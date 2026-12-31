#ifdef WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h> // For MultiByteToWideChar
#endif

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _XOPEN_SOURCE_EXTENDED
#define _XOPEN_SOURCE_EXTENDED
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>

#include <zsv.h>

#include "sheet/curses.h"
#ifdef HAVE_VTCURSES
#include "sheet/vtcurses.c"
#endif
#include "sheet/terminal.h"

#include <locale.h>
#include <wchar.h>
#include <pthread.h>
#ifndef WIN32
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

#define ZSV_COMMAND sheet
#include "zsv_command.h"

#include "../include/zsv/ext/sheet.h"
#include "../include/zsv/utils/string.h"
#include "../include/zsv/utils/utf8.h"
#include "sheet/sheet_internal.h"
#include "sheet/struct-ops.h"
#include "sheet/pattern.c"
#include "sheet/screen_buffer.c"
#include "sheet/lexer.c"
#include "sheet/procedure.c"
#include "utils/column_range.h"

/* TODO: move this somewhere else like common or utils */
#define UNUSED(X) ((void)X)

struct zsvsheet_opts {
  char hide_row_nums;                  // if 1, will load row nums
  const struct zsvsheet_pattern *find; // borrowed; NULL when not searching
  size_t find_specified_column_plus_1; // if 0, find in any column; else only search specified column (1-based)
  size_t find_start_colnum;            // parser column where the first row searched begins
  size_t find_stop_rownum;             // last row searched; 0 searches through the last row
  size_t find_stop_colnum;             // on the stop row, search columns before this one; SIZE_MAX: the whole row
  char find_last;                      // report the last match in the range rather than the first
  size_t found_rownum;
  size_t found_colnum;
  // if set, called with each data row and its raw row number, through row find_stop_rownum, and
  // the screen buffer is left as it is
  void (*on_row)(void *ctx, zsv_parser parser, size_t rownum);
  void *on_row_ctx;
};

#define ZSVSHEET_COMPARE_DIFF_COLOR_PAIR 1
#define ZSVSHEET_COMPARE_MATCH_COLOR_PAIR 2

struct zsvsheet_compare_opts {
  struct zsv_column_range r1, r2;
  char active;
};

// Column name lookup for :compare: searches screen buffer header row (row 0)
struct zsvsheet_colname_lookup_ctx {
  zsvsheet_screen_buffer_t buffer;
  size_t col_offset; // 1 if rownum column present, else 0
};

static unsigned zsvsheet_colname_lookup(const char *name, size_t len, unsigned start_after, void *ctx) {
  struct zsvsheet_colname_lookup_ctx *c = ctx;
  size_t colcount = zsvsheet_screen_buffer_cols(c->buffer);
  for (size_t i = c->col_offset; i < colcount; i++) {
    unsigned data_col = (unsigned)(i - c->col_offset + 1); // 1-based data column
    if (data_col <= start_after)
      continue;
    const unsigned char *colname = zsvsheet_screen_buffer_cell_display(c->buffer, 0, i);
    if (colname) {
      size_t clen = strlen((const char *)colname);
      if (clen == len && zsv_strincmp(colname, clen, (const unsigned char *)name, len) == 0)
        return data_col;
    }
  }
  return 0;
}

static const char *zsvsheet_colname_at(unsigned col_1based, size_t *len, void *ctx) {
  struct zsvsheet_colname_lookup_ctx *c = ctx;
  if (col_1based == 0)
    return NULL;
  size_t buf_col = (col_1based - 1) + c->col_offset;
  size_t colcount = zsvsheet_screen_buffer_cols(c->buffer);
  if (buf_col >= colcount)
    return NULL;
  const unsigned char *name = zsvsheet_screen_buffer_cell_display(c->buffer, 0, buf_col);
  if (!name)
    return NULL;
  *len = strlen((const char *)name);
  return (const char *)name;
}

// Wrapper: parse compare spec and populate zsvsheet_compare_opts.
// lookup and name_at share the same ctx.
static int zsvsheet_parse_compare(const char *spec, struct zsvsheet_compare_opts *cmp, zsv_column_name_lookup lookup,
                                  zsv_column_name_at name_at, void *ctx) {
  if (zsv_column_range_parse_ex(spec, &cmp->r1, &cmp->r2, lookup, ctx, name_at, ctx) != 0)
    return -1;
  cmp->active = 1;
  return 0;
}

#include "sheet/utf8-width.c"
#include "sheet/cell-overlay.c"
#include "sheet/status-message.c"
#include "sheet/clipboard.c"
#include "sheet/number.c"
#include "sheet/stats.c"
#include "sheet/edits.c"
#include "sheet/hidden-columns.c"
#include "sheet/undo.c"
#include "sheet/ui_buffer.c"
#include "sheet/index.c"
#include "sheet/read-data.c"
#include "sheet/key-bindings.c"

// set once the terminal that sheet reads keys from (stdin) has hung up or closed
static char zsvsheet_input_gone = 0;

static int zsvsheet_input_closed(void) {
#ifdef WIN32
  return 0;
#else
  struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
  if (poll(&p, 1, 0) != 1)
    return 0;
  if (p.revents & (POLLHUP | POLLERR))
    return 1;
  if (p.revents & POLLNVAL) { // macOS also reports this for a working stdin opened as /dev/tty
    struct termios t;
    return fcntl(STDIN_FILENO, F_GETFD) < 0 || (tcgetattr(STDIN_FILENO, &t) < 0 && errno == EIO);
  }
  return 0;
#endif
}

// getch() for every input loop. Once the terminal is gone, getch() returns ERR at once rather
// than after its timeout, and a loop that retries would spin: report the key as ESC, which
// cancels any prompt, and set zsvsheet_input_gone, on which the main loop ends.
static int zsvsheet_getch(void) {
  int ch = getch();
  if (ch == ERR && (zsvsheet_input_gone || zsvsheet_input_closed())) {
    zsvsheet_input_gone = 1;
    return ZSVSHEET_KEY_ESC;
  }
  return ch;
}

// Compare columns and set cell_attrs for cells that differ
static void zsvsheet_apply_compare_attrs(struct zsvsheet_ui_buffer *uib, const struct zsvsheet_compare_opts *cmp) {
  if (!cmp->active || !uib || !uib->buffer)
    return;
  struct zsvsheet_screen_buffer *buff = uib->buffer;
  size_t rows = uib->buff_used_rows;
  size_t cols = zsvsheet_screen_buffer_cols(buff);
  size_t total = zsvsheet_screen_buffer_rows(buff);

  // Allocate cell_attrs if needed
  if (!buff->cell_attrs) {
    buff->cell_attrs = calloc(total, cols * sizeof(*buff->cell_attrs));
    if (!buff->cell_attrs)
      return;
  } else {
    memset(buff->cell_attrs, 0, total * cols * sizeof(*buff->cell_attrs));
  }

  // Account for rownum column offset
  size_t col_offset = uib->rownum_col_offset ? 1 : 0;

  int diff_attr = COLOR_PAIR(ZSVSHEET_COMPARE_DIFF_COLOR_PAIR);
  int match_attr = COLOR_PAIR(ZSVSHEET_COMPARE_MATCH_COLOR_PAIR);

  // Start from row 1 (skip header row 0)
  for (size_t r = 1; r < rows; r++) {
    for (size_t k = 0; k < cmp->r1.count; k++) {
      size_t c1 = cmp->r1.start + k + col_offset;
      size_t c2 = cmp->r2.start + k + col_offset;
      if (c1 >= cols || c2 >= cols)
        continue;
      const unsigned char *v1 = zsvsheet_screen_buffer_cell_display(buff, r, c1);
      const unsigned char *v2 = zsvsheet_screen_buffer_cell_display(buff, r, c2);
      const char *s1 = v1 ? (const char *)v1 : "";
      const char *s2 = v2 ? (const char *)v2 : "";
      int attr = (strcmp(s1, s2) != 0) ? diff_attr : match_attr;
      buff->cell_attrs[r * cols + c1] = attr;
      buff->cell_attrs[r * cols + c2] = attr;
    }
  }
}

// One past the last screen column the display can reach
static size_t zsvsheet_max_buffer_cols(struct zsvsheet_ui_buffer *ui_buffer) {
  size_t col_count = ui_buffer->dimensions.col_count + (ui_buffer->rownum_col_offset ? 1 : 0);
  return col_count > zsvsheet_screen_buffer_cols(ui_buffer->buffer) ? zsvsheet_screen_buffer_cols(ui_buffer->buffer)
                                                                    : col_count;
}

// Columns the grid can draw: every screen column up to that bound that is not hidden
static size_t zsvsheet_ui_buffer_visible_cols(struct zsvsheet_ui_buffer *ui_buffer) {
  return zsvsheet_ui_buffer_visible_col_count(ui_buffer, 0, zsvsheet_max_buffer_cols(ui_buffer));
}

// Columns the footer line keeps for the status text and the cell value beside the
// hidden-column marker before the marker shortens to its compact form
#define ZSVSHEET_FOOTER_LEFT_MIN 15

#define ZSVSHEET_CELL_DISPLAY_MIN_WIDTH 10
// Width one cell is drawn at: the screen is split evenly across the columns the grid can
// draw, so hiding a column widens the rest
static size_t zsvsheet_cell_display_width(struct zsvsheet_ui_buffer *ui_buffer,
                                          struct zsvsheet_display_dimensions *ddims) {
  size_t shown = zsvsheet_ui_buffer_visible_cols(ui_buffer);
  size_t width;
  if (!shown) // nothing is drawn at all; any divisor keeps this finite
    shown = 1;
  width = ddims->columns / shown;
  return width < ZSVSHEET_CELL_DISPLAY_MIN_WIDTH ? ZSVSHEET_CELL_DISPLAY_MIN_WIDTH : width;
}

// Cells the screen draws at once, all of one width
static size_t zsvsheet_display_slots(struct zsvsheet_ui_buffer *ui_buffer, struct zsvsheet_display_dimensions *ddims) {
  return ddims->columns / zsvsheet_cell_display_width(ui_buffer, ddims);
}

// After the buffer's hidden-column set changed, or the window resized, put the cursor and
// the display window back on columns that are not hidden: the cursor takes the nearest
// visible column (the next one to its right, else the one to its left), and the window
// starts at a visible column no later than the cursor and shifts right until the cursor's
// slot is inside it
static void zsvsheet_settle_view_cols(struct zsvsheet_ui_buffer *ui_buffer, struct zsvsheet_display_dimensions *ddims) {
  const size_t max_cols = zsvsheet_max_buffer_cols(ui_buffer);
  size_t abs, start, slots;

  if (!max_cols) {
    ui_buffer->buff_offset.col = 0;
    ui_buffer->cursor_col = 0;
    return;
  }
  abs = ui_buffer->buff_offset.col + ui_buffer->cursor_col; // the cursor's column
  if (abs >= max_cols)
    abs = max_cols - 1;
  if (zsvsheet_ui_buffer_col_hidden(ui_buffer, abs)) {
    const size_t next = zsvsheet_ui_buffer_visible_col(ui_buffer, abs + 1, max_cols);
    if (next < max_cols)
      abs = next;
    else {
      const size_t prev = zsvsheet_ui_buffer_visible_col_before(ui_buffer, abs);
      if (prev == (size_t)-1) // every column hidden: the handler refuses to reach this state
        return;
      abs = prev;
    }
  }
  start = ui_buffer->buff_offset.col < abs ? ui_buffer->buff_offset.col : abs;
  start = zsvsheet_ui_buffer_visible_col(ui_buffer, start, abs + 1);
  slots = zsvsheet_display_slots(ui_buffer, ddims);
  while (zsvsheet_ui_buffer_visible_col_count(ui_buffer, start, abs) >= slots) {
    const size_t next_start = zsvsheet_ui_buffer_visible_col(ui_buffer, start + 1, abs + 1);
    if (next_start > abs)
      break; // abs is visible, so this cannot happen; it ends the loop regardless
    start = next_start;
  }
  ui_buffer->buff_offset.col = start;
  ui_buffer->cursor_col = abs - start;
}

struct zsvsheet_sheet_context;

