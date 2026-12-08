#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include <sqlite3.h>

#include <zsv.h>
#include <zsv/utils/overwrite.h>
#include <zsv/utils/cache.h>
#include <zsv/utils/file.h>
#include <zsv/utils/os.h>

#define zsv_overwrite_sqlite3_prefix "sqlite3://"
#define zsv_overwrite_sql_prefix "sql="

/* Overwrite structure for CSV or SQLITE3 sources */
void *zsv_overwrite_context_new(struct zsv_overwrite_opts *opts) {
  struct zsv_overwrite_ctx *ctx = calloc(1, sizeof(*ctx));
  if (ctx && opts->src) {
    if (!(ctx->src = strdup(opts->src)))
      fprintf(stderr, "zsv_overwrite_context_new: out of memory!\n");
  }
  return ctx;
}

enum zsv_status zsv_overwrite_context_delete(void *h) {
  struct zsv_overwrite_ctx *ctx = h;
  if (ctx) {
    if (ctx->sqlite3.filename)
      free(ctx->sqlite3.filename);
    if (ctx->sqlite3.stmt)
      sqlite3_finalize(ctx->sqlite3.stmt);
    if (ctx->sqlite3.db)
      sqlite3_close(ctx->sqlite3.db);
    if (ctx->csv.f)
      fclose(ctx->csv.f);
    if (ctx->csv.parser)
      zsv_delete(ctx->csv.parser);
    sqlite3_finalize(ctx->csv.sorted.stmt);
    sqlite3_close(ctx->csv.sorted.db);
    free(ctx->src);
    free(ctx);
  }
  return zsv_status_ok;
}

// a row or column index: a non-empty run of decimal digits that fits size_t. Returns 0 if c is not one
static char zsv_overwrite_parse_index(struct zsv_cell c, size_t *out) {
  size_t n = 0;
  if (!c.len)
    return 0;
  for (size_t i = 0; i < c.len; i++) {
    unsigned d = (unsigned)(c.str[i] - '0');
    if (d > 9 || n > (SIZE_MAX - d) / 10)
      return 0;
    n = n * 10 + d;
  }
  *out = n;
  return 1;
}

// the next entry with a valid row and column; skips blank rows, and warns about and skips rows with an invalid index
static enum zsv_status zsv_next_overwrite_csv(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  while (zsv_next_row(ctx->csv.parser) == zsv_status_row) {
    // row, column, value
    struct zsv_cell row = zsv_get_cell(ctx->csv.parser, 0);
    struct zsv_cell col = zsv_get_cell(ctx->csv.parser, 1);
    size_t row_ix, col_ix;
    if (!zsv_overwrite_parse_index(row, &row_ix) || !zsv_overwrite_parse_index(col, &col_ix)) {
      if (!zsv_row_is_blank(ctx->csv.parser))
        fprintf(stderr, "Warning: overwrite source row skipped: invalid row or column '%.*s,%.*s'\n", (int)row.len,
                row.len ? (const char *)row.str : "", (int)col.len, col.len ? (const char *)col.str : "");
      continue;
    }
    odata->row_ix = row_ix;
    odata->col_ix = col_ix;
    odata->val = zsv_get_cell(ctx->csv.parser, 2);
    struct zsv_cell empty = {0};
    odata->author = ctx->author_ix ? zsv_get_cell(ctx->csv.parser, ctx->author_ix) : empty;
    odata->old_value = ctx->old_value_ix ? zsv_get_cell(ctx->csv.parser, ctx->old_value_ix) : empty;
    odata->timestamp = 0;
    if (ctx->timestamp_ix) {
      struct zsv_cell timestamp = zsv_get_cell(ctx->csv.parser, ctx->timestamp_ix);
      if (timestamp.len) {
        char *end = (char *)(timestamp.str + timestamp.len);
        char **endp = &end;
        odata->timestamp = strtoumax((char *)timestamp.str, endp, 10);
      }
    }
    return zsv_status_ok;
  }
  odata->have = 0;
  return zsv_status_ok;
}

