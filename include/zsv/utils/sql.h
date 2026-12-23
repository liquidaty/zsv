#ifndef ZSV_UTILS_SQL_H
#define ZSV_UTILS_SQL_H

typedef struct zsv_sqlite3_db *zsv_sqlite3_db_t;

struct zsv_sqlite3_dbopts {
  unsigned char in_memory : 1;
  unsigned char dedupe_cols : 1;      // auto-rename duplicate input column names (a, a_2, ...)
  unsigned char warn_dupe_rename : 1; // note each such rename on stderr (off for curses UIs)
  // let a scan that a join repeats with column = value constraints read an indexed copy of the table's
  // rows, kept in temporary disk space (or in memory, with in_memory), once zsv_csv_cache_lookups() allows it; a
  // repeated scan that has no such constraint is reported on stderr once it has read 1 GiB again
  unsigned char csv_cache : 1;
  unsigned char _ : 4;
};

#endif
