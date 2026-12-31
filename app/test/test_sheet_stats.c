/*
 * Unit test of what a sheet cell's numeric value is, how a number is shown, and the statistics
 * of selected cells (app/sheet/number.c, app/sheet/stats.c)
 */
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../sheet/number.h"
#include "../sheet/stats.h"

static int failed = 0;

static struct zsvsheet_number_format format(const char *decimal_point, const char *thousands_sep) {
  struct zsvsheet_number_format f;
  zsvsheet_number_format_set(&f, decimal_point, thousands_sep);
  return f;
}

// The value is parsed from a heap copy without a terminator, so that a sanitizer sees a read past it
static int parse(const struct zsvsheet_number_format *f, const char *s, double *d) {
  size_t len = strlen(s);
  unsigned char *copy = malloc(len ? len : 1);
  if (!copy)
    exit(1);
  memcpy(copy, s, len);
  int rc = zsvsheet_number_parse(f, copy, len, d);
  free(copy);
  return rc;
}

static void is_number(const struct zsvsheet_number_format *f, const char *s, double expected) {
  double d = -999;
  if (!parse(f, s, &d) || d != expected) {
    fprintf(stderr, "'%s': expected %.17g, got %.17g\n", s, expected, d);
    failed = 1;
  }
}

static void is_text(const struct zsvsheet_number_format *f, const char *s) {
  double d = -999;
  if (parse(f, s, &d) || d != -999) {
    fprintf(stderr, "'%s': expected no numeric value, got %.17g\n", s, d);
    failed = 1;
  }
}

static void prints(const struct zsvsheet_number_format *f, double d, const char *expected) {
  char buf[ZSVSHEET_NUMBER_TEXT_SIZE];
  zsvsheet_number_print(f, buf, d);
  if (strcmp(buf, expected)) {
    fprintf(stderr, "%.17g: expected '%s', got '%s'\n", d, expected, buf);
    failed = 1;
  }
}

static void stats_are(const struct zsvsheet_number_format *f, const char *const *cells, const char *expected) {
  struct zsvsheet_stats st = {0};
  char buf[ZSVSHEET_STATS_TEXT_SIZE];
  for (; *cells; cells++)
    zsvsheet_stats_add(&st, f, (const unsigned char *)*cells, strlen(*cells));
  zsvsheet_stats_text(&st, f, buf);
  if (strcmp(buf, expected)) {
    fprintf(stderr, "expected '%s', got '%s'\n", expected, buf);
    failed = 1;
  }
}
#define STATS_ARE(f, expected, ...) stats_are(f, (const char *const[]){__VA_ARGS__, NULL}, expected)