// read stmt's next row (row, column, value, timestamp, author) into odata, or clear odata after the last. Returns
// sqlite3_step()'s code
static int zsv_overwrite_step(sqlite3_stmt *stmt, struct zsv_overwrite_data *odata) {
  int rc = sqlite3_step(stmt);
  if (rc == SQLITE_ROW) {
    odata->row_ix = sqlite3_column_int64(stmt, 0);
    odata->col_ix = sqlite3_column_int64(stmt, 1);
    odata->val.str = (unsigned char *)sqlite3_column_text(stmt, 2);
    odata->val.len = sqlite3_column_bytes(stmt, 2);
    odata->timestamp = sqlite3_column_int64(stmt, 3);
    odata->author.str = (unsigned char *)sqlite3_column_text(stmt, 4);
    odata->author.len = sqlite3_column_bytes(stmt, 4);
  } else {
    odata->row_ix = 0;
    odata->col_ix = 0;
    odata->val.len = 0;
    odata->timestamp = 0;
    odata->author.len = 0;
    odata->have = 0;
  }
  return rc;
}

static enum zsv_status zsv_next_overwrite_sqlite3(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  if (odata->have && ctx->sqlite3.stmt)
    zsv_overwrite_step(ctx->sqlite3.stmt, odata);
  return zsv_status_ok;
}

// the next entry of a CSV source copied by zsv_overwrite_csv_sort()
static enum zsv_status zsv_next_overwrite_csv_sorted(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  if (odata->have) {
    int rc = zsv_overwrite_step(ctx->csv.sorted.stmt, odata);
    odata->old_value.str = rc == SQLITE_ROW ? (unsigned char *)sqlite3_column_text(ctx->csv.sorted.stmt, 5) : NULL;
    odata->old_value.len = rc == SQLITE_ROW ? (size_t)sqlite3_column_bytes(ctx->csv.sorted.stmt, 5) : 0;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
      fprintf(stderr, "Overwrite source %s: %s\n", ctx->src, sqlite3_errmsg(ctx->csv.sorted.db));
      return zsv_status_error;
    }
  }
  return zsv_status_ok;
}

enum zsv_status zsv_overwrite_next(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  return ctx->next(ctx, odata);
}

static enum zsv_status zsv_overwrite_init_sqlite3(struct zsv_overwrite_ctx *ctx, const char *source, size_t len) {
  char ok = 0;
  size_t pfx_len;
  if (len > (pfx_len = strlen(zsv_overwrite_sqlite3_prefix)) &&
      !memcmp(source, zsv_overwrite_sqlite3_prefix, pfx_len)) {
    ctx->sqlite3.filename = malloc(len - pfx_len + 1);
    memcpy(ctx->sqlite3.filename, source + pfx_len, len - pfx_len);
    ctx->sqlite3.filename[len - pfx_len] = '\0';
    char *q = memchr(ctx->sqlite3.filename, '?', len - pfx_len);
    if (q) {
      *q = '\0';
      q++;
      const char *sql = strstr(q, zsv_overwrite_sql_prefix);
      if (sql)
        ctx->sqlite3.sql = sql + strlen(zsv_overwrite_sql_prefix);
    }

    if (!ctx->sqlite3.filename || !*ctx->sqlite3.filename) {
      fprintf(stderr, "Missing sqlite3 file name\n");
      return zsv_status_error;
    }

    if (!ctx->sqlite3.sql || !*ctx->sqlite3.sql) {
      // to do: detect it from the db
      fprintf(stderr, "Missing sql select statement for sqlite3 overwrite data e.g.:\n"
                      "  select row, column, value from overwrites order by row, column\n");
      return zsv_status_error;
    }
    ok = 1;
  } else if (len > strlen(".sqlite3") && !strcmp(source + len - strlen(".sqlite3"), ".sqlite3")) {
    ctx->sqlite3.filename = strdup(source);
    ctx->sqlite3.sql = "select * from overwrites order by row, column";
    ok = 1;
  }

  if (ok) {
    int rc = sqlite3_open_v2(ctx->sqlite3.filename, &ctx->sqlite3.db, SQLITE_OPEN_READONLY, NULL);
    if (rc != SQLITE_OK || !ctx->sqlite3.db) {
      fprintf(stderr, "%s: %s\n", sqlite3_errstr(rc), ctx->sqlite3.filename);
      return zsv_status_error;
    }

    rc = sqlite3_prepare_v2(ctx->sqlite3.db, ctx->sqlite3.sql, -1, &ctx->sqlite3.stmt, NULL);
    if (rc != SQLITE_OK || !ctx->sqlite3.stmt) {
      fprintf(stderr, "%s\n", sqlite3_errmsg(ctx->sqlite3.db));
      return zsv_status_error;
    }

    // successful sqlite3 connection
    return zsv_status_ok;
  }

