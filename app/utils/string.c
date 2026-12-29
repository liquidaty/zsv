/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdlib.h>
#include <stdio.h>

#include <sglib.h>

#include <zsv/utils/compiler.h>
#include <zsv/utils/utf8.h>
#include <zsv/utils/string.h>

#ifdef ZSV_UTILS_STRING_STANDALONE
#include "../../src/zsv_strencode.c"
#endif

#ifndef NO_UTF8PROC
#include <utf8proc.h>

static utf8proc_int32_t utf8proc_tolower1(utf8proc_int32_t codepoint, void *data) {
  (void)data;
  return utf8proc_tolower(codepoint);
}

static unsigned char *utf8proc_tolower_str(const unsigned char *str, size_t *len) {
  // note: for some unknown reason, this func intermittently can fail on win (compiled w mingw64) when called in a tight
  // loop may be related to realloc()
  utf8proc_uint8_t *output;
  utf8proc_option_t options = {0};
  /* options = UTF8PROC_COMPOSE | UTF8PROC_COMPAT
  | UTF8PROC_CASEFOLD | UTF8PROC_IGNORE | UTF8PROC_STRIPMARK | UTF8PROC_STRIPCC | UTF8PROC_STRIPNA;
  */
  // utf8proc_map_custom allocates new mem
  options = UTF8PROC_STRIPNA;
  *len = (size_t)utf8proc_map_custom((const utf8proc_uint8_t *)str, (utf8proc_ssize_t)*len, &output, options,
                                     utf8proc_tolower1, NULL);
  return (unsigned char *)output;
}
#endif // ndef NO_UTF8PROC

// zsv_strtolowercase(): to do: utf8 support
unsigned char *zsv_strtolowercase_w_err(const unsigned char *s, size_t *lenp, int *err) {
  *err = 0;
#ifndef NO_UTF8PROC
  size_t len_orig = *lenp;
  unsigned char *new_s = utf8proc_tolower_str(s, lenp);
  if (!new_s && len_orig) {
    *err = 1;
    unsigned char *tmp_s = malloc(len_orig + 1);
    if (tmp_s) {
      memcpy(tmp_s, s, len_orig);
      tmp_s[len_orig] = '\0';
      *lenp = zsv_strencode(tmp_s, len_orig, '?', NULL, NULL);
      new_s = utf8proc_tolower_str(tmp_s, lenp);
      free(tmp_s);
    }
  }
#else  // ndef NO_UTF8PROC
  unsigned char *new_s = malloc((*lenp + 1) * sizeof(*new_s));
  if (new_s) {
    for (size_t i = 0, j = *lenp; i < j; i++)
      new_s[i] = tolower(s[i]);
    new_s[*lenp] = '\0';
  }
#endif // ndef NO_UTF8PROC
  return new_s;
}

unsigned char *zsv_strtolowercase(const unsigned char *s, size_t *lenp) {
  int err;
  size_t len_orig = *lenp;
  unsigned char *result = zsv_strtolowercase_w_err(s, lenp, &err);
  if (err)
    fprintf(stderr, "Warning: malformed UTF8 '%.*s'\n", (int)len_orig, s);
  return result;
}

// zsv_strstr(): strstr
const unsigned char *zsv_strstr(const unsigned char *hay, const unsigned char *needle) {
  return (const unsigned char *)strstr((const char *)hay, (const char *)needle);
}

/*
 * zsv_stricmp, zsv_strincmp(): case-insensitive comparison
 *
 * @param s1     string to convert
 * @param len1   length of s1
 * @param s2     string to convert
 * @param len2   length of s2
 */
int zsv_stricmp(const unsigned char *s1, const unsigned char *s2) {
  return zsv_strincmp(s1, strlen((const char *)s1), s2, strlen((const char *)s2));
}

int zsv_strincmp_ascii(const unsigned char *s1, size_t len1, const unsigned char *s2, size_t len2) {
  while (len1 && len2) {
    if (!*s1)
      return *s2 == 0 ? 0 : -1;
    if (!*s2)
      return 1;
    int c1 = tolower(*s1);
    int c2 = tolower(*s2);
    if (c1 == c2) {
      s1++, s2++, len1--, len2--;
    } else
      return c1 < c2 ? -1 : 1;
  }
  return len1 > len2 ? 1 : len1 < len2 ? -1 : 0;
}

