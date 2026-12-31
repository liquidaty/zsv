#ifndef ZSVSHEET_NUMBER_H
#define ZSVSHEET_NUMBER_H

#include <stddef.h>

// The characters a locale writes numbers with
struct zsvsheet_number_format {
  char decimal; // '.' or ','
  char group;   // ',', '.', '\'' (also U+2019) or ' ' (also U+00A0 and U+202F)
};

// Set *f from a locale's decimal point and thousands separator (as localeconv() returns them).
// A locale without a usable separator, such as "C", gets the usual partner of its decimal point
void zsvsheet_number_format_set(struct zsvsheet_number_format *f, const char *decimal_point, const char *thousands_sep);

// Whether the whole of s is a numeric value: returns 1 and sets *d, or returns 0. Reads what
// Excel reads as a number when typed into a cell, dates, times and fractions excepted:
//   1234.5  .5  5.  +5  - 5  (5)  1,234.56  1.5E-3  12%  %12  $5  -$5  $-5  €5  5€
// with spaces around it. A thousands separator needs a number other than 0 before it and at
// least three digits after it. LC_NUMERIC must be "C"
int zsvsheet_number_parse(const struct zsvsheet_number_format *f, const unsigned char *s, size_t len, double *d);

// Longest text zsvsheet_number_print() writes, terminator included
#define ZSVSHEET_NUMBER_TEXT_SIZE 32

// Write d with up to 5 decimal places; in scientific notation with 3 significant digits if it is
// nearer 0 than 0.001, or with up to 5 decimal places if it has more digits than a double holds.
// LC_NUMERIC must be "C"
void zsvsheet_number_print(const struct zsvsheet_number_format *f, char buf[ZSVSHEET_NUMBER_TEXT_SIZE], double d);

#endif