  fprintf(stderr, "Invalid overwrite source: %s\n", source);
  return zsv_status_error;
}

// a parser for a CSV overwrite source, at the stream's current position
static zsv_parser zsv_overwrite_csv_parser_new(FILE *f) {
  struct zsv_opts opts = {0};
  opts.scan_engine = ZSV_SCAN_ENGINE_COMPAT; // reads cell values, which the fast engine stores raw
  opts.stream = f;
  return zsv_new(&opts);
}

/*
 * Set *ascending to whether the source's entries with a valid row and column come in ascending row order, then
 * return to the start of the file. Prints nothing
 */
static enum zsv_status zsv_overwrite_csv_check_order(struct zsv_overwrite_ctx *ctx, char *ascending) {
  zsv_parser parser = zsv_overwrite_csv_parser_new(ctx->csv.f);
  if (!parser)
    return zsv_status_memory;
  *ascending = 1;
  size_t prev = 0;
  if (zsv_next_row(parser) == zsv_status_row) // the header
    while (*ascending && zsv_next_row(parser) == zsv_status_row) {
      size_t row_ix, col_ix;
      if (zsv_overwrite_parse_index(zsv_get_cell(parser, 0), &row_ix) &&
          zsv_overwrite_parse_index(zsv_get_cell(parser, 1), &col_ix)) {
        *ascending = row_ix >= prev;
        prev = row_ix;
      }
    }
  zsv_delete(parser);
  if (fseek(ctx->csv.f, 0, SEEK_SET)) {
    perror(ctx->src);
    return zsv_status_error;
  }
  return zsv_status_ok;
}

// a row or column index as sqlite stores it. An index above INT64_MAX matches no input row or column either way
static sqlite3_int64 zsv_overwrite_sqlite3_index(size_t ix) {
  return ix > INT64_MAX ? INT64_MAX : (sqlite3_int64)ix;
}

/*
 * Copy the source's remaining entries into a private temporary database and select them by row, column and file
 * order, so that the first entry for a cell still wins. sqlite spills the table and the sort to disk, so memory
 * stays bounded for any source size
 */
static enum zsv_status zsv_overwrite_csv_sort(struct zsv_overwrite_ctx *ctx) {
  sqlite3_stmt *insert = NULL;
  int rc = sqlite3_open_v2("", &ctx->csv.sorted.db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
  sqlite3 *db = ctx->csv.sorted.db;
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(db,
                      "CREATE TABLE e(row INTEGER, col INTEGER, value TEXT, timestamp INTEGER, author TEXT, "
                      "old_value TEXT); BEGIN",
                      NULL, NULL, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(db, "INSERT INTO e VALUES(?, ?, ?, ?, ?, ?)", -1, &insert, NULL);
  struct zsv_overwrite_data od = {.have = 1};
  while (rc == SQLITE_OK && zsv_next_overwrite_csv(ctx, &od) == zsv_status_ok && od.have) {
    sqlite3_bind_int64(insert, 1, zsv_overwrite_sqlite3_index(od.row_ix));
    sqlite3_bind_int64(insert, 2, zsv_overwrite_sqlite3_index(od.col_ix));
    sqlite3_bind_text64(insert, 3, (const char *)od.val.str, od.val.len, SQLITE_STATIC, SQLITE_UTF8);
    sqlite3_bind_int64(insert, 4, (sqlite3_int64)od.timestamp);
    sqlite3_bind_text64(insert, 5, (const char *)od.author.str, od.author.len, SQLITE_STATIC, SQLITE_UTF8);
    sqlite3_bind_text64(insert, 6, (const char *)od.old_value.str, od.old_value.len, SQLITE_STATIC, SQLITE_UTF8);
    if ((rc = sqlite3_step(insert)) == SQLITE_DONE)
      rc = sqlite3_reset(insert);
  }
  sqlite3_finalize(insert);
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(db, "SELECT row, col, value, timestamp, author, old_value FROM e ORDER BY row, col, rowid",
                            -1, &ctx->csv.sorted.stmt, NULL);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "Could not sort overwrite source %s: %s\n", ctx->src, sqlite3_errmsg(db));
    return zsv_status_error;
  }
  return zsv_status_ok;
}