static void display_buffer_subtable(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *ui_buffer,
                                    size_t input_header_span);

static void zsvsheet_priv_set_status(const struct zsvsheet_display_dimensions *ddims, int overwrite, const char *fmt,
                                     ...);

struct zsvsheet_display_info {
  int update_buffer;
  struct zsvsheet_display_dimensions *dimensions;
  size_t header_span;
  struct {
    struct zsvsheet_ui_buffer **base;
    struct zsvsheet_ui_buffer **current;
  } ui_buffers;
};

// The selected cells: the rectangle from the anchor to the cursor (see selection.c)
struct zsvsheet_selection {
  struct zsvsheet_rowcol anchor; // raw row and screen column where it started
  size_t keypress;               // the select key it is up to date with (0: none)
  struct zsvsheet_stats stats;
};

struct zsvsheet_sheet_context {
  struct zsvsheet_display_info display_info;
  struct zsvsheet_pattern find;
  char *goto_column;
  size_t numeric_input;
  struct zsv_prop_handler *custom_prop_handler;
  struct zsvsheet_compare_opts compare;
  char edit_mode;                // keys type into cells (see zsvsheet_edit_mode_key)
  char *clipboard;               // edit mode's <ctrl>c / <ctrl>v value (NULL: empty)
  size_t keypress_count;         // keys pressed so far
  size_t discard_offer_keypress; // the <esc> that offered to discard a modified buffer (0: none);
                                 // only the next key can accept, so it is on the same buffer
  size_t idle_ticks;             // input timeouts since the last key, the cell overlay's idle clock
  struct zsvsheet_selection selection;
  struct zsvsheet_number_format number_format; // how the user's locale writes numbers
  // a <ctrl>o sequence waiting for its next key
  enum zsvsheet_struct_prefix struct_prefix;
};

static void update_numeric_input(const int ch, struct zsvsheet_sheet_context *state) {
  state->numeric_input = state->numeric_input * 10 + (ch - '0');
}

static void reset_numeric_input(struct zsvsheet_sheet_context *state) {
  state->numeric_input = 0;
}

// isprint() is only defined for EOF and values representable as unsigned char;
// getch() also returns ERR and KEY_* codes well above UCHAR_MAX. Bytes >= 0x80
// are UTF-8 input where getch() delivers that (see curses.h).
static int zsvsheet_ch_is_print(int ch) {
  return ch >= 0 && ch <= 0xff && ((ZSVSHEET_GETCH_UTF8_BYTES && ch >= 0x80) || isprint(ch));
}

// Append one getch() byte to buff[0, idx) and echo it. A UTF-8 code point is never
// split at the end of the buffer: a lead byte is taken only if its whole sequence
// fits, a continuation byte only if it continues an incomplete trailing sequence.
// Returns the new length.
static size_t prompt_append(char *buff, size_t idx, size_t buffsize, int ch) {
  int need = ZSVSHEET_GETCH_UTF8_BYTES ? ZSV_UTF8_CHARLEN(ch) : 1; // -1: continuation (or invalid) byte
  if (need < 0) {
    size_t lead = idx; // index after the lead byte of the trailing sequence
    while (lead > 0 && ZSV_UTF8_SUBSEQUENT_CHAR_OK((unsigned char)buff[lead - 1]))
      lead--;
    if (lead == 0 || (int)(idx - lead + 1) >= ZSV_UTF8_CHARLEN((unsigned char)buff[lead - 1]))
      return idx; // stray continuation byte, or the sequence is already complete
    need = 1;
  }
  if (idx + (size_t)need > buffsize - 1)
    return idx;
  buff[idx++] = (char)ch;
  buff[idx] = '\0';
  addch(ch); // ncursesw assembles the character once its last byte arrives
  return idx;
}

// Redraw the text shown after the prompt, leaving the cursor at its end
static void prompt_redraw(int y, int x, const char *buff) {
  move(y, x);
  clrtoeol();
  mvaddstr(y, x, buff);
}

// Replace the prompt's edit buffer and the text shown after the prompt.
// Returns the new length.
static size_t prompt_set_text(char *buff, size_t buffsize, int y, int x, const char *text) {
  size_t n = strlen(text);
  if (!buffsize)
    return 0;
  if (n > buffsize - 1)
    n = buffsize - 1;
  memcpy(buff, text, n);
  buff[n] = '\0';
  prompt_redraw(y, x, buff);
  return n;
}

// Erase the last code point of buff[0, idx) and redraw. Returns the new length.
// UTF-8 aware on every backend: prompt_set_text() can insert a UTF-8 column name.
static size_t prompt_backspace(char *buff, size_t idx, int y, int x) {
  while (idx > 0 && ZSV_UTF8_SUBSEQUENT_CHAR_OK((unsigned char)buff[--idx]))
    ; // skip UTF-8 continuation bytes back to the lead byte
  buff[idx] = '\0';
  prompt_redraw(y, x, buff);
  return idx;
}

// Longest command-name prefix Tab will complete. Anything longer cannot match.
#define ZSVSHEET_COMPLETE_MAX_PREFIX 64

#define ZSVSHEET_NO_KEY (-1) // no key: zsvsheet_prompt_edit() reads every key from the keyboard

static int zsvsheet_key_is_enter(int ch) {
  return ch == '\n' || ch == '\r' || ch == ZSVSHEET_KEY_PAD_ENTER;
}

static int zsvsheet_key_is_backspace(int ch) {
  return ch == KEY_BACKSPACE || ch == 127 || ch == '\b';
}

// The move or select procedure an edit-mode navigation key runs, or ZSVSHEET_PROC_INVALID if it is not one. The same
// keys end typing in edit mode, which then stores the value and makes the move
static zsvsheet_proc_id_t zsvsheet_edit_nav_proc(int ch) {
  if (zsvsheet_key_is_enter(ch))
    return zsvsheet_builtin_proc_move_down;
  switch (ch) {
  case KEY_DOWN:
    return zsvsheet_builtin_proc_move_down;
  case KEY_UP:
    return zsvsheet_builtin_proc_move_up;
  case '\t':
  case KEY_RIGHT:
    return zsvsheet_builtin_proc_move_right;
  case KEY_BTAB:
  case KEY_LEFT:
    return zsvsheet_builtin_proc_move_left;
  case ZSVSHEET_KEY_SHIFT_UP:
    return zsvsheet_builtin_proc_select_up;
  case ZSVSHEET_KEY_SHIFT_DOWN:
    return zsvsheet_builtin_proc_select_down;
  case KEY_SLEFT:
    return zsvsheet_builtin_proc_select_left;
  case KEY_SRIGHT:
    return zsvsheet_builtin_proc_select_right;
  default:
    return ZSVSHEET_PROC_INVALID;
  }
}

enum {
  ZSVSHEET_PROMPT_COMPLETE_PROCS = 1, // Tab cycles through command names matching what has been typed so far
  ZSVSHEET_PROMPT_NAV_ENDS = 2,       // edit-mode navigation keys end input, as Enter does
};

// Append text, which the caller has checked fits, to buff[0, idx) as if typed and redraw. The
// prompt edits one line, so control characters (such as line breaks) become spaces. Returns
// the new length
static size_t prompt_insert(char *buff, size_t idx, int y, int x, const char *text) {
  for (const unsigned char *s = (const unsigned char *)text; *s; s++)
    buff[idx++] = (char)(*s < 0x20 || *s == 0x7f ? ' ' : *s);
  buff[idx] = '\0';
  prompt_redraw(y, x, buff);
  return idx;
}

// Read a line of input in the footer, starting from default_value (if non-NULL) and then
// first_key (unless ZSVSHEET_NO_KEY) as if typed. flags: ZSVSHEET_PROMPT_*
// clipboard: in edit mode, the clipboard: <ctrl>c copies the input to it and <ctrl>v inserts
// it. Otherwise NULL, and <ctrl>c cancels as <esc> does (as in vim)
// Returns the key that ended input: ZSVSHEET_KEY_ESC if cancelled (buff is then empty), else
// Enter or, with ZSVSHEET_PROMPT_NAV_ENDS, a navigation key
static int zsvsheet_prompt_edit(const char *prompt, char *buff, size_t buffsize, int footer_row,
                                const char *default_value, int first_key, int flags, char **clipboard) {
  if (!buffsize) // buffsize reaches here from extensions via zsvsheet_ext_prompt()
    return ZSVSHEET_KEY_ESC;
  *buff = '\0';

  // this is a hack to blank-out the currently-selected cell value
  int max_screen_width = 256; // to do: don't assume this
  for (int i = 0; i < max_screen_width; i++)
    mvprintw(footer_row, i, "%c", ' ');

  mvaddstr(footer_row, 0, prompt);
  addstr(": ");

  int ch;
  int y, x;
  getyx(stdscr, y, x); // where the input starts: after the prompt, before any default value
  size_t idx = 0;
  if (default_value) {
    strncpy(buff, default_value, buffsize);
    buff[buffsize - 1] = '\0';
    idx = strlen(buff); // strlen(buff), not strlen(default_value): the copy is clamped
    addstr(buff);
  }

  char comp_prefix[ZSVSHEET_COMPLETE_MAX_PREFIX]; // fixed while cycling; buff changes under us
  size_t comp_prefix_len = 0;
  char comp_active = 0;

  while (1) {
    ch = first_key != ZSVSHEET_NO_KEY ? first_key : zsvsheet_getch();
    first_key = ZSVSHEET_NO_KEY;
    if (ch == ZSVSHEET_KEY_COPY && !clipboard)
      ch = ZSVSHEET_KEY_ESC;
    if (ch == ZSVSHEET_KEY_ESC) {
      buff[0] = '\0';
      return ch;
    } else if (zsvsheet_key_is_enter(ch) ||
               ((flags & ZSVSHEET_PROMPT_NAV_ENDS) && zsvsheet_edit_nav_proc(ch) != ZSVSHEET_PROC_INVALID)) {
      buff[idx] = '\0';
      return ch;
    } else if (ch == '\t' && (flags & ZSVSHEET_PROMPT_COMPLETE_PROCS)) {
      const char *after = NULL;
      if (comp_active)
        after = buff; // cycle to the name after the one now shown
      else if (idx >= sizeof(comp_prefix))
        continue; // longer than any command name, so nothing can match anyway
      else {
        memcpy(comp_prefix, buff, idx);
        comp_prefix_len = idx;
      }
      const char *match = zsvsheet_proc_name_complete(comp_prefix, comp_prefix_len, after);
      if (!match)
        continue; // nothing matches; leave what was typed alone
      idx = prompt_set_text(buff, buffsize, y, x, match);
      comp_active = 1;
      continue;
    } else if (clipboard && ch == ZSVSHEET_KEY_COPY) {
      buff[idx] = '\0';
      char *copy = strdup(buff);
      if (!copy)
        beep(); // out of memory: the clipboard keeps its value
      else {
        free(*clipboard);
        *clipboard = copy;
        zsvsheet_clipboard_put(buff, idx); // and the system clipboard, as outside edit mode
      }
      continue;
    } else if (clipboard && ch == ZSVSHEET_KEY_PASTE) {
      // the input is one screen line, so a value that would not fit is not pasted
      if (!*clipboard || idx + strlen(*clipboard) + 1 > buffsize ||
          (size_t)x + idx + strlen(*clipboard) + 1 >= (size_t)getmaxx(stdscr)) {
        beep();
        continue;
      }
      idx = prompt_insert(buff, idx, y, x, *clipboard);
    } else if (ch == ZSVSHEET_CTRL('A')) {
      idx = prompt_set_text(buff, buffsize, y, x, "");
    } else if (zsvsheet_key_is_backspace(ch)) {
      idx = prompt_backspace(buff, idx, y, x);
    } else if (zsvsheet_ch_is_print(ch)) { // Printable character
      idx = prompt_append(buff, idx, buffsize, ch);
    } else
      continue;      // Ignore other keys, and leave any completion cycle running
    comp_active = 0; // the input was edited, so re-read the prefix on the next Tab
  }
}

