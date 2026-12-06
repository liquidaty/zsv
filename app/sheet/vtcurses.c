// vtcurses: see vtcurses.h. Keeps two grids, what the program drew and what the terminal shows,
// and refresh() writes only the cells that differ

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <utf8proc.h>

#include "vtcurses.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#else
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#endif

#define VT_DEFAULT_ROWS 24
#define VT_DEFAULT_COLS 80
#define VT_DEFAULT_ESCDELAY_MS 1000 // ncurses' default
#define VT_RESIZE_POLL_MS 100       // longest getch() waits between checks of the terminal size
#define VT_SEQ_MAX 16               // bytes after ESC that the key decoder reads
#define VT_PRINTW_STACK 512         // printw() output that needs no allocation
#define VT_TABSTOP 8
#define VT_ESC 0x1b
#define VT_DEL 0x7f
#define VT_REPLACEMENT_CHAR 0xFFFD
#define VT_READ_TIMEOUT (-1)
#define VT_READ_EOF (-2)
#define VT_KEY_UNNAMED (KEY_MAX + 1) // a complete escape sequence for a key not in the table

// cp 0: the right half of the wide character to its left
struct vt_cell {
  uint32_t cp;
  attr_t attr;
};

struct vtcurses_window {
  bool keypad;
};

static WINDOW vt_stdscr;
WINDOW *stdscr = &vt_stdscr;
int LINES, COLS;

static struct {
  struct vt_cell *want; // LINES * COLS: what the program drew
  struct vt_cell *have; // LINES * COLS: what the terminal shows
  int y, x;
  attr_t attr;
  attr_t term_attr;   // the terminal's current SGR state
  int term_y, term_x; // where refresh() left the terminal's cursor; -1: unknown
  short pair_fg[COLOR_PAIRS], pair_bg[COLOR_PAIRS];
  int delay_ms; // getch() wait; < 0 blocks
  int escdelay_ms;
  // input read but not yet returned: the bytes after an unrecognized ESC, decoded again in turn.
  // Each unread puts back at most VT_SEQ_MAX bytes, all of them read from here or since
  unsigned char pending[2 * VT_SEQ_MAX];
  int pending_len, pending_pos;
  uint32_t utf8_cp; // a UTF-8 character addch() is assembling
  int utf8_need, utf8_len;
  bool clear_pending;          // clear(): the next refresh clears the terminal and redraws every cell
  volatile sig_atomic_t ended; // endwin(): the next refresh restores the program's screen; read by signal handlers
  struct {
    char *buf;
    size_t len, cap;
  } out;
#ifndef VTCURSES_NO_TTY
  struct termios shell, prog;
  bool have_tty;
#endif
} vt = {.delay_ms = -1, .escdelay_ms = VT_DEFAULT_ESCDELAY_MS, .term_y = -1, .term_x = -1};

static const struct vt_cell vt_blank = {' ', A_NORMAL};

// Platform: write bytes, read one byte within timeout_ms (< 0 blocks), get the terminal size, sleep
#if defined(__EMSCRIPTEN__)

EM_JS(void, vt_js_write, (const char *buf, size_t len), { Module.vtWrite(HEAPU8.slice(buf, buf + len)); })
EM_ASYNC_JS(int, vt_js_read_byte, (int timeout_ms), { return await Module.vtReadByte(timeout_ms); })
EM_JS(int, vt_js_rows, (void), { return Module.vtRows(); })
EM_JS(int, vt_js_cols, (void), { return Module.vtCols(); })

static int vt_write(const char *buf, size_t len) {
  vt_js_write(buf, len);
  return 0;
}

static int vt_read_byte(int timeout_ms) {
  int b = vt_js_read_byte(timeout_ms);
  return b < 0 ? VT_READ_TIMEOUT : b;
}

static void vt_size(int *rows, int *cols) {
  *rows = vt_js_rows();
  *cols = vt_js_cols();
  if (*rows <= 0 || *cols <= 0) {
    *rows = VT_DEFAULT_ROWS;
    *cols = VT_DEFAULT_COLS;
  }
}

