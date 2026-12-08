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
#include <zsv/utils/compiler.h>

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
    free(ctx->src);
    free(ctx);
  }
  return zsv_status_ok;
}

/*
 * CSV source: a header row, then one entry per row with its row and column indexes in cells 0 and 1 and its value
 * in cell 2. The header names any "timestamp", "author" and "old value" columns
 */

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

// a parser for a CSV overwrite source, at the stream's current position; errprintf NULL prints to stderr
static zsv_parser zsv_overwrite_csv_parser_new(FILE *f, int (*errprintf)(void *, const char *, ...)) {
  struct zsv_opts opts = {0};
  opts.scan_engine = ZSV_SCAN_ENGINE_COMPAT; // reads cell values, which the fast engine stores raw
  opts.stream = f;
  opts.errprintf = errprintf;
  return zsv_new(&opts);
}

// an errprintf that prints nothing, for a pass whose warnings the reading pass repeats
static int zsv_overwrite_no_printf(void *ctx, const char *format, ...) {
  (void)ctx;
  (void)format;
  return 0;
}

/*
 * The next entry with a valid row and column; skips blank rows, and warns about and skips rows with an invalid
 * index. Sets the entry's old value only if the source has that column. A read error prints a message, clears have
 * and returns its status
 */
static enum zsv_status zsv_next_overwrite_csv(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  enum zsv_status stat;
  while ((stat = zsv_next_row(ctx->csv.parser)) == zsv_status_row) {
    ctx->data_row++;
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
    if (ctx->old_value_ix)
      odata->old_value = zsv_get_cell(ctx->csv.parser, ctx->old_value_ix);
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
  if (stat != zsv_status_done && stat != zsv_status_no_more_input) {
    fprintf(stderr, "Could not read overwrite source %s\n", ctx->src);
    return stat == zsv_status_memory ? stat : zsv_status_error;
  }
  return zsv_status_ok;
}

/*
 * sqlite3 source: the rows of ctx->sqlite3.stmt, either a query of a sqlite3 file or the sorted copy of a CSV
 * source (see zsv_overwrite_csv_sort()). Columns 0-4 are the row, column, value, timestamp and author. An index
 * above INT64_MAX is stored as the int64 with the same bits
 */

// odata's entry from the statement's current row
static void zsv_overwrite_stmt_entry(sqlite3_stmt *stmt, struct zsv_overwrite_data *odata) {
  odata->row_ix = (size_t)sqlite3_column_int64(stmt, 0);
  odata->col_ix = (size_t)sqlite3_column_int64(stmt, 1);
  odata->val.str = (unsigned char *)sqlite3_column_text(stmt, 2);
  odata->val.len = sqlite3_column_bytes(stmt, 2);
  odata->timestamp = sqlite3_column_int64(stmt, 3);
  odata->author.str = (unsigned char *)sqlite3_column_text(stmt, 4);
  odata->author.len = sqlite3_column_bytes(stmt, 4);
}

// clear odata after a source's last entry
static void zsv_overwrite_no_entry(struct zsv_overwrite_data *odata) {
  odata->row_ix = 0;
  odata->col_ix = 0;
  odata->val.len = 0;
  odata->timestamp = 0;
  odata->author.len = 0;
  odata->have = 0;
}

// zsv_next_overwrite_stmt()'s failure path, out of line so that the entry path needs no stack frame for the
// message
ZSV_NOINLINE ZSV_COLD static enum zsv_status zsv_overwrite_stmt_failed(struct zsv_overwrite_ctx *ctx) {
  fprintf(stderr, "Overwrite source %s: %s\n", ctx->src, sqlite3_errmsg(ctx->sqlite3.db));
  return zsv_status_error;
}

// the next entry of ctx->sqlite3.stmt, or clear odata after the last. A failed step also clears odata, prints its
// error and returns zsv_status_error
static enum zsv_status zsv_next_overwrite_stmt(struct zsv_overwrite_ctx *ctx, struct zsv_overwrite_data *odata) {
  int rc = sqlite3_step(ctx->sqlite3.stmt);
  if (VERY_LIKELY(rc == SQLITE_ROW)) {
    zsv_overwrite_stmt_entry(ctx->sqlite3.stmt, odata);
    return zsv_status_ok;
  }
  zsv_overwrite_no_entry(odata);
  if (rc == SQLITE_DONE)
    return zsv_status_ok;
  return zsv_overwrite_stmt_failed(ctx);
}

static enum zsv_status zsv_next_overwrite_sqlite3(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  if (!odata->have)
    return zsv_status_ok;
  if (ctx->sqlite3.stmt)
    return zsv_next_overwrite_stmt(ctx, odata);
  zsv_overwrite_no_entry(odata); // no statement: no entries
  return zsv_status_ok;
}

// the sorted copy's columns after the entry's: its old value, if the source has that column, and its data row
static void zsv_overwrite_sorted_entry(struct zsv_overwrite_ctx *ctx, struct zsv_overwrite_data *odata) {
  sqlite3_stmt *stmt = ctx->sqlite3.stmt;
  if (ctx->old_value_ix) {
    odata->old_value.str = (unsigned char *)sqlite3_column_text(stmt, 5);
    odata->old_value.len = (size_t)sqlite3_column_bytes(stmt, 5);
  }
  ctx->data_row = (size_t)sqlite3_column_int64(stmt, 6);
}

// the next entry of a CSV source's sorted copy
static enum zsv_status zsv_next_overwrite_csv_sorted(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  if (!odata->have)
    return zsv_status_ok;
  enum zsv_status stat = zsv_next_overwrite_stmt(ctx, odata);
  if (odata->have)
    zsv_overwrite_sorted_entry(ctx, odata);
  return stat;
}

// the first entry of a CSV source's sorted copy, the row zsv_overwrite_csv_sort() stepped to
static enum zsv_status zsv_next_overwrite_csv_sorted_first(void *h, struct zsv_overwrite_data *odata) {
  struct zsv_overwrite_ctx *ctx = h;
  ctx->next = zsv_next_overwrite_csv_sorted;
  if (odata->have) {
    zsv_overwrite_stmt_entry(ctx->sqlite3.stmt, odata);
    zsv_overwrite_sorted_entry(ctx, odata);
  }
  return zsv_status_ok;
}

// a source with no entries
static enum zsv_status zsv_next_overwrite_none(void *h, struct zsv_overwrite_data *odata) {
  (void)h;
  zsv_overwrite_no_entry(odata);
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
    // rows in unsigned order: a row above INT64_MAX is stored as the negative int64 with the same bits, so those come
    // last. Each half is a range of the (row, column) index, so neither needs a sort
    ctx->sqlite3.sql = "select * from (select * from overwrites where row >= 0 order by row, column) "
                       "union all select * from (select * from overwrites where row < 0 order by row, column)";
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

/*
 * CSV source order. The parser consumes entries in ascending row order, so zsv_overwrite_open() streams a source
 * already in that order and sorts any other. zsv_overwrite_csv_scan_order() decides from the raw bytes when the
 * file's rows are its lines; zsv_overwrite_csv_parse_order() decides for any other file
 */

// zsv_overwrite_csv_scan_order() verdicts
enum zsv_overwrite_order {
  zsv_overwrite_order_unknown, // the file needs the compat parser
  zsv_overwrite_order_ascending,
  zsv_overwrite_order_unsorted
};

// zsv_overwrite_csv_scan_order()'s buffer. A line that fits is one row to the compat parser too, whose buffer holds
// at least two rows of ZSV_ROW_MAX_SIZE_DEFAULT; a longer line goes to the compat parser
#define ZSV_OVERWRITE_SCAN_BUFSIZE ZSV_ROW_MAX_SIZE_DEFAULT

/*
 * An index cell for zsv_overwrite_csv_scan_order(): the digits from *c, which it advances past them. The buffer
 * holds a non-digit after them.
 *
 * Returns 0 if there are none, or if zsv_overwrite_parse_index() would reject them. At most 9 digits cannot
 * overflow a 32-bit size_t, so a shorter run needs no check
 */
static char zsv_overwrite_scan_index(unsigned char **c, size_t *ix) {
  unsigned char *s = *c, *e = s;
  size_t v = 0;
  for (unsigned d; (d = (unsigned)(*e - '0')) <= 9; e++)
    v = v * 10 + d;
  *c = e;
  if (e - s < 10) {
    *ix = v;
    return e > s;
  }
  struct zsv_cell cell = {.str = s, .len = (size_t)(e - s)};
  return zsv_overwrite_parse_index(cell, ix);
}

// 1 if the line at *c starts with a valid row index, ',' and column index, which ends at ',' or the line's end. Sets
// *row_ix, and advances *c past what it read
static char zsv_overwrite_scan_entry(unsigned char **c, size_t *row_ix) {
  size_t col_ix;
  if (!zsv_overwrite_scan_index(c, row_ix) || **c != ',')
    return 0;
  ++*c;
  return zsv_overwrite_scan_index(c, &col_ix) && (**c == ',' || **c == '\n' || **c == '\r');
}

// the end of the content of the line from p to its \n at q, before a \r that ends it. NULL if the line holds any
// other \r, which the parser reads as a row end
static unsigned char *zsv_overwrite_scan_line_end(unsigned char *p, unsigned char *q) {
  if (q > p && q[-1] == '\r')
    q--;
  return memchr(p, '\r', (size_t)(q - p)) ? NULL : q;
}

/*
 * The order of a CSV source's entries from its raw bytes, for a file whose rows are its lines: no quote, and no \r
 * except before \n. A UTF-8 BOM at the start is skipped; the header is the first line with a byte other than ','
 * (the parser skips header rows with only empty cells). Returns zsv_overwrite_order_unknown for any other file, or
 * a line longer than the buffer. f must be at its start
 */
static enum zsv_overwrite_order zsv_overwrite_csv_scan_order(FILE *f) {
  unsigned char *buf = malloc(ZSV_OVERWRITE_SCAN_BUFSIZE + 1); // + a \n after the data, so every line ends
  if (!buf)
    return zsv_overwrite_order_unknown;
  enum zsv_overwrite_order order = zsv_overwrite_order_ascending;
  size_t kept = 0, prev = 0;
  char header = 1, start = 1, has_cr = 0;
  while (order == zsv_overwrite_order_ascending) {
    size_t n = fread(buf + kept, 1, ZSV_OVERWRITE_SCAN_BUFSIZE - kept, f);
    if (ferror(f) || memchr(buf + kept, '"', n)) {
      order = zsv_overwrite_order_unknown;
      break;
    }
    if (!has_cr && memchr(buf + kept, '\r', n))
      has_cr = 1;
    unsigned char *p = buf, *end = buf + kept + n;
    *end = '\n';
    if (start && end - p >= 3 && !memcmp(p, "\xef\xbb\xbf", 3))
      p += 3;
    start = 0;
    kept = 0;
    while (p < end && order == zsv_overwrite_order_ascending) {
      unsigned char *c = p;
      size_t row_ix;
      char valid = !header && zsv_overwrite_scan_entry(&c, &row_ix);
      unsigned char *q = c;
      while (*q != '\n')
        q++;
      if (q == end && n) { // the line continues in the next read
        kept = (size_t)(end - p);
        break;
      }
      unsigned char *next = q + 1;
      if (has_cr && !(q = zsv_overwrite_scan_line_end(p, q))) {
        order = zsv_overwrite_order_unknown;
        break;
      }
      if (header) {
        for (const unsigned char *h = p; h < q && header; h++)
          header = *h == ',';
      } else if (valid) {
        if (row_ix < prev)
          order = zsv_overwrite_order_unsorted;
        prev = row_ix;
      }
      p = next;
    }
    if (!n)
      break;
    if (kept == ZSV_OVERWRITE_SCAN_BUFSIZE)
      order = zsv_overwrite_order_unknown; // a line longer than the buffer
    else
      memmove(buf, p, kept);
  }
  free(buf);
  return order;
}

// 1 if the source's entries with a valid row and column come in ascending row order. Prints nothing
static char zsv_overwrite_csv_parse_order(zsv_parser parser) {
  size_t prev = 0;
  if (zsv_next_row(parser) == zsv_status_row) // the header
    while (zsv_next_row(parser) == zsv_status_row) {
      size_t row_ix, col_ix;
      if (zsv_overwrite_parse_index(zsv_get_cell(parser, 0), &row_ix) &&
          zsv_overwrite_parse_index(zsv_get_cell(parser, 1), &col_ix)) {
        if (row_ix < prev)
          return 0;
        prev = row_ix;
      }
    }
  return 1;
}

/*
 * Set *ascending to whether the source's entries with a valid row and column come in ascending row order, from
 * the raw bytes where zsv_overwrite_csv_scan_order() can tell, else with the compat parser. Then return to the start
 * of the file. Prints nothing
 */
static enum zsv_status zsv_overwrite_csv_check_order(struct zsv_overwrite_ctx *ctx, char *ascending) {
  enum zsv_overwrite_order order = zsv_overwrite_csv_scan_order(ctx->csv.f);
  if (order == zsv_overwrite_order_unknown) {
    zsv_parser parser;
    if (fseek(ctx->csv.f, 0, SEEK_SET)) {
      perror(ctx->src);
      return zsv_status_error;
    }
    if (!(parser = zsv_overwrite_csv_parser_new(ctx->csv.f, zsv_overwrite_no_printf)))
      return zsv_status_memory;
    order = zsv_overwrite_csv_parse_order(parser) ? zsv_overwrite_order_ascending : zsv_overwrite_order_unsorted;
    zsv_delete(parser);
  }
  *ascending = order == zsv_overwrite_order_ascending;
  if (fseek(ctx->csv.f, 0, SEEK_SET)) {
    perror(ctx->src);
    return zsv_status_error;
  }
  return zsv_status_ok;
}

/*
 * Copy the source's remaining entries into a private temporary database, sorted by row, column and file order so
 * that the first entry for a cell still wins, and install the reader of the copy. An index above INT64_MAX is stored
 * as the negative int64 with the same bits, which the ORDER BY puts after the others. sqlite spills the table and the
 * sort to disk, so memory stays bounded for any source size.
 *
 * The first step runs the whole sort, so it runs here: a sort that fails (e.g. temporary space is full) fails the
 * open
 */
static enum zsv_status zsv_overwrite_csv_sort(struct zsv_overwrite_ctx *ctx) {
  sqlite3_stmt *insert = NULL;
  enum zsv_status stat = zsv_status_ok;
  int rc = sqlite3_open_v2("", &ctx->sqlite3.db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
  sqlite3 *db = ctx->sqlite3.db;
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(db,
                      "CREATE TABLE e(row INTEGER, col INTEGER, value TEXT, timestamp INTEGER, author TEXT, "
                      "old_value TEXT, data_row INTEGER); BEGIN",
                      NULL, NULL, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(db, "INSERT INTO e VALUES(?, ?, ?, ?, ?, ?, ?)", -1, &insert, NULL);
  struct zsv_overwrite_data od = {.have = 1};
  while (rc == SQLITE_OK && (stat = zsv_next_overwrite_csv(ctx, &od)) == zsv_status_ok && od.have) {
    sqlite3_bind_int64(insert, 1, (sqlite3_int64)od.row_ix);
    sqlite3_bind_int64(insert, 2, (sqlite3_int64)od.col_ix);
    sqlite3_bind_text64(insert, 3, (const char *)od.val.str, od.val.len, SQLITE_STATIC, SQLITE_UTF8);
    sqlite3_bind_int64(insert, 4, (sqlite3_int64)od.timestamp);
    sqlite3_bind_text64(insert, 5, (const char *)od.author.str, od.author.len, SQLITE_STATIC, SQLITE_UTF8);
    sqlite3_bind_text64(insert, 6, (const char *)od.old_value.str, od.old_value.len, SQLITE_STATIC, SQLITE_UTF8);
    sqlite3_bind_int64(insert, 7, (sqlite3_int64)ctx->data_row);
    if ((rc = sqlite3_step(insert)) == SQLITE_DONE)
      rc = sqlite3_reset(insert);
  }
  sqlite3_finalize(insert);
  if (stat != zsv_status_ok) // zsv_next_overwrite_csv() printed the cause
    return stat;
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(db,
                            "SELECT row, col, value, timestamp, author, old_value, data_row FROM e "
                            "ORDER BY row < 0, row, col < 0, col, rowid",
                            -1, &ctx->sqlite3.stmt, NULL);
  if (rc == SQLITE_OK) {
    rc = sqlite3_step(ctx->sqlite3.stmt);
    if (rc == SQLITE_ROW || rc == SQLITE_DONE) {
      ctx->next = rc == SQLITE_ROW ? zsv_next_overwrite_csv_sorted_first : zsv_next_overwrite_none;
      rc = SQLITE_OK;
    }
  }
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
    if (!(ctx->csv.parser = zsv_overwrite_csv_parser_new(ctx->csv.f, NULL)))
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
    if (ascending)
      ctx->next = zsv_next_overwrite_csv;
    else if ((stat = zsv_overwrite_csv_sort(ctx)) != zsv_status_ok) // installs the reader of the sorted copy
      return stat;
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
