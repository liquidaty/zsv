#ifndef ZSVSHEET_STATS_H
#define ZSVSHEET_STATS_H

#include "number.h"

// Statistics of a set of cells. A zeroed struct is an empty set
struct zsvsheet_stats {
  size_t count;     // cells that are not blank
  size_t numeric;   // cells with a numeric value, which the members below describe
  double sum;       // running sum
  double sum_error; // what rounding has cost sum so far (Neumaier summation)
  double sum_abs;   // sum of the absolute values
  double min;
  double max;
};

void zsvsheet_stats_add(struct zsvsheet_stats *st, const struct zsvsheet_number_format *f, const unsigned char *cell,
                        size_t len);

double zsvsheet_stats_sum(const struct zsvsheet_stats *st);

// Longest text zsvsheet_stats_text() writes, terminator included
#define ZSVSHEET_STATS_TEXT_SIZE (64 + 4 * ZSVSHEET_NUMBER_TEXT_SIZE)

// "count: 3 avg: 2 sum: 6 min: 1 max: 3"; only the count if no cell is numeric. As in Excel, avg
// is the average of the numeric cells
void zsvsheet_stats_text(const struct zsvsheet_stats *st, const struct zsvsheet_number_format *f,
                         char buf[ZSVSHEET_STATS_TEXT_SIZE]);

#endif
