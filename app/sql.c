/*
 * Copyright (C) 2021 Liquidaty and zsv contributors. All rights reserved.
 *
 * This file is part of zsv/lib, distributed under the MIT license as defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <sys/stat.h>
// #include <sqlite3.h>
#include "external/sqlite3/sqlite3.h"
#include "external/sqlite3/sqlite3_csv_vtab-mem.h"

#define ZSV_COMMAND sql
#include "zsv_command.h"

#include <zsv/utils/writer.h>
#include <zsv/utils/file.h>
#include <zsv/utils/prop.h>
#include <zsv/utils/string.h>
#include <zsv/utils/sql.h>
#include "sql_internal.h"
#include "sql_authorizer.h"

#include <unistd.h> // unlink

// memory that lookups may keep, see zsv_csv_cache_set_memory(): the environment variable that sets it when
// --join-memory does not, and the bytes when neither does, without and with --memory
#define ZSV_SQL_JOIN_MEMORY_ENV "ZSV_JOIN_MEMORY"
#define ZSV_SQL_JOIN_MEMORY_DEFAULT ((sqlite3_int64)64 << 20)
#define ZSV_SQL_JOIN_MEMORY_IN_MEMORY ((sqlite3_int64)1 << 30)

#ifndef STRING_LIST
#define STRING_LIST
struct string_list {
  struct string_list *next;
  char *value;
};
#endif

const char *zsv_sql_usage_msg[] = {
  ZSV_USAGE_PROG " " APPNAME ": run ad hoc sql on a CSV file",
  "          or join multiple CSV files on one or more common column(s)",
  "",
#ifdef NO_STDIN
  "Usage: " ZSV_USAGE_PROG " " APPNAME " <filename> [filename ...] <sql | @file.sql>",
#else
  "Usage: " ZSV_USAGE_PROG " " APPNAME
  " [filename, or - for stdin] [filename ...] <sql | @file.sql | --join-indexes <N,...>>",
#endif
  "  e.g. " ZSV_USAGE_PROG " " APPNAME " file.csv \"select * from data\"",
  "  e.g. " ZSV_USAGE_PROG " " APPNAME " file1.csv file2.csv \"select * from data inner join data2\"",
  "  e.g. " ZSV_USAGE_PROG " " APPNAME " file1.csv file2.csv --join-indexes 1,2",
  "",
  "Loads your CSV file into a table named 'data', then runs your sql, which must be a single",
  "statement that starts with 'select '.",
  "If multiple files are specified, tables will be named data, data2, data3, ...",
  "A join, or a correlated subquery, that reads a file again for each outer row to find the rows with",
  "equal values may copy the columns it uses to temporary disk space, and look the rows up there instead.",
  "",
  "Options:",
  "  --join-indexes <n1...>: specify one or more column names to join multiple files by",
  "                          each n is treated as an index in the first input file that determines a column",
  "                          of the join. For example, if joining two files that, respectively, have columns",
  "                          A,B,C,D and X,B,C,A,Y then `--join-indexes 1,3` will join on columns A and C.",
  "                          An sql statement is optional with this option. If given, the table `data` in it is",
  "                          the joined files. If several files have a column `x` that they are not joined on,",
  "                          its names in `data` are \"x\", \"x:1\", \"x:2\", ... Numbering starts",
  "                          after any `x:<n>` that a file already has",
  "  -b                    : output with BOM",
  "  -C,--max-cols <n>     : change the maximum allowable columns. must be > 0 and < 2000",
  "  -o <filename>         : filename to save output to",
  "  --memory              : use in-memory instead of temporary db (see https://www.sqlite.org/inmemorydb.html).",
  "                          A copy that a join or subquery makes is kept in memory as well",
  "  --join-memory <size>  : memory that joins and subqueries may use, all together, to keep rows they look up",
  "                          again: a number of bytes, or a number followed by K, M or G. With --memory, this",
  "                          includes the copies. A lower limit can make a query slower, and does not change its",
  "                          output. Defaults to environment variable " ZSV_SQL_JOIN_MEMORY_ENV " or, if that is not",
  "                          set, to 64M, or 1G with --memory",
  "  --error-on-duplicate-columns : fail (non-zero exit) if the input has duplicate column names,",
  "                          instead of auto-disambiguating them (a, a_2, a_3, ...). Column-name",
  "                          comparison is case-insensitive",
  "  --rename-duplicate-columns : (default; retained for back-compat) auto-rename duplicate input",
  "                          column names to a, a_2, a_3, ... A one-line summary is printed to stderr",
  NULL,
};

static int zsv_sql_usage(FILE *f) {
  zsv_fprint_usage(f, zsv_sql_usage_msg);
  return f == stderr ? 1 : 0;
}

struct zsv_sql_data {
  FILE *in;
  const char *input_filename;
  struct string_list *more_input_filenames;
  char *sql_dynamic;  // will hold contents of sql file, or the join query built for --join-indexes, if any
  char *join_indexes; // will hold contents of join_indexes arg, prefixed and suffixed with a comma
  struct string_list *join_column_names;
  unsigned char in_memory : 1;
  unsigned char rename_dup_cols : 1;   // back-compat alias for the default (auto-disambiguate); a no-op
  unsigned char error_on_dup_cols : 1; // opt-out: error on duplicate input columns instead of renaming
  unsigned char _ : 5;
};

static void zsv_sql_finalize(struct zsv_sql_data *data) {
  (void)data;
}

static void zsv_sql_cleanup(struct zsv_sql_data *data) {
  if (data->in && data->in != stdin)
    fclose(data->in);
  free(data->sql_dynamic);
  free(data->join_indexes);
  if (data->join_column_names) {
    struct string_list *next;
    for (struct string_list *tmp = data->join_column_names; tmp; tmp = next) {
      next = tmp->next;
      free(tmp->value);
      free(tmp);
    }
  }

  if (data->more_input_filenames) {
    struct string_list *next;
    for (struct string_list *tmp = data->more_input_filenames; tmp; tmp = next) {
      next = tmp->next;
      free(tmp);
    }
  }
  (void)data;
}

static char is_select_sql(const char *s) {
  return strlen(s) > strlen("select ") && !zsv_strincmp((const unsigned char *)"select ", strlen("select "),
                                                        (const unsigned char *)s, strlen("select "));
}

/*
 * The plan of the statement that `eqp` explains, as text: the detail of each row of EXPLAIN QUERY PLAN up to
 * " VIRTUAL TABLE INDEX" (what follows is the csv table's own choice of lookup), then the order in which the
 * statement starts its virtual table scans, which tells apart two loops that the rows describe alike.
 * Returns NULL if the statement does not compile or memory runs out. Free the text with sqlite3_free()
 */
