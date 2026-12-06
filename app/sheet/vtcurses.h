#ifndef ZSVSHEET_VTCURSES_H
#define ZSVSHEET_VTCURSES_H

// vtcurses: the subset of curses that sheet uses, drawn with ANSI/VT escape sequences. Needs no
// terminfo and no curses library. Natively it reads and writes the controlling terminal; under
// emscripten it calls the page's terminal through Module.vtReadByte, vtWrite, vtRows and vtCols
// (see runSheet() in playground/index.html), and getch() yields to the browser while it waits (-sASYNCIFY)

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

#include <zsv/utils/compiler.h>

#if defined(__EMSCRIPTEN__)
#define VTCURSES_NO_TTY // no termios: every key reaches the app
#endif

typedef unsigned int chtype;
typedef unsigned int attr_t;
typedef struct vtcurses_window WINDOW;

extern WINDOW *stdscr;
extern int LINES, COLS;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define OK 0
#define ERR (-1)

// ncurses' layout: character in the low byte, color pair in the next, attributes above
#define A_CHARTEXT 0xffu
#define A_COLOR 0xff00u
#define A_NORMAL 0u
#define A_STANDOUT (1u << 16)
#define A_UNDERLINE (1u << 17)
#define A_REVERSE (1u << 18)
#define A_BLINK (1u << 19)
#define A_DIM (1u << 20)
#define A_BOLD (1u << 21)
#define A_ITALIC (1u << 31)
#define COLOR_PAIR(n) ((attr_t)((n)&0xff) << 8)
#define PAIR_NUMBER(a) ((int)(((a)&A_COLOR) >> 8))
#define COLOR_PAIRS 256

#define COLOR_BLACK 0
#define COLOR_RED 1
#define COLOR_GREEN 2
#define COLOR_YELLOW 3
#define COLOR_BLUE 4
#define COLOR_MAGENTA 5
#define COLOR_CYAN 6
#define COLOR_WHITE 7

// ncurses' key codes
#define KEY_DOWN 0402
#define KEY_UP 0403
#define KEY_LEFT 0404
#define KEY_RIGHT 0405
#define KEY_HOME 0406
#define KEY_BACKSPACE 0407
#define KEY_F0 0410
#define KEY_F(n) (KEY_F0 + (n))
#define KEY_DC 0512
#define KEY_IC 0513
#define KEY_SF 0520
#define KEY_SR 0521
#define KEY_NPAGE 0522
#define KEY_PPAGE 0523
#define KEY_ENTER 0527
#define KEY_BTAB 0541
#define KEY_END 0550
#define KEY_SLEFT 0611
#define KEY_SRIGHT 0622
#define KEY_RESIZE 0632
#define KEY_MAX 0777 // codes above are keys with no name here

WINDOW *vtcurses_initscr(void);
int vtcurses_endwin(void);
int vtcurses_refresh(void);
int vtcurses_erase(void);
int vtcurses_clear(void);
int vtcurses_clrtoeol(void);
int vtcurses_move(int y, int x);
int vtcurses_addch(chtype ch);
int vtcurses_addnstr(const char *s, int n);
int vtcurses_addnwstr(const wchar_t *s, int n);
int vtcurses_printw(const char *fmt, ...) ZSV_PRINTF_FORMAT(1, 2);
int vtcurses_attron(int attrs);
int vtcurses_attroff(int attrs);
int vtcurses_cury(void);
int vtcurses_curx(void);
bool vtcurses_has_colors(void);
int vtcurses_start_color(void);
int vtcurses_use_default_colors(void);
int vtcurses_init_pair(short pair, short fg, short bg);
int vtcurses_getch(void);
int vtcurses_keypad(WINDOW *win, bool on);
int vtcurses_cbreak(void);
int vtcurses_raw(void);
int vtcurses_noecho(void);
int vtcurses_halfdelay(int tenths);
void vtcurses_timeout(int ms);
int vtcurses_set_escdelay(int ms);
int vtcurses_def_prog_mode(void);
int vtcurses_napms(int ms);
int vtcurses_beep(void);
const char *vtcurses_keyname(int c);

// Function-like, as ncurses defines most of these, so a field or variable of the same name is untouched
#define initscr() vtcurses_initscr()
#define endwin() vtcurses_endwin()
#define refresh() vtcurses_refresh()
#define erase() vtcurses_erase()
#define clear() vtcurses_clear()
#define clrtoeol() vtcurses_clrtoeol()
#define move(y, x) vtcurses_move(y, x)
#define addch(ch) vtcurses_addch(ch)
#define addstr(s) vtcurses_addnstr(s, -1)
#define addnstr(s, n) vtcurses_addnstr(s, n)
#define addnwstr(s, n) vtcurses_addnwstr(s, n)
#define printw(...) vtcurses_printw(__VA_ARGS__)
#define mvaddstr(y, x, s) (vtcurses_move(y, x) == ERR ? ERR : vtcurses_addnstr(s, -1))
#define mvaddnstr(y, x, s, n) (vtcurses_move(y, x) == ERR ? ERR : vtcurses_addnstr(s, n))
#define mvaddnwstr(y, x, s, n) (vtcurses_move(y, x) == ERR ? ERR : vtcurses_addnwstr(s, n))
#define mvprintw(y, x, ...) (vtcurses_move(y, x) == ERR ? ERR : vtcurses_printw(__VA_ARGS__))
#define attron(a) vtcurses_attron(a)
#define attroff(a) vtcurses_attroff(a)
#define getyx(win, y, x) ((void)(win), (y) = vtcurses_cury(), (x) = vtcurses_curx())
#define getmaxyx(win, y, x) ((void)(win), (y) = LINES, (x) = COLS)
#define getmaxx(win) ((void)(win), COLS)
#define has_colors() vtcurses_has_colors()
#define start_color() vtcurses_start_color()
#define use_default_colors() vtcurses_use_default_colors()
#define init_pair(p, f, b) vtcurses_init_pair(p, f, b)
#define getch() vtcurses_getch()
#define keypad(win, on) vtcurses_keypad(win, on)
#define cbreak() vtcurses_cbreak()
#define raw() vtcurses_raw()
#define noecho() vtcurses_noecho()
#define halfdelay(t) vtcurses_halfdelay(t)
#define timeout(ms) vtcurses_timeout(ms)
#define set_escdelay(ms) vtcurses_set_escdelay(ms)
#define def_prog_mode() vtcurses_def_prog_mode()
#define napms(ms) vtcurses_napms(ms)
#define beep() vtcurses_beep()
#define keyname(c) vtcurses_keyname(c)

#endif // ZSVSHEET_VTCURSES_H