static void test_parse(void) {
  const struct zsvsheet_number_format us = format(".", ",");
  const struct {
    const char *s;
    double d;
  } numbers[] = {
    {"0", 0},
    {"1234.5", 1234.5},
    {"007", 7},
    {".5", .5},
    {"5.", 5},
    {"+5", 5},
    {"-5", -5},
    {"- 123", -123},
    {"  10  ", 10},
    {"(5)", -5},
    {"( 1,234.56 )", -1234.56},
    {"1,234", 1234},
    {"1,234.56", 1234.56},
    {"1234,123", 1234123},
    {"001,123", 1123},
    {"6,1984", 61984},
    {"1,234,567", 1234567},
    {"1,234E2", 123400},
    {"1e5", 1e5},
    {"1E+05", 1e5},
    {"1.5E-3", .0015},
    {"-1e-400", 0},
    {"12%", .12},
    {"%12", .12},
    {"12 %", .12},
    {"(12%)", -.12},
    {"-12%", -.12},
    {"$5", 5},
    {"-$5", -5},
    {"$-5", -5},
    {"$ 1", 1},
    {"($5)", -5},
    {"\xe2\x82\xac"
     "5",
     5},
    {"5\xe2\x82\xac", 5},
    {"5 \xe2\x82\xac", 5},
    {"9.99999999999999E+307", 9.99999999999999e307},
  };
  const char *texts[] = {
    "",
    " ",
    "abc",
    "1a",
    "a1",
    ".",
    "-",
    "+",
    "$",
    "%",
    "(",
    ")",
    "()",
    "(5",
    "5)",
    "5-",
    "--5",
    "-+5",
    "(-5)",
    "-(5)",
    "1 234",
    "1,23",
    "0,123",
    ",123",
    "1,234,",
    "12,34,567",
    "1.5,000",
    "1,,234",
    "1,23.5",
    "1.2.3",
    "12%%",
    "%%5",
    "$%5",
    "%$5",
    "(5x",
    ".e5",
    "1e%",
    "%12%",
    "5$",
    "$5%",
    "$$5",
    "$5\xe2\x82\xac",
    "1e",
    "1e+",
    "1E5.5",
    "e5",
    "1e400",
    "-1e400",
    "0x10",
    "inf",
    "nan",
    "infinity",
    "TRUE",
    "1/2",
    "2026-12-31",
    "12:30",
    "1\xc2\xa0"
    "234",
    "\xe2\x82",
    "5\xe2\x82",
    "5\t",
  };
  for (size_t i = 0; i < sizeof(numbers) / sizeof(*numbers); i++)
    is_number(&us, numbers[i].s, numbers[i].d);
  for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); i++)
    is_text(&us, texts[i]);

  // the digits a value may have are limited: as many as fit, then one more, at each place that adds one
  char s[512];
  memset(s, '0', sizeof(s));
  s[399] = '1';
  s[400] = '\0';
  is_number(&us, s, 1);
  s[400] = '0', s[401] = '\0';
  is_text(&us, s);
  s[400] = '.';
  is_text(&us, s);
  s[398] = '1', s[399] = '.', s[400] = '\0';
  is_number(&us, s, 1);
  s[400] = '0';
  is_text(&us, s);
  memcpy(s + 398, "1e0", 4);
  is_text(&us, s);
  memcpy(s + 397, "1e0", 4);
  is_number(&us, s, 1);
  // a double's 309 integer digits fit; a value too large for one is text
  memset(s, '9', 310);
  s[308] = '\0';
  is_number(&us, s, 1e308);
  s[308] = '9', s[310] = '\0';
  is_text(&us, s);
}

static void test_locales(void) {
  const struct zsvsheet_number_format c = format(".", ""), none = format(NULL, NULL), de = format(",", "."),
                                      no_group = format(",", ""), fr = format(",", "\xe2\x80\xaf"),
                                      pl = format(",", "\xc2\xa0"), win = format(",", "\xa0"),
                                      ch = format(".", "\xe2\x80\x99");
  is_number(&c, "1,234.56", 1234.56);
  is_number(&none, "1,234.56", 1234.56);
  is_number(&de, "1.234,56", 1234.56);
  is_number(&de, "1.234", 1234);
  is_number(&de, "-1,5E3 %", -15);
  is_text(&de, "1,234.56");
  is_text(&de, "1.5");
  is_number(&no_group, "1.234,56", 1234.56);
  const struct zsvsheet_number_format *spaces[] = {&fr, &pl, &win};
  for (size_t i = 0; i < 3; i++) {
    is_number(spaces[i], "1 234,56", 1234.56);
    is_number(spaces[i],
              "1\xc2\xa0"
              "234,56",
              1234.56);
    is_number(spaces[i],
              "1\xe2\x80\xaf"
              "234\xe2\x80\xaf"
              "567",
              1234567);
    is_number(spaces[i], "1 234 ", 1234);
    is_number(spaces[i], "12 %", .12);
    is_text(spaces[i], "1 23");
    is_text(spaces[i], "1.234,56");
  }
  is_number(&ch, "1'234.56", 1234.56);
  is_number(&ch,
            "1\xe2\x80\x99"
            "234.56",
            1234.56);
  is_text(&ch, "1,234.56");
  prints(&de, 1234.56, "1234,56");
  prints(&de, .000123, "1,23E-04");
  prints(&de, 12, "12");
}