int zsv_strincmp(const unsigned char *s1, size_t len1, const unsigned char *s2, size_t len2) {
#ifndef NO_UTF8PROC
  unsigned char *lc1 = zsv_strtolowercase(s1, &len1);
  unsigned char *lc2 = zsv_strtolowercase(s2, &len2);
  int result;
  if (VERY_UNLIKELY(!lc1 || !lc2))
    fprintf(stderr, "Out of memory!\n"), result = -2;
  else
    result = strcmp((char *)lc1, (char *)lc2);
  free(lc1);
  free(lc2);
  return result;
#else
  return zsv_strincmp_ascii(s1, len1, s2, len2);
#endif
}

// Decode and lowercase the code point at s[0, len), len >= 1; return bytes consumed (>= 1).
// `ascii` (the needle is ASCII) skips utf8proc: only U+0130 (-> i) and U+212A (-> k) can
// still match, so they are recognized by byte sequence. A byte that starts no valid
// sequence yields -1 - b, which only that same byte can equal.
static inline size_t zsv_fold_next(const unsigned char *s, size_t len, int32_t *cp, char ascii) {
  unsigned char b = s[0];
  if (b < 0x80) {
    *cp = (unsigned)(b - 'A') < 26u ? b | 0x20 : b;
    return 1;
  }
  if (ascii) {
    if (b == 0xC4 && len > 1 && s[1] == 0xB0) {
      *cp = 'i';
      return 2;
    }
    if (b == 0xE2 && len > 2 && s[1] == 0x84 && s[2] == 0xAA) {
      *cp = 'k';
      return 3;
    }
  }
#ifndef NO_UTF8PROC
  else {
    utf8proc_int32_t c;
    utf8proc_ssize_t n = utf8proc_iterate(s, (utf8proc_ssize_t)len, &c);
    if (n > 0) {
      *cp = utf8proc_tolower(c);
      return (size_t)n;
    }
  }
#endif
  *cp = -1 - (int32_t)b;
  return 1;
}

int32_t *zsv_strfold(const unsigned char *s, size_t len, size_t *outlen, unsigned *flags) {
  *outlen = 0;
  *flags = 0;
  if (len > SIZE_MAX / sizeof(int32_t))
    return NULL;
  int32_t *fold = malloc((len ? len : 1) * sizeof(*fold)); // at most one code point per byte
  if (!fold)
    return NULL;
  size_t n = 0;
  unsigned f = ZSV_STRFOLD_ASCII | ZSV_STRFOLD_EXACT;
  for (size_t i = 0; i < len; n++) {
    i += zsv_fold_next(s + i, len - i, &fold[n], 0);
    if (fold[n] < 0)
      f = ZSV_STRFOLD_MALFORMED;
    else if (fold[n] >= 0x80)
      f &= ~(unsigned)(ZSV_STRFOLD_ASCII | ZSV_STRFOLD_EXACT);
    else if ((unsigned)(fold[n] - 'a') < 26u)
      f &= ~(unsigned)ZSV_STRFOLD_EXACT;
  }
  *outlen = n;
  *flags = f;
  return fold;
}

// Non-zero if the folded haystack starting at hay[i] begins with the whole needle
static inline int zsv_fold_match_at(const unsigned char *hay, size_t len, size_t i, const int32_t *fold, size_t n,
                                    char ascii) {
  int32_t cp;
  size_t j = 0;
  for (; j < n && i < len; j++) {
    i += zsv_fold_next(hay + i, len - i, &cp, ascii);
    if (cp != fold[j])
      break;
  }
  return j == n;
}

// Offset of the first c in s[from, len), else len
static inline size_t zsv_memchr_pos(const unsigned char *s, size_t from, size_t len, unsigned char c) {
  const unsigned char *p = memchr(s + from, c, len - from);
  return p ? (size_t)(p - s) : len;
}