static void vt_sleep_ms(int ms) {
  emscripten_sleep((unsigned int)ms);
}

#else

static int vt_write(const char *buf, size_t len) {
  while (len) {
    ssize_t n = write(STDOUT_FILENO, buf, len);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return -1;
    buf += n;
    len -= (size_t)n;
  }
  return 0;
}

static int vt_read_byte(int timeout_ms) {
  struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
  for (;;) {
    int r = poll(&p, 1, timeout_ms);
    if (r < 0 && errno == EINTR)
      continue;
    if (r <= 0)
      return VT_READ_TIMEOUT;
    unsigned char b;
    ssize_t n = read(STDIN_FILENO, &b, 1);
    if (n == 1)
      return b;
    if (n < 0 && errno == EINTR)
      continue;
    return VT_READ_EOF;
  }
}

static void vt_size(int *rows, int *cols) {
  struct winsize ws;
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row && ws.ws_col) {
    *rows = ws.ws_row;
    *cols = ws.ws_col;
  } else {
    *rows = VT_DEFAULT_ROWS;
    *cols = VT_DEFAULT_COLS;
  }
}

static void vt_sleep_ms(int ms) {
  struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
  while (nanosleep(&ts, &ts) && errno == EINTR)
    ;
}

#endif

#ifdef VTCURSES_NO_TTY
#define vt_tty_apply() OK
#define vt_redraw_if_resumed()
#else
static int vt_tty_apply(void) {
  return !vt.have_tty || !tcsetattr(STDIN_FILENO, TCSANOW, &vt.prog) ? OK : ERR;
}

static volatile sig_atomic_t vt_resumed; // the program stopped on SIGTSTP and continued

// Give the terminal back to the shell from a signal handler (async-signal-safe calls only)
static void vt_leave_from_signal(void) {
  static const char leave[] = "\x1b[0m\x1b[?25h\x1b[?1049l";
  if (!vt.ended) {
    vt_write(leave, sizeof(leave) - 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &vt.shell);
  }
}

// SIGINT, SIGTERM: as ncurses does, restore the terminal, then end as the signal would have
static void vt_on_quit(int sig) {
  vt_leave_from_signal();
  signal(sig, SIG_DFL);
  raise(sig); // delivered once this handler returns
}

// <ctrl>z, as ncurses handles it: give the terminal back, stop, and on continuing take it again.
// Async-signal-safe calls only; the next getch() redraws the screen
static void vt_on_tstp(int sig) {
  static const char enter[] = "\x1b[?1049h";
  int saved_errno = errno;
  vt_leave_from_signal();
  signal(sig, SIG_DFL);
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, sig);
  pthread_sigmask(SIG_UNBLOCK, &set, NULL); // blocked while its handler runs
  raise(sig);                               // stops here until SIGCONT
  signal(sig, vt_on_tstp);
  if (!vt.ended) {
    tcsetattr(STDIN_FILENO, TCSANOW, &vt.prog);
    vt_write(enter, sizeof(enter) - 1);
    vt_resumed = 1;
  }
  errno = saved_errno;
}

// Handle sig with handler, unless a parent already chose what it does (e.g. SIG_IGN)
static void vt_catch(int sig, void (*handler)(int)) {
  void (*prior)(int) = signal(sig, handler);
  if (prior != SIG_DFL && prior != SIG_ERR)
    signal(sig, prior);
}

static void vt_redraw_if_resumed(void) {
  if (vt_resumed) {
    vt_resumed = 0;
    vt.clear_pending = true;
    vtcurses_refresh();
  }
}
#endif

static void vt_flush(void) {
  if (vt.out.len)
    vt_write(vt.out.buf, vt.out.len);
  vt.out.len = 0;
}

// Queue output; what cannot be queued (out of memory) is written at once, after what was queued
static void vt_out(const char *s, size_t n) {
  if (vt.out.len + n > vt.out.cap) {
    size_t cap = vt.out.cap ? vt.out.cap : 4096;
    while (cap < vt.out.len + n && cap <= SIZE_MAX / 2)
      cap *= 2;
    char *buf = cap >= vt.out.len + n ? realloc(vt.out.buf, cap) : NULL;
    if (!buf) {
      vt_flush();
      vt_write(s, n);
      return;
    }
    vt.out.buf = buf;
    vt.out.cap = cap;
  }
  memcpy(vt.out.buf + vt.out.len, s, n);
  vt.out.len += n;
}

