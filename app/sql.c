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
  "",
  "Options:",
  "  --join-indexes <n1...>: specify one or more column names to join multiple files by",
  "                          each n is treated as an index in the first input file that determines a column",
  "                          of the join. For example, if joining two files that, respectively, have columns",
  "                          A,B,C,D and X,B,C,A,Y then `--join-indexes 1,3` will join on columns A and C.",
  "                          When using this option, do not include an sql statement",
  "  -b                    : output with BOM",
  "  -C,--max-cols <n>     : change the maximum allowable columns. must be > 0 and < 2000",
  "  -o <filename>         : filename to save output to",
  "  --memory              : use in-memory instead of temporary db (see https://www.sqlite.org/inmemorydb.html)",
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
  char *sql_dynamic;  // will hold contents of sql file, if any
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

// A correlated subquery that reads a csv file larger than this draws a warning (see zsv_sql_plan_csv_scans)
#define ZSV_SQL_CORRELATED_MAX_BYTES (1024 * 1024)

// the size of the file behind csv table ix, or -1 if unknown
static long long zsv_sql_csv_file_size(const struct zsv_sqlite3_db *zdb, int ix) {
  // csv_files lists the tables newest first
  int at = zdb->table_count - 1;
  for (const struct zsv_sqlite3_csv_file *zcf = zdb->csv_files; zcf; zcf = zcf->next, at--) {
    struct stat st;
    if (at == ix)
      return stat(zcf->path, &st) ? -1 : (long long)st.st_size;
  }
  return -1;
}

/* One row of a query plan, as zsv_sql_plan_csv_scans() reads it */
struct zsv_sql_plan_row {
  int id;
  int parent;
  int csv_ix;               // the csv table (0 for data, 1 for data2, ...) this row loops over, or -1
  unsigned char loop : 1;   // a SCAN or SEARCH: a loop over a table or subquery
  unsigned char correl : 1; // a correlated subquery, run again for each outer row
  unsigned char _ : 6;
};

// Which csv table a plan row's detail loops over: "SCAN TABLE data AS a VIRTUAL TABLE INDEX 0:"
// (SQLite 3.33's wording) gives 0, data2 gives 1. Other tables, and virtual tables that are
// not csv files such as json_each, give -1.
static int zsv_sql_plan_csv_ix(const char *detail, int table_count) {
  const char *name;
  if (!strncmp(detail, "SCAN TABLE ", strlen("SCAN TABLE ")))
    name = detail + strlen("SCAN TABLE ");
  else if (!strncmp(detail, "SEARCH TABLE ", strlen("SEARCH TABLE ")))
    name = detail + strlen("SEARCH TABLE ");
  else
    return -1;
  if (!strstr(name, " VIRTUAL TABLE INDEX ") || sqlite3_strnicmp(name, "data", 4))
    return -1;
  name += 4;
  if (*name == ' ')
    return 0;
  int n = 0;
  for (; *name >= '0' && *name <= '9' && n <= table_count; name++)
    n = n * 10 + (*name - '0');
  return *name == ' ' && n >= 2 && n <= table_count ? n - 1 : -1;
}

// the name of csv table ix: data, data2, data3, ...
static void zsv_sql_table_name(int ix, char *buf, size_t size) {
  if (ix)
    snprintf(buf, size, "data%i", ix + 1);
  else
    snprintf(buf, size, "data");
}

/*
 * The csv virtual table offers only a full scan, and SQLite builds no index on a
 * virtual table. A csv table read in an inner loop of a join is therefore parsed
 * again in full for each row of the loops outside it, and one read by a correlated
 * subquery for each row of the outer query: minutes for a self-join of a few MB.
 * Read the statement's query plan first. Copy each csv table read in an inner loop or
 * by a correlated subquery into a temp table of the same name, which the statement then
 * reads (temp shadows main): SQLite builds an automatic index on it for a join, and
 * scans it about 4 times as fast as it parses the file. A correlated subquery is still
 * slow on a large file when the outer query has many rows, which the plan does not show,
 * so one that reads a file larger than ZSV_SQL_CORRELATED_MAX_BYTES draws a warning that
 * names the faster forms, and runs.
 * Returns 0 when the statement may run, else nonzero after reporting why not.
 */