// ASCII kernel: a match can only start at a byte equal to the first code point, to its
// other-case form, or to the lead byte of U+0130 / U+212A. One forward-only memchr()
// cursor per candidate byte keeps the scan linear in len.
static int zsv_strcasestr_ascii(const unsigned char *hay, size_t len, const int32_t *fold, size_t fold_len) {
  unsigned char cand[3] = {(unsigned char)fold[0]};
  size_t pos[3], nc = 1;
  if ((unsigned)(fold[0] - 'a') < 26u) {
    cand[nc++] = (unsigned char)(fold[0] ^ 0x20);
    if (fold[0] == 'i')
      cand[nc++] = 0xC4;
    else if (fold[0] == 'k')
      cand[nc++] = 0xE2;
  }
  for (size_t k = 0; k < nc; k++)
    pos[k] = zsv_memchr_pos(hay, 0, len, cand[k]);
  for (size_t i = 0; i + fold_len <= len; i++) {
    size_t next = len;
    for (size_t k = 0; k < nc; k++) {
      if (pos[k] < i) // consumed; a cursor at len is exhausted and never refires
        pos[k] = zsv_memchr_pos(hay, i, len, cand[k]);
      if (pos[k] < next)
        next = pos[k];
    }
    if ((i = next) + fold_len > len)
      break;
    if (zsv_fold_match_at(hay, len, i, fold, fold_len, 1))
      return 1;
  }
  return 0;
}

int zsv_strcasestr_folded(const unsigned char *hay, size_t len, const int32_t *fold, size_t fold_len, char ascii) {
  if (!fold_len)
    return 1;
  if (!hay || len < fold_len) // each code point is >= 1 byte, so fewer bytes than fold_len cannot match
    return 0;
  if (ascii)
    return zsv_strcasestr_ascii(hay, len, fold, fold_len);
  for (size_t i = 0; i + fold_len <= len; i++)
    if (zsv_fold_match_at(hay, len, i, fold, fold_len, 0))
      return 1;
  return 0;
}

// Unicode White_Space: categories Zs, Zl, Zp plus the Cc controls TAB, LF, VT, FF, CR and NEL.
// In ASCII, Zs is only SPACE and Zl/Zp are empty, so ASCII skips the category lookup
__attribute__((always_inline)) static inline int zsv_codepoint_is_trim_space(utf8proc_int32_t codepoint) {
  if (codepoint < 0x80)
    return codepoint == ' ' || (codepoint >= 0x09 && codepoint <= 0x0D);
  if (codepoint == 0x85)
    return 1;
  utf8proc_category_t category = utf8proc_category(codepoint);
  return category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL || category == UTF8PROC_CATEGORY_ZP;
}

__attribute__((always_inline)) static inline const unsigned char *zsv_strtrim_left_inline(
  const char unsigned *restrict s, size_t *lenp) {
  utf8proc_ssize_t bytes_read;
  utf8proc_int32_t codepoint = 0;
  size_t len = *lenp;

  // trim front
  while ((bytes_read = zsv_strnext(s, len, &codepoint)) > 0 && zsv_codepoint_is_trim_space(codepoint)) {
    s += bytes_read;
    len -= bytes_read;
  }
  *lenp = len;
  return s;
}

__attribute__((always_inline)) static inline const unsigned char *zsv_strtrim_right_inline(
  const char unsigned *restrict s, size_t *lenp) {
  utf8proc_ssize_t bytes_read;
  utf8proc_int32_t codepoint = 0;
  size_t len = *lenp;

  // trim back
  while ((bytes_read = zsv_strlast(s, len, (int32_t *)&codepoint)) > 0 && zsv_codepoint_is_trim_space(codepoint)) {
    len -= bytes_read;
  }
  *lenp = len;
  return s;
}

const unsigned char *zsv_strtrim_right(const char unsigned *restrict s, size_t *lenp) {
  return zsv_strtrim_right_inline(s, lenp);
}

const unsigned char *zsv_strtrim_left(const char unsigned *restrict s, size_t *lenp) {
  return zsv_strtrim_left_inline(s, lenp);
}

const unsigned char *zsv_strtrim(const char unsigned *restrict s, size_t *lenp) {
  s = zsv_strtrim_left_inline(s, lenp);
  return zsv_strtrim_right_inline(s, lenp);
}

size_t zsv_strnext(const unsigned char *s, size_t len, int32_t *codepoint) {
  // ASCII, as utf8proc_iterate() decodes it, without the call: zsv_strtrim() reads a cell's first and last characters
  if (LIKELY(len && *s < 0x80)) {
    *codepoint = *s;
    return 1;
  }
  utf8proc_ssize_t bytes_read = utf8proc_iterate(s, len, (utf8proc_int32_t *)codepoint);
  if (bytes_read < 1)
    return 0;
  return (size_t)bytes_read;
}

