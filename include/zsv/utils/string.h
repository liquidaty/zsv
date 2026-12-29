/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ASCII_STRING_H
#define ASCII_STRING_H

#include "../zsv_export.h"
#include <stddef.h>
#include <stdint.h>

/*
 * zsv_strtolowercase(): convert to lower case. if built with utf8proc, converts unicode points
 *   on malformed UTF8, prints to stderr
 *
 * @param s     string to convert
 * @param lenp  pointer to length of input string; will be set to length of output string
 *
 * @returns     newly-allocated string; caller must free()
 */
unsigned char *zsv_strtolowercase(const unsigned char *s, size_t *lenp);

/*
 * zsv_strtolowercase_w_err(): convert to lower case. if built with utf8proc, converts unicode points
 *   on malformed UTF8, sets *err to non-zero
 *
 */
unsigned char *zsv_strtolowercase_w_err(const unsigned char *s, size_t *lenp, int *err);

const unsigned char *zsv_strstr(const unsigned char *hay, const unsigned char *needle);

/*
 * zsv_stricmp, zsv_strincmp(): case-insensitive comparison (unicode-compatible if built with utf8proc)
 * zsv_strincmp_ascii: ascii case-insensitive comparison
 *
 * @param   s1     string to convert
 * @param   len1   length of s1
 * @param   s2     string to convert
 * @param   len2   length of s2
 *
 * @returns 0 if the strings are equal, -1 if s1 < s2, else 1
 */
int zsv_stricmp(const unsigned char *s1, const unsigned char *s2);
int zsv_strincmp(const unsigned char *s1, size_t len1, const unsigned char *s2, size_t len2);
int zsv_strincmp_ascii(const unsigned char *s1, size_t len1, const unsigned char *s2, size_t len2);

#define ZSV_STRFOLD_ASCII 1     // every folded code point is ASCII: zsv_strcasestr_folded() may byte-scan
#define ZSV_STRFOLD_EXACT 2     // no code point has a case variant: a byte-exact search gives the same answer
#define ZSV_STRFOLD_MALFORMED 4 // some byte was not valid UTF-8 and is matched byte-wise
/**
 * zsv_strfold(): lowercase s[0, len) into code points for zsv_strcasestr_folded()
 * (Unicode simple case mapping via utf8proc; ASCII-only without it). A byte b that
 * is not valid UTF-8 is stored as -1 - b, so it matches only that same byte where
 * it is likewise not valid UTF-8.
 *
 * @param outlen receives the number of code points (0 on failure)
 * @param flags  receives ZSV_STRFOLD_* bits (0 on failure)
 * @returns      newly-allocated array; caller must free(). NULL on allocation failure
 */
int32_t *zsv_strfold(const unsigned char *s, size_t len, size_t *outlen, unsigned *flags);

/**
 * zsv_strcasestr_folded(): case-insensitive substring test against a needle from zsv_strfold().
 * The haystack is folded on the fly by the same mapping; nothing is allocated.
 *
 * @param ascii  non-zero iff zsv_strfold() reported ZSV_STRFOLD_ASCII; selects the byte-scanning kernel
 * @returns      non-zero if hay[0, len) contains the needle (an empty needle is found everywhere).
 *               Cost is O(len * fold_len) in the worst case and O(len) for a typical short needle
 */
int zsv_strcasestr_folded(const unsigned char *hay, size_t len, const int32_t *fold, size_t fold_len, char ascii);

/**
 * zsv_strreplace_lineend(): replace each line end (CRLF, or a CR or LF on its own) with one byte, in place
 *
 * @param s           string to convert
 * @param len         length of input string
 * @param replacement byte to write for each line end; may itself be CR or LF
 * @returns           new length
 */
size_t zsv_strreplace_lineend(unsigned char *s, size_t len, char replacement);

/**
 * Map from string to size_t. An empty map is a NULL pointer. A lookup or an insertion takes time logarithmic in the
 * number of keys, whatever the keys are
 */
struct zsv_strmap;

/**
 * zsv_strmap_find(): look up a key (compared byte for byte)
 *
 * @returns pointer to the value, which the caller may change, or NULL if the map does not have the key
 */