#define vt_out_lit(s) vt_out(s, sizeof(s) - 1)

static void vt_out_cup(int y, int x) {
  vt.term_y = vt.term_x = -1; // until refresh() records where it leaves the cursor
  char s[32];
  int n = snprintf(s, sizeof(s), "\x1b[%d;%dH", y + 1, x + 1);
  if (n > 0 && (size_t)n < sizeof(s))
    vt_out(s, (size_t)n);
}

static void vt_out_sgr(attr_t a) {
  char s[64];
  size_t n = 0;
  memcpy(s, "\x1b[0", 3);
  n = 3;
#define VT_SGR(flag, code)                                                                                             \
  if (a & (flag)) {                                                                                                    \
    memcpy(s + n, code, sizeof(code) - 1);                                                                             \
    n += sizeof(code) - 1;                                                                                             \
  }
  VT_SGR(A_BOLD, ";1")
  VT_SGR(A_DIM, ";2")
  VT_SGR(A_ITALIC, ";3")
  VT_SGR(A_UNDERLINE, ";4")
  VT_SGR(A_BLINK, ";5")
  VT_SGR(A_REVERSE | A_STANDOUT, ";7")
#undef VT_SGR
  int pair = PAIR_NUMBER(a);
  if (pair) {
    if (vt.pair_fg[pair] >= COLOR_BLACK && vt.pair_fg[pair] <= COLOR_WHITE)
      n += (size_t)snprintf(s + n, sizeof(s) - n, ";3%d", vt.pair_fg[pair]);
    if (vt.pair_bg[pair] >= COLOR_BLACK && vt.pair_bg[pair] <= COLOR_WHITE)
      n += (size_t)snprintf(s + n, sizeof(s) - n, ";4%d", vt.pair_bg[pair]);
  }
  s[n++] = 'm';
  vt_out(s, n);
  vt.term_attr = a;
}

static void vt_fill(struct vt_cell *grid, struct vt_cell c) {
  for (size_t i = 0, n = (size_t)LINES * (size_t)COLS; i < n; i++)
    grid[i] = c;
}

// Make both grids rows x cols, keeping what the program drew where it still fits, as ncurses'
// resizeterm() does. The terminal is redrawn at the next refresh. On failure the size is unchanged
static int vt_resize(int rows, int cols) {
  if (rows <= 0 || cols <= 0 || (size_t)rows > SIZE_MAX / sizeof(struct vt_cell) / (size_t)cols)
    return ERR;
  size_t n = (size_t)rows * (size_t)cols;
  struct vt_cell *want = malloc(n * sizeof(*want));
  struct vt_cell *have = malloc(n * sizeof(*have));
  if (!want || !have) {
    free(want);
    free(have);
    return ERR;
  }
  for (size_t i = 0; i < n; i++)
    want[i] = vt_blank;
  for (int y = 0; vt.want && y < rows && y < LINES; y++) {
    const struct vt_cell *from = vt.want + (size_t)y * (size_t)COLS;
    struct vt_cell *to = want + (size_t)y * (size_t)cols;
    int w = cols < COLS ? cols : COLS;
    memcpy(to, from, (size_t)w * sizeof(*to));
    if (w < COLS && !from[w].cp) // a wide character cut in half at the new right edge
      to[w - 1] = vt_blank;
  }
  free(vt.want);
  free(vt.have);
  vt.want = want;
  vt.have = have;
  LINES = rows;
  COLS = cols;
  vt.clear_pending = true;
  if (vt.y >= LINES)
    vt.y = LINES - 1;
  if (vt.x >= COLS)
    vt.x = COLS - 1;
  return OK;
}

static int vt_charwidth(uint32_t cp) {
  return utf8proc_charwidth((utf8proc_int32_t)cp) == 2 ? 2 : 1;
}

