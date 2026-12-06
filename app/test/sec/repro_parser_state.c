/*
 * Parser-state regressions, built under ASan+UBSan. Includes zsv.c so it can call static functions.
 *   fixed:    more fixed-width offsets than max_columns must be rejected, not written past row.cells
 *   overflow: after a row is cut at the buffer size, overflow_row_handler sees the row's remainder
 *             (each engine), not cells measured from the previous buffer's cell offset
 *   insert:   zsv_insert_string() after a buffered partial row ends the row at partial + len and
 *             stays inside the buffer when the header does not fit
 *   skip-off: a caller that turns skip_cells off inside a quoted cell, before a stray quote, gets the
 *             compat engine's rows from the fast engine's fallback (no stale quote state)
 *   handoff:  skip_cells turned off by a row handler (the caller's, or rows_to_ignore's) at any row:
 *             every later row has the cells the compat engine gives it; LF and CRLF, SIMD blocks and
 *             scalar tails, one buffer and many
 *   handoff-abort, handoff-fallback, handoff-max-rows: a skip-off does not undo or cause a cancel
 *   crlf-split: the row-only scan counts a CRLF split across 64-byte blocks or input chunks once
 *   parse-bytes-insert: zsv_parse_bytes() delivers opts.insert_header_row first
 *   caller-buff: a caller buffer under the minimum is rejected; at or above it, max_row_size is
 *             ignored and nothing is written past the buffer
 */

#include <limits.h> // UINT_MAX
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

/*
 * Add a cell's value to a checksum. The fast engine stores a quoted cell raw (quotes kept,
 * quoted == 0): checksum the value compat gives it, without the enclosing quotes and with each ""
 * inside them collapsed
 */
static unsigned long sum_cell(unsigned long sum, struct zsv_cell c) {
  int raw = c.len >= 2 && !c.quoted && c.str[0] == '"', in_quotes = raw;
  size_t len = 0;
  unsigned long body = 0;
  for (size_t j = raw; j < c.len; j++) {
    if (in_quotes && c.str[j] == '"') {
      if (j + 1 < c.len && c.str[j + 1] == '"')
        j++;
      else {
        in_quotes = 0;
        continue;
      }
    }
    body = body * 31 + c.str[j];
    len++;
  }
  return (sum * 31 + len + 1) * 1000003 + body;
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
  for (size_t i = 0; i < n; i++)
    skip.sum = sum_cell(skip.sum, zsv_get_cell(skip.p, i));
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

/* ---- skip_cells handoff ---- */

static size_t read_nothing(void *buff, size_t n, size_t size, void *in) {
  (void)buff, (void)n, (void)size, (void)in;
  return 0;
}

/*
 * End input given to zsv_parse_bytes() as zsv_parse_more() does at end of file, then finish.
 * (zsv_finish() straight after zsv_parse_bytes() input that ends in a row end adds an empty row)
 */
static enum zsv_status finish_bytes(zsv_parser p) {
  zsv_set_read(p, read_nothing);
  enum zsv_status stat = zsv_parse_more(p);
  if (stat != zsv_status_no_more_input && stat != zsv_status_ok)
    return stat;
  return zsv_finish(p);
}

struct handoff_ctx {
  zsv_parser p;
  size_t rows;
  size_t off_after;  // row after which the handler turns skip_cells off; SIZE_MAX: never
  int abort_too;     // 1: then zsv_abort(); 2: zsv_abort() first
  int on_again;      // turn skip_cells back on in the same handler
  unsigned long sum; // checksum of the cells of rows after the switch
};

static struct handoff_ctx handoff;

static void handoff_sum_row(void) {
  size_t n = zsv_cell_count(handoff.p);
  handoff.sum = handoff.sum * 31 + n + 1;
  for (size_t i = 0; i < n; i++)
    handoff.sum = sum_cell(handoff.sum, zsv_get_cell(handoff.p, i));
}

static void handoff_row(void *ctx) {
  (void)ctx;
  if (handoff.off_after == SIZE_MAX || handoff.rows > handoff.off_after)
    handoff_sum_row();
  if (handoff.rows++ == handoff.off_after) {
    if (handoff.abort_too == 2)
      zsv_abort(handoff.p);
    zsv_set_skip_cells(handoff.p, 0);
    if (handoff.abort_too == 1)
      zsv_abort(handoff.p);
    if (handoff.on_again)
      zsv_set_skip_cells(handoff.p, 1);
  }
}

// rows of 1 to 3 cells, some quoted with an embedded delimiter, row end or "", of varying length
static size_t handoff_input(unsigned char *buff, size_t size, size_t rows, const char *eol) {
  size_t n = 0;
  for (size_t r = 0; r < rows && n + 64 < size; r++) {
    switch (r % 4) {
    case 0:
      n += (size_t)snprintf((char *)buff + n, size - n, "%zu,b%zu%s", r, r * 7 % 13, eol);
      break;
    case 1:
      n += (size_t)snprintf((char *)buff + n, size - n, "\"q,%zu\",\"x\"\"y\"%s", r, eol);
      break;
    case 2:
      n += (size_t)snprintf((char *)buff + n, size - n, "abcdefghij%zu,\"line%sbreak\",c%s", r, eol, eol);
      break;
    default:
      n += (size_t)snprintf((char *)buff + n, size - n, "%zu%s", r * 1000003, eol);
    }
  }
  return n;
}

struct handoff_run {
  unsigned char engine;
  size_t buffsize; // 0: default
  unsigned rows_to_ignore;
  enum zsv_status stat; // last parse status
};

// parse input with skip_cells set from the start; returns non-zero if zsv_new fails
static int handoff_parse(struct handoff_run *r, const unsigned char *input, size_t len, size_t chunk) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = r->engine;
  opts.keep_empty_header_rows = 1;
  opts.rows_to_ignore = r->rows_to_ignore;
  opts.buffsize = r->buffsize;
  if (r->buffsize)
    opts.max_row_size = (unsigned)(r->buffsize / 2);
  opts.row_handler = handoff_row;
  if (!(handoff.p = zsv_new(&opts)))
    return 1;
  zsv_set_skip_cells(handoff.p, 1);
  r->stat = zsv_status_ok;
  for (size_t off = 0; off < len && r->stat == zsv_status_ok; off += chunk)
    r->stat = zsv_parse_bytes(handoff.p, input + off, len - off < chunk ? len - off : chunk);
  if (r->stat == zsv_status_ok)
    r->stat = finish_bytes(handoff.p);
  zsv_delete(handoff.p);
  return 0;
}