// complete_procs: if non-zero, Tab cycles through command names matching what has
// been typed so far
// Returns 1 if the input was entered (possibly empty), 0 if cancelled with <esc>
static char get_subcommand(const char *prompt, char *buff, size_t buffsize, int footer_row, const char *default_value,
                           char complete_procs) {
  return zsvsheet_prompt_edit(prompt, buff, buffsize, footer_row, default_value, ZSVSHEET_NO_KEY,
                              complete_procs ? ZSVSHEET_PROMPT_COMPLETE_PROCS : 0, NULL) != ZSVSHEET_KEY_ESC;
}

// Column picker: like get_subcommand, but up/down arrows cycle through column names.
// col_names: array of column name strings (NULL-terminated)
// col_count: number of entries in col_names
static void get_subcommand_with_columns(const char *prompt, char *buff, size_t buffsize, int footer_row,
                                        const char **col_names, size_t col_count) {
  if (!buffsize)
    return;
  *buff = '\0';

  int max_screen_width = 256;
  for (int i = 0; i < max_screen_width; i++)
    mvprintw(footer_row, i, "%c", ' ');

  char full_prompt[256];
  if (col_count > 0)
    snprintf(full_prompt, sizeof(full_prompt), "%s (up/down to browse)", prompt);
  else
    snprintf(full_prompt, sizeof(full_prompt), "%s", prompt);

  mvaddstr(footer_row, 0, full_prompt);
  addstr(": ");

  int ch;
  int y, x;
  getyx(stdscr, y, x);
  size_t idx = 0;
  int sel = -1; // -1 = no column selected (free typing mode)

  while (1) {
    ch = zsvsheet_getch();
    if (ch == ZSVSHEET_KEY_ESC || ch == ZSVSHEET_KEY_COPY) { // <ctrl>c cancels, as in vim
      buff[0] = '\0';
      break;
    } else if (zsvsheet_key_is_enter(ch)) {
      buff[idx] = '\0';
      break;
    } else if ((ch == KEY_DOWN || ch == KEY_UP) && col_count > 0) {
      if (ch == KEY_DOWN)
        sel = (sel + 1) % (int)col_count;
      else
        sel = (sel - 1 + (int)col_count) % (int)col_count;

      idx = prompt_set_text(buff, buffsize, y, x, col_names[sel]);
    } else if (ch == ZSVSHEET_CTRL('A')) {
      idx = prompt_set_text(buff, buffsize, y, x, "");
      sel = -1;
    } else if (zsvsheet_key_is_backspace(ch)) {
      idx = prompt_backspace(buff, idx, y, x);
      sel = -1;
    } else if (zsvsheet_ch_is_print(ch)) {
      idx = prompt_append(buff, idx, buffsize, ch);
      sel = -1;
    }
  }
}

zsvsheet_status zsvsheet_ext_prompt(struct zsvsheet_proc_context *ctx, char *buffer, size_t bufsz, const char *fmt,
                                    ...) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;

  int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
  char prompt_buffer[256] = {0};

  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(prompt_buffer, sizeof(prompt_buffer), fmt, args);
  va_end(args);

  if (!(n > 0 && (size_t)n < sizeof(prompt_buffer)))
    return zsvsheet_status_ok;

  if (!bufsz) // nothing can be returned, so don't claim success
    return zsvsheet_status_error;

  get_subcommand(prompt_buffer, buffer, bufsz, prompt_footer_row, NULL, 0);
  return zsvsheet_status_ok;
}

size_t zsvsheet_get_input_raw_row(struct zsvsheet_rowcol *input_offset, struct zsvsheet_rowcol *buff_offset,
                                  size_t cursor_row) {
  return input_offset->row + buff_offset->row + cursor_row;
}

#include "sheet/cursor.c"

struct zsvsheet_display_dimensions get_display_dimensions(size_t header_span, size_t footer_span) {
  struct zsvsheet_display_dimensions dims = {0};
  int max_y, max_x;
  getmaxyx(stdscr, max_y, max_x);

  if (max_y < (int)(header_span + footer_span + 1))
    dims.rows = header_span + footer_span + 1;
  else
    dims.rows = (size_t)max_y;
  if (max_x < 12)
    dims.columns = 12;
  else
    dims.columns = (size_t)max_x;
  dims.header_span = header_span;
  dims.footer_span = footer_span;
  return dims;
}

size_t display_data_rowcount(struct zsvsheet_display_dimensions *dims) {
  return dims->rows - dims->footer_span - dims->header_span;
}

char zsvsheet_status_text[256] = {0};

// what the user types to quit without saving changes
#define ZSVSHEET_QUIT_CONFIRMATION "yes"

// shown before the status while keys type into cells
#define ZSVSHEET_EDIT_MODE_STATUS "-- EDIT -- "
// Text drawn here goes through addstr() rather than printw(): some ncurses builds format printw()
// output in a buffer the size of the screen, and crash on text longer than that buffer
static void zsvsheet_display_status_text(const struct zsvsheet_display_dimensions *ddims) {
  // clear the entire line
  move(ddims->rows - ddims->footer_span, 0);
  clrtoeol();

  // add status, highlighted
  attron(A_REVERSE);
  mvaddstr(ddims->rows - ddims->footer_span, 0, zsvsheet_status_text);
  attroff(A_REVERSE);
}

// Put prefix before the status text (truncating the status to fit) and redisplay it
static void zsvsheet_status_prefix(const struct zsvsheet_display_dimensions *ddims, const char *prefix) {
  size_t plen = strlen(prefix), len = strlen(zsvsheet_status_text);
  if (plen >= sizeof(zsvsheet_status_text))
    plen = sizeof(zsvsheet_status_text) - 1;
  if (plen + len >= sizeof(zsvsheet_status_text))
    len = sizeof(zsvsheet_status_text) - 1 - plen;
  memmove(zsvsheet_status_text + plen, zsvsheet_status_text, len);
  memcpy(zsvsheet_status_text, prefix, plen);
  zsvsheet_status_text[plen + len] = '\0';
  zsvsheet_display_status_text(ddims);
}

static char *zsvsheet_one_line(char *dst, size_t dstsz, const char *src);

static void zsvsheet_priv_set_status(const struct zsvsheet_display_dimensions *ddims, int overwrite, const char *fmt,
                                     ...) {
  if (overwrite || !*zsvsheet_status_text) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(zsvsheet_status_text, sizeof(zsvsheet_status_text), fmt, args);
    if (n > 0 && (size_t)(n + 2) < sizeof(zsvsheet_status_text) && zsvsheet_status_text[n - 1] != ' ') {
      zsvsheet_status_text[n] = ' ';
      zsvsheet_status_text[n + 1] = '\0';
    }
    va_end(args);
    // note: if (n < (int)sizeof(zsvsheet_status_text)), then we just ignore
    // a status message can echo what the user typed (a file name, a search term): map what a
    // terminal would draw in a width of its own, as a cell value is mapped, so that the columns
    // this text measures as are the columns it is drawn as and the cell value placed after it
    zsvsheet_one_line(zsvsheet_status_text, sizeof(zsvsheet_status_text), zsvsheet_status_text);
  }
  zsvsheet_display_status_text(ddims);
}

#include "sheet/terminfo.c"
#include "sheet/handlers_internal.h"
#include "sheet/handlers.c"
#include "sheet/selection.c"
#include "sheet/edit.c"
#include "sheet/file.c"
#include "sheet/usage.c"
#include "sheet/transformation.c"

struct zsvsheet_key_data *zsvsheet_key_handlers = NULL;
struct zsvsheet_key_data **zsvsheet_next_key_handler = &zsvsheet_key_handlers;

/* Common page movement function */
// TO DO: get rid of di->header_span. Just always assume it is 1
static zsvsheet_status zsvsheet_move_page(struct zsvsheet_display_info *di, bool up) {
  size_t current, target;
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);

  if (up && current_ui_buffer->dimensions.row_count <= di->header_span)
    return zsvsheet_status_ok; // no data

  current = zsvsheet_get_input_raw_row(&current_ui_buffer->input_offset, &current_ui_buffer->buff_offset,
                                       current_ui_buffer->cursor_row);

  if (up) {
    if (current <= display_data_rowcount(di->dimensions) + di->header_span) {
      return zsvsheet_status_ok; // already at top
    } else {
      target = current - display_data_rowcount(di->dimensions);
      if (target >= current_ui_buffer->dimensions.row_count)
        target = current_ui_buffer->dimensions.row_count > 0 ? current_ui_buffer->dimensions.row_count - 1 : 0;
    }
  } else {
    if (current >= current_ui_buffer->dimensions.row_count - display_data_rowcount(di->dimensions)) {
      return zsvsheet_status_ok; // already at bottom
    } else {
      target = current + display_data_rowcount(di->dimensions);
    }
  }

  di->update_buffer |= zsvsheet_goto_input_raw_row(current_ui_buffer, target, di->header_span, di->dimensions,
                                                   current_ui_buffer->cursor_row);
  return zsvsheet_status_ok;
}

/* Common vertical movement function */
static zsvsheet_status zsvsheet_move_ver(struct zsvsheet_display_info *di, bool up) {
  size_t current;
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);
  current = zsvsheet_get_input_raw_row(&current_ui_buffer->input_offset, &current_ui_buffer->buff_offset,
                                       current_ui_buffer->cursor_row);
  if (up) {
    if (current > di->header_span) {
      di->update_buffer |=
        zsvsheet_goto_input_raw_row(current_ui_buffer, current - 1, di->header_span, di->dimensions,
                                    current_ui_buffer->cursor_row > 0 ? current_ui_buffer->cursor_row - 1 : 0);
    } else if (current_ui_buffer->cursor_row > 0) {
      current_ui_buffer->cursor_row--;
    }
  } else {
    if (current >= current_ui_buffer->dimensions.row_count - 1)
      return zsvsheet_status_ok;
    di->update_buffer |= zsvsheet_goto_input_raw_row(current_ui_buffer, current + 1, di->header_span, di->dimensions,
                                                     current_ui_buffer->cursor_row + 1);
  }
  return zsvsheet_status_ok;
}

/* Common horizontal movement function: one column that is not hidden */
static zsvsheet_status zsvsheet_move_hor(struct zsvsheet_display_info *di, bool right) {
  struct zsvsheet_ui_buffer *uib = *(di->ui_buffers.current);
  const size_t max_cols = zsvsheet_max_buffer_cols(uib); // one past the last column the display can reach
  const size_t slots = zsvsheet_display_slots(uib, di->dimensions);
  const size_t start = uib->buff_offset.col;
  const size_t abs = start + uib->cursor_col; // the cursor's column

  if (right) {
    const size_t next = zsvsheet_ui_buffer_visible_col(uib, abs + 1, max_cols);
    if (next >= max_cols)
      return zsvsheet_status_ok; // nothing to the right
    if (zsvsheet_ui_buffer_visible_col_count(uib, start, next) < slots)
      uib->cursor_col = next - start; // the next column fits within the window
    else {                            // the cursor is on the window's last slot: scroll one column
      const size_t new_start = zsvsheet_ui_buffer_visible_col(uib, start + 1, max_cols);
      if (new_start < max_cols) {
        uib->buff_offset.col = new_start;
        uib->cursor_col = next - new_start;
      }
    }
  } else {
    const size_t prev = zsvsheet_ui_buffer_visible_col_before(uib, abs);
    if (prev == (size_t)-1)
      return zsvsheet_status_ok; // nothing to the left
    if (prev >= start)
      uib->cursor_col = prev - start;
    else { // the cursor is on the window's first slot: scroll one column
      const size_t new_start = zsvsheet_ui_buffer_visible_col_before(uib, start);
      if (new_start != (size_t)-1) {
        uib->buff_offset.col = new_start;
        uib->cursor_col = prev - new_start;
      }
    }
  }
  return zsvsheet_status_ok;
}