static char *zsv_sql_plan(sqlite3 *db, const char *eqp) {
  sqlite3_stmt *stmt = NULL;
  sqlite3_str *plan = sqlite3_str_new(db);
  int rc = sqlite3_prepare_v2(db, eqp, -1, &stmt, NULL);
  while (rc == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
    const char *detail = (const char *)sqlite3_column_text(stmt, 3);
    const char *cut = detail ? strstr(detail, " VIRTUAL TABLE INDEX") : NULL;
    if (!detail)
      rc = SQLITE_NOMEM;
    else
      sqlite3_str_appendf(plan, "%.*s\n", cut ? (int)(cut - detail) : (int)strlen(detail), detail);
  }
  if (stmt && rc == SQLITE_OK && (rc = sqlite3_reset(stmt)) == SQLITE_OK) // sqlite3_reset: the last step's result
    zsv_csv_cache_scan_order(stmt, plan);
  sqlite3_finalize(stmt);
  char *text = sqlite3_str_finish(plan);
  if (rc != SQLITE_OK) {
    sqlite3_free(text);
    text = NULL;
  }
  return text;
}

/*
 * Allow index lookups on the csv tables (see zsv_csv_cache_lookups()) if `sql` has the same plan with them
 * as without: the same loops, nested in the same order, so that it returns the same rows in the same order.
 * Otherwise, and when either plan cannot be read, the statement runs without lookups
 */
static void zsv_sql_allow_csv_lookups(sqlite3 *db, const char *sql, char verbose) {
  char *eqp = sqlite3_mprintf("EXPLAIN QUERY PLAN %s", sql);
  char *plan = eqp ? zsv_sql_plan(db, eqp) : NULL;
  if (plan) {
    zsv_csv_cache_lookups(db, 1);
    char *lookup_plan = zsv_sql_plan(db, eqp);
    if (!lookup_plan || strcmp(plan, lookup_plan)) {
      zsv_csv_cache_lookups(db, 0);
      if (verbose && lookup_plan)
        fprintf(stderr, "csv lookups off: the query plan differs with them\n");
    }
    sqlite3_free(lookup_plan);
  }
  sqlite3_free(plan);
  sqlite3_free(eqp);
}