// Set one cell, blanking the other half of any wide character it overwrites part of
static void vt_set_cell(int y, int x, uint32_t cp, attr_t attr) {
  struct vt_cell *row = vt.want + (size_t)y * (size_t)COLS;
  if (cp && !row[x].cp && x > 0)
    row[x - 1] = vt_blank;
  if (row[x].cp && x + 1 < COLS && !row[x + 1].cp)
    row[x + 1] = vt_blank;
  row[x].cp = cp;
  row[x].attr = attr & ~A_CHARTEXT;
}

// Move the cursor past w columns, to the next line at the right edge. At the bottom-right
// corner the cursor stays and the call fails, as in ncurses
static int vt_advance(int w) {
  vt.x += w;
  if (vt.x < COLS)
    return OK;
  if (vt.y + 1 < LINES) {
    vt.y++;
    vt.x = 0;
    return OK;
  }
  vt.x = COLS - 1;
  return ERR;
}

static int vt_put_cp(uint32_t cp, attr_t attr) {
  if (!vt.want)
    return ERR;
  switch (cp) {
  case '\n':
    vtcurses_clrtoeol();
    if (vt.y + 1 >= LINES)
      return ERR;
    vt.y++;
    vt.x = 0;
    return OK;
  case '\r':
    vt.x = 0;
    return OK;
  case '\b':
    if (vt.x > 0)
      vt.x--;
    return OK;
  case '\t':
    for (int n = VT_TABSTOP - vt.x % VT_TABSTOP; n > 0; n--)
      if (vt_put_cp(' ', attr) == ERR)
        return ERR;
    return OK;
  }
  if (cp < 0x20 || cp == VT_DEL) // drawn as ^X, as ncurses does
    return vt_put_cp('^', attr) == ERR ? ERR : vt_put_cp(cp ^ 0x40, attr);
  if (utf8proc_charwidth((utf8proc_int32_t)cp) <= 0)
    return OK; // combining and other zero-width characters are not drawn
  int w = vt_charwidth(cp);
  if (w > COLS) // fits on no line, which ncurses also refuses
    return ERR;
  if (w == 2 && vt.x == COLS - 1) { // a wide character that does not fit wraps, leaving a blank
    vt_set_cell(vt.y, vt.x, ' ', attr);
    if (vt_advance(1) == ERR)
      return ERR;
  }
  vt_set_cell(vt.y, vt.x, cp, attr);
  if (w == 2)
    vt_set_cell(vt.y, vt.x + 1, 0, attr);
  return vt_advance(w);
}

// Feed one byte of UTF-8 text. A malformed sequence draws U+FFFD
static int vt_put_byte(unsigned char b, attr_t attr) {
  static const uint32_t min_cp[] = {0, 0x80, 0x800, 0x10000}; // smallest code point of each length: shorter is overlong
  int rc = OK;
  if (vt.utf8_need) {
    if ((b & 0xc0) == 0x80) {
      vt.utf8_cp = (vt.utf8_cp << 6) | (b & 0x3f);
      if (--vt.utf8_need)
        return OK;
      uint32_t cp = vt.utf8_cp;
      if (cp < min_cp[vt.utf8_len - 1] || !utf8proc_codepoint_valid((utf8proc_int32_t)cp))
        cp = VT_REPLACEMENT_CHAR;
      return vt_put_cp(cp, attr);
    }
    vt.utf8_need = 0; // a truncated sequence, then b starts anew
    rc = vt_put_cp(VT_REPLACEMENT_CHAR, attr);
  }
  if (b < 0x80)
    return vt_put_cp(b, attr) == ERR ? ERR : rc;
  if (b >= 0xc2 && b <= 0xdf)
    vt.utf8_need = 1, vt.utf8_cp = b & 0x1f;
  else if (b >= 0xe0 && b <= 0xef)
    vt.utf8_need = 2, vt.utf8_cp = b & 0x0f;
  else if (b >= 0xf0 && b <= 0xf4)
    vt.utf8_need = 3, vt.utf8_cp = b & 0x07;
  else
    return vt_put_cp(VT_REPLACEMENT_CHAR, attr);
  vt.utf8_len = vt.utf8_need + 1;
  return rc;
}