static int zsv_sql_plan_csv_scans(struct zsv_sqlite3_db *zdb, const char *sql, char verbose) {
  sqlite3_stmt *stmt = NULL;
  struct zsv_sql_plan_row *rows = NULL;
  size_t row_count = 0, row_max = 0;
  unsigned char *copy = NULL;
  int err = 0;
  char warned = 0;
  char *eqp = sqlite3_mprintf("EXPLAIN QUERY PLAN %s", sql);
  // a statement that does not compile is reported by the caller's own prepare
  if (!eqp || sqlite3_prepare_v2(zdb->db, eqp, -1, &stmt, NULL) != SQLITE_OK || !stmt)
    goto done;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    if (row_count == row_max) {
      size_t new_max = row_max ? row_max * 2 : 16;
      struct zsv_sql_plan_row *tmp = realloc(rows, new_max * sizeof(*rows));
      if (!tmp) {
        fprintf(stderr, "Out of memory!\n");
        err = 1;
        goto done;
      }
      rows = tmp;
      row_max = new_max;
    }
    const char *detail = (const char *)sqlite3_column_text(stmt, 3);
    struct zsv_sql_plan_row *r = &rows[row_count++];
    memset(r, 0, sizeof(*r));
    r->id = sqlite3_column_int(stmt, 0);
    r->parent = sqlite3_column_int(stmt, 1);
    r->csv_ix = detail ? zsv_sql_plan_csv_ix(detail, zdb->table_count) : -1;
    r->loop = detail && (!strncmp(detail, "SCAN ", 5) || !strncmp(detail, "SEARCH ", 7));
    r->correl = detail && !strncmp(detail, "CORRELATED ", strlen("CORRELATED "));
  }

  if (!(copy = calloc((size_t)zdb->table_count + 1, 1))) {
    fprintf(stderr, "Out of memory!\n");
    err = 1;
    goto done;
  }
  for (size_t i = 0; i < row_count && !err; i++) {
    if (rows[i].csv_ix < 0)
      continue;
    // inside a correlated subquery: walk up the parents, each of which precedes its child
    for (size_t at = i, j = i; j-- > 0;) {
      if (rows[j].id != rows[at].parent)
        continue;
      if (rows[j].correl) {
        long long size = zsv_sql_csv_file_size(zdb, rows[i].csv_ix);
        copy[rows[i].csv_ix] = 1;
        if (!warned && size > ZSV_SQL_CORRELATED_MAX_BYTES) {
          char name[32];
          zsv_sql_table_name(rows[i].csv_ix, name, sizeof(name));
          fprintf(stderr,
                  "Warning: a correlated subquery reads table %s, a file of more than %i MiB, which is read\n"
                  "again for each row of the outer query. A window function is faster, such as\n"
                  "  lag(x) over (partition by k order by cast(n as integer))\n"
                  "or a join of two derived tables:\n"
                  "  (select ... from %s where ...) a left join (select ... from %s where ...) b on ...\n",
                  name, ZSV_SQL_CORRELATED_MAX_BYTES / (1024 * 1024), name, name);
          warned = 1;
        }
        break;
      }
      at = j;
    }
    // an inner loop: an earlier loop of the same select runs outside it
    for (size_t j = 0; j < i && !err; j++)
      if (rows[j].loop && rows[j].parent == rows[i].parent)
        copy[rows[i].csv_ix] = 1;
  }

  // the copies are our own statements: lift the read-only authorizer for them alone
  for (int ix = 0; !err && ix < zdb->table_count; ix++) {
    if (!copy[ix])
      continue;
    char name[32];
    zsv_sql_table_name(ix, name, sizeof(name));
    if (verbose)
      fprintf(stderr, "Copying %s to a temporary table: the query reads it in a nested loop\n", name);
    char *copy_sql = sqlite3_mprintf("CREATE TEMP TABLE \"%w\" AS SELECT * FROM main.\"%w\"", name, name);
    char *msg = NULL;
    sqlite3_set_authorizer(zdb->db, NULL, NULL);
    int rc = copy_sql ? sqlite3_exec(zdb->db, copy_sql, NULL, NULL, &msg) : SQLITE_NOMEM;
    sqlite3_set_authorizer(zdb->db, zsv_sql_authorizer, NULL);
    if (rc != SQLITE_OK)
      fprintf(stderr, "Error copying %s to a temporary table: %s\n", name, msg ? msg : sqlite3_errstr(rc)), err = 1;
    sqlite3_free(msg);
    sqlite3_free(copy_sql);
  }

