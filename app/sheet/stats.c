// Statistics of a set of cells: see stats.h

#include "stats.h"

#include <float.h>
#include <math.h>
#include <stdio.h>

void zsvsheet_stats_add(struct zsvsheet_stats *st, const struct zsvsheet_number_format *f, const unsigned char *cell,
                        size_t len) {
  double d;
  if (!len)
    return;
  st->count++;
  if (!zsvsheet_number_parse(f, cell, len, &d))
    return;
  if (!st->numeric++)
    st->min = st->max = d;
  else if (d < st->min)
    st->min = d;
  else if (d > st->max)
    st->max = d;
  const double sum = st->sum + d;
  st->sum_error += fabs(st->sum) >= fabs(d) ? (st->sum - sum) + d : (d - sum) + st->sum;
  st->sum = sum;
  st->sum_abs += fabs(d);
}

double zsvsheet_stats_sum(const struct zsvsheet_stats *st) {
  if (!isfinite(st->sum)) // sum_error is then not a number
    return st->sum;
  const double sum = st->sum + st->sum_error;
  // decimals such as 0.1 are not exact in binary, so 0.1 + 0.2 - 0.3 leaves about 3E-17: a sum
  // that small beside its parts is 0
  return fabs(sum) < 1e-3 && fabs(sum) <= DBL_EPSILON * st->sum_abs ? 0 : sum;
}

void zsvsheet_stats_text(const struct zsvsheet_stats *st, const struct zsvsheet_number_format *f,
                         char buf[ZSVSHEET_STATS_TEXT_SIZE]) {
  if (!st->numeric) {
    snprintf(buf, ZSVSHEET_STATS_TEXT_SIZE, "count: %zu", st->count);
    return;
  }
  const double total = zsvsheet_stats_sum(st);
  char avg[ZSVSHEET_NUMBER_TEXT_SIZE], sum[ZSVSHEET_NUMBER_TEXT_SIZE], min[ZSVSHEET_NUMBER_TEXT_SIZE],
    max[ZSVSHEET_NUMBER_TEXT_SIZE];
  zsvsheet_number_print(f, avg, total / (double)st->numeric);
  zsvsheet_number_print(f, sum, total);
  zsvsheet_number_print(f, min, st->min);
  zsvsheet_number_print(f, max, st->max);
  snprintf(buf, ZSVSHEET_STATS_TEXT_SIZE, "count: %zu avg: %s sum: %s min: %s max: %s", st->count, avg, sum, min, max);
}