WINDOW *vtcurses_initscr(void) {
  if (vt.want)
    return stdscr;
#ifndef VTCURSES_NO_TTY
  vt.have_tty = !tcgetattr(STDIN_FILENO, &vt.shell);
  vt.prog = vt.shell;
  if (vt.have_tty) {
    vt_catch(SIGTSTP, vt_on_tstp);
    vt_catch(SIGINT, vt_on_quit);
    vt_catch(SIGTERM, vt_on_quit);
  }
#endif
  for (int i = 0; i < COLOR_PAIRS; i++)
    vt.pair_fg[i] = vt.pair_bg[i] = -1;
  int rows, cols;
  vt_size(&rows, &cols);
  if (vt_resize(rows, cols) == ERR) { // ncurses also ends the program when it cannot start
    fprintf(stderr, "Unable to initialize the screen: out of memory\n");
    exit(1);
  }
  vt_out_lit("\x1b[?1049h"); // alternate screen
  return stdscr;
}

int vtcurses_endwin(void) {
  if (!vt.want || vt.ended)
    return ERR;
  vt_out_sgr(A_NORMAL);
  vt_out_cup(LINES - 1, 0);
  vt_out_lit("\x1b[?25h\x1b[?1049l"); // cursor visible; normal screen
  vt_flush();
  vt.ended = true;
#ifndef VTCURSES_NO_TTY
  if (vt.have_tty && tcsetattr(STDIN_FILENO, TCSANOW, &vt.shell))
    return ERR;
#endif
  return OK;
}

int vtcurses_refresh(void) {
  if (!vt.want)
    return ERR;
  if (vt.ended) {
    vt.ended = false;
    vt_out_lit("\x1b[?1049h");
    vt.clear_pending = true;
    if (vt_tty_apply() == ERR)
      return ERR;
  }
  if (vt.clear_pending) {
    vt_out_sgr(A_NORMAL);
    vt_out_lit("\x1b[H\x1b[2J");
    vt_fill(vt.have, vt_blank);
    vt.clear_pending = false;
  }
  for (int y = 0; y < LINES; y++) {
    struct vt_cell *want = vt.want + (size_t)y * (size_t)COLS, *have = vt.have + (size_t)y * (size_t)COLS;
    int tx = -1; // the terminal cursor's column on this row, or -1 if unknown
    for (int x = 0; x < COLS;) {
      int w = want[x].cp && x + 1 < COLS && !want[x + 1].cp ? 2 : 1;
      bool same = want[x].cp == have[x].cp && want[x].attr == have[x].attr;
      if (w == 2)
        same = same && want[x + 1].cp == have[x + 1].cp && want[x + 1].attr == have[x + 1].attr;
      if (same) {
        x += w;
        continue;
      }
      if (tx != x)
        vt_out_cup(y, x);
      if (want[x].attr != vt.term_attr)
        vt_out_sgr(want[x].attr);
      char u[4];
      utf8proc_ssize_t n = utf8proc_encode_char(want[x].cp ? (utf8proc_int32_t)want[x].cp : ' ', (utf8proc_uint8_t *)u);
      vt_out(u, (size_t)n);
      for (int i = 0; i < w; i++)
        have[x + i] = want[x + i];
      x += w;
      // position the cursor again past the right edge, where the terminal waits to wrap, and after a
      // wide character, which a terminal with older Unicode tables may draw one column wide
      tx = w == 1 && x < COLS ? x : -1;
    }
  }
  if (vt.out.len || vt.term_y != vt.y || vt.term_x != vt.x) {
    vt_out_cup(vt.y, vt.x);
    vt.term_y = vt.y;
    vt.term_x = vt.x;
  }
  vt_flush();
  return OK;
}

int vtcurses_erase(void) {
  if (!vt.want)
    return ERR;
  vt_fill(vt.want, vt_blank);
  vt.y = vt.x = 0;
  return OK;
}

int vtcurses_clear(void) {
  vt.clear_pending = true;
  return vtcurses_erase();
}