/*
 * Set *out to the size that `s`, the value of `name`, gives: digits, then optionally K, M or G for a power of
 * 1024. Returns non-zero, after printing an error, if it is invalid
 */
static int zsv_sql_parse_size(const char *name, const char *s, sqlite3_int64 *out) {
  static const char units[] = "KMG";
  const sqlite3_int64 max = (sqlite3_int64)1 << 50;
  size_t digits = strspn(s, "0123456789");
  const char *unit = s[digits] ? strchr(units, toupper((unsigned char)s[digits])) : NULL;
  int valid = digits > 0 && (!s[digits] || (unit && !s[digits + 1]));
  sqlite3_int64 n = 0;
  for (size_t i = 0; valid && i < digits; i++)
    valid = (n = n * 10 + (s[i] - '0')) <= max;
  for (int i = unit ? (int)(unit - units) + 1 : 0; valid && i > 0; i--)
    valid = (n *= 1024) <= max;
  if (!valid) {
    fprintf(stderr, "Invalid %s value (%s): must be a number of bytes, or a number followed by K, M or G\n", name, s);
    return 1;
  }
  *out = n;
  return 0;
}

/*
 * Create the view `data`, which hides the table of that name, as the select statement `join_sql`. Repeats of a column
 * name x are named x:1, x:2 and so on, starting after any x:n that an input already has: the names that SQLite chooses
 * for repeats differ from run to run after the fourth.
 * Hidden columns give the first file's row number under SQLite's names for it. An input's own column of such a name
 * comes first.
 * Returns non-zero, after printing an error, on failure
 */