// Common vertical movement
static zsvsheet_status zsvsheet_move_ver_to_row(struct zsvsheet_display_info *di, size_t target_row) {
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);

  const size_t row_count = current_ui_buffer->dimensions.row_count;
  if (row_count <= 1) {
    return zsvsheet_status_ok;
  }

  const size_t current_row = zsvsheet_get_input_raw_row(&current_ui_buffer->input_offset,
                                                        &current_ui_buffer->buff_offset, current_ui_buffer->cursor_row);
  if (target_row == current_row) {
    return zsvsheet_status_ok;
  }

  if (target_row >= row_count) {
    target_row = row_count - 1;
  }

  // If target row is visible on the current screen, just move the cursor
  const size_t visible_rows = di->dimensions->rows - di->dimensions->header_span - di->dimensions->footer_span;
  const size_t row_start =
    zsvsheet_get_input_raw_row(&current_ui_buffer->input_offset, &current_ui_buffer->buff_offset, 1);
  const size_t row_end =
    zsvsheet_get_input_raw_row(&current_ui_buffer->input_offset, &current_ui_buffer->buff_offset, visible_rows);
  if (target_row >= row_start && target_row <= row_end) {
    current_ui_buffer->cursor_row =
      target_row - current_ui_buffer->input_offset.row - current_ui_buffer->buff_offset.row;
    return zsvsheet_status_ok;
  }

  // Move the buffer to bring the target row into view

  // Calculate target cursor position (center by default)
  // If the target row is right above, move one row up
  // If the target row is right below, move one row down
  // If target row is near the start, pin to top
  // If target row is near the end, pin to bottom
  size_t final_cursor_position;
  if (target_row == row_start - 1) {
    final_cursor_position = di->header_span;
  } else if (target_row == row_end + 1) {
    final_cursor_position = di->dimensions->rows - di->dimensions->footer_span - 1;
  } else if (target_row < (visible_rows / 2)) {
    final_cursor_position = di->header_span + (target_row - 1);
  } else if ((row_count - target_row) <= (visible_rows / 2)) {
    const size_t rows_from_end = (row_count - 1) - target_row;
    final_cursor_position = (di->dimensions->rows - di->dimensions->footer_span - 1) - rows_from_end;
  } else {
    final_cursor_position = di->header_span + (visible_rows / 2);
  }

  // Ensure final_cursor_position is not above header_span
  if (final_cursor_position < di->header_span)
    final_cursor_position = di->header_span;

  di->update_buffer |=
    zsvsheet_goto_input_raw_row(current_ui_buffer, target_row, di->header_span, di->dimensions, final_cursor_position);
  return zsvsheet_status_ok;
}

static zsvsheet_status zsvsheet_move_hor_to(struct zsvsheet_display_info *di, size_t move_to) {
  // to do: directly set current_ui_buffer->cursor_col and buff_offset.col
  struct zsvsheet_ui_buffer *uib = *(di->ui_buffers.current);
  enum zsvsheet_status stat = zsvsheet_status_ok;
  const size_t max_cols = zsvsheet_max_buffer_cols(uib);
  if (!max_cols)
    return zsvsheet_status_ok;

  // the cursor rests only on a visible column, so aim at one: the last before the target,
  // else the first after it. Aiming exactly at a hidden column would make the steps below
  // skip past it and turn back, never arriving
  if (move_to >= max_cols)
    move_to = max_cols - 1;
  if (zsvsheet_ui_buffer_col_hidden(uib, move_to)) {
    const size_t prev = zsvsheet_ui_buffer_visible_col_before(uib, move_to);
    move_to = prev != (size_t)-1 ? prev : zsvsheet_ui_buffer_visible_col(uib, move_to + 1, max_cols);
    if (move_to >= max_cols)
      return zsvsheet_status_ok; // no visible column at all
  }

  // step one visible column at a time, so the cursor's screen slot and the window follow
  for (size_t current = uib->buff_offset.col + uib->cursor_col; current != move_to;) {
    if ((stat = zsvsheet_move_hor(di, current < move_to)) != zsvsheet_status_ok)
      break;
    const size_t next = uib->buff_offset.col + uib->cursor_col;
    if (next == current)
      break; // nothing moved: no visible column in that direction
    current = next;
  }
  return stat;
}

/* Common horizontal movement between extremes */
static zsvsheet_status zsvsheet_move_hor_end(struct zsvsheet_display_info *di, bool right) {
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);
  if (right)
    zsvsheet_move_hor_to(di, current_ui_buffer->dimensions.col_count);
  else
    zsvsheet_move_hor_to(di, 0);
  return zsvsheet_status_ok;
}

// zsvsheet_handle_find: return non-zero if a result was found. backward searches from the
// cursor cell towards the beginning (find previous) rather than towards the end
static char zsvsheet_handle_find(struct zsvsheet_display_info *di, struct zsvsheet_ui_buffer *uib,
                                 const struct zsvsheet_pattern *pattern, size_t specified_column_plus_1,
                                 size_t header_span, struct zsvsheet_display_dimensions *ddims, int *update_buffer,
                                 struct zsv_prop_handler *custom_prop_handler, bool backward) {
  // find reads the file, so it must hold the edits; the status says why if they could not be written
  if (zsvsheet_ui_buffer_has_file(uib) && !zsvsheet_buffer_data_filename(uib))
    return 0;
  struct zsvsheet_opts zsvsheet_opts = {0};
  zsvsheet_opts.find = pattern;
  zsvsheet_opts.find_specified_column_plus_1 = specified_column_plus_1;
  // parser-to-screen column offset: the screen leads with a row-number column,
  // which a data file that carries its own "Row #" (filter/sort output) already counts
  const size_t col_offset = zsvsheet_find_col_offset(uib);
  const size_t cursor_row = zsvsheet_get_input_raw_row(&uib->input_offset, &uib->buff_offset, uib->cursor_row);
  const size_t start_col = uib->cursor_col + uib->buff_offset.col + 1 - col_offset; // parser col after the cursor
  char wrapped = 0;
  const int found = zsvsheet_find_search(uib, &zsvsheet_opts, header_span, custom_prop_handler, cursor_row, start_col,
                                         backward, &wrapped);

  if (found > 0) {
    *update_buffer = zsvsheet_goto_input_raw_row(uib, zsvsheet_opts.found_rownum, header_span, ddims, (size_t)-1);
    zsvsheet_move_hor_to(di, zsvsheet_opts.found_colnum + col_offset);
    if (wrapped) // vim's message for a search that passed the end it was heading for
      zsvsheet_ui_buffer_set_status(uib, backward ? "search hit TOP, continuing at BOTTOM"
                                                  : "search hit BOTTOM, continuing at TOP");
    return 1;
  }
  // a failed read is not an empty result
  zsvsheet_ui_buffer_set_status(uib, found < 0 ? "Find failed" : zsvsheet_pattern_not_found_text(pattern));
  return 0;
}

/* Scan column headers for the first case-insensitive substring match of a
 * needle folded by zsv_strfold(), skipping hidden columns, which the cursor cannot
 * land on. Scanning begins at column start_col and wraps around so every remaining
 * column is examined exactly once.
 * Returns 1 + the matching column index, or 0 if no column matches. */
static size_t zsvsheet_find_column_match(const struct zsvsheet_ui_buffer *uib, zsvsheet_screen_buffer_t buffer,
                                         size_t colcount, const int32_t *fold, size_t fold_len, char ascii,
                                         size_t start_col) {
  for (size_t n = 0; n < colcount; n++) {
    size_t i = (start_col + n) % colcount;
    const unsigned char *colname;
    if (zsvsheet_ui_buffer_col_hidden(uib, i))
      continue;
    colname = zsvsheet_screen_buffer_cell_display(buffer, 0, i);
    if (colname && zsv_strcasestr_folded(colname, strlen((const char *)colname), fold, fold_len, ascii))
      return i + 1;
  }
  return 0;
}

/* Find column handler: case-insensitive column header find.
 * If next is true, reuse the previously entered search term and continue from
 * the column after the cursor (wrapping around); otherwise prompt for a new
 * term and search from the first column. */
static zsvsheet_status zsvsheet_goto_column(struct zsvsheet_sheet_context *state, bool next) {
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);
  if (!zsvsheet_ui_buffer_has_file(current_ui_buffer))
    return zsvsheet_status_ok;

  if (!next) {
    char prompt_buffer[256] = {0};
    int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
    get_subcommand("Find column", prompt_buffer, sizeof(prompt_buffer), prompt_footer_row, state->goto_column, 0);
    if (*prompt_buffer == '\0')
      return zsvsheet_status_ok;
    free(state->goto_column);
    state->goto_column = strdup(prompt_buffer);
  }

  if (!state->goto_column)
    return zsvsheet_status_ok;

  size_t fold_len;
  unsigned flags;
  int32_t *fold = zsv_strfold((const unsigned char *)state->goto_column, strlen(state->goto_column), &fold_len, &flags);
  if (fold && fold_len) {
    zsvsheet_screen_buffer_t buffer = current_ui_buffer->buffer;
    size_t colcount = zsvsheet_screen_buffer_cols(buffer);
    if (colcount > 0) {
      // For "next", start scanning just after the current column so repeated
      // invocations cycle through all matches; otherwise start from column 0.
      size_t start_col = 0;
      if (next) {
        size_t current_col = current_ui_buffer->buff_offset.col + current_ui_buffer->cursor_col;
        start_col = (current_col + 1) % colcount;
      }
      size_t found = zsvsheet_find_column_match(current_ui_buffer, buffer, colcount, fold, fold_len,
                                                (flags & ZSV_STRFOLD_ASCII) != 0, start_col);
      if (found)
        zsvsheet_move_hor_to(di, found - 1);
      else
        zsvsheet_ui_buffer_set_status(current_ui_buffer, "Column not found");
    }
  }
  free(fold);
  return zsvsheet_status_ok;
}

/* Find, find-next and find-previous handler */
static zsvsheet_status zsvsheet_find(struct zsvsheet_sheet_context *state, bool prompt, bool backward) {
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *current_ui_buffer = *(di->ui_buffers.current);

  // Note: no data-file guard here; static (in-memory) buffers such as help are searched directly.

  if (prompt) {
    char prompt_buffer[256] = {0};
    char errbuf[256];
    int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
    get_subcommand("Find (any case; /re = regex, exact case)", prompt_buffer, sizeof(prompt_buffer), prompt_footer_row,
                   NULL, 0);
    if (*prompt_buffer == '\0')
      return zsvsheet_status_ok;

    // parse into a temporary so that a bad pattern leaves the prior one usable by `n`
    struct zsvsheet_pattern pattern;
    enum zsvsheet_pattern_status pstat = zsvsheet_pattern_parse(&pattern, prompt_buffer, errbuf, sizeof(errbuf));
    if (pstat != zsvsheet_pattern_status_ok) {
      zsvsheet_ui_buffer_set_status(current_ui_buffer, zsvsheet_pattern_status_message(pstat, errbuf));
      return zsvsheet_status_ok;
    }
    zsvsheet_pattern_free(&state->find);
    state->find = pattern;
  }

  if (zsvsheet_pattern_is_set(&state->find))
    zsvsheet_handle_find(di, current_ui_buffer, &state->find, 0, // any column
                         di->header_span, di->dimensions, &di->update_buffer, state->custom_prop_handler, backward);

  return zsvsheet_status_ok;
}

static zsvsheet_status zsvsheet_open_file_handler(struct zsvsheet_proc_context *ctx) {
  // TODO: should be PATH_MAX but that's going to be about a page and compiler
  //       might complain about stack being too large. Probably move to handler
  //       state or something.
  // TODO: allow additional zsv options
  char prompt_buffer[256] = {0};
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  const char *filename;

  struct zsvsheet_display_info *di = &state->display_info;
  int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
  int err;

  UNUSED(ctx);

  if (ctx->num_params > 0) {
    filename = ctx->params[0].u.string;
  } else {
    if (!ctx->invocation.interactive)
      return zsvsheet_status_error;
    get_subcommand("File to open", prompt_buffer, sizeof(prompt_buffer), prompt_footer_row, NULL, 0);
    if (*prompt_buffer == '\0')
      goto no_input;
    filename = prompt_buffer; // opening the file copies its name
  }

  if ((err = zsvsheet_ui_buffer_open_file(filename, NULL, state->custom_prop_handler, di->ui_buffers.base,
                                          di->ui_buffers.current))) {
    if (err > 0)
      zsvsheet_ui_buffer_set_statusf(*di->ui_buffers.current, "%s: %s", filename, strerror(err));
    else if (err < 0)
      zsvsheet_ui_buffer_set_status(*di->ui_buffers.current, "Unexpected error");
    else
      zsvsheet_ui_buffer_set_statusf(*di->ui_buffers.current, "Not found: %s", filename);
    return zsvsheet_status_ignore;
  }
no_input:
  return zsvsheet_status_ok;
}