size_t *zsv_strmap_find(struct zsv_strmap *map, const char *key);

/**
 * zsv_strmap_add(): add a copy of a key that the map does not have
 *
 * @returns 0 on success, non-zero if out of memory
 */
int zsv_strmap_add(struct zsv_strmap **map, const char *key, size_t value);

/**
 * zsv_strmap_delete(): free all entries and set *map to NULL
 */
void zsv_strmap_delete(struct zsv_strmap **map);

#define ZSV_STRWHITE_FLAG_NO_EMBEDDED_NEWLINE 1
/**
 * zsv_strwhite(): convert consecutive white to single space
 *
 * @param s     string to convert
 * @param len   length of input string
 * @param flags bitfield of any of the following flags:
 *                ZSV_STRWHITE_FLAG_NO_EMBEDDED_NEWLINE
 */
size_t zsv_strwhite(unsigned char *s, size_t len, unsigned int flags);

/**
 * Force a string to conform to UTF8 encoding. Replaces any non-conforming utf8
 * with the specified char, or removes from the string (and shortens the string)
 * if replace = 0
 * @param  s        input string. invalid UTF8 bytes will be overwritten
 * @param  n        length (in bytes) of input
 * @param  replace  the character to replace any malformed UTF8 bytes with, or 0
 *                  to remove and shorten the result
 * @param  callback optional callback invoked upon scanning malformed UTF8
 * @param  ctx      context pointer passed to callback
 * @return          length of the valid string
 */
ZSV_EXPORT
size_t zsv_strencode(unsigned char *s, size_t n, unsigned char replace,
                     int (*malformed_handler)(void *, const unsigned char *s, size_t n, size_t offset),
                     void *handler_ctx);

size_t zsv_strip_trailing_zeros(const char *s, size_t len);

/**
 * Trim trailing whitespace
 * Returns the input string and new length
 */
const unsigned char *zsv_strtrim_right(const char unsigned *restrict s, size_t *lenp);

/**
 * Trim leading whitespace
 * Returns the pointer to the new string start and new length
 */
const unsigned char *zsv_strtrim_left(const char unsigned *restrict s, size_t *lenp);

/**
 * Trim leading and trailing whitespace
  Returns the pointer to the new string start and new length
 */
const unsigned char *zsv_strtrim(const char unsigned *restrict s, size_t *lenp);

/**
 * zsv_strunescape_backslash(): in place, replace each two-byte escape \t, \n
 * and \r with a TAB, LF or CR. Any other backslash stays as it is
 *
 * @param s     string to convert
 * @param len   length of input string
 * @return      new length of s
 */
size_t zsv_strunescape_backslash(unsigned char *s, size_t len);

/**
 * Get the next UTF8 codepoint in a string
 * Return: length of next character (in bytes), or 0 on error or end of string
 */
size_t zsv_strnext(const unsigned char *s, size_t len, int32_t *codepoint);

/**
 * Get the last UTF8 codepoint in a string
 * Return: length of last character (in bytes), or 0 on error or end of string. A string
 * that ends in bytes that are not UTF8 is an error
 */
size_t zsv_strlast(const unsigned char *s, size_t len, int32_t *codepoint);

/**
 *  Check if the next char is a plus or minus. If so, return its length, else return 0
 */
size_t zsv_strnext_is_sign(const unsigned char *s, size_t len);

/**
 *  Check if the next char is a currency char. If so, return its length, else return 0
 */
size_t zsv_strnext_is_currency(const unsigned char *s, size_t len);

/*
 * Convert a string to a double. must convert entire string, else returns error
 * @param s     string to convert
 * @param d     pointer to converted value, on success
 *
 * @returns     0 on success, non-zero on error
 */
int zsv_strtod_exact(const char *s, double *d);

/*
 * `zsv_get_cell_trimmed` is equivalent to `zsv_get_cell`, except that it
 * @param s     string to convert
 * @param len   length of input string
 * returns a value with leading and trailing whitespace removed
 */
#include <zsv.h>
struct zsv_cell zsv_get_cell_trimmed(zsv_parser parser, size_t index);

#endif