static int handoff_compare(const unsigned char *input, size_t len, size_t off_after, size_t buffsize,
                           unsigned rows_to_ignore, size_t chunk, const char *what) {
  struct handoff_run fast = {ZSV_MODE_DELIM_FAST, buffsize, rows_to_ignore, zsv_status_ok};
  struct handoff_run compat = {ZSV_MODE_COMPAT, buffsize, rows_to_ignore, zsv_status_ok};
  memset(&handoff, 0, sizeof(handoff));
  handoff.off_after = off_after;
  if (handoff_parse(&fast, input, len, chunk))
    return fail("handoff: zsv_new");
  size_t fast_rows = handoff.rows;
  unsigned long fast_sum = handoff.sum;
  memset(&handoff, 0, sizeof(handoff));
  handoff.off_after = off_after;
  if (handoff_parse(&compat, input, len, chunk))
    return fail("handoff: zsv_new");
  if (fast_rows != handoff.rows || fast_sum != handoff.sum || fast.stat != compat.stat) {
    fprintf(stderr, "  %s: switch after row %zu, buffsize %zu, chunk %zu: fast %zu rows, compat %zu\n", what, off_after,
            buffsize, chunk, fast_rows, handoff.rows);
    return fail("handoff: rows after the switch differ from compat");
  }
  return 0;
}

static int test_handoff(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  enum {
    ROWS = 400
  };
  static unsigned char input[ROWS * 48];
  static const char *eols[] = {"\n", "\r\n"}, *names[] = {"LF", "CRLF"};
  for (size_t e = 0; e < 2; e++) {
    size_t len = handoff_input(input, sizeof(input), ROWS, eols[e]);
    for (size_t k = 0; k + 1 < ROWS; k++) {
      if (handoff_compare(input, len, k, 0, 0, len, names[e]) ||
          handoff_compare(input, len, k, BUFF_SIZE, 0, len, names[e]) ||
          handoff_compare(input, len, k, BUFF_SIZE, 0, 100, names[e]))
        return 1;
    }
  }
#endif
  return 0;
}

// skip_cells set before parsing, with rows to ignore: set_callbacks() turns it off inside the loop
static int test_handoff_rows_to_ignore(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static unsigned char input[200 * 48];
  size_t len = handoff_input(input, sizeof(input), 200, "\n");
  for (unsigned skip = 1; skip < 150; skip += 7)
    if (handoff_compare(input, len, SIZE_MAX, 0, skip, len, "rows_to_ignore") ||
        handoff_compare(input, len, SIZE_MAX, BUFF_SIZE, skip, len, "rows_to_ignore"))
      return 1;
#endif
  return 0;
}

