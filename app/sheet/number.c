// Numeric cell values: see number.h

#include "number.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zsv.h>
#include <zsv/utils/string.h>

// Most characters of a number's digits, decimal point and exponent: more than the 309 digits of
// the largest double
#define ZSVSHEET_NUMBER_MAX_LEN 400

#define ZSVSHEET_NUMBER_SMALL 1e-3 // nearer 0 than this: scientific notation
#define ZSVSHEET_NUMBER_LARGE 1e15 // from here on, a double does not hold every digit

#define ZSVSHEET_NBSP "\xc2\xa0"            // U+00A0
#define ZSVSHEET_NARROW_NBSP "\xe2\x80\xaf" // U+202F
#define ZSVSHEET_RIGHT_QUOTE "\xe2\x80\x99" // U+2019
#define ZSVSHEET_EURO "\xe2\x82\xac"        // U+20AC
#define ZSVSHEET_NBSP_WINDOWS_ANSI "\xa0"   // what a Windows locale may return for U+00A0

// Bytes of text at s, or 0 if it is not there
static size_t number_text_at(const unsigned char *s, const unsigned char *end, const char *text) {
  const size_t len = strlen(text);
  return (size_t)(end - s) >= len && !memcmp(s, text, len) ? len : 0;
}

// Bytes of the thousands separator at s, or 0 if there is none
static size_t number_group_at(char group, const unsigned char *s, const unsigned char *end) {
  size_t n = 0;
  if (s < end && *s == (unsigned char)group)
    return 1;
  if (group == ' ' && !(n = number_text_at(s, end, ZSVSHEET_NBSP)))
    n = number_text_at(s, end, ZSVSHEET_NARROW_NBSP);
  else if (group == '\'')
    n = number_text_at(s, end, ZSVSHEET_RIGHT_QUOTE);
  return n;
}

static int number_is_digit(const unsigned char *s, const unsigned char *end) {
  return s < end && *s >= '0' && *s <= '9';
}

static const unsigned char *number_skip_spaces(const unsigned char *s, const unsigned char *end) {
  while (s < end && *s == ' ')
    s++;
  return s;
}

void zsvsheet_number_format_set(struct zsvsheet_number_format *f, const char *decimal_point,
                                const char *thousands_sep) {
  f->decimal = decimal_point && *decimal_point == ',' ? ',' : '.';
  f->group = f->decimal == ',' ? '.' : ',';
  if (!thousands_sep)
    return;
  if (!strcmp(thousands_sep, " ") || !strcmp(thousands_sep, ZSVSHEET_NBSP) ||
      !strcmp(thousands_sep, ZSVSHEET_NARROW_NBSP) || !strcmp(thousands_sep, ZSVSHEET_NBSP_WINDOWS_ANSI))
    f->group = ' ';
  else if (!strcmp(thousands_sep, "'") || !strcmp(thousands_sep, ZSVSHEET_RIGHT_QUOTE))
    f->group = '\'';
}

int zsvsheet_number_parse(const struct zsvsheet_number_format *f, const unsigned char *s, size_t len, double *d) {
  const unsigned char *end = s + len;
  char plain[ZSVSHEET_NUMBER_MAX_LEN + 1]; // the number as strtod() reads it
  size_t n = 0, skip;
  char sign = 0, percent = 0, currency = 0;

  s = number_skip_spaces(s, end);
  const char paren = s < end && *s == '(';
  s += paren;
  for (;; s += skip) { // a sign, and a percent or currency symbol, in any order
    s = number_skip_spaces(s, end);
    if (s == end)
      return 0;
    skip = 1;
    if (*s == '+' || *s == '-') {
      if (sign || paren)
        return 0;
      sign = (char)*s;
    } else if (*s == '%' || *s == '$' || (skip = number_text_at(s, end, ZSVSHEET_EURO))) {
      if (percent || currency)
        return 0;
      if (*s == '%')
        percent = 1;
      else
        currency = 1;
    } else
      break;
  }

  // the integer part: its groups of digits
  char nonzero = 0;
  for (size_t group_digits = 0, groups = 0;;) {
    if (number_is_digit(s, end)) {
      if (n == ZSVSHEET_NUMBER_MAX_LEN)
        return 0;
      nonzero |= *s != '0';
      plain[n++] = (char)*s++;
      group_digits++;
      continue;
    }
    if (groups && group_digits < 3)
      return 0;
    skip = number_group_at(f->group, s, end);
    if (!skip || !number_is_digit(s + skip, end))
      break;
    if (!nonzero)
      return 0;
    s += skip;
    groups++;
    group_digits = 0;
  }
  if (s < end && *s == (unsigned char)f->decimal) {
    s++;
    if (n == ZSVSHEET_NUMBER_MAX_LEN)
      return 0;
    plain[n++] = '.';
    while (number_is_digit(s, end)) {
      if (n == ZSVSHEET_NUMBER_MAX_LEN)
        return 0;
      plain[n++] = (char)*s++;
    }
  }
  if (s < end && (*s == 'e' || *s == 'E')) {
    const unsigned char *exponent = s + 1;
    if (exponent < end && (*exponent == '+' || *exponent == '-'))
      exponent++;
    while (number_is_digit(exponent, end))
      exponent++;
    if ((size_t)(exponent - s) > ZSVSHEET_NUMBER_MAX_LEN - n)
      return 0;
    memcpy(plain + n, s, (size_t)(exponent - s));
    n += (size_t)(exponent - s);
    s = exponent;
  }
  plain[n] = '\0';

  s = number_skip_spaces(s, end);
  if (!percent && !currency) {
    if (s < end && *s == '%') {
      percent = 1;
      s++;
    } else
      s += number_text_at(s, end, ZSVSHEET_EURO);
    s = number_skip_spaces(s, end);
  }
  if (paren) {
    if (s == end || *s != ')')
      return 0;
    s = number_skip_spaces(s + 1, end);
  }

  // the conversion refuses a number without digits, or with an exponent without any
  double value;
  if (s != end || zsv_strtod_exact(plain, &value) || !isfinite(value))
    return 0;
  if (percent)
    value /= 100;
  *d = paren || sign == '-' ? -value : value;
  return 1;
}

void zsvsheet_number_print(const struct zsvsheet_number_format *f, char buf[ZSVSHEET_NUMBER_TEXT_SIZE], double d) {
  const double size = fabs(d);
  if (d == 0)
    d = 0; // no "-0"
  if (size > 0 && size < ZSVSHEET_NUMBER_SMALL)
    snprintf(buf, ZSVSHEET_NUMBER_TEXT_SIZE, "%.2E", d);
  else if (!(size < ZSVSHEET_NUMBER_LARGE))
    snprintf(buf, ZSVSHEET_NUMBER_TEXT_SIZE, "%.6G", d);
  else {
    size_t len = (size_t)snprintf(buf, ZSVSHEET_NUMBER_TEXT_SIZE, "%.5f", d);
    while (buf[len - 1] == '0')
      len--;
    if (buf[len - 1] == '.')
      len--;
    buf[len] = '\0';
  }
  char *point = strchr(buf, '.');
  if (point)
    *point = f->decimal;
}
