/*
 * Parser-state regressions, built under ASan+UBSan. Includes zsv.c so it can call static functions.
 *   fixed:    more fixed-width offsets than max_columns must be rejected, not written past row.cells
 *   overflow: after a row is cut at the buffer size, overflow_row_handler sees the row's remainder
 *             (each engine), not cells measured from the previous buffer's cell offset
 *   insert:   zsv_insert_string() after a buffered partial row ends the row at partial + len and
 *             stays inside the buffer when the header does not fit
 *   skip-off: a caller that turns skip_cells off inside a quoted cell, before a stray quote, gets the
 *             compat engine's rows from the fast engine's fallback (no stale quote state)
 */

#include "zsv.c"

#define BUFF_SIZE 4096 /* ZSV_MIN_SCANNER_BUFFSIZE */

static int fail(const char *what) {
  fprintf(stderr, "FAIL: %s\n", what);
  return 1;
}

static int test_fixed_offsets_exceed_max_columns(void) {
  enum {
    MAX_COLS = 8,
    OFFSET_COUNT = 12
  };
  size_t offsets[OFFSET_COUNT];
  for (size_t i = 0; i < OFFSET_COUNT; i++)
    offsets[i] = i + 1;
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.max_columns = MAX_COLS;
  opts.errf = fopen("/dev/null", "w");
  opts.errclose = (int (*)(void *))fclose;
  zsv_parser p = zsv_new(&opts);
  if (!p)
    return fail("fixed: zsv_new");
  static const unsigned char data[] = "xxxxxxxxxxxxxxxxxxxx\n";
  enum zsv_status stat = zsv_set_fixed_offsets(p, OFFSET_COUNT, offsets);
  if (stat == zsv_status_ok) { // pre-fix: parsing now writes past row.cells
    zsv_parse_bytes(p, data, sizeof(data) - 1);
    zsv_finish(p);
  }
  zsv_delete(p);
  return stat == zsv_status_invalid_option ? 0 : fail("fixed: offset count > max_columns accepted");
}

struct overflow_ctx {
  size_t overflow_rows;
  size_t first_len;
  int first_ok;
};

static struct overflow_ctx overflow;

// zsv_throwaway_row() passes the parser, not opts.ctx, to overflow_row_handler
static void overflow_row(void *parser) {
  struct overflow_ctx *o = &overflow;
  if (o->overflow_rows++ == 0) {
    struct zsv_cell c = zsv_get_cell((zsv_parser)parser, 0);
    o->first_len = c.len;
    o->first_ok = 1;
    for (size_t i = 0; i < c.len; i++) // pre-fix: an underflowed length reads far past the buffer
      if (c.str[i] != 'B')
        o->first_ok = 0;
  }
}

static void ignore_row(void *ctx) {
  (void)ctx;
}

// row: 4000 x 'A', ',', 300 x 'B', ",z\n"; the cut at BUFF_SIZE leaves the 'B' cell's last
// 300 - (BUFF_SIZE - 4001) bytes as the first cell of the overflow row
static int test_overflow_remainder(unsigned char engine) {
  enum {
    A_LEN = 4000,
    B_LEN = 300
  };
  size_t expect = B_LEN - (BUFF_SIZE - (A_LEN + 1));
  unsigned char row[A_LEN + 1 + B_LEN + 3];
  memset(row, 'A', A_LEN);
  row[A_LEN] = ',';
  memset(row + A_LEN + 1, 'B', B_LEN);
  memcpy(row + A_LEN + 1 + B_LEN, ",z\n", 3);

  struct overflow_ctx *o = &overflow;
  memset(o, 0, sizeof(*o));
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2;
  opts.scan_engine = engine;
  opts.keep_empty_header_rows = 1;
  opts.row_handler = ignore_row;
  opts.overflow_row_handler = overflow_row;
  opts.errf = fopen("/dev/null", "w");
  opts.errclose = (int (*)(void *))fclose;
  zsv_parser p = zsv_new(&opts);
  if (!p)
    return fail("overflow: zsv_new");
  zsv_parse_bytes(p, row, sizeof(row));
  zsv_finish(p);
  zsv_delete(p);
  if (o->overflow_rows != 1 || o->first_len != expect || !o->first_ok)
    return fail(engine == ZSV_MODE_DELIM_FAST ? "overflow: fast engine remainder cell"
                                              : "overflow: compat engine remainder cell");
  return 0;
}

struct insert_ctx {
  zsv_parser p;
  size_t rows;
  size_t cells;
  char cell[3][8];
};

static void insert_row(void *ctx) {
  struct insert_ctx *x = ctx;
  if (x->rows++ == 0) {
    x->cells = zsv_cell_count(x->p);
    for (size_t i = 0; i < x->cells && i < 3; i++) {
      struct zsv_cell c = zsv_get_cell(x->p, i);
      snprintf(x->cell[i], sizeof(x->cell[i]), "%.*s", (int)c.len, c.str);
    }
  }
}

// parse "ab,c" with no row end and move it to the buffer start, as the next zsv_parse_more() would
static enum zsv_status buffer_partial_row(zsv_parser p) {
  enum zsv_status stat = zsv_parse_bytes(p, (const unsigned char *)"ab,c", 4);
  if (stat == zsv_status_ok)
    stat = scanner_pre_parse(p, NULL);
  return stat == zsv_status_ok && p->partial_row_length == 4 ? zsv_status_ok : zsv_status_error;
}