int vtcurses_clrtoeol(void) {
  if (!vt.want)
    return ERR;
  for (int x = vt.x; x < COLS; x++)
    vt_set_cell(vt.y, x, ' ', A_NORMAL);
  return OK;
}

int vtcurses_move(int y, int x) {
  if (y < 0 || y >= LINES || x < 0 || x >= COLS)
    return ERR;
  vt.y = y;
  vt.x = x;
  vt.utf8_need = 0;
  return OK;
}

int vtcurses_addch(chtype ch) {
  attr_t a = ch & ~A_CHARTEXT;
  return vt_put_byte((unsigned char)(ch & A_CHARTEXT), ((a & A_COLOR) ? vt.attr & ~A_COLOR : vt.attr) | a);
}

int vtcurses_addnstr(const char *s, int n) {
  for (int i = 0; (n < 0 || i < n) && s[i]; i++)
    if (vt_put_byte((unsigned char)s[i], vt.attr) == ERR)
      return ERR;
  return OK;
}

int vtcurses_addnwstr(const wchar_t *s, int n) {
  for (int i = 0; (n < 0 || i < n) && s[i]; i++) {
    uint32_t cp = (uint32_t)s[i];
    if (vt_put_cp(utf8proc_codepoint_valid((utf8proc_int32_t)cp) ? cp : VT_REPLACEMENT_CHAR, vt.attr) == ERR)
      return ERR;
  }
  return OK;
}

int vtcurses_printw(const char *fmt, ...) {
  char stackbuf[VT_PRINTW_STACK];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(stackbuf, sizeof(stackbuf), fmt, ap);
  va_end(ap);
  if (n < 0)
    return ERR;
  if ((size_t)n < sizeof(stackbuf))
    return vtcurses_addnstr(stackbuf, n);
  char *buf = malloc((size_t)n + 1);
  if (!buf)
    return ERR;
  va_start(ap, fmt);
  vsnprintf(buf, (size_t)n + 1, fmt, ap);
  va_end(ap);
  int rc = vtcurses_addnstr(buf, n);
  free(buf);
  return rc;
}

int vtcurses_attron(int attrs) {
  attr_t a = (attr_t)attrs;
  if (a & A_COLOR) // one color pair at a time
    vt.attr &= ~A_COLOR;
  vt.attr |= a & ~A_CHARTEXT;
  return OK;
}

int vtcurses_attroff(int attrs) {
  attr_t a = (attr_t)attrs;
  if (a & A_COLOR) // any color pair turns color off, as in ncurses
    a |= A_COLOR;
  vt.attr &= ~(a & ~A_CHARTEXT);
  return OK;
}

int vtcurses_cury(void) {
  return vt.y;
}

int vtcurses_curx(void) {
  return vt.x;
}

bool vtcurses_has_colors(void) {
  return true;
}

int vtcurses_start_color(void) {
  return OK;
}

int vtcurses_use_default_colors(void) {
  return OK;
}

int vtcurses_init_pair(short pair, short fg, short bg) {
  if (pair < 1 || pair >= COLOR_PAIRS)
    return ERR;
  vt.pair_fg[pair] = fg;
  vt.pair_bg[pair] = bg;
  return OK;
}

