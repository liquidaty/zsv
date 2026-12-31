#ifndef ZSVSHEET_CURSES_H
#define ZSVSHEET_CURSES_H

#if defined(HAVE_VTCURSES)
#include "vtcurses.h"
#elif defined(WIN32) || defined(_WIN32)
#ifdef HAVE_NCURSESW
#include <ncursesw/ncurses.h>
#elif defined(HAVE_NCURSES)
#include <ncurses/ncurses.h>
#elif defined(HAVE_PDCURSES)
#define PDC_WIDE
#define set_escdelay(x) // no-op for PDCurses
#include <curses.h>
#endif // HAVE_NCURSESW
#else
#if __has_include(<ncursesw/curses.h>)
#include <ncursesw/curses.h>
#elif __has_include(<curses.h>)
#include <curses.h>
#else
#error Cannot find ncurses include file!
#endif
#endif

// Differences between the curses backends:
// - ZSVSHEET_GETCH_UTF8_BYTES: how getch() delivers a typed non-ASCII character: ncurses
//   returns its UTF-8 bytes one call at a time; PDCurses (wincon/pdckbd.c) returns a UTF-16
//   code unit, which no caller here decodes yet, so such input is dropped there
// - ZSVSHEET_KEY_PAD_ENTER: the key code of keypad Enter: KEY_ENTER on ncurses (application
//   keypad mode), PADENTER on PDCurses (wincon/pdckbd.c)
// - ZSVSHEET_KEY_SHIFT_UP, ZSVSHEET_KEY_SHIFT_DOWN: the key codes of shift with an arrow: ncurses
//   names them after the scroll keys
// - ZSVSHEET_DEFINE_KEY(sequence, code): have getch() return code for sequence; nothing where
//   the backend has no terminal description to add it to
#if defined(HAVE_PDCURSES) && !defined(HAVE_NCURSESW) && !defined(HAVE_NCURSES)
#define ZSVSHEET_GETCH_UTF8_BYTES 0
#define ZSVSHEET_KEY_PAD_ENTER PADENTER
#define ZSVSHEET_KEY_SHIFT_UP KEY_SUP
#define ZSVSHEET_KEY_SHIFT_DOWN KEY_SDOWN
#else
#define ZSVSHEET_GETCH_UTF8_BYTES 1
#define ZSVSHEET_KEY_PAD_ENTER KEY_ENTER
#define ZSVSHEET_KEY_SHIFT_UP KEY_SR
#define ZSVSHEET_KEY_SHIFT_DOWN KEY_SF
#endif

#if defined(NCURSES_EXT_FUNCS) && NCURSES_EXT_FUNCS
#define ZSVSHEET_DEFINE_KEY(sequence, code) ((void)define_key(sequence, code))
#else
#define ZSVSHEET_DEFINE_KEY(sequence, code) ((void)0)
#endif

#endif // ZSVSHEET_CURSES_H