#include "sheet/filter.c"
#include "sheet/hide.c"
#include "sheet/struct-ops.c"
#include "sheet/undo-ops.c"

static zsvsheet_status zsvsheet_filter_handler(struct zsvsheet_proc_context *ctx) {
  char prompt_buffer[256] = {0};
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *current_ui_buffer = *state->display_info.ui_buffers.current;
  size_t single_column = 0;
  if (ctx->proc_id == zsvsheet_builtin_proc_filter_this) {
    struct zsvsheet_rowcol rc;
    zsvsheet_buffer_t buff = zsvsheet_buffer_current(ctx);
    if (zsvsheet_buffer_get_selected_cell(buff, &rc) != zsvsheet_status_ok)
      return zsvsheet_status_error;
    single_column = rc.col;
  }
  int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
  struct zsvsheet_buffer_info_internal binfo = zsvsheet_buffer_info_internal(current_ui_buffer);
  const char *filter;

  if (binfo.write_in_progress && !binfo.write_done)
    return zsvsheet_status_busy;

  // No data-file guard: zsvsheet_push_transformation materializes static buffers (e.g. help) to a temp CSV first.

  if (ctx->num_params > 0) {
    filter = ctx->params[0].u.string;
  } else {
    if (!ctx->invocation.interactive)
      return zsvsheet_status_error;
    if (single_column)
      get_subcommand("Filter this column (any case; /re = regex)", prompt_buffer, sizeof(prompt_buffer),
                     prompt_footer_row, NULL, 0);
    else
      get_subcommand("Filter (any case; /re = regex, exact case)", prompt_buffer, sizeof(prompt_buffer),
                     prompt_footer_row, NULL, 0);
    if (*prompt_buffer == '\0')
      return zsvsheet_status_ok;
    filter = prompt_buffer;
  }

  char errbuf[256] = {0};
  zsvsheet_status stat = zsvsheet_filter_file(ctx, filter, single_column, errbuf, sizeof(errbuf));
  if (*errbuf) { // a pattern that would not compile: say so rather than fail silently
    zsvsheet_ui_buffer_set_status(current_ui_buffer, errbuf);
    return zsvsheet_status_ok;
  }
  return stat;
}

static zsvsheet_status zsvsheet_subcommand_handler(struct zsvsheet_proc_context *ctx) {
  char prompt_buffer[256] = {0};
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);

  get_subcommand("", prompt_buffer, sizeof(prompt_buffer), prompt_footer_row, NULL, 1);
  if (*prompt_buffer == '\0')
    return zsvsheet_status_ok;

  struct zsvsheet_proc_context context = {
    .invocation.interactive = true,
    .invocation.type = zsvsheet_proc_invocation_type_proc,
    .invocation.u.proc.id = ctx->proc_id,
    .subcommand_context = ctx->subcommand_context,
  };
  char unrecognized = 0;
  zsvsheet_status rc = zsvsheet_proc_invoke_from_command(prompt_buffer, &context, &unrecognized);
  if (unrecognized) {
    // an unknown command, or one the lexer rejected (e.g. an unsupported backslash
    // escape inside quotes), must not silently do nothing
    zsvsheet_ui_buffer_set_statusf(*di->ui_buffers.current, "Invalid command: %s", prompt_buffer);
    return zsvsheet_status_ok;
  }
  return rc;
}

static zsvsheet_status zsvsheet_buffer_new_static(struct zsvsheet_proc_context *ctx, const size_t cols,
                                                  const unsigned char **(*get_header)(void *cbctx),
                                                  const unsigned char **(*get_row)(void *cbctx),
                                                  const unsigned char *(*get_status)(void *cbctx), void *cbctx,
                                                  struct zsvsheet_screen_buffer_opts *boptsp) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_screen_buffer_opts bopts = {
    .no_rownum_column = 1,
    .cell_buff_len = 64,
    .max_cell_len = 0,
    .rows = 256,
  };
  if (boptsp)
    bopts = *boptsp;
  struct zsvsheet_ui_buffer_opts uibopts = {
    .buff_opts = &bopts,
    .filename = NULL,
    .data_filename = NULL,
    .no_rownum_col_offset = 1,
    .write_after_open = 0,
    .transient = 1,
  };
  struct zsvsheet_ui_buffer *uib = NULL;
  zsvsheet_screen_buffer_t buffer;
  enum zsvsheet_priv_status pstat;
  enum zsvsheet_status stat = zsvsheet_status_error;

  buffer = zsvsheet_screen_buffer_new(cols, &bopts, &pstat);
  if (pstat != zsvsheet_priv_status_ok)
    goto free_buffer;

  uib = zsvsheet_ui_buffer_new(buffer, &uibopts);
  if (!uib)
    goto free_buffer;

  const unsigned char **head = get_header(cbctx);
  for (size_t j = 0; j < cols && head[j]; j++) {
    if (*head[j])
      pstat = zsvsheet_screen_buffer_write_cell(buffer, 0, j, head[j]);
    if (pstat != zsvsheet_priv_status_ok)
      goto free_buffer;
  }

  size_t row = 1;
  const unsigned char **row_data;
  while ((row_data = get_row(cbctx)) != NULL) {
    for (size_t j = 0; j < cols && row_data[j]; j++) {
      if (*row_data[j]) {
        pstat = zsvsheet_screen_buffer_write_cell(buffer, row, j, row_data[j]);
        if (pstat != zsvsheet_priv_status_ok)
          goto free_buffer;
      }
    }
    row++;
  }

  uib->dimensions.col_count = cols;
  uib->dimensions.row_count = row;
  uib->buff_used_rows = row;

  const unsigned char *status = get_status(cbctx);
  if (status)
    zsvsheet_ui_buffer_set_status(uib, (const char *)status);

  zsvsheet_ui_buffer_push(di->ui_buffers.base, di->ui_buffers.current, uib);
  stat = zsvsheet_status_ok;
  goto out;

free_buffer:
  if (uib)
    zsvsheet_ui_buffer_delete(uib);
  else
    zsvsheet_screen_buffer_delete(buffer);
out:
  return stat;
}

#include "sheet/help.c"
#include "sheet/errors.c"

#include "sheet/pivot.c"
#include "sheet/sqlfilter.c"
#include "sheet/sort.c"
#include "sheet/newline_handler.c"

static zsvsheet_status zsvsheet_compare_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *uib = *di->ui_buffers.current;
  zsvsheet_status result = zsvsheet_status_ok;
  char spec_buffer[256] = {0};

  // Set up column name lookup from screen buffer headers
  size_t col_offset = uib->rownum_col_offset ? 1 : 0;
  struct zsvsheet_colname_lookup_ctx lookup_ctx = {.buffer = uib->buffer, .col_offset = col_offset};

  // Build column name list for interactive picker
  size_t total_cols = zsvsheet_screen_buffer_cols(uib->buffer);
  size_t data_col_count = total_cols > col_offset ? total_cols - col_offset : 0;
  const char **all_col_names = NULL;
  if (data_col_count > 0) {
    all_col_names = calloc(data_col_count, sizeof(const char *));
    if (all_col_names) {
      for (size_t i = 0; i < data_col_count; i++) {
        const unsigned char *name = zsvsheet_screen_buffer_cell_display(uib->buffer, 0, i + col_offset);
        all_col_names[i] = name ? (const char *)name : "";
      }
    }
  }

  if (ctx->num_params > 0) {
    // Join all params (handles ":compare 2-14 v 15-27" split into multiple tokens)
    size_t pos = 0;
    for (int i = 0; i < ctx->num_params && pos < sizeof(spec_buffer) - 1; i++) {
      const char *p = ctx->params[i].u.string;
      size_t len = strlen(p);
      if (pos + len >= sizeof(spec_buffer) - 1)
        break;
      memcpy(spec_buffer + pos, p, len);
      pos += len;
    }
    spec_buffer[pos] = '\0';
  } else {
    if (!ctx->invocation.interactive) {
      result = zsvsheet_status_error;
      goto compare_done;
    }
    int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
    get_subcommand_with_columns("Compare column/range", spec_buffer, sizeof(spec_buffer), prompt_footer_row,
                                all_col_names, all_col_names ? data_col_count : 0);
    if (*spec_buffer == '\0')
      goto compare_done;
  }

  struct zsvsheet_compare_opts cmp = {0};
  if (zsvsheet_parse_compare(spec_buffer, &cmp, zsvsheet_colname_lookup, zsvsheet_colname_at, &lookup_ctx) != 0) {
    // Check if it's a valid single value (number or column name); if so, prompt for the second
    unsigned dummy1, dummy2;
    if (ctx->invocation.interactive &&
        zsv_column_range_parse_side_ex(spec_buffer, &dummy1, &dummy2, zsvsheet_colname_lookup, &lookup_ctx, 0) >= 0) {
      // Filter second prompt to only columns after the first selection
      size_t right_start = 0;
      if (dummy2 > 0 && dummy2 < data_col_count)
        right_start = dummy2;

      char second[256] = {0};
      int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
      const char **right_cols = all_col_names ? all_col_names + right_start : NULL;
      size_t right_count = all_col_names ? data_col_count - right_start : 0;
      get_subcommand_with_columns("Compare against", second, sizeof(second), prompt_footer_row, right_cols,
                                  right_count);
      if (*second == '\0')
        goto compare_done;

      // Combine: "first_range vs second_range"
      size_t first_len = strlen(spec_buffer);
      if (first_len + 3 + strlen(second) < sizeof(spec_buffer)) {
        memcpy(spec_buffer + first_len, "vs", 2);
        strcpy(spec_buffer + first_len + 2, second);
      }
      if (zsvsheet_parse_compare(spec_buffer, &cmp, zsvsheet_colname_lookup, zsvsheet_colname_at, &lookup_ctx) != 0) {
        zsvsheet_ui_buffer_set_status(uib, "Invalid compare ranges");
        goto compare_done;
      }
    } else {
      zsvsheet_ui_buffer_set_status(uib, "Invalid spec. Use A-B v C-D, A v C (1-based), or column names");
      goto compare_done;
    }
  }

  state->compare = cmp;
  zsvsheet_apply_compare_attrs(uib, &state->compare);

compare_done:
  free(all_col_names);
  return result;
}

/* We do most procedures in one handler. More complex procedures can be
 * separated into their own handlers.
 */