// a buffered partial row "ab,c" followed by the inserted header "h1,h2" scans as one row
static int test_insert_after_partial_row(void) {
  struct insert_ctx x = {0};
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = ZSV_MODE_COMPAT;
  opts.keep_empty_header_rows = 1;
  opts.row_handler = insert_row;
  opts.ctx = &x;
  if (!(x.p = zsv_new(&opts)))
    return fail("insert: zsv_new");
  enum zsv_status stat = buffer_partial_row(x.p);
  x.p->insert_string = "h1,h2";
  if (stat == zsv_status_ok)
    stat = zsv_insert_string(x.p);
  zsv_delete(x.p);
  if (stat != zsv_status_ok || x.rows != 1 || x.cells != 3 || strcmp(x.cell[0], "ab") || strcmp(x.cell[1], "ch1") ||
      strcmp(x.cell[2], "h2"))
    return fail("insert: row after a buffered partial row");
  return 0;
}

// a header exactly as long as the space after the partial row is cut by one byte for the row end
static int test_insert_cut_after_partial_row(void) {
  unsigned char *buff = malloc(BUFF_SIZE);
  char *header = malloc(BUFF_SIZE + 1);
  if (!buff || !header) {
    free(buff);
    free(header);
    return fail("insert-cut: malloc");
  }
  size_t header_len = BUFF_SIZE - 4; // the space after the 4-byte partial row
  memset(header, 'h', header_len);
  header[header_len] = '\0';
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.buff = buff; // exact-size caller buffer: ASan reports any write past it
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2; // else zsv_new raises buffsize past the caller's buffer
  opts.scan_engine = ZSV_MODE_COMPAT;
  opts.keep_empty_header_rows = 1;
  opts.row_handler = ignore_row;
  zsv_parser p = zsv_new(&opts);
  int rc = 0;
  if (!p)
    rc = fail("insert-cut: zsv_new");
  else {
    if (buffer_partial_row(p) != zsv_status_ok)
      rc = fail("insert-cut: partial row");
    p->insert_string = header;
    zsv_insert_string(p);
    if (buff[BUFF_SIZE - 1] != '\n')
      rc = fail("insert-cut: row end not at the last buffer byte");
    zsv_delete(p);
  }
  free(buff);
  free(header);
  return rc;
}

struct skip_ctx {
  zsv_parser p;
  size_t rows;
  size_t off_after; // row after which skip_cells is turned off
  unsigned long sum;
};

static struct skip_ctx skip;

// checksums the rows after the switch (skip mode stores no cells before it)
static void skip_row(void *ctx) {
  (void)ctx;
  size_t n = skip.rows > skip.off_after ? zsv_cell_count(skip.p) : 0;
  for (size_t i = 0; i < n; i++) {
    struct zsv_cell c = zsv_get_cell(skip.p, i);
    skip.sum = skip.sum * 31 + c.len + 1;
    for (size_t j = 0; j < c.len; j++)
      skip.sum = skip.sum * 31 + c.str[j];
  }
  if (skip.rows++ == skip.off_after)
    zsv_set_skip_cells(skip.p, 0);
}

// ten rows; a row whose quoted cell holds a newline and ends before a stray quote; three rows
static size_t skip_input(unsigned char *buff, size_t size) {
  static const char quoted_row[] = "a,\"QQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQ\n"
                                   "QQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQ\",b\"c\n";
  size_t n = 0;
  for (int r = 0; r < 10; r++)
    n += (size_t)snprintf((char *)buff + n, size - n, "1,2\n");
  n += (size_t)snprintf((char *)buff + n, size - n, "%s", quoted_row);
  for (int r = 0; r < 3; r++)
    n += (size_t)snprintf((char *)buff + n, size - n, "3,4\n");
  return n;
}

static int skip_off_run(unsigned char engine, size_t *rows, unsigned long *sum) {
  unsigned char input[256];
  size_t len = skip_input(input, sizeof(input));
  memset(&skip, 0, sizeof(skip));
  skip.off_after = 9;
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = engine;
  opts.keep_empty_header_rows = 1;
  opts.row_handler = skip_row;
  if (!(skip.p = zsv_new(&opts)))
    return fail("skip-off: zsv_new");
  zsv_set_skip_cells(skip.p, 1);
  zsv_parse_bytes(skip.p, input, len);
  zsv_finish(skip.p);
  zsv_delete(skip.p);
  *rows = skip.rows;
  *sum = skip.sum;
  return 0;
}

static int test_skip_off_then_stray_quote(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  size_t fast_rows, compat_rows;
  unsigned long fast_sum, compat_sum;
  if (skip_off_run(ZSV_MODE_DELIM_FAST, &fast_rows, &fast_sum) ||
      skip_off_run(ZSV_MODE_COMPAT, &compat_rows, &compat_sum))
    return 1;
  if (fast_rows != compat_rows || fast_sum != compat_sum)
    return fail("skip-off: fast fallback rows differ from compat");
#endif
  return 0;
}

static int test_overflow_compat(void) {
  return test_overflow_remainder(ZSV_MODE_COMPAT);
}

static int test_overflow_fast(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  return test_overflow_remainder(ZSV_MODE_DELIM_FAST);
#else
  return 0;
#endif
}

// usage: repro_parser_state [test-name]; runs all tests when no name is given
int main(int argc, char *argv[]) {
  static const struct {
    const char *name;
    int (*run)(void);
  } tests[] = {
    {"fixed", test_fixed_offsets_exceed_max_columns},
    {"overflow-compat", test_overflow_compat},
    {"overflow-fast", test_overflow_fast},
    {"insert", test_insert_after_partial_row},
    {"insert-cut", test_insert_cut_after_partial_row},
    {"skip-off", test_skip_off_then_stray_quote},
  };
  int failed = 0, ran = 0;
  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
    if (argc > 1 && strcmp(argv[1], tests[i].name))
      continue;
    ran++;
    failed |= tests[i].run();
  }
  if (!ran)
    return fail("unknown test name");
  if (!failed)
    printf("PASS: parser state regressions\n");
  return failed;
}
