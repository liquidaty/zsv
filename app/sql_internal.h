#ifndef SQL_INTERNAL_H
#define SQL_INTERNAL_H

#include <stdlib.h>
#include <string.h>
#include "external/sqlite3/sqlite3.h"
#include "external/sqlite3/sqlite3_csv_vtab-mem.h"
#include <zsv/utils/prop.h>
#include <zsv/utils/string.h>

extern sqlite3_module CsvModule;

struct zsv_sqlite3_csv_file {
  struct zsv_sqlite3_csv_file *next;
  char *path;
  unsigned char added : 1;
  unsigned char _ : 7;
};

struct zsv_sqlite3_db {
  sqlite3 *db;
  int table_count;
  char *err_msg;
  struct zsv_sqlite3_csv_file *csv_files;
  int rc;
  unsigned char dedupe_cols : 1;      // auto-rename duplicate input column names (a, a_2, ...)
  unsigned char warn_dupe_rename : 1; // note each such rename on stderr (off for curses UIs)
  unsigned char csv_cache : 1;        // see struct zsv_sqlite3_dbopts
  unsigned char in_memory : 1;        // see struct zsv_sqlite3_dbopts
};

#include "../include/zsv/utils/sql.h"

struct zsv_sqlite3_db *zsv_sqlite3_db_new(struct zsv_sqlite3_dbopts *dbopts);
void zsv_sqlite3_db_delete(struct zsv_sqlite3_db *zdb);

/**
 * @param opts: if non-null, opts and custom_prop_handler will be saved for use by the sqlite3 csvModule
 *              and the saved entry will be removed by zsv_sqlite3_db_delete()
 *              if NULL, csvModule will rely on any previously saved opts/custom_prop_handler
 */
int zsv_sqlite3_add_csv(struct zsv_sqlite3_db *zdb, const char *csv_filename, struct zsv_opts *opts,
                        struct zsv_prop_handler *custom_prop_handler);

/**
 * zsv_sqlite3_add_csv_no_dq is the same as zsv_sqlite3_add_csv() but also disables double-quoted
 * values from being interpreted as literals by executing the below:
 *   sqlite3_db_config(db, SQLITE_DBCONFIG_DQS_DML, 0, (void*)0);
 */
int zsv_sqlite3_add_csv_no_dq(struct zsv_sqlite3_db *zdb, const char *csv_filename, struct zsv_opts *opts,
                              struct zsv_prop_handler *custom_prop_handler);

/**
 * A csv table that a struct zsv_sqlite3_dbopts with csv_cache set creates can answer a scan that a join or a
 * correlated subquery repeats with `column = value` constraints from an indexed copy of its rows, instead of
 * reading the file again. The functions below are defined in external/sqlite3/sqlite3_csv_vtab-zsv.c
 */

/**
 * Allow or forbid such lookups in the statements prepared from now on, for every such table of `db`.
 * They are forbidden until the first call that allows them. Without them a statement has the plan, and
 * every scan reads the file, as with a table created without csv_cache
 */
void zsv_csv_cache_lookups(sqlite3 *db, int allow);

/**
 * Append to `out` the cursor number of each virtual table scan of `stmt`, in the order the
 * statement's program starts them
 */
void zsv_csv_cache_scan_order(sqlite3_stmt *stmt, sqlite3_str *out);

/**
 * Find the `data` of a `from data` in `sql`, which starts with "select ". Of several, choose the first that reads
 * " from data" and is followed by a space or by only whitespace up to the end, or else the first.
 * Returns NULL if there is none
 */
const char *zsv_sql_find_from_data(const char *sql);

/**
 * Set the memory, in bytes, that the lookups of all such tables of the process may use together: the rows of
 * earlier lookups, kept for later scans with the same values, and the copies themselves for a table created
 * with in_memory. It is 0 until set. Not safe to call while another thread runs a statement
 */
void zsv_csv_cache_set_memory(sqlite3_int64 nByte);

/**
 * For test builds: take the test points that `points` names by letter (listed at the function's definition)
 * in every csv table of the process. `points` must stay valid
 */
void zsv_csv_cache_test(const char *points);

#endif