zsvsheet_status zsvsheet_builtin_proc_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_ui_buffer *current_ui_buffer = *(state->display_info.ui_buffers.current);

  const size_t numeric_input = state->numeric_input;

  switch (ctx->proc_id) {
  case zsvsheet_builtin_proc_quit:
    for (const struct zsvsheet_ui_buffer *b = current_ui_buffer; b; b = b->prior) {
      if (zsvsheet_ui_buffer_modified(b)) {
        char answer[16];
        if (ctx->invocation.interactive) {
          int footer_row = (int)(state->display_info.dimensions->rows - state->display_info.dimensions->footer_span);
          get_subcommand("Type " ZSVSHEET_QUIT_CONFIRMATION " to quit without saving", answer, sizeof(answer),
                         footer_row, NULL, 0);
          if (!strcmp(answer, ZSVSHEET_QUIT_CONFIRMATION))
            return zsvsheet_status_exit;
        }
        zsvsheet_ui_buffer_set_status(current_ui_buffer, "Not quit: :w saves, :q! quits without saving");
        return zsvsheet_status_ok;
      }
    }
    return zsvsheet_status_exit;
  case zsvsheet_builtin_proc_quit_hint:
    zsvsheet_ui_buffer_set_status(current_ui_buffer, "Type :q and press <Enter> to quit");
    return zsvsheet_status_ok;
  case zsvsheet_builtin_proc_quit_force:
    return zsvsheet_status_exit;
  case zsvsheet_builtin_proc_resize:
    *(state->display_info.dimensions) = get_display_dimensions(1, 1);
    // the new width holds fewer cells, so the window may no longer show the cursor at all
    zsvsheet_settle_view_cols(current_ui_buffer, state->display_info.dimensions);
    if (zsvsheet_selection_was_live(state)) // a resize is not a key the user pressed
      state->selection.keypress = state->keypress_count;
    break;

  case zsvsheet_builtin_proc_move_up:
    return zsvsheet_move_ver(&state->display_info, true);
  case zsvsheet_builtin_proc_move_down:
    return zsvsheet_move_ver(&state->display_info, false);
  case zsvsheet_builtin_proc_move_right:
    return zsvsheet_move_hor(&state->display_info, true);
  case zsvsheet_builtin_proc_move_left:
    return zsvsheet_move_hor(&state->display_info, false);

  case zsvsheet_builtin_proc_select_up:
    return zsvsheet_selection_extend(state, zsvsheet_move_ver, true);
  case zsvsheet_builtin_proc_select_down:
    return zsvsheet_selection_extend(state, zsvsheet_move_ver, false);
  case zsvsheet_builtin_proc_select_right:
    return zsvsheet_selection_extend(state, zsvsheet_move_hor, true);
  case zsvsheet_builtin_proc_select_left:
    return zsvsheet_selection_extend(state, zsvsheet_move_hor, false);

  case zsvsheet_builtin_proc_pg_up:
    return zsvsheet_move_page(&state->display_info, true);
  case zsvsheet_builtin_proc_pg_down:
    return zsvsheet_move_page(&state->display_info, false);

  case zsvsheet_builtin_proc_move_top: {
    const size_t target_row = 1;
    return zsvsheet_move_ver_to_row(&state->display_info, target_row);
  }
  case zsvsheet_builtin_proc_move_bottom: {
    const size_t target_row = numeric_input ? numeric_input : current_ui_buffer->dimensions.row_count;
    return zsvsheet_move_ver_to_row(&state->display_info, target_row);
  }

  case zsvsheet_builtin_proc_move_last_col:
    return zsvsheet_move_hor_end(&state->display_info, true);
  case zsvsheet_builtin_proc_move_first_col:
    return zsvsheet_move_hor_end(&state->display_info, false);

  case zsvsheet_builtin_proc_escape:
    if (zsvsheet_selection_was_live(state))
      return zsvsheet_status_ok; // this key ends the selection, and only that
    // never drop to the blank base by closing the last buffer the user opened;
    // a transient view (help, errors) closes regardless. :q quits
    if (current_ui_buffer->prior &&
        (current_ui_buffer->prior != *state->display_info.ui_buffers.base || current_ui_buffer->transient)) {
      if (zsvsheet_ui_buffer_modified(current_ui_buffer) &&
          !(state->discard_offer_keypress && state->discard_offer_keypress + 1 == state->keypress_count)) {
        state->discard_offer_keypress = state->keypress_count;
        zsvsheet_ui_buffer_set_status(current_ui_buffer, "Unsaved changes: :w to save, or <esc> again to discard");
        return zsvsheet_status_ok;
      }
      if (zsvsheet_ui_buffer_pop(state->display_info.ui_buffers.base, state->display_info.ui_buffers.current, NULL)) {
        state->display_info.update_buffer = 1;
      }
    }
    break;

  case zsvsheet_builtin_proc_find:
    return zsvsheet_find(state, true, false);
  case zsvsheet_builtin_proc_find_next:
    return zsvsheet_find(state, false, false);
  case zsvsheet_builtin_proc_find_prev:
    return zsvsheet_find(state, false, true);
  case zsvsheet_builtin_proc_goto_column:
    return zsvsheet_goto_column(state, false);
  case zsvsheet_builtin_proc_goto_column_next:
    return zsvsheet_goto_column(state, true);
  }

  return zsvsheet_status_error;
}

/* clang-format off */
struct builtin_proc_desc {
  int proc_id;
  const char *name;
  const char *alias; // optional short form typed at the prompt, e.g. "q" for ":q"; NULL for none
  const char *description;
  zsvsheet_proc_fn handler;
} builtin_procedures[] = {
  { zsvsheet_builtin_proc_quit,             "quit",           "q",  "Exit the application",                                            zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_quit_force,       "quit!",          "q!", "Exit the application, discarding unsaved changes",                zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_escape,           "escape",         NULL, "Leave the current view or cancel a subcommand",                   zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_bottom,      "bottom",         NULL, "Jump to the last row (nG for specific row e.g. 10G)",             zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_top,         "top",            NULL, "Jump to the first row",                                           zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_first_col,   "first",          NULL, "Jump to the first column",                                        zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_pg_down,          "pagedown",       NULL, "Move down one page",                                              zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_pg_up,            "pageup",         NULL, "Move up one page",                                                zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_last_col,    "last",           NULL, "Jump to the last column",                                         zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_up,          "up",             NULL, "Move up one row",                                                 zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_down,        "down",           NULL, "Move down one row",                                               zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_left,        "left",           NULL, "Move left one column",                                            zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_move_right,       "right",          NULL, "Move right one column",                                           zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_select_up,        "select-up",      NULL, "Select cells: extend up one row",                                 zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_select_down,      "select-down",    NULL, "Select cells: extend down one row",                               zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_select_left,      "select-left",    NULL, "Select cells: extend left one column",                            zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_select_right,     "select-right",   NULL, "Select cells: extend right one column",                           zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_find,             "find",           NULL, "Find a cell (any case); /re = regex; /re/i = regex, any case",    zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_find_next,        "next",           NULL, "Find the next match",                                             zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_find_prev,        "prev",           NULL, "Find the previous match",                                         zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_goto_column,      "gotocolumn",     NULL, "Find a column by name and jump to the first match",               zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_goto_column_next, "gotocolumnnext", NULL, "Jump to the next column matching the find-column term",           zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_resize,           "resize",         NULL, "Resize the layout to fit new terminal dimensions",                zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_open_file,        "open",           NULL, "Open another CSV file",                                           zsvsheet_open_file_handler },
  { zsvsheet_builtin_proc_filter,           "filter",         NULL, "Filter rows (any case); /re = regex; /re/i = regex, any case",    zsvsheet_filter_handler },
  { zsvsheet_builtin_proc_filter_this,      "filtercol",      NULL, "Filter on this column",                                           zsvsheet_filter_handler },
  { zsvsheet_builtin_proc_sqlfilter,        "where",          NULL, "Filter by sql expression",                                        zsvsheet_sqlfilter_handler },
  { zsvsheet_builtin_proc_subcommand,       "subcommand",     NULL, "Editor subcommand",                                               zsvsheet_subcommand_handler },
  { zsvsheet_builtin_proc_help,             "help",           NULL, "Display a list of actions and key-bindings",                      zsvsheet_help_handler },
  { zsvsheet_builtin_proc_newline,          "<Enter>",        NULL, "Follow hyperlink (if any)",                                       zsvsheet_newline_handler },
  { zsvsheet_builtin_proc_pivot_cur_col,    "pivot",          NULL, "Group rows by the column under the cursor: move to a column, then v or :pivot", zsvsheet_pivot_handler },
  { zsvsheet_builtin_proc_pivot_expr,       "pivotexpr",      NULL, "Group rows by a SQL expression, e.g. :pivotexpr substr(City,1,1)", zsvsheet_pivot_handler },
  { zsvsheet_builtin_proc_errors,           "errors",         NULL, "Show errors (if any)",                                            zsvsheet_errors_handler },
  { zsvsheet_builtin_proc_errors_clear,     "errors-clear",   NULL, "Clear any/all errors",                                            zsvsheet_errors_handler },
  { zsvsheet_builtin_proc_compare,          "compare",        NULL, "Highlight differences between two column ranges",                 zsvsheet_compare_handler },
  { zsvsheet_builtin_proc_sort_cur_col,     "sort",           NULL, "Sort rows by the column under the cursor (or :sort <col> [asc|desc])", zsvsheet_sort_handler },
  { zsvsheet_builtin_proc_sort_cur_col_desc, "sortdesc",      "sort!", "(alias: sort!) Sort rows descending by the column under the cursor", zsvsheet_sort_handler },
  { zsvsheet_builtin_proc_sort_expr,        "sortexpr",       NULL, "Sort rows by SQL expression",                                     zsvsheet_sort_handler },
  { zsvsheet_builtin_proc_edit,             "cell",           NULL, "Edit the cell under the cursor (or :cell <value>)",               zsvsheet_edit_handler },
  { zsvsheet_builtin_proc_write,            "write",          "w",  "Save this buffer as CSV (or :w <file>)",                          zsvsheet_write_handler },
  { zsvsheet_builtin_proc_edit_mode,        "editmode",       NULL, "Type into cells as in a spreadsheet; <esc> leaves",               zsvsheet_edit_mode_handler },
  { zsvsheet_builtin_proc_quit_hint,        "quithint",       NULL, "Show how to quit",                                                zsvsheet_builtin_proc_handler },
  { zsvsheet_builtin_proc_copy_cell,        "copy",           NULL, "Copy the cell to the clipboard",          zsvsheet_copy_cell_handler },
  { zsvsheet_builtin_proc_hide_column,      "hide-column",    NULL, "Hide the column under the cursor, or columns named by an argument", zsvsheet_hide_columns_handler },
  { zsvsheet_builtin_proc_unhide_column,    "unhide-column",  NULL, "Unhide all hidden columns, or only those named by an argument",   zsvsheet_hide_columns_handler },
  { zsvsheet_builtin_proc_insert_row,       "insert-row",     NULL, "Insert an empty row below the cursor (or :insert-row above)",     zsvsheet_struct_op_handler },
  { zsvsheet_builtin_proc_delete_row,       "delete-row",     NULL, "Delete the row under the cursor",                                 zsvsheet_struct_op_handler },
  { zsvsheet_builtin_proc_insert_col,       "insert-column",  NULL, "Insert an empty column right of the cursor (or :insert-column left)", zsvsheet_struct_op_handler },
  { zsvsheet_builtin_proc_delete_col,       "delete-column",  NULL, "Delete the column under the cursor",                              zsvsheet_struct_op_handler },
  { zsvsheet_builtin_proc_save,             "save",           NULL, "As :w, but does nothing when nothing changed since the last save", zsvsheet_write_handler },
  { zsvsheet_builtin_proc_save_rownum,      "save-rownum",    NULL, "As :w, keeping a Row # column that sheet added", zsvsheet_write_handler },
  { zsvsheet_builtin_proc_undo,             "undo",           NULL, "Undo the last cell edit, or row or column insert or delete",      zsvsheet_undo_handler },
  { zsvsheet_builtin_proc_redo,             "redo",           NULL, "Redo what was last undone",                                       zsvsheet_undo_handler },
  { -1, NULL, NULL, NULL, NULL }
};
/* clang-format on */

void zsvsheet_register_builtin_procedures(void) {
  for (struct builtin_proc_desc *desc = builtin_procedures; desc->proc_id != -1; ++desc) {
    if (zsvsheet_register_builtin_proc(desc->proc_id, desc->name, desc->alias, desc->description, desc->handler) < 0) {
      fprintf(stderr, "Failed to register builtin procedure\n");
    }
  }
}