/**
 * Return the 1-based position of the last byte
 */
__attribute__((always_inline)) static inline size_t zsv_strlast_position(const unsigned char *s, size_t len) {
  // from the end, search backwards for the first byte that begins with 0 or 11
  while (len && !(s[len - 1] < 128 || s[len - 1] >= 192))
    len--;
  return len;
}

size_t zsv_strlast(const unsigned char *s, size_t len, int32_t *codepoint) {
  // ASCII first, and before any call: zsv_strtrim() reads the last character of each cell
  if (LIKELY(len && s[len - 1] < 0x80)) {
    *codepoint = s[len - 1];
    return 1;
  }
  size_t position = zsv_strlast_position(s, len);
  if (position) {
    position--;
    size_t n = zsv_strnext(s + position, len - position, codepoint);
    if (position + n == len) // else the bytes after this character are not UTF-8
      return n;
  }
  return 0;
}

/**
 *  Check if the next char is a currency char. If so, return its length, else return 0
 */
size_t zsv_strnext_is_currency(const unsigned char *s, size_t len) {
  utf8proc_int32_t codepoint;
  utf8proc_ssize_t bytes_read = utf8proc_iterate(s, len, &codepoint);
  if (VERY_LIKELY(bytes_read > 0)) {
    utf8proc_category_t category = utf8proc_category(codepoint);
    if (category == UTF8PROC_CATEGORY_SC)
      return (size_t)bytes_read;
  }
  return 0;
}

/**
 *  Check if the next char is a plus or minus. If so, return its length, else return 0
 */
size_t zsv_strnext_is_sign(const unsigned char *s, size_t len) {
  if (len && *s == '+')
    return 1;

  utf8proc_int32_t codepoint;
  utf8proc_ssize_t bytes_read = utf8proc_iterate(s, len, &codepoint);
  if (VERY_LIKELY(bytes_read > 0)) {
    utf8proc_category_t category = utf8proc_category(codepoint);
    if (category == UTF8PROC_CATEGORY_PD)
      return (size_t)bytes_read;
  }
  return 0;
}

typedef struct zsv_strmap {
  struct zsv_strmap *left;
  struct zsv_strmap *right;
  const char *key; // in a map: a copy, stored after this struct
  size_t value;
  unsigned char color;
} zsv_strmap;

#define ZSV_STRMAP_CMP(x, y) strcmp((x)->key, (y)->key)
SGLIB_DEFINE_RBTREE_PROTOTYPES(zsv_strmap, left, right, color, ZSV_STRMAP_CMP);
SGLIB_DEFINE_RBTREE_FUNCTIONS(zsv_strmap, left, right, color, ZSV_STRMAP_CMP);

size_t *zsv_strmap_find(struct zsv_strmap *map, const char *key) {
  struct zsv_strmap node = {.key = key};
  struct zsv_strmap *found = sglib_zsv_strmap_find_member(map, &node);
  return found ? &found->value : NULL;
}

int zsv_strmap_add(struct zsv_strmap **map, const char *key, size_t value) {
  size_t size = strlen(key) + 1;
  struct zsv_strmap *node = calloc(1, sizeof(*node) + size);
  if (!node)
    return 1;
  node->key = memcpy(node + 1, key, size);
  node->value = value;
  sglib_zsv_strmap_add(map, node);
  return 0;
}

void zsv_strmap_delete(struct zsv_strmap **map) {
  struct sglib_zsv_strmap_iterator it;
  for (struct zsv_strmap *node = sglib_zsv_strmap_it_init(&it, *map); node; node = sglib_zsv_strmap_it_next(&it))
    free(node);
  *map = NULL;
}

size_t zsv_strreplace_lineend(unsigned char *s, size_t len, char replacement) {
  size_t i = 0;
  while (i < len && s[i] != '\r' && s[i] != '\n')
    i++;
  size_t new_len = i;
  for (; i < len; i++) {
    unsigned char c = s[i];
    if (c == '\r' || c == '\n') {
      if (c == '\r' && i + 1 < len && s[i + 1] == '\n')
        i++;
      c = (unsigned char)replacement;
    }
    s[new_len++] = c;
  }
  return new_len;
}

