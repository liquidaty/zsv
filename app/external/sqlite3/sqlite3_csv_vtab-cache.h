#ifndef SQLITE3_CSV_VTAB_CACHE_H
#define SQLITE3_CSV_VTAB_CACHE_H

#include "sqlite3.h"

/**
 * A csv table created with the module parameter `cache=1` can answer a scan that a join or a
 * correlated subquery repeats with `column = value` constraints from an indexed copy of its
 * rows, instead of reading the file again (see sqlite3_csv_vtab-cache.c).
 */

/**
 * Allow or forbid such lookups in the statements prepared from now on, for every table of
 * `db` created with `cache=1`. They are forbidden until the first call that allows them,
 * and a table plans and runs without them exactly as one created without `cache=1`
 */
void zsv_csv_cache_lookups(sqlite3 *db, int allow);

/**
 * Append to `out` the cursor number of each virtual table scan of `stmt`, in the order the
 * statement's program starts them
 */
void zsv_csv_cache_scan_order(sqlite3_stmt *stmt, sqlite3_str *out);

/**
 * Test points: each is passed to the callback that a test build installs with
 * sqlite3_test_control(SQLITE_TESTCTRL_FAULT_INSTALL), which returns nonzero to take it
 */
enum zsv_csv_cache_test {
  zsv_csv_cache_test_eager = 7370, /* build the copy at the first lookup, without waiting for rescans */
  zsv_csv_cache_test_build,        /* the build of the copy fails */
  zsv_csv_cache_test_index,        /* the build of an index fails */
  zsv_csv_cache_test_read,         /* the read of a lookup's next row fails */
  zsv_csv_cache_test_columns       /* a statement prepared after the build uses other columns */
};

#endif