static void zsvsheet_check_buffer_updates(struct zsvsheet_ui_buffer *ub,
                                          struct zsvsheet_display_dimensions *display_dims,
                                          struct zsvsheet_sheet_context *handler_state) {
  pthread_mutex_lock(&ub->mutex);
  if (ub->status) {
    // a message the user has had time to read goes away, and the footer's own hint returns with
    // this repaint; a worker's state note ("(building index) ", "(working) ") is state, not a
    // message, and stays until its owner ends it (zsvsheet_status_message_expired() is the whole rule)
    if (zsvsheet_status_message_expired(ub->status_set_ms, zsv_now_ms(), zsvsheet_status_message_timeout_ms()))
      zsvsheet_ui_buffer_status_clear_locked(ub);
    else if (display_dims)
      // overwrite=0: a message a handler just set on the display channel is the newer news, and
      // this one comes back on the next pass
      zsvsheet_priv_set_status(display_dims, 0, "%s", ub->status);
  }
  if (ub->index_ready && ub->dimensions.row_count != ub->index->row_count + 1) {
    ub->dimensions.row_count = ub->index->row_count + 1;
    if (handler_state)
      handler_state->display_info.update_buffer = true;
  }
  pthread_mutex_unlock(&ub->mutex);
}

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *optsp,
                               struct zsv_prop_handler *custom_prop_handler) {
  if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    zsvsheet_usage();
    return zsv_status_ok;
  }

  struct zsvsheet_compare_opts compare_opts = {0};
  const char *compare_spec = NULL;
  const char *filename_arg = NULL;

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--compare") && i + 1 < argc) {
      compare_spec = argv[++i];
    } else if (!zsv_arg_is_option(argv[i]) && !filename_arg) {
      /* accepts a filename, or a bare '-' which sheet cannot open (not an option) */
      filename_arg = argv[i];
    } else {
      fprintf(stderr, "Unrecognized option: %s\n", argv[i]);
      return 1;
    }
  }

#if defined(WIN32) || defined(_WIN32)
  if (setenv("TERM", "", 1) != 0)
    fprintf(stderr, "Warning: unable to unset TERM env var\n");
#endif

  struct zsvsheet_number_format number_format;
  setlocale(LC_NUMERIC, "");
  zsvsheet_number_format_set(&number_format, localeconv()->decimal_point, localeconv()->thousands_sep);

  const char *locale = setlocale(LC_ALL, "C.UTF-8");
  if (!locale || strstr(locale, "UTF-8") == NULL)
    locale = setlocale(LC_ALL, "");
#if !defined(WIN32) && !defined(_WIN32)
  if (!locale || strstr(locale, "UTF-8") == NULL) {
    fprintf(stderr, "Unable to set locale to UTF-8\n");
    return 1; // TO DO: option to continue
  }
#endif
  // number.c reads and writes the user's format itself. This call may free the string locale points to
  setlocale(LC_NUMERIC, "C");

  if (!terminfo_ok()) {
    fprintf(stderr, "Warning: unable to set or detect TERMINFO\n");
    return 1;
  }

  struct zsvsheet_ui_buffer *ui_buffers = NULL;
  struct zsvsheet_ui_buffer *current_ui_buffer = NULL;

  size_t header_span = 0; // number of rows that comprise the header
  int err;
  {
    struct zsvsheet_ui_buffer *tmp_ui_buffer = NULL;
    zsvsheet_ui_buffer_new_blank(&tmp_ui_buffer);
    if (!tmp_ui_buffer) {
      fprintf(stderr, "Out of memory!\n");
      return ENOMEM;
    }
    zsvsheet_ui_buffer_push(&ui_buffers, &current_ui_buffer, tmp_ui_buffer);
  }

  if (filename_arg) {
    if ((err =
           zsvsheet_ui_buffer_open_file(filename_arg, optsp, custom_prop_handler, &ui_buffers, &current_ui_buffer))) {
      if (err > 0) // an errno value, which errno itself may no longer hold
        fprintf(stderr, "%s: %s\n", filename_arg, strerror(err));
      else
        fprintf(stderr, "%s: no data found\n", filename_arg); // to do: change this to a base-buff status msg

      err = -1;
      goto zsvsheet_exit;
    }
  }

  // Parse --compare spec now that the buffer is populated (enables column name lookup)
  if (compare_spec) {
    if (current_ui_buffer && current_ui_buffer->buffer) {
      struct zsvsheet_colname_lookup_ctx lookup_ctx = {.buffer = current_ui_buffer->buffer,
                                                       .col_offset = current_ui_buffer->rownum_col_offset ? 1 : 0};
      if (zsvsheet_parse_compare(compare_spec, &compare_opts, zsvsheet_colname_lookup, zsvsheet_colname_at,
                                 &lookup_ctx) != 0) {
        fprintf(stderr, "Invalid --compare spec. Use e.g. 2-14v15-27, 2v15 (1-based columns), or column names\n");
        err = -1;
        goto zsvsheet_exit;
      }
    } else {
      // No buffer available — fall back to numeric-only parsing
      if (zsvsheet_parse_compare(compare_spec, &compare_opts, NULL, NULL, NULL) != 0) {
        fprintf(stderr, "Invalid --compare spec. Use e.g. 2-14v15-27 or 2v15 (1-based columns)\n");
        err = -1;
        goto zsvsheet_exit;
      }
    }
  }

  err = 0;
  header_span = 1;
  initscr();
  noecho();
  keypad(stdscr, TRUE);
  cbreak();
  // as xterm and most other terminals send them, for a terminal description without them
  ZSVSHEET_DEFINE_KEY("\033[1;2A", ZSVSHEET_KEY_SHIFT_UP);
  ZSVSHEET_DEFINE_KEY("\033[1;2B", ZSVSHEET_KEY_SHIFT_DOWN);
  ZSVSHEET_DEFINE_KEY("\033[1;2C", KEY_SRIGHT);
  ZSVSHEET_DEFINE_KEY("\033[1;2D", KEY_SLEFT);
  set_escdelay(30);

  if (has_colors()) {
    start_color();
    use_default_colors();
    init_pair(ZSVSHEET_COMPARE_DIFF_COLOR_PAIR, COLOR_RED, -1);
    init_pair(ZSVSHEET_COMPARE_MATCH_COLOR_PAIR, COLOR_GREEN, -1);
  }

  struct zsvsheet_display_dimensions display_dims = get_display_dimensions(1, 1);

  zsvsheet_register_builtin_procedures();

  /* TODO: allow user to pass key binding choice and dmux here */
  zsvsheet_register_vim_key_bindings();
  // zsvsheet_register_emacs
  //...
  //

  struct zsvsheet_sheet_context handler_state = {
    .display_info.ui_buffers.base = &ui_buffers,
    .display_info.ui_buffers.current = &current_ui_buffer,
    .display_info.dimensions = &display_dims,
    .display_info.header_span = header_span,
    .find = {0},
    .goto_column = NULL,
    .custom_prop_handler = custom_prop_handler,
    .compare = compare_opts,
    .number_format = number_format,
  };

  if (handler_state.compare.active)
    zsvsheet_apply_compare_attrs(current_ui_buffer, &handler_state.compare);

  zsvsheet_status status;

#if defined(WIN32) || defined(_WIN32)
  // induce delay for index to complete before checking updates (observed under WSL)
  // maybe, need a thread coordination strategy using condition variable to proceed?
  napms(100);
#endif

  zsvsheet_check_buffer_updates(current_ui_buffer, &display_dims, &handler_state);
  display_buffer_subtable(&handler_state, current_ui_buffer, header_span);

  // now ncurses getch() will fire every ZSVSHEET_INPUT_TIMEOUT_TENTHS tenths of a second so we can
  // check for status update
  halfdelay(ZSVSHEET_INPUT_TIMEOUT_TENTHS);
  if (zsvsheet_keys_reach_app()) // after halfdelay(), which sets its own terminal mode
    zsvsheet_ui_buffer_set_status(current_ui_buffer,
                                  "Unable to set up the terminal: <ctrl>c may quit, and <ctrl>o may not reach sheet");

  int ch;
  while (true) {
    ch = zsvsheet_getch();
    if (zsvsheet_input_gone)
      break; // e.g. a hangup that did not end sheet

    handler_state.display_info.update_buffer = false;
    zsvsheet_priv_set_status(&display_dims, 1, "");

    if (ch != ERR) {
      handler_state.keypress_count++;
      handler_state.idle_ticks = 0;
      // the key takes any overlay away, and a handler that prompts draws only on the footer line,
      // so repaint the grid the overlay covered before the handler runs
      if (zsvsheet_cell_overlay_painted())
        display_buffer_subtable(&handler_state, current_ui_buffer, header_span);
      if (zsvsheet_struct_key(ch, &handler_state, &status)) // a <ctrl>o row or column key, in either mode
        ;
      else if (!handler_state.edit_mode && isdigit(ch)) { // in edit mode, digits are typed into cells
        update_numeric_input(ch, &handler_state);
        continue;
      } else
        status =
          handler_state.edit_mode ? zsvsheet_edit_mode_key(ch, &handler_state) : zsvsheet_key_press(ch, &handler_state);
      reset_numeric_input(&handler_state); // e.g. 3 <ctrl>o o: the count does not carry past the sequence

      if (status == zsvsheet_status_exit)
        break;
      if (status != zsvsheet_status_ok)
        continue;
    } else
      handler_state.idle_ticks++; // no key: the cell overlay counts down to its delay

    struct zsvsheet_ui_buffer *ub = current_ui_buffer;
    zsvsheet_check_buffer_updates(ub, &display_dims, &handler_state);

    if (handler_state.display_info.update_buffer && zsvsheet_ui_buffer_has_file(ub)) {
      struct zsvsheet_opts zsvsheet_opts = {0};
      if (read_data(&ub, NULL, current_ui_buffer->input_offset.row, current_ui_buffer->input_offset.col, header_span,
                    &zsvsheet_opts, custom_prop_handler)) {
        zsvsheet_ui_buffer_set_status(ub, "Unexpected error!"); // to do: better error message
        handler_state.selection.keypress = 0;                   // its statistics would hide the message
        continue;
      }
      if (handler_state.compare.active)
        zsvsheet_apply_compare_attrs(ub, &handler_state.compare);
    }
    if (ch != ERR && zsvsheet_selection_is_live(&handler_state))
      zsvsheet_selection_update_stats(&handler_state, ub);

    display_buffer_subtable(&handler_state, ub, header_span);
  }

  endwin();
  if (zsvsheet_input_gone)
    fprintf(stderr, "sheet: the terminal input closed\n");
  zsvsheet_pattern_free(&handler_state.find);
  free(handler_state.goto_column);
  free(handler_state.clipboard);
zsvsheet_exit:
  zsvsheet_ui_buffers_delete(current_ui_buffer);
  zsvsheet_key_handlers_delete(&zsvsheet_key_handlers, &zsvsheet_next_key_handler);
  return err;
}

// Most bytes of a cell value that the screen draws: more than any screen row can show
#define ZSVSHEET_CELL_SHOWN_MAX 1024

// Copy src into dst (dstsz bytes) as one line to draw: every character a terminal would draw in a
// width of its own becomes a space (the cell overlay's mapping, so that what the footer and the
// grid show here is what the overlay measures there), a line break becomes a space, and a UTF-8
// character that does not fit is left out whole. Drawn as itself, a tab would advance the rest of
// the line to the next tab stop and a control byte would take ncurses' two-column ^X form, either
// of which would put what is drawn out of step with the widths this display counts on. The value
// itself (in the screen buffer) keeps its bytes for copying and editing
static char *zsvsheet_one_line(char *dst, size_t dstsz, const char *src) {
  size_t len = strlen(src);
  if (len > dstsz - 1) {
    len = dstsz - 1;
    while (len > 0 && ZSV_UTF8_SUBSEQUENT_CHAR_OK((unsigned char)src[len])) // don't split a character
      len--;
  }
  zsvsheet_cell_overlay_sanitize((unsigned char *)dst, (const unsigned char *)src, len);
  for (size_t i = 0; i < len; i++) {
    if (dst[i] == '\n' || dst[i] == '\r')
      dst[i] = ' '; // one line: the line breaks the overlay's wrap reads are spaces here
  }
  dst[len] = '\0';
  return dst;
}