// The key an escape sequence (the bytes after ESC) stands for, or 0
static int vt_key_for(const unsigned char *seq, int n) {
  static const struct {
    const char *seq;
    int key;
  } keys[] = {
    {"[A", KEY_UP},        {"[B", KEY_DOWN},     {"[C", KEY_RIGHT},  {"[D", KEY_LEFT},   {"OA", KEY_UP},
    {"OB", KEY_DOWN},      {"OC", KEY_RIGHT},    {"OD", KEY_LEFT},   {"[1;2A", KEY_SR},  {"[1;2B", KEY_SF},
    {"[1;2C", KEY_SRIGHT}, {"[1;2D", KEY_SLEFT}, {"[H", KEY_HOME},   {"OH", KEY_HOME},   {"[1~", KEY_HOME},
    {"[7~", KEY_HOME},     {"[F", KEY_END},      {"OF", KEY_END},    {"[4~", KEY_END},   {"[8~", KEY_END},
    {"[2~", KEY_IC},       {"[3~", KEY_DC},      {"[5~", KEY_PPAGE}, {"[6~", KEY_NPAGE}, {"[Z", KEY_BTAB},
    {"OM", KEY_ENTER},     {"OP", KEY_F(1)},     {"OQ", KEY_F(2)},   {"OR", KEY_F(3)},   {"OS", KEY_F(4)},
    {"[11~", KEY_F(1)},    {"[12~", KEY_F(2)},   {"[13~", KEY_F(3)}, {"[14~", KEY_F(4)}, {"[15~", KEY_F(5)},
    {"[17~", KEY_F(6)},    {"[18~", KEY_F(7)},   {"[19~", KEY_F(8)}, {"[20~", KEY_F(9)}, {"[21~", KEY_F(10)},
    {"[23~", KEY_F(11)},   {"[24~", KEY_F(12)},
  };
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
    if (strlen(keys[i].seq) == (size_t)n && !memcmp(keys[i].seq, seq, (size_t)n))
      return keys[i].key;
  return 0;
}

// The next input byte: one put back first, then the terminal's within timeout_ms
static int vt_next_byte(int timeout_ms) {
  if (vt.pending_pos < vt.pending_len)
    return vt.pending[vt.pending_pos++];
  return vt_read_byte(timeout_ms);
}

// Put n bytes back before any still pending, to be read (and decoded) again
static void vt_unread(const unsigned char *b, int n) {
  int left = vt.pending_len - vt.pending_pos;
  if (n > (int)sizeof(vt.pending) - left) // more than was read: see pending
    n = (int)sizeof(vt.pending) - left;
  memmove(vt.pending + n, vt.pending + vt.pending_pos, (size_t)left);
  memcpy(vt.pending, b, (size_t)n);
  vt.pending_pos = 0;
  vt.pending_len = n + left;
}

// After ESC: the key its sequence stands for, or VT_KEY_UNNAMED for a complete sequence of a key
// not in the table (e.g. <ctrl>Left, ESC [ 1 ; 5 D), as ncurses returns a code sheet does not bind.
// Otherwise ESC, and the bytes that followed are read again, so ESC ESC [ B is ESC then KEY_DOWN
static int vt_decode_escape(void) {
  unsigned char seq[VT_SEQ_MAX];
  bool complete = false;
  int n = 0, c = vt_next_byte(vt.escdelay_ms);
  if (c < 0)
    return VT_ESC;
  seq[n++] = (unsigned char)c;
  if (c == '[') { // CSI: parameter (0x30-0x3f) and intermediate (0x20-0x2f) bytes, then a final byte
    while (n < VT_SEQ_MAX && (c = vt_next_byte(vt.escdelay_ms)) >= 0) {
      seq[n++] = (unsigned char)c;
      if ((complete = c >= 0x40 && c <= 0x7e) || c < 0x20 || c > 0x3f)
        break;
    }
  } else if (c == 'O' && (c = vt_next_byte(vt.escdelay_ms)) >= 0) { // SS3, then one final byte
    seq[n++] = (unsigned char)c;
    complete = c >= 0x40 && c <= 0x7e;
  }
  int key = vt_key_for(seq, n);
  if (key)
    return key;
  if (complete)
    return VT_KEY_UNNAMED;
  vt_unread(seq, n);
  return VT_ESC;
}

// The terminal changed size and the grids now match it
static bool vt_resized(void) {
  int rows, cols;
  vt_size(&rows, &cols);
  return (rows != LINES || cols != COLS) && vt_resize(rows, cols) == OK;
}

int vtcurses_getch(void) {
  vtcurses_refresh(); // as ncurses' wgetch() does
  for (int left = vt.delay_ms;;) {
    vt_redraw_if_resumed();
    int slice = left >= 0 && left < VT_RESIZE_POLL_MS ? left : VT_RESIZE_POLL_MS;
    int b = vt_next_byte(slice);
    if (b == VT_READ_EOF)
      return ERR;
    if (b >= 0) {
      if (b == VT_ESC && stdscr->keypad)
        return vt_decode_escape();
      return b == VT_DEL && stdscr->keypad ? KEY_BACKSPACE : b;
    }
    if (vt_resized())
      return KEY_RESIZE;
    if (left >= 0 && (left -= slice) <= 0)
      return ERR;
  }
}