static void test_print(void) {
  const struct zsvsheet_number_format us = format(".", ",");
  prints(&us, 0, "0");
  prints(&us, -0.0, "0");
  prints(&us, 1, "1");
  prints(&us, 100, "100");
  prints(&us, -1.5, "-1.5");
  prints(&us, 1234.56, "1234.56");
  prints(&us, 1.0 / 3, "0.33333");
  prints(&us, 2.0 / 3, "0.66667");
  prints(&us, 1.000001, "1");
  prints(&us, .001, "0.001");
  prints(&us, -.001, "-0.001");
  prints(&us, .0009, "9.00E-04");
  prints(&us, .000123456, "1.23E-04");
  prints(&us, -.000123456, "-1.23E-04");
  prints(&us, 999999999999999, "999999999999999");
  prints(&us, -99999999999999.12345, "-99999999999999.125");
  prints(&us, 1e15, "1E+15");
  prints(&us, -1.234567e20, "-1.23457E+20");
  prints(&us, -DBL_MAX, "-1.79769E+308");
}

static void test_stats(void) {
  const struct zsvsheet_number_format us = format(".", ","), de = format(",", ".");
  STATS_ARE(&us, "count: 0", "", "");
  STATS_ARE(&us, "count: 2", "abc", "", " ");
  STATS_ARE(&us, "count: 3 avg: 15 sum: 30 min: 10 max: 20", "Amount", "10", "", "20");
  STATS_ARE(&us, "count: 3 avg: -2 sum: -6 min: -3 max: -1", "-2", "-3", "-1");
  STATS_ARE(&us, "count: 1 avg: 5 sum: 5 min: 5 max: 5", "5");
  STATS_ARE(&de, "count: 2 avg: 1,25 sum: 2,5 min: 1 max: 1,5", "1", "1,5");
  // rounding neither shows as a sum near 0 nor loses the small parts of a large one
  STATS_ARE(&us, "count: 3 avg: 0 sum: 0 min: -0.3 max: 0.2", "0.1", "0.2", "-0.3");
  STATS_ARE(&us, "count: 3 avg: 0.33333 sum: 1 min: -1E+16 max: 1E+16", "1e16", "1", "-1e16");
  STATS_ARE(&us, "count: 3 avg: 0.33333 sum: 1 min: -1E+16 max: 1E+16", "1", "1e16", "-1e16");
  STATS_ARE(&us, "count: 1 avg: 1.00E-20 sum: 1.00E-20 min: 1.00E-20 max: 1.00E-20", "1e-20");

  // the longest text fits
  struct zsvsheet_stats st = {
    .count = (size_t)-1, .numeric = 1, .sum = -DBL_MAX, .min = -99999999999999.12345, .max = -999999999999999};
  char buf[ZSVSHEET_STATS_TEXT_SIZE];
  zsvsheet_stats_text(&st, &us, buf);
  if (!strstr(buf, "max: -999999999999999")) {
    fprintf(stderr, "cut: %s\n", buf);
    failed = 1;
  }
  // a sum past the largest double is not a number that rounding was subtracted from
  st = (struct zsvsheet_stats){0};
  zsvsheet_stats_add(&st, &us, (const unsigned char *)"9e307", 5);
  zsvsheet_stats_add(&st, &us, (const unsigned char *)"9e307", 5);
  zsvsheet_stats_add(&st, &us, (const unsigned char *)"9e307", 5);
  if (!(zsvsheet_stats_sum(&st) > DBL_MAX)) {
    fprintf(stderr, "expected an infinite sum\n");
    failed = 1;
  }
}

int main(void) {
  test_parse();
  test_locales();
  test_print();
  test_stats();
  return failed;
}