const char *display_cell(struct zsvsheet_screen_buffer *buff, size_t data_row, size_t data_col, int row, int col,
                         size_t cell_display_width) {
  char *str = (char *)zsvsheet_screen_buffer_cell_display(buff, data_row, data_col);
  size_t len = str ? strlen(str) : 0;
  int attrs = zsvsheet_screen_buffer_cell_attrs(buff, data_row, data_col);
  if (attrs)
    attron(attrs);
  char shown[ZSVSHEET_CELL_SHOWN_MAX];
  len = strlen(zsvsheet_one_line(shown, sizeof(shown), str ? str : ""));
  if (len == 0 || has_multibyte_char(shown, len < cell_display_width ? len : cell_display_width) == 0)
    mvprintw(row, col * cell_display_width, "%-*.*s", (int)cell_display_width, (int)cell_display_width - 1, shown);
  else {
    size_t used_width;
    int err = 0;
    unsigned char *s = (unsigned char *)shown;
    size_t nbytes = utf8_bytes_up_to_max_width_and_replace_newlines(s, len, cell_display_width - 2, &used_width, &err);

    // convert the substring to wide characters
    wchar_t wsubstring[256]; // Ensure this buffer is large enough
#if defined(WIN32) || defined(_WIN32)
    // windows does not have mbsnrtowcs
    shown[nbytes] = '\0';
    size_t wlen = MultiByteToWideChar(CP_UTF8, 0, shown, -1, wsubstring, sizeof(wsubstring) / sizeof(wchar_t));
#else
    const char *p = shown;
    size_t wlen = mbsnrtowcs(wsubstring, &p, nbytes, sizeof(wsubstring) / sizeof(wchar_t), NULL);
#endif
    if (wlen == (size_t)-1) {
      fprintf(stderr, "Unable to convert to wide chars: %s\n", str);
      goto out;
    }

    // move to the desired position
    move(row, col * cell_display_width);

    // print the wide-character string with right padding
    addnwstr(wsubstring, wlen);
    for (size_t k = used_width; k < cell_display_width; k++)
      addch(' ');
  }
out:
  if (attrs)
    attroff(attrs);
  return str;
}

// Given a 0-based data column (excluding rownum offset), return the paired column
// index if it falls within a compare range, or (size_t)-1 if not.
static size_t zsvsheet_compare_paired_col(const struct zsvsheet_compare_opts *cmp, size_t data_col) {
  if (!cmp->active)
    return (size_t)-1;
  if (data_col >= cmp->r1.start && data_col < cmp->r1.start + cmp->r1.count)
    return cmp->r2.start + (data_col - cmp->r1.start);
  if (data_col >= cmp->r2.start && data_col < cmp->r2.start + cmp->r2.count)
    return cmp->r1.start + (data_col - cmp->r2.start);
  return (size_t)-1;
}

static void display_buffer_subtable(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *ui_buffer,
                                    size_t input_header_span) {
  struct zsvsheet_display_dimensions *ddims = state->display_info.dimensions;
  const struct zsvsheet_compare_opts *cmp = &state->compare;
  char edit_mode = state->edit_mode;
  struct zsvsheet_screen_buffer *buffer = ui_buffer->buffer;
  size_t start_row = ui_buffer->buff_offset.row;
  size_t buffer_used_row_count = ui_buffer->buff_used_rows;
  size_t start_col = ui_buffer->buff_offset.col;
  size_t max_col_count = zsvsheet_max_buffer_cols(ui_buffer);
  size_t cursor_row = ui_buffer->cursor_row;
  size_t cursor_col = ui_buffer->cursor_col;

  erase(); // use erase() instead of clear() to avoid changes being saved to
           // screen buffer history
  const size_t DATA_START_ROW = input_header_span;
  const size_t SCREEN_DATA_START_ROW = ddims->header_span;

  size_t SCREEN_DATA_ROWS = ddims->rows > SCREEN_DATA_START_ROW + 1 ? ddims->rows - SCREEN_DATA_START_ROW - 1 : 2;

  size_t end_row = start_row + SCREEN_DATA_ROWS + DATA_START_ROW;
  if (end_row > buffer_used_row_count)
    end_row = buffer_used_row_count;

  size_t cell_display_width = zsvsheet_cell_display_width(ui_buffer, ddims);
  size_t slots = zsvsheet_display_slots(ui_buffer, ddims); // cells the screen draws at once

  const struct zsvsheet_cell_range selected = zsvsheet_selection_range(state, ui_buffer);
  const char *cursor_value = NULL;
  size_t cursor_data_row = 0; // buffer row of cursor cell (set when cursor is on data)
  size_t cursor_buf_col = 0;  // buffer column of cursor cell

  // First, display header row (buffer[0]) at screen row 0. Hidden columns take no screen
  // slot, so the loop fills the screen with the columns that remain, however many are hidden
  attron(A_REVERSE);
  for (size_t j = start_col, slot = 0; j < max_col_count && slot < slots; j++) {
    if (zsvsheet_ui_buffer_col_hidden(ui_buffer, j))
      continue;
    const char is_cursor = cursor_row == 0 && cursor_col + start_col == j;
    const char marked = is_cursor || zsvsheet_cell_range_has(&selected, 0, j);
    if (marked)
      attroff(A_REVERSE);
    const char *value = display_cell(buffer, 0, j, 0, (int)slot, cell_display_width);
    if (marked)
      attron(A_REVERSE);
    if (is_cursor)
      cursor_value = value;
    slot++;
  }
  attroff(A_REVERSE);

  // Then display data starting from start_row + DATA_START_ROW
  size_t screen_row = SCREEN_DATA_START_ROW;
  for (size_t i = start_row + DATA_START_ROW; i < end_row; i++, screen_row++) {
    for (size_t j = start_col, slot = 0; j < max_col_count && slot < slots; j++) {
      if (zsvsheet_ui_buffer_col_hidden(ui_buffer, j))
        continue;
      const char is_cursor = screen_row == cursor_row && j == cursor_col + start_col;
      const char marked = is_cursor || zsvsheet_cell_range_has(&selected, ui_buffer->input_offset.row + i, j);
      if (marked)
        attron(A_REVERSE);
      const char *value = display_cell(buffer, i, j, screen_row, (int)slot, cell_display_width);
      if (marked)
        attroff(A_REVERSE);
      if (is_cursor) {
        cursor_value = value;
        cursor_data_row = i;
        cursor_buf_col = j;
      }
      slot++;
    }
  }

  // The footer line shows a message if one is up (applied above with overwrite), else the
  // buffer's own state: an unsaved edit stays visible as long as it is true, unlike a message.
  // A <ctrl>o sequence waiting for its next key says which keys it takes, in place of either
  const char *struct_hint = zsvsheet_struct_prefix_hint(state->struct_prefix);
  if (struct_hint)
    zsvsheet_priv_set_status(ddims, 1, "%s", struct_hint);
  if (zsvsheet_selection_is_live(state)) { // its statistics take the place of a message and the cursor's value
    char stats[ZSVSHEET_STATS_TEXT_SIZE];
    zsvsheet_stats_text(&state->selection.stats, &state->number_format, stats);
    zsvsheet_priv_set_status(ddims, 1, "%s", stats);
    cursor_value = NULL;
  }
  if (edit_mode) { // '?' and ':' type into cells here
    zsvsheet_priv_set_status(ddims, 0,
                             zsvsheet_ui_buffer_modified(ui_buffer) ? zsvsheet_modified_text(1)
                                                                    : "<esc> leaves edit mode, <ctrl>s saves");
    zsvsheet_status_prefix(ddims, ZSVSHEET_EDIT_MODE_STATUS);
  } else if (zsvsheet_ui_buffer_modified(ui_buffer))
    zsvsheet_priv_set_status(ddims, 0, "%s", zsvsheet_modified_text(0));
  else if (ui_buffer->parse_errs.count > 0)
    zsvsheet_priv_set_status(ddims, 0, "? for help, :errors for errors");
  else
    zsvsheet_priv_set_status(ddims, 0, "? for help");

  // The footer line shows the cursor cell's value after the status text (its width, not its
  // byte count, is where the value starts and what the cell overlay measures against), and a
  // hidden-column count at its right-hand end. The marker's columns belong to neither: the
  // status text and the value are drawn only up to it, so neither runs under the marker and a
  // wide character cannot straddle the two
  int footer_row = (int)(ddims->rows - ddims->footer_span);
  const size_t hidden_count = zsvsheet_ui_buffer_hidden_count(ui_buffer);
  char marker[48] = {0};
  size_t marker_cols = 0;
  size_t footer_limit = ddims->columns; // what the status text and the value may use
  size_t footer_col;

  if (hidden_count) {
    size_t status_cols = 0, status_bytes;
    int err = 0;
    snprintf(marker, sizeof(marker), "[%zu hidden]", hidden_count);
    marker_cols = zsvsheet_cell_overlay_text_width((const unsigned char *)marker, strlen(marker));
    // on a line too narrow for that and the value beside it, the compact form keeps both: the
    // usual hint is eleven columns, and a value needs room too
    if (ddims->columns < marker_cols + ZSVSHEET_FOOTER_LEFT_MIN) {
      snprintf(marker, sizeof(marker), "[%zuh]", hidden_count);
      marker_cols = zsvsheet_cell_overlay_text_width((const unsigned char *)marker, strlen(marker));
    }
    if (marker_cols > ddims->columns)
      marker_cols = ddims->columns;
    footer_limit = ddims->columns - marker_cols;
    // repaint the status text, which the branches above drew to the screen's edge, clipped
    move(footer_row, 0);
    clrtoeol();
    status_bytes = utf8_bytes_up_to_max_width_and_replace_newlines(
      (unsigned char *)zsvsheet_status_text, strlen(zsvsheet_status_text), footer_limit, &status_cols, &err);
    attron(A_REVERSE);
    if (status_bytes)
      zsvsheet_mvaddnstr_utf8(footer_row, 0, zsvsheet_status_text, status_bytes);
    attroff(A_REVERSE);
    footer_col = status_cols;
  } else
    footer_col =
      zsvsheet_cell_overlay_text_width((const unsigned char *)zsvsheet_status_text, strlen(zsvsheet_status_text));

  if (cursor_value) {
    char value_line[ZSVSHEET_CELL_SHOWN_MAX];                       // the value on one line
    char paired_line[ZSVSHEET_CELL_SHOWN_MAX];                      // its compare partner, when there is one
    char footer_tail[2 * ZSVSHEET_CELL_SHOWN_MAX + sizeof(" vs ")]; // what the footer line shows for it
    size_t col_offset = ui_buffer->rownum_col_offset ? 1 : 0;
    size_t data_col = cursor_buf_col >= col_offset ? cursor_buf_col - col_offset : 0;
    size_t paired_data_col = zsvsheet_compare_paired_col(cmp, data_col);

    zsvsheet_one_line(value_line, sizeof(value_line), cursor_value);
    if (paired_data_col != (size_t)-1 && cursor_row > 0) {
      const unsigned char *paired_val =
        zsvsheet_screen_buffer_cell_display(buffer, cursor_data_row, paired_data_col + col_offset);
      const char *pv = paired_val ? (const char *)paired_val : "";
      snprintf(footer_tail, sizeof(footer_tail), "%s vs %s", value_line,
               zsvsheet_one_line(paired_line, sizeof(paired_line), pv));
    } else
      snprintf(footer_tail, sizeof(footer_tail), "%s", value_line);

    if (hidden_count) { // the value stops where the marker begins
      size_t value_cols = 0;
      int err = 0;
      size_t avail = footer_limit > footer_col ? footer_limit - footer_col : 0;
      size_t value_bytes = utf8_bytes_up_to_max_width_and_replace_newlines(
        (unsigned char *)footer_tail, strlen(footer_tail), avail, &value_cols, &err);
      if (value_bytes)
        zsvsheet_mvaddnstr_utf8(footer_row, (int)footer_col, footer_tail, value_bytes);
    } else
      zsvsheet_mvaddnstr_utf8(footer_row, (int)footer_col, footer_tail, strlen(footer_tail));
  }

  // How many columns are hidden is state, not a message: paint it at the right-hand end of the
  // footer on every repaint, where no status text can push it out of sight, and leave the
  // status text itself alone (this repaint may run twice for one key)
  if (marker_cols) {
    attron(A_REVERSE);
    mvaddstr(footer_row, (int)footer_limit, marker);
    attroff(A_REVERSE);
  }

  // the overlay sees every repaint: one without a box is what takes the last one off the screen.
  // It is told the columns the footer line has already used, the marker's included, so a value
  // that reaches into the marker is one the footer cannot show in full
  zsvsheet_cell_overlay_draw(ddims, footer_col + marker_cols, cursor_value, state->idle_ticks);

  refresh();
}