int vtcurses_keypad(WINDOW *win, bool on) {
  win->keypad = on;
  return OK;
}

int vtcurses_cbreak(void) {
#ifndef VTCURSES_NO_TTY
  vt.prog.c_lflag &= ~(tcflag_t)ICANON;
  vt.prog.c_cc[VMIN] = 1;
  vt.prog.c_cc[VTIME] = 0;
#endif
  vt.delay_ms = -1;
  return vt_tty_apply();
}

int vtcurses_raw(void) {
#ifndef VTCURSES_NO_TTY
  vt.prog.c_lflag &= ~(tcflag_t)(ISIG | IEXTEN);
  vt.prog.c_iflag &= ~(tcflag_t)(IXON | BRKINT | PARMRK);
#endif
  return vtcurses_cbreak();
}

int vtcurses_noecho(void) {
#ifndef VTCURSES_NO_TTY
  vt.prog.c_lflag &= ~(tcflag_t)ECHO;
#endif
  return vt_tty_apply();
}

int vtcurses_halfdelay(int tenths) {
  if (tenths < 1 || tenths > 255)
    return ERR;
  int rc = vtcurses_cbreak();
  vt.delay_ms = tenths * 100;
  return rc;
}

void vtcurses_timeout(int ms) {
  vt.delay_ms = ms;
}

int vtcurses_set_escdelay(int ms) {
  if (ms < 0)
    return ERR;
  vt.escdelay_ms = ms;
  return OK;
}

int vtcurses_def_prog_mode(void) {
#ifndef VTCURSES_NO_TTY
  if (vt.have_tty && tcgetattr(STDIN_FILENO, &vt.prog))
    return ERR;
#endif
  return OK;
}

int vtcurses_napms(int ms) {
  if (ms > 0)
    vt_sleep_ms(ms);
  return OK;
}

int vtcurses_beep(void) {
  vt_out_lit("\a");
  vt_flush();
  return OK;
}

// ncurses' names: the character itself, ^X for a control character, M- before one with the
// high bit set, or the KEY_ name; NULL for a code with no name
const char *vtcurses_keyname(int c) {
  static const struct {
    int key;
    const char *name;
  } names[] = {
    {KEY_DOWN, "KEY_DOWN"},   {KEY_UP, "KEY_UP"},         {KEY_LEFT, "KEY_LEFT"},
    {KEY_RIGHT, "KEY_RIGHT"}, {KEY_HOME, "KEY_HOME"},     {KEY_BACKSPACE, "KEY_BACKSPACE"},
    {KEY_DC, "KEY_DC"},       {KEY_IC, "KEY_IC"},         {KEY_SF, "KEY_SF"},
    {KEY_SR, "KEY_SR"},       {KEY_NPAGE, "KEY_NPAGE"},   {KEY_PPAGE, "KEY_PPAGE"},
    {KEY_ENTER, "KEY_ENTER"}, {KEY_BTAB, "KEY_BTAB"},     {KEY_END, "KEY_END"},
    {KEY_SLEFT, "KEY_SLEFT"}, {KEY_SRIGHT, "KEY_SRIGHT"}, {KEY_RESIZE, "KEY_RESIZE"},
  };
  static char buf[16]; // "M-^X", or "KEY_F(nn)"
  if (c >= 0 && c <= 0xff) {
    size_t n = 0;
    if (c & 0x80) {
      memcpy(buf, "M-", 2);
      n = 2;
      c &= 0x7f;
    }
    if (c < 0x20 || c == VT_DEL) {
      buf[n++] = '^';
      c ^= 0x40;
    }
    buf[n++] = (char)c;
    buf[n] = '\0';
    return buf;
  }
  if (c >= KEY_F0 && c <= KEY_F(63)) {
    snprintf(buf, sizeof(buf), "KEY_F(%d)", c - KEY_F0);
    return buf;
  }
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    if (names[i].key == c)
      return names[i].name;
  return NULL;
}