// a skip-off and zsv_abort() in one row handler, in either order: the parse stops at that row
static int test_handoff_abort(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static unsigned char input[100 * 48];
  size_t len = handoff_input(input, sizeof(input), 100, "\n");
  for (int order = 1; order <= 2; order++) {
    memset(&handoff, 0, sizeof(handoff));
    handoff.off_after = 20;
    handoff.abort_too = order;
    struct handoff_run r = {ZSV_MODE_DELIM_FAST, 0, 0, zsv_status_ok};
    if (handoff_parse(&r, input, len, len))
      return fail("handoff-abort: zsv_new");
    if (handoff.rows != 21 || r.stat != zsv_status_cancelled)
      return fail(order == 1 ? "handoff-abort: skip-off then abort did not cancel"
                             : "handoff-abort: abort then skip-off did not cancel");
  }
  // off and on again in one handler: no handoff, no cancel
  memset(&handoff, 0, sizeof(handoff));
  handoff.off_after = 20;
  handoff.on_again = 1;
  struct handoff_run r = {ZSV_MODE_DELIM_FAST, 0, 0, zsv_status_ok};
  if (handoff_parse(&r, input, len, len))
    return fail("handoff-abort: zsv_new");
  if (handoff.rows != 100 || r.stat != zsv_status_ok)
    return fail("handoff-abort: skip-off then skip-on cancelled the parse");
#endif
  return 0;
}

// the fast engine has handed the parse to compat (a stray quote): a later skip-off must not cancel
static int test_handoff_fallback(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static unsigned char input[100 * 48];
  size_t n = (size_t)snprintf((char *)input, sizeof(input), "a,b\"c\n");
  n += handoff_input(input + n, sizeof(input) - n, 99, "\n");
  memset(&handoff, 0, sizeof(handoff));
  handoff.off_after = 50;
  struct handoff_run r = {ZSV_MODE_DELIM_FAST, 0, 0, zsv_status_ok};
  if (handoff_parse(&r, input, n, n))
    return fail("handoff-fallback: zsv_new");
  if (handoff.rows != 100 || r.stat != zsv_status_ok)
    return fail("handoff-fallback: skip-off after the compat fallback cancelled the parse");
#endif
  return 0;
}

#ifdef ZSV_EXTRAS
// the handler turns skip off on the max_rows row: the parse stays stopped, even if skip is set again
static int test_handoff_max_rows(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static unsigned char input[100 * 48];
  size_t len = handoff_input(input, sizeof(input), 100, "\n");
  memset(&handoff, 0, sizeof(handoff));
  handoff.off_after = 9;
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = ZSV_MODE_DELIM_FAST;
  opts.keep_empty_header_rows = 1;
  opts.max_rows = 10;
  opts.row_handler = handoff_row;
  if (!(handoff.p = zsv_new(&opts)))
    return fail("handoff-max-rows: zsv_new");
  zsv_set_skip_cells(handoff.p, 1);
  enum zsv_status stat = zsv_parse_bytes(handoff.p, input, len / 2);
  zsv_set_skip_cells(handoff.p, 1);
  enum zsv_status stat2 = zsv_parse_bytes(handoff.p, input + len / 2, len - len / 2);
  zsv_delete(handoff.p);
  if (stat != zsv_status_max_rows_read || stat2 != zsv_status_cancelled || handoff.rows != 10)
    return fail("handoff-max-rows: parse continued past max_rows");
#endif
  return 0;
}
#endif

/* ---- CRLF split across blocks and chunks, row-only scan ---- */

static size_t crlf_rows;
static void crlf_count_row(void *ctx) {
  (void)ctx;
  crlf_rows++;
}

#ifdef ZSV_FAST_PARSER_AVAILABLE
// rows counted by the fast engine's row-only scan, input fed in chunks of the given size
static size_t crlf_skip_count(const unsigned char *input, size_t n, size_t chunk) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = ZSV_MODE_DELIM_FAST;
  opts.keep_empty_header_rows = 1;
  opts.row_handler = crlf_count_row;
  zsv_parser p = zsv_new(&opts);
  if (!p)
    return SIZE_MAX;
  zsv_set_skip_cells(p, 1);
  crlf_rows = 0;
  for (size_t off = 0; off < n; off += chunk)
    zsv_parse_bytes(p, input + off, n - off < chunk ? n - off : chunk);
  finish_bytes(p);
  zsv_delete(p);
  return crlf_rows;
}
#endif