static int zsv_sql_create_join_view(sqlite3 *db, const char *join_sql) {
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(db, join_sql, -1, &stmt, NULL);
  if (rc == SQLITE_OK) {
    sqlite3_str *str = sqlite3_str_new(db);
    const int col_count = sqlite3_column_count(stmt);
    sqlite3_str_appendall(str, "create temp view data");
    for (int i = 0; i < col_count; i++) {
      const char *name = sqlite3_column_name(stmt, i);
      size_t len = strlen(name);
      unsigned long repeat = 0, used = 0; // used: the greatest n for which an input has its own column x:n
      for (int j = 0; j < col_count; j++) {
        const char *other = sqlite3_column_name(stmt, j);
        if (!sqlite3_strnicmp(name, other, (int)len)) {
          if (!other[len])
            repeat += j < i;
          else if (other[len] == ':' && strtoul(other + len + 1, NULL, 10) > used)
            used = strtoul(other + len + 1, NULL, 10);
        }
      }
      sqlite3_str_appendf(str, repeat ? "%c\"%w:%lu\"" : "%c\"%w\"", i ? ',' : '(', name, used + repeat);
    }
    sqlite3_str_appendf(str, ",rowid,_rowid_,oid) as select *, data.rowid, data._rowid_, data.oid%s",
                        join_sql + strlen("select *"));
    char *view_sql = sqlite3_str_finish(str);
    rc = view_sql ? sqlite3_exec(db, view_sql, NULL, NULL, NULL) : SQLITE_NOMEM;
    if (rc == SQLITE_OK)
      rc = zsv_sql_hide_view_columns(db, col_count);
    sqlite3_free(view_sql);
  }
  if (rc != SQLITE_OK)
    fprintf(stderr, "%s:\n  %s\n (or bad CSV/utf8 input)\n\n",
            rc == SQLITE_NOMEM ? sqlite3_errstr(rc) : sqlite3_errmsg(db), join_sql);
  sqlite3_finalize(stmt);
  return rc != SQLITE_OK;
}

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *opts,
                               struct zsv_prop_handler *custom_prop_handler) {
  /**
   * We need to pass the following data to the sqlite3 virtual table code:
   * a. zsv parser options indicated in the cmd line
   * b. input file path
   * c. cmd-line options used in (a), so that we can print warnings in case of
   *    conflict between (a) and properties of (b)
   */
  int err = 0;
  if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))
    err = zsv_sql_usage(argc < 2 ? stderr : stdout);
  else {
    struct zsv_sql_data data = {0};
    const char *my_sql = NULL;
    const char *join_memory = NULL;
    sqlite3_int64 join_memory_bytes = 0;
    struct string_list **next_input_filename = &data.more_input_filenames;

    struct zsv_csv_writer_options writer_opts = zsv_writer_get_default_opts();
    for (int arg_i = 1; !err && arg_i < argc; arg_i++) {
      const char *arg = argv[arg_i];
      if (!strcmp(arg, "--join-indexes")) {
        if (data.join_indexes) {
          fprintf(stderr, "%s specified more than once\n", arg);
          err = 1;
        } else if (!(++arg_i < argc)) {
          fprintf(stderr, "%s option requires a value\n", arg);
          err = 1;
        } else {
          arg = argv[arg_i];
          int have = 0;
          for (const char *s = arg; *s; s++) {
            if (*s == ',')
              ;
            else if ((*s >= '0' && *s <= '9'))
              have = 1;
            else
              err = 1;
          }
          if (!have || err)
            fprintf(stderr,
                    "Invalid --join-indexes value (%s): must be a comma-separated"
                    " list of indexes with no spaces or other characters\n",
                    arg),
              err = 1;
          else {
            if (asprintf(&data.join_indexes, ",%s,", arg) < 0)
              data.join_indexes = NULL, fprintf(stderr, "Out of memory!\n"), err = 1;
            else if (strstr(data.join_indexes, ",0,"))
              fprintf(stderr, "--join-indexes index values must be greater than zero\n"), err = 1;
          }
        }
      } else if (!my_sql && ((*arg == '@' && arg[1]) || is_select_sql(arg))) {
        if (is_select_sql(arg))
          my_sql = arg;
        else {
          struct stat st;
          if (stat(arg + 1, &st) == 0 && st.st_size > 0) {
            FILE *f = fopen(arg + 1, "rb");
            if (f) {
              data.sql_dynamic = malloc(st.st_size + 1);
              if (!data.sql_dynamic)
                fprintf(stderr, "Out of memory!\n"), err = 1;
              else if (fread(data.sql_dynamic, 1, st.st_size, f) == (size_t)st.st_size) {
                data.sql_dynamic[st.st_size] = '\0';
                if (is_select_sql(data.sql_dynamic))
                  my_sql = (const char *)data.sql_dynamic;
                else {
                  fprintf(stderr, "File %s contents must be a sql SELECT statement\n", arg + 1);
                  err = 1;
                }
              }
              fclose(f);
            }
          }
          if (!my_sql && !err) {
            fprintf(stderr, "File %s empty or not readable\n", arg + 1);
            err = 1;
          }
        }
      } else if (!strcmp(arg, "-o") || !strcmp(arg, "--output"))
        writer_opts.output_path = zsv_next_arg(++arg_i, argc, argv, &err);
      else if (!strcmp(arg, "--memory"))
        data.in_memory = 1;
      else if (!strcmp(arg, "--join-memory")) {
        if ((join_memory = zsv_next_arg(++arg_i, argc, argv, &err)))
          err = zsv_sql_parse_size(arg, join_memory, &join_memory_bytes);
      }
#ifdef ZSV_SQL_TEST_CSV_CACHE // test builds only (app/test/Makefile)
      else if (!strcmp(arg, "--test-csv-cache"))
        zsv_csv_cache_test(zsv_next_arg(++arg_i, argc, argv, &err));
#endif
      else if (!strcmp(arg, "--rename-duplicate-columns"))
        data.rename_dup_cols = 1;
      else if (!strcmp(arg, "--error-on-duplicate-columns"))
        data.error_on_dup_cols = 1;
      else if (!strcmp(arg, "-b"))
        writer_opts.with_bom = 1;
      else if (!zsv_arg_is_option(arg)) {
        if (!data.in && !strcmp(arg, "-")) {
          data.in = stdin; /* bare '-' is the stdin sentinel (see usage) */
        } else if (!data.in) {
          data.input_filename = arg;
          if (!(data.in = fopen(arg, "rb"))) {
            fprintf(stderr, "Unable to open for reading: %s\n", arg);
            err = 1;
          }
        } else { // another input file
          FILE *tmp_f;
          if (!(tmp_f = fopen(arg, "rb"))) {
            fprintf(stderr, "Unable to open %s for reading\n", arg);
            err = 1;
          } else {
            fclose(tmp_f);
            struct string_list *tmp = calloc(1, sizeof(**next_input_filename));
            if (!tmp)
              fprintf(stderr, "Out of memory!\n"), err = 1;
            else {
              tmp->value = (char *)arg;
              *next_input_filename = tmp;
              next_input_filename = &tmp->next;
            }
          }
        }
      } else {
        err = 1;
        fprintf(stderr, "Unrecognized option: %s\n", arg);
      }
    }

    if (!err && !join_memory) {
      if ((join_memory = getenv(ZSV_SQL_JOIN_MEMORY_ENV)) && *join_memory)
        err = zsv_sql_parse_size(ZSV_SQL_JOIN_MEMORY_ENV, join_memory, &join_memory_bytes);
      else
        join_memory_bytes = data.in_memory ? ZSV_SQL_JOIN_MEMORY_IN_MEMORY : ZSV_SQL_JOIN_MEMORY_DEFAULT;
    }
    if (!err) {
      zsv_csv_cache_set_memory(join_memory_bytes);
      if (opts->verbose)
        fprintf(stderr, "join memory limit: %lld bytes\n", (long long)join_memory_bytes);
    }

    if (!err && data.rename_dup_cols && data.error_on_dup_cols) {
      fprintf(stderr, "--rename-duplicate-columns and --error-on-duplicate-columns are mutually exclusive\n");
      err = 1;
    }

    if (!data.in || !data.input_filename) {
#ifdef NO_STDIN
      fprintf(stderr, "Please specify an input file\n");
      err = 1;
#else
      data.in = stdin;
#endif
    }

    if (!my_sql && !data.join_indexes) {
      fprintf(stderr, "No sql command specified\n");
      err = 1;
    }

    // stdin input is buffered to a temp file whose path has no property cache,
    // so honor --stdin-filename here rather than in the vtab's property lookup;
    // a corrupt cache is fatal, matching the vtab's own property-load failure
    struct zsv_opts first_opts = *opts; // the first input's: these properties do not apply to the others
    if (!err && !data.input_filename && opts->stdin_filename &&
        zsv_cache_load_props(opts->stdin_filename, &first_opts, custom_prop_handler).stat != zsv_status_ok) {
      fprintf(stderr, "Error: unable to load properties for %s\n", opts->stdin_filename);
      err = 1;
    }

    if (err) {
      zsv_sql_cleanup(&data);
      return 1;
    }

    if (data.in != stdin) {
      fclose(data.in);
      data.in = NULL;
    }

    char *tmpfn = NULL;
    if (data.input_filename) {
      FILE *f = fopen(data.input_filename, "rb"); // to do: don't open in the first place
      if (!f)
        fprintf(stderr, "Unable to open %s for reading\n", data.input_filename), err = 1;
      else
        fclose(f);
    } else if (!(tmpfn = zsv_get_temp_filename("zsq")))
      fprintf(stderr, "Unable to create temp file name\n"), err = 1;
    else {
      FILE *tmpf = fopen(tmpfn, "wb");
      if (!tmpf)
        fprintf(stderr, "Unable to open temp file %s\n", tmpfn), err = 1;
      else {
        int copy_err = zsv_copy_file_ptr(stdin, tmpf);
        int close_err = fclose(tmpf);
        if (ferror(stdin))
          perror("stdin"), err = 1;
        else if (copy_err || close_err)
          fprintf(stderr, "%s: %s\n", tmpfn, strerror(copy_err ? copy_err : errno)), err = 1;
      }
    }

    // zsv_writer_new reports an output path it cannot open
    zsv_csv_writer cw = err ? NULL : zsv_writer_new(&writer_opts);
    if (!cw)
      err = 1;
    else {
      unsigned char cw_buff[1024];
      zsv_writer_set_temp_buff(cw, cw_buff, sizeof(cw_buff));

      int dedupe = !data.error_on_dup_cols; // auto-disambiguate by default; --error-on-duplicate-columns opts out
      struct zsv_sqlite3_dbopts dbopts = {
        .in_memory = data.in_memory,
        .dedupe_cols = dedupe,
        .warn_dupe_rename = dedupe, // non-interactive: emit one-line rename summary on stderr
        .csv_cache = 1,
      };
      struct zsv_sqlite3_db *zdb = zsv_sqlite3_db_new(&dbopts);
      if (!zdb)
        err = 1; // zsv_sqlite3_db_new reports why
      else {
        const char *csv_filename = tmpfn ? (const char *)tmpfn : data.input_filename;

        // for simplicity, we assume the same command-line opts and custom_prop_handler for every input
        // it may be desirable later to make this customizable for each input
        if (zdb->rc == SQLITE_OK &&
            zsv_sqlite3_add_csv(zdb, csv_filename, &first_opts, custom_prop_handler) == SQLITE_OK) {
          for (struct string_list *sl = data.more_input_filenames; sl; sl = sl->next)
            if (zsv_sqlite3_add_csv(zdb, sl->value, opts, custom_prop_handler) != SQLITE_OK)
              break;
        }

        if (zdb->rc == SQLITE_OK && data.join_indexes) { // get column names, and construct the sql
          // sql template, which runs as is or, if the user gave sql, defines the view `data` that it reads:
          // select t1.*, t2.*, t3.* from t1 left join (select * from t2 group by a) t2 left join (select * from t3
          // group by a) t3 using(a);
          sqlite3_stmt *stmt = NULL;
          zdb->rc = sqlite3_prepare_v2(zdb->db, "select * from data", -1, &stmt, NULL);
          if (zdb->rc != SQLITE_OK) {
            fprintf(stderr, "%s:\n  %s\n (or bad CSV/utf8 input)\n\n", sqlite3_errstr(zdb->rc), "select * from data");
            err = 1;
          }
          if (!err && stmt) {
            struct string_list **next_joined_column_name = &data.join_column_names;
            int col_count = sqlite3_column_count(stmt);
            for (char *ix_str = data.join_indexes; !err && ix_str && *ix_str && *(++ix_str);
                 ix_str = strchr(ix_str + 1, ',')) {
              unsigned int next_ix;
              if (sscanf(ix_str, "%u,", &next_ix) == 1) {
                if (next_ix == 0)
                  fprintf(stderr, "--join-indexes index must be greater than zero\n"), err = 1;
                else if (next_ix > (unsigned)col_count)
                  fprintf(stderr, "Column %u out of range; input has only %i columns\n", next_ix, col_count), err = 1;
                else if (!sqlite3_column_name(stmt, next_ix - 1))
                  fprintf(stderr, "Column %u unexpectedly missing name\n", next_ix), err = 1;
                else {
                  struct string_list *tmp = calloc(1, sizeof(**next_joined_column_name));
                  if (!tmp || !(tmp->value = strdup(sqlite3_column_name(stmt, next_ix - 1))))
                    free(tmp), fprintf(stderr, "Out of memory!\n"), err = 1;
                  else {
                    *next_joined_column_name = tmp;
                    next_joined_column_name = &tmp->next;
                  }
                }
              }
            }

            if (!data.more_input_filenames)
              fprintf(stderr, "--join-indexes requires more than one input\n"), err = 1;
            else if (!err) { // now build the join select
              sqlite3_str *select_clause = sqlite3_str_new(zdb->db);
              sqlite3_str *from_clause = sqlite3_str_new(zdb->db);
              sqlite3_str *group_by_clause = sqlite3_str_new(zdb->db);

              sqlite3_str_appendf(select_clause, my_sql ? "*" : "data.*");
              sqlite3_str_appendf(from_clause, my_sql ? "main.data" : "data"); // main: the table, not the view

              for (struct string_list *sl = data.join_column_names; sl; sl = sl->next) {
                if (sl != data.join_column_names)
                  sqlite3_str_appendf(group_by_clause, ",");
                sqlite3_str_appendf(group_by_clause, "\"%w\"", sl->value);
              }

              int i = 2;
              for (struct string_list *sl = data.more_input_filenames; sl; sl = sl->next, i++) {
                if (!my_sql)
                  sqlite3_str_appendf(select_clause, ", data%i.*", i);
                // left join (select * from t2 group by a) t2 using(x,...)
                sqlite3_str_appendf(from_clause, " left join (select * from data%i group by %s) data%i", i,
                                    sqlite3_str_value(group_by_clause), i);
                sqlite3_str_appendf(from_clause, " using (%s)", sqlite3_str_value(group_by_clause));
              }

              char *join_sql = NULL;
              if (sqlite3_str_errcode(select_clause) || sqlite3_str_errcode(from_clause) ||
                  sqlite3_str_errcode(group_by_clause) ||
                  asprintf(&join_sql, "select %s from %s", sqlite3_str_value(select_clause),
                           sqlite3_str_value(from_clause)) < 0)
                fprintf(stderr, "Out of memory!\n"), err = 1;
              else {
                if (opts->verbose)
                  fprintf(stderr, "Join sql:\n%s\n", join_sql);
                if (my_sql) {
                  err = zsv_sql_create_join_view(zdb->db, join_sql);
                  free(join_sql);
                } else
                  my_sql = data.sql_dynamic = join_sql;
              }
              sqlite3_free(sqlite3_str_finish(select_clause));
              sqlite3_free(sqlite3_str_finish(from_clause));
              sqlite3_free(sqlite3_str_finish(group_by_clause));
            }
          }
          if (stmt)
            sqlite3_finalize(stmt);
        }

        // Input tables, and any view that joins them, now exist; constrain every
        // statement prepared hereafter to read-only operations so uncontrolled
        // SQL cannot escape read semantics.
        if (zdb->rc == SQLITE_OK)
          sqlite3_set_authorizer(zdb->db, zsv_sql_authorizer, NULL);

        if (zdb->rc == SQLITE_OK && !err && my_sql)
          zsv_sql_allow_csv_lookups(zdb->db, my_sql, opts->verbose);

        if (zdb->rc == SQLITE_OK && !err && my_sql) {
          sqlite3_stmt *stmt = NULL;
          sqlite3_stmt *extra = NULL;
          const char *tail = NULL;
          if (sqlite3_prepare_v2(zdb->db, my_sql, -1, &stmt, &tail) != SQLITE_OK)
            fprintf(stderr, "%s:\n  %s\n (or bad CSV/utf8 input)\n\n", sqlite3_errmsg(zdb->db), my_sql), err = 1;
          // a tail of only whitespace, ';' or comments compiles to no statement
          else if (sqlite3_prepare_v2(zdb->db, tail, -1, &extra, NULL) != SQLITE_OK || extra)
            fprintf(stderr, "Error: sql must be a single statement; found more after: %s\n",
                    tail + strspn(tail, " \t\r\n\f\v")),
              err = 1;
          else {
            int col_count = sqlite3_column_count(stmt);

            // write header row
            for (int i = 0; i < col_count; i++) {
              const char *colname = sqlite3_column_name(stmt, i);
              zsv_writer_cell(cw, !i, (const unsigned char *)colname, colname ? strlen(colname) : 0, 1);
            }

            // write sql results
            int rc;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
              for (int i = 0; i < col_count; i++) {
                const unsigned char *text = sqlite3_column_text(stmt, i);
                int len = text ? sqlite3_column_bytes(stmt, i) : 0;
                zsv_writer_cell(cw, !i, text, len, 1);
              }
            }
            if (rc != SQLITE_DONE)
              fprintf(stderr, "Error: %s\n", sqlite3_errmsg(zdb->db)), err = 1;
          }
          sqlite3_finalize(extra);
          sqlite3_finalize(stmt);
        }
        if (zdb->err_msg)
          fprintf(stderr, "Error: %s\n", zdb->err_msg), err = 1;
        else if (!zdb->db)
          fprintf(stderr, "Error (unable to open db, code %i): %s\n", zdb->rc, sqlite3_errstr(zdb->rc)), err = 1;
        else if (zdb->rc != SQLITE_OK)
          fprintf(stderr, "Error (code %i): %s\n", zdb->rc, sqlite3_errstr(zdb->rc)), err = 1;

        zsv_sqlite3_db_delete(zdb);
      }
    }
    zsv_sql_finalize(&data);
    zsv_sql_cleanup(&data);
    // stdout failures are reported by the command seam; escalate only for -o output, as select does
    if (cw && zsv_writer_delete(cw) != zsv_writer_status_ok && writer_opts.output_path)
      fprintf(stderr, "Error writing %s\n", writer_opts.output_path), err = 1;

    if (tmpfn) {
      if (unlink(tmpfn))
        perror(tmpfn);
      free(tmpfn);
    }
  }
  return err;
}