enum zsv_status zsv_overwrite_open(void *h) {
  struct zsv_overwrite_ctx *ctx = h;
  if (!ctx->src)
    return zsv_status_ok;
  char ok = 0;
  size_t src_len = strlen(ctx->src);
  if ((src_len > strlen(zsv_overwrite_sqlite3_prefix) &&
       !memcmp(zsv_overwrite_sqlite3_prefix, ctx->src, strlen(zsv_overwrite_sqlite3_prefix))) ||
      (src_len > strlen(".sqlite3") && !strcmp(ctx->src + src_len - strlen(".sqlite3"), ".sqlite3"))) {
    if (zsv_overwrite_init_sqlite3(ctx, ctx->src, src_len) == zsv_status_ok) {
      ctx->next = zsv_next_overwrite_sqlite3;
      ok = 1;
    }
  } else { // csv
    ctx->csv.f = zsv_fopen(ctx->src, "rb");
    if (!ctx->csv.f) {
      perror(ctx->src);
      return zsv_status_error;
    }
    // the parser consumes entries in ascending row order: stream a file already in that order, else sort it. A
    // stream that cannot be reread (a pipe) is sorted without the check
    char ascending = 0;
    enum zsv_status stat =
      fseek(ctx->csv.f, 0, SEEK_SET) ? zsv_status_ok : zsv_overwrite_csv_check_order(ctx, &ascending);
    if (stat != zsv_status_ok)
      return stat;
    if (!(ctx->csv.parser = zsv_overwrite_csv_parser_new(ctx->csv.f)))
      return zsv_status_memory;

    if (zsv_next_row(ctx->csv.parser) != zsv_status_row) {
      fprintf(stderr, "Unable to fetch any data from overwrite source %s\n", ctx->src);
    } else {
      // row, column, value
      struct zsv_cell row = zsv_get_cell(ctx->csv.parser, 0);
      struct zsv_cell col = zsv_get_cell(ctx->csv.parser, 1);
      struct zsv_cell val = zsv_get_cell(ctx->csv.parser, 2);
      if (row.len < 3 || memcmp(row.str, "row", 3) || col.len < 3 || memcmp(col.str, "col", 3) || val.len < 3 ||
          memcmp(val.str, "val", 3))
        fprintf(stderr, "Warning! overwrite expects 'row,col,value' header, got '%.*s,%.*s,%.*s'\n", (int)row.len,
                row.str, (int)col.len, col.str, (int)val.len, val.str);
      struct zsv_cell next;
      for (size_t i = 3; (next = zsv_get_cell(ctx->csv.parser, i)).len > 0; i++) {
        if (next.len >= 9 && !memcmp(next.str, "timestamp", 9)) {
          ctx->timestamp_ix = i;
        } else if (next.len >= 6 && !memcmp(next.str, "author", 6)) {
          ctx->author_ix = i;
        } else if (next.len >= 9 && !memcmp(next.str, "old value", 9)) {
          ctx->old_value_ix = i;
        }
      }
    }
    if (!ascending && (stat = zsv_overwrite_csv_sort(ctx)) != zsv_status_ok)
      return stat;
    ctx->next = ascending ? zsv_next_overwrite_csv : zsv_next_overwrite_csv_sorted;
    ok = 1;
  }
  return ok ? zsv_status_ok : zsv_status_error;
}

/*
 * zsv_overwrite_auto() returns:
 * - zsv_status_done if a valid overwrite file was found
 * - zsv_status_no_more_input if no overwrite file was found
 * - a different status code on error
 */
enum zsv_status zsv_overwrite_auto(struct zsv_opts *opts, const char *csv_path) {
  enum zsv_status status = zsv_status_error;
  if (opts->overwrite.ctx || opts->overwrite.open || opts->overwrite.next || opts->overwrite.close)
    status = zsv_status_error;
  else {
    unsigned char *overwrite_fn = zsv_cache_filepath((const unsigned char *)csv_path, zsv_cache_type_overwrite, 0, 0);
    if (!overwrite_fn)
      status = zsv_status_memory;
    else if (!zsv_file_exists((char *)overwrite_fn))
      status = zsv_status_no_more_input;
    else {
      struct zsv_overwrite_opts overwrite_opts = {0};
      overwrite_opts.src = (char *)overwrite_fn;
      if (!(opts->overwrite.ctx = zsv_overwrite_context_new(&overwrite_opts)))
        status = zsv_status_memory;
      else {
        opts->overwrite.open = zsv_overwrite_open;
        opts->overwrite.next = zsv_overwrite_next;
        opts->overwrite.close = zsv_overwrite_context_delete;
        status = zsv_status_done;
      }
    }
    free(overwrite_fn);
  }
  return status;
}