/**
 * zsv_strwhite(): convert consecutive white to single space
 *
 * @param s     string to convert
 * @param len   length of input string
 * @param flags bitfield of ZSV_STRWHITE_FLAG_XXX values
 */
size_t zsv_strwhite(unsigned char *s, size_t len, unsigned int flags) {
  int this_is_space, last_was_space = 0;
  size_t new_len = 0;
  char replacement = ' ';
  int clen;

  for (size_t i = 0; i < len; i += clen) {
#ifndef NO_UTF8PROC
    clen = ZSV_UTF8_CHARLEN(s[i]);
    this_is_space = 0;
    if (UNLIKELY(clen < 1 || i + clen > len)) { // bad UTF8. replace w '?'
      clen = 1;
      s[i] = '?';
    } else if (UNLIKELY(clen > 1)) { // multi-byte UTF8
      utf8proc_int32_t codepoint;
      utf8proc_ssize_t bytes_read = utf8proc_iterate(s + i, clen, &codepoint);
      if (UNLIKELY(bytes_read < 1)) { // error! but this could only happen if ZSV_UTF8_CHARLEN was wrong
        clen = 1;
        s[i] = '?';
      } else {
        utf8proc_category_t category = utf8proc_category(codepoint);
        switch (category) {        // Unicode space categories
        case UTF8PROC_CATEGORY_ZL: // line separator
        case UTF8PROC_CATEGORY_ZP: // paragraph separator
          this_is_space = 1;
          s[i] = (flags & ZSV_STRWHITE_FLAG_NO_EMBEDDED_NEWLINE ? ' ' : '\n');
          break;
        case UTF8PROC_CATEGORY_ZS: // regular space
          this_is_space = 1;
          s[i] = ' ';
          break;
        default:
          break;
        }
      }
    } else { // regular ascii, clen == 1
      this_is_space = isspace(s[i]);
    }
#else  // no UTF8PROC, assume clen = 1
    {
      clen = 1;
      this_is_space = isspace(s[i]);
    }
#endif // ndef NO_UTF8PROC

    if (this_is_space) {
      if (UNLIKELY((s[i] == '\n' || s[i] == '\r')) && !(flags & ZSV_STRWHITE_FLAG_NO_EMBEDDED_NEWLINE))
        replacement = '\n';
      else if (!last_was_space)
        replacement = ' ';
      last_was_space = 1;
    } else {
      // current position is not a space
      if (last_was_space)
        s[new_len++] = replacement;
      for (int j = 0; j < clen; j++)
        s[new_len++] = s[i + j];
      last_was_space = 0;
    }
  }
  return new_len;
}

size_t zsv_strip_trailing_zeros(const char *s, size_t len) {
  if (len && memchr(s, '.', len)) {
    while (len && s[len - 1] == '0')
      len--;
    if (len && s[len - 1] == '.')
      len--;
  }
  return len;
}

/**
 * zsv_strunescape_backslash(): in place, replace each two-byte escape \t, \n
 * and \r with a TAB, LF or CR. Any other backslash stays as it is
 *
 * @param s     string to convert
 * @param len   length of input string
 * @return      new length of s
 */
size_t zsv_strunescape_backslash(unsigned char *s, size_t len) {
  if (len == 0 || !memchr(s, '\\', len - 1))
    return len;
  size_t j = 0;
  for (size_t i = 0; i < len; i++, j++) {
    if (UNLIKELY(s[i] == '\\' && i + 1 < len && memchr("tnr", s[i + 1], 3))) {
      ++i;
      s[j] = s[i] == 't' ? '\t' : s[i] == 'n' ? '\n' : '\r';
    } else
      s[j] = s[i];
  }
  return j;
}

// zsv_strtod_exact(const char *s): return error; if 0, set value of *d
int zsv_strtod_exact(const char *s, double *d) {
  if (!*s)
    return 1;
  char *end;
  *d = strtod(s, &end);
  if (*end)
    return 1;
  return 0;
}

#ifndef ZSV_STRING_LIB_ONLY
struct zsv_cell zsv_get_cell_trimmed(zsv_parser parser, size_t ix) {
  struct zsv_cell c = zsv_get_cell(parser, ix);
  c.str = (unsigned char *)zsv_strtrim(c.str, &c.len);
  return c;
}
#endif