// rows of L bytes plus CRLF, fed in chunks of C bytes: every split of a CRLF across a 64-byte block
// or a chunk (with and without a partial row before it) occurs for some L and C. Then a CR that ends
// a chunk, with the next chunk starting at its LF and holding no row end (an open quoted cell that a
// later stray quote hands to compat)
static int test_crlf_split(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static unsigned char input[4096];
  static const size_t chunks[] = {1, 2, 3, 63, 64, 65, 100, 127, 128, 129, 1000, sizeof(input)};
  for (size_t L = 1; L <= 130; L++) {
    size_t rows = 0, n = 0;
    while (n + L + 2 <= sizeof(input)) {
      memset(input + n, 'x', L);
      memcpy(input + n + L, "\r\n", 2);
      n += L + 2;
      rows++;
    }
    for (size_t ci = 0; ci < sizeof(chunks) / sizeof(*chunks); ci++) {
      size_t got = crlf_skip_count(input, n, chunks[ci]);
      if (got != rows) {
        fprintf(stderr, "  row length %zu, chunk %zu: %zu rows, want %zu\n", L, chunks[ci], got, rows);
        return fail("crlf-split: row count");
      }
    }
  }
  size_t n = 0;
  memset(input, '0', 71), n = 71;
  memcpy(input + n, "\r\n\"", 3), n += 3;
  memset(input + n, 'x', 70), n += 70;
  memcpy(input + n, "\"y\"z\r\n", 6), n += 6;
  size_t got = crlf_skip_count(input, n, 72);
  if (got != 2) {
    fprintf(stderr, "  LF starting a chunk after a CR: %zu rows, want 2\n", got);
    return fail("crlf-split: row count");
  }
#endif
  return 0;
}

/* ---- zsv_parse_bytes() and the inserted header row ---- */

static int test_parse_bytes_insert(void) {
  static const unsigned char engines[] = {ZSV_MODE_COMPAT
#ifdef ZSV_FAST_PARSER_AVAILABLE
                                          ,
                                          ZSV_MODE_DELIM_FAST
#endif
  };
  for (size_t e = 0; e < sizeof(engines); e++) {
    struct insert_ctx x = {0};
    struct zsv_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.scan_engine = engines[e];
    opts.insert_header_row = "h1,h2";
    opts.row_handler = insert_row;
    opts.ctx = &x;
    if (!(x.p = zsv_new(&opts)))
      return fail("parse-bytes-insert: zsv_new");
    enum zsv_status stat = zsv_parse_bytes(x.p, (const unsigned char *)"1,2\n3,4\n", 8);
    if (stat == zsv_status_ok)
      stat = finish_bytes(x.p);
    zsv_delete(x.p);
    if (stat != zsv_status_ok || x.rows != 3 || x.cells != 2 || strcmp(x.cell[0], "h1") || strcmp(x.cell[1], "h2"))
      return fail("parse-bytes-insert: inserted header not the first row");
  }
  return 0;
}

/* ---- caller-supplied buffer ---- */

static int test_caller_buff(void) {
  int rc = 0;
  unsigned char *buff = malloc(BUFF_SIZE);
  unsigned char *row = malloc(BUFF_SIZE + 1000);
  if (!buff || !row) {
    free(buff);
    free(row);
    return fail("caller-buff: malloc");
  }
  static const size_t too_small[] = {0, BUFF_SIZE - 1};
  for (size_t k = 0; k < 2; k++) {
    struct zsv_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.buff = buff;
    opts.buffsize = too_small[k];
    opts.errf = fopen("/dev/null", "w");
    opts.errclose = (int (*)(void *))fclose;
    zsv_parser p = zsv_new(&opts);
    if (p) {
      zsv_delete(p);
      rc = fail("caller-buff: buffer under the minimum accepted");
    }
  }
  // a row longer than the buffer, with max_row_size far above it: cut inside the buffer (ASan)
  memset(row, 'r', BUFF_SIZE + 999);
  row[BUFF_SIZE + 999] = '\n';
  static const unsigned max_row_sizes[] = {0, BUFF_SIZE, UINT_MAX};
  for (size_t k = 0; k < 3; k++) {
    struct zsv_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.buff = buff;
    opts.buffsize = BUFF_SIZE;
    opts.max_row_size = max_row_sizes[k];
    opts.keep_empty_header_rows = 1;
    opts.row_handler = ignore_row;
    opts.errf = fopen("/dev/null", "w");
    opts.errclose = (int (*)(void *))fclose;
    zsv_parser p = zsv_new(&opts);
    if (!p) {
      rc = fail("caller-buff: buffer of the minimum size rejected");
      continue;
    }
    if (p->buff.size != BUFF_SIZE)
      rc = fail("caller-buff: buffer size changed");
    zsv_parse_bytes(p, row, BUFF_SIZE + 1000);
    zsv_finish(p);
    zsv_delete(p);
  }
  free(buff);
  free(row);
  return rc;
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
    {"handoff", test_handoff},
    {"handoff-rows-to-ignore", test_handoff_rows_to_ignore},
    {"handoff-abort", test_handoff_abort},
    {"handoff-fallback", test_handoff_fallback},
#ifdef ZSV_EXTRAS
    {"handoff-max-rows", test_handoff_max_rows},
#endif
    {"crlf-split", test_crlf_split},
    {"parse-bytes-insert", test_parse_bytes_insert},
    {"caller-buff", test_caller_buff},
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