done:
  free(copy);
  free(rows);
  sqlite3_finalize(stmt);
  sqlite3_free(eqp);
  return err;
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
            asprintf(&data.join_indexes, ",%s,", arg);
            if (data.join_indexes && strstr(data.join_indexes, ",0,"))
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
              if (data.sql_dynamic) {
                fread(data.sql_dynamic, 1, st.st_size, f);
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
          if (!data.sql_dynamic && !err) {
            fprintf(stderr, "File %s empty or not readable\n", arg + 1);
            err = 1;
          }
        }
      } else if (!strcmp(arg, "-o") || !strcmp(arg, "--output"))
        writer_opts.output_path = zsv_next_arg(++arg_i, argc, argv, &err);
      else if (!strcmp(arg, "--memory"))
        data.in_memory = 1;
      else if (!strcmp(arg, "--rename-duplicate-columns"))
        data.rename_dup_cols = 1;
      else if (!strcmp(arg, "--error-on-duplicate-columns"))
        data.error_on_dup_cols = 1;
      else if (!strcmp(arg, "-b"))
        writer_opts.with_bom = 1;
      else if (!zsv_arg_is_option(arg)) {
        if (!data.input_filename && !strcmp(arg, "-")) {
          data.in = stdin; /* bare '-' is the stdin sentinel (see usage) */
        } else if (!data.input_filename) {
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
              fprintf(stderr, "Out of memory!\n");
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
    if (!err && !data.input_filename && opts->stdin_filename &&
        zsv_cache_load_props(opts->stdin_filename, opts, custom_prop_handler).stat != zsv_status_ok) {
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
      };
      struct zsv_sqlite3_db *zdb = zsv_sqlite3_db_new(&dbopts);
      if (!zdb)
        err = 1; // zsv_sqlite3_db_new reports why
      else {
        const char *csv_filename = tmpfn ? (const char *)tmpfn : data.input_filename;

        // for simplicity, we assume the same opts and custom_prop_handler for every input
        // it may be desirable later to make this customizable for each input
        if (zdb->rc == SQLITE_OK && zsv_sqlite3_add_csv(zdb, csv_filename, opts, custom_prop_handler) == SQLITE_OK) {
          for (struct string_list *sl = data.more_input_filenames; sl; sl = sl->next)
            if (zsv_sqlite3_add_csv(zdb, sl->value, opts, custom_prop_handler) != SQLITE_OK)
              break;
        }

        // Input tables are now registered; constrain every statement prepared
        // hereafter (the internally-built join query and the user's query) to
        // read-only operations so uncontrolled SQL cannot escape read semantics.
        if (zdb->rc == SQLITE_OK)
          sqlite3_set_authorizer(zdb->db, zsv_sql_authorizer, NULL);

        if (zdb->rc == SQLITE_OK && data.join_indexes) { // get column names, and construct the sql
          // sql template:
          // select t1.*, t2.*, t3.* from t1 left join (select * from t2 group by a) t2 left join (select * from t3
          // group by a) t3 using(a);
          sqlite3_stmt *stmt = NULL;
          const char *prefix_search = NULL;
          const char *prefix_end = NULL;
          if (my_sql) {
            prefix_search = " from data ";
            prefix_end = strstr(my_sql, prefix_search);
            if (!prefix_end) {
              prefix_search = " from data";
              prefix_end = strstr(my_sql, prefix_search);
              if (prefix_end && (prefix_end + strlen(prefix_search) != my_sql + strlen(my_sql)))
                prefix_end = NULL;
            }
            if (!prefix_end || !prefix_search) {
              err = 1;
              fprintf(stderr, "Invalid sql: must contain 'from data'\n");
            }
          }

          if (!err) {
            zdb->rc = sqlite3_prepare_v2(zdb->db, "select * from data", -1, &stmt, NULL);
            if (zdb->rc != SQLITE_OK) {
              fprintf(stderr, "%s:\n  %s\n (or bad CSV/utf8 input)\n\n", sqlite3_errstr(zdb->rc), "select * from data");
              err = 1;
            }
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
                  if (!tmp)
                    fprintf(stderr, "Out of memory!\n"), err = 1;
                  else {
                    tmp->value = strdup(sqlite3_column_name(stmt, next_ix - 1));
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

              sqlite3_str_appendf(select_clause, "data.*");
              sqlite3_str_appendf(from_clause, "data");

              for (struct string_list *sl = data.join_column_names; sl; sl = sl->next) {
                if (sl != data.join_column_names)
                  sqlite3_str_appendf(group_by_clause, ",");
                sqlite3_str_appendf(group_by_clause, "\"%w\"", sl->value);
              }

              int i = 2;
              for (struct string_list *sl = data.more_input_filenames; sl; sl = sl->next, i++) {
                sqlite3_str_appendf(select_clause, ", data%i.*", i);
                // left join (select * from t2 group by a) t2 using(x,...)
                sqlite3_str_appendf(from_clause, " left join (select * from data%i group by %s) data%i", i,
                                    sqlite3_str_value(group_by_clause), i);
                sqlite3_str_appendf(from_clause, " using (%s)", sqlite3_str_value(group_by_clause));
              }

              if (!prefix_end || !prefix_search)
                asprintf(&data.sql_dynamic, "select %s from %s", sqlite3_str_value(select_clause),
                         sqlite3_str_value(from_clause));
              else {
                asprintf(&data.sql_dynamic, "%.*s from %s%s%s", (int)(prefix_end - my_sql), my_sql,
                         sqlite3_str_value(from_clause), strlen(prefix_end + strlen(prefix_search)) ? " " : "",
                         strlen(prefix_end + strlen(prefix_search)) ? prefix_end + strlen(prefix_search) : "");
              }

              my_sql = data.sql_dynamic;
              if (opts->verbose)
                fprintf(stderr, "Join sql:\n%s\n", my_sql);
              sqlite3_free(sqlite3_str_finish(select_clause));
              sqlite3_free(sqlite3_str_finish(from_clause));
              sqlite3_free(sqlite3_str_finish(group_by_clause));
            }
          }
          if (stmt)
            sqlite3_finalize(stmt);
        }

        if (zdb->rc == SQLITE_OK && !err && my_sql && zsv_sql_plan_csv_scans(zdb, my_sql, opts->verbose))
          err = 1;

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
