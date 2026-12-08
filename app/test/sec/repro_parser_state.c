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
 *   insert-offset: with an inserted header row, zsv_cum_scanned_length() counts input bytes only
 *   cut-skip: a row cut at the buffer size leaves skip_cells as it was, and is reported once
 *   finish-bytes: zsv_finish() after zsv_parse_bytes() gives the rows zsv_parse_more() gives
 *   cut-pull: zsv_next_row() gives the rows zsv_parse_more() gives when rows are cut at the buffer size;
 *             a cut row counts once toward max_rows and the progress count, and both stop at the same row
 *   pull-abort: after zsv_abort(), zsv_next_row() returns no further row, then zsv_status_cancelled,
 *             also after the last row of input with no final newline; at the max_rows limit, done
 *   push-abort: after zsv_abort() or max_rows, no parse function reads input or calls a handler for a
 *             later row; they return zsv_status_cancelled (overflow after an overflow_error abort)
 *   header-cells: the fast engine calls cell_handler for every cell the compat engine does when a header
 *             phase ends mid-buffer
 *   header-cells-stop: an abort or progress cancel at that header row still ends the parse, and the row
 *             keeps its cells
 *   collate-empty: header_span over rows of empty cells gives a header of empty cells
 *   offsets:  each row's zsv_cum_scanned_length() and start, and the final value, are input positions after
 *             cut rows, an unterminated last row and an unclosed quote at the end of input
 *   collate-cut: header_span counts a cut header row, and keeps a later header row's extra cells
 *   fixed-finish: fixed-width zsv_finish() after zsv_parse_bytes() gives the rows zsv_parse_more() gives, an
 *             unterminated last row included; a second zsv_finish() gives none
 *   fixed-limit: fixed-width max_rows stops at the row and with the status CSV input does, a cut row that ends
 *             the input included
 *   fixed-pull: the pull parser refuses fixed-width offsets, set before or after it starts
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
    r->stat = zsv_finish(handoff.p);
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
  zsv_finish(p);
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
      stat = zsv_finish(x.p);
    zsv_delete(x.p);
    if (stat != zsv_status_ok || x.rows != 3 || x.cells != 2 || strcmp(x.cell[0], "h1") || strcmp(x.cell[1], "h2"))
      return fail("parse-bytes-insert: inserted header not the first row");
  }
  return 0;
}

/* ---- input from memory through zsv_parse_more() ---- */

struct mem_input {
  const unsigned char *s;
  size_t len, pos;
};

static size_t mem_read(void *buff, size_t n, size_t size, void *in) {
  struct mem_input *m = in;
  size_t want = n * size, left = m->len - m->pos;
  if (want > left)
    want = left;
  memcpy(buff, m->s + m->pos, want);
  m->pos += want;
  return want;
}

enum parse_mode {
  PARSE_MORE,
  PARSE_BYTES,
  PARSE_PULL
};

/* parse all of input with zsv_parse_more(), zsv_parse_bytes() or zsv_next_row(), then zsv_finish() */
static enum zsv_status parse_all(zsv_parser p, enum parse_mode mode, struct mem_input *in, void (*pull_row)(void)) {
  enum zsv_status stat = zsv_status_ok;
  switch (mode) {
  case PARSE_MORE:
    while ((stat = zsv_parse_more(p)) == zsv_status_ok)
      ;
    break;
  case PARSE_BYTES:
    stat = zsv_parse_bytes(p, in->s, in->len);
    break;
  case PARSE_PULL:
    while ((stat = zsv_next_row(p)) == zsv_status_row)
      pull_row();
    return stat == zsv_status_done ? zsv_status_ok : stat; // zsv_next_row() finishes at end of input
  }
  if (stat != zsv_status_ok && stat != zsv_status_no_more_input)
    return stat;
  return zsv_finish(p);
}

static int quiet_errprintf(void *ctx, const char *format, ...) {
  (void)ctx;
  (void)format;
  return 0;
}

static const unsigned char parse_engines[] = {ZSV_MODE_COMPAT
#ifdef ZSV_FAST_PARSER_AVAILABLE
                                              ,
                                              ZSV_MODE_DELIM_FAST
#endif
};

// opts to parse in from memory with the engine and a BUFF_SIZE buffer (longer rows are cut), quietly, with row as
// the row handler
static void mem_opts_init(struct zsv_opts *opts, unsigned char engine, struct mem_input *in, void (*row)(void *)) {
  memset(opts, 0, sizeof(*opts));
  opts->scan_engine = engine;
  opts->buffsize = BUFF_SIZE;
  opts->max_row_size = BUFF_SIZE / 2;
  opts->errprintf = quiet_errprintf;
  opts->read = mem_read;
  opts->stream = in;
  opts->row_handler = row;
}

/* ---- zsv_cum_scanned_length() after an inserted header row ---- */

#define OFFSET_ROWS 700 // input over BUFF_SIZE: offsets across buffer reads

struct offset_ctx {
  zsv_parser p;
  size_t rows;
  size_t cum[OFFSET_ROWS + 2];   // zsv_cum_scanned_length() at each row
  size_t start[OFFSET_ROWS + 2]; // that minus zsv_row_length_raw_bytes(): the row's start
  size_t final;                  // zsv_cum_scanned_length() after the parse
};

static struct offset_ctx offset;

static void offset_row(void *ctx) {
  (void)ctx;
  if (offset.rows < sizeof(offset.cum) / sizeof(offset.cum[0])) {
    offset.cum[offset.rows] = zsv_cum_scanned_length(offset.p);
    offset.start[offset.rows] = offset.cum[offset.rows] - zsv_row_length_raw_bytes(offset.p);
  }
  offset.rows++;
}

static void offset_pull_row(void) {
  offset_row(NULL);
}

static size_t offset_abort_at;

#ifdef ZSV_EXTRAS
static int offset_progress(void *ctx, size_t cumulative_row_count) {
  (void)ctx;
  return cumulative_row_count == offset_abort_at;
}
#endif

// header and layout options for offset_run()
struct offset_hdr {
  unsigned rows_to_ignore, header_span;
  char keep_empty_header_rows;
  char fixed; // fixed-width columns ending at offsets 2 and 4
};

// hdr: header options, or NULL for none. stop_at: if not 0, end the parse at that row count, by the max_rows limit or
// (by_abort) a progress abort
static int offset_run(unsigned char engine, enum parse_mode mode, const char *insert, const struct offset_hdr *hdr,
                      size_t stop_at, int by_abort, const unsigned char *input, size_t len, struct offset_ctx *out) {
  struct mem_input in = {input, len, 0};
  memset(&offset, 0, sizeof(offset));
  struct zsv_opts opts;
  mem_opts_init(&opts, engine, &in, offset_row);
  opts.insert_header_row = insert;
  if (hdr) {
    opts.rows_to_ignore = hdr->rows_to_ignore;
    opts.header_span = hdr->header_span;
    opts.keep_empty_header_rows = hdr->keep_empty_header_rows;
  }
  offset_abort_at = 0;
#ifdef ZSV_EXTRAS
  if (!by_abort)
    opts.max_rows = stop_at;
  else if ((offset_abort_at = stop_at)) {
    opts.progress.rows_interval = 1;
    opts.progress.callback = offset_progress;
  }
#else
  (void)stop_at, (void)by_abort;
#endif
  if (!(offset.p = zsv_new(&opts)))
    return fail("offset-run: zsv_new");
  static size_t fixed_offsets[] = {2, 4};
  if (hdr && hdr->fixed && zsv_set_fixed_offsets(offset.p, 2, fixed_offsets) != zsv_status_ok) {
    zsv_delete(offset.p);
    return fail("offset-run: zsv_set_fixed_offsets");
  }
  enum zsv_status stat = parse_all(offset.p, mode, &in, offset_pull_row);
  offset.final = zsv_cum_scanned_length(offset.p);
  zsv_delete(offset.p);
  *out = offset;
#ifdef ZSV_EXTRAS
  if (stop_at && stat == (by_abort ? zsv_status_cancelled : zsv_status_max_rows_read))
    return 0; // zsv_parse_more() stopped at the limit; zsv_next_row() reports done
#endif
  return stat == zsv_status_ok ? 0 : fail("offset-run: parse failed");
}

// with an inserted header, each input row reports the input offset it reports without one; the inserted
// rows report their own offsets (the inserted text's length), also when the row limit or a progress abort ends the
// parse there
static int test_insert_offset(void) {
  static unsigned char input[OFFSET_ROWS * 16];
  size_t len = (size_t)snprintf((char *)input, sizeof(input), "a,b\n");
  for (int r = 1; r < OFFSET_ROWS; r++)
    len += (size_t)snprintf((char *)input + len, sizeof(input) - len, "%d,x%d\n", r * 7, r);
  for (size_t e = 0; e < sizeof(parse_engines); e++)
    for (enum parse_mode m = PARSE_MORE; m <= PARSE_PULL; m++) {
      static struct offset_ctx plain, inserted;
      if (offset_run(parse_engines[e], m, NULL, NULL, 0, 0, input, len, &plain) ||
          offset_run(parse_engines[e], m, "h1,h2", NULL, 0, 0, input, len, &inserted))
        return 1;
      if (plain.rows != OFFSET_ROWS || inserted.rows != OFFSET_ROWS + 1)
        return fail("insert-offset: row count");
      if (inserted.cum[0] != strlen("h1,h2")) // in every mode
        return fail("insert-offset: offset at the inserted header row");
      for (size_t r = 0; r < OFFSET_ROWS; r++)
        if (inserted.cum[r + 1] != plain.cum[r])
          return fail("insert-offset: inserted header bytes counted as input");
#ifdef ZSV_EXTRAS
      for (int by_abort = 0; by_abort < 2; by_abort++) {
        static struct offset_ctx one, two, first;
        if (offset_run(parse_engines[e], m, "h1,h2", NULL, 1, by_abort, input, len, &one) ||
            offset_run(parse_engines[e], m, "h1\nh2", NULL, 2, by_abort, input, len, &two) ||
            offset_run(parse_engines[e], m, "h1,h2", NULL, 2, by_abort, input, len, &first))
          return 1;
        if (one.rows != 1 || one.cum[0] != strlen("h1,h2") || two.rows != 2 || two.cum[0] != strlen("h1") ||
            two.cum[1] != strlen("h1\nh2") || first.rows != 2 || first.cum[1] != plain.cum[0])
          return fail("insert-offset: offset at a row that ends the parse at max_rows or a progress abort");
      }
#endif
    }
  return 0;
}

/* ---- a cut row in skip-cells mode ---- */

enum {
  CUT_ROW_INDEX = 11, // rows before the cut row: a header and ten data rows
  CUT_ROWS_AFTER = 300
};

struct cut_ctx {
  zsv_parser p;
  size_t rows;
  size_t rows_skip_off; // rows after the cut row seen with skip_cells off
  size_t warnings;      // "truncated" messages
};

static struct cut_ctx cut;

// as count's header handler: skip cells from the first data row
static void cut_row(void *ctx) {
  (void)ctx;
  if (cut.rows++ == 0)
    zsv_set_skip_cells(cut.p, 1);
  else if (cut.rows > CUT_ROW_INDEX + 2 && !cut.p->skip_cells)
    cut.rows_skip_off++;
}

static int cut_errprintf(void *ctx, const char *format, ...) {
  (void)ctx;
  if (strstr(format, "truncated"))
    cut.warnings++;
  return 0;
}

// a header, ten rows, a row of row_len bytes, then CUT_ROWS_AFTER rows
static unsigned char *cut_input(size_t row_len, size_t *len) {
  size_t cap = row_len + (CUT_ROW_INDEX + CUT_ROWS_AFTER) * 16;
  unsigned char *s = malloc(cap);
  if (!s)
    return NULL;
  size_t n = (size_t)snprintf((char *)s, cap, "h1,h2\n");
  for (int r = 1; r < CUT_ROW_INDEX; r++)
    n += (size_t)snprintf((char *)s + n, cap - n, "%d,x\n", r);
  memset(s + n, 'c', row_len);
  n += row_len;
  s[n++] = '\n';
  for (int r = 0; r < CUT_ROWS_AFTER; r++)
    n += (size_t)snprintf((char *)s + n, cap - n, "%d,\"y\"\n", r);
  *len = n;
  return s;
}

static int cut_run(unsigned char engine, unsigned rows_to_ignore, const unsigned char *input, size_t len) {
  struct mem_input in = {input, len, 0};
  memset(&cut, 0, sizeof(cut));
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = engine;
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2;
  opts.rows_to_ignore = rows_to_ignore;
  opts.row_handler = cut_row;
  opts.errprintf = cut_errprintf;
  opts.read = mem_read;
  opts.stream = &in;
  if (!(cut.p = zsv_new(&opts)))
    return fail("cut-skip: zsv_new");
  enum zsv_status stat = parse_all(cut.p, PARSE_MORE, &in, NULL);
  zsv_delete(cut.p);
  return stat == zsv_status_ok ? 0 : fail("cut-skip: parse failed");
}

/*
 * a row cut at the buffer size, after the header handler turned skip_cells on: the rows after it
 * are still scanned without cells, the cut is reported once although the row spans three buffers,
 * and the row count matches the other engine. Also with the cut row discarded by rows_to_ignore
 */
static int test_cut_skip(void) {
  size_t len;
  unsigned char *input = cut_input(BUFF_SIZE * 2 + 100, &len);
  if (!input)
    return fail("cut-skip: malloc");
  int rc = 0;
  size_t rows[sizeof(parse_engines)];
  for (size_t e = 0; e < sizeof(parse_engines) && !rc; e++) {
    if ((rc = cut_run(parse_engines[e], 0, input, len)))
      break;
    rows[e] = cut.rows;
    if (cut.rows != CUT_ROW_INDEX + 1 + CUT_ROWS_AFTER)
      rc = fail("cut-skip: row count");
    else if (cut.rows_skip_off)
      rc = fail("cut-skip: skip_cells off after the cut row");
    else if (cut.warnings != 1)
      rc = fail("cut-skip: cut reported more than once");
  }
  for (size_t e = 1; e < sizeof(parse_engines) && !rc; e++)
    if (rows[e] != rows[0])
      rc = fail("cut-skip: engines count different rows");
  free(input);

  // the cut row first, discarded by rows_to_ignore: the header after it turns skip_cells on
  input = malloc(BUFF_SIZE * 2 + 100 + CUT_ROWS_AFTER * 16);
  if (!rc && !input)
    rc = fail("cut-skip: malloc");
  if (!rc) {
    size_t n = BUFF_SIZE * 2 + 100;
    memset(input, 'c', n);
    input[n++] = '\n';
    n += (size_t)snprintf((char *)input + n, 16, "h1,h2\n");
    for (int r = 0; r < CUT_ROWS_AFTER - 1; r++)
      n += (size_t)snprintf((char *)input + n, 16, "%d,\"y\"\n", r);
    for (size_t e = 0; e < sizeof(parse_engines) && !rc; e++) {
      if ((rc = cut_run(parse_engines[e], 1, input, n)))
        break;
      if (cut.rows != CUT_ROWS_AFTER)
        rc = fail("cut-skip: rows_to_ignore row count");
      else if (cut.rows_skip_off)
        rc = fail("cut-skip: skip_cells off after a cut row discarded by rows_to_ignore");
    }
  }
  free(input);
  return rc;
}

/* ---- zsv_finish() straight after zsv_parse_bytes() ---- */

enum {
  ROWS_MAX_SUMS = 2048
};

// how the progress callback aborts at rows_ctl.abort_at
enum rows_abort_how {
  ROWS_ABORT_RETURN,   // returns 2: any nonzero value aborts
  ROWS_ABORT_CALL,     // calls zsv_abort() and returns nonzero
  ROWS_ABORT_CALL_ONLY // calls zsv_abort() and returns 0: the abort stays
};

// rows_run() controls; NULL or all zero: none
struct rows_ctl {
  size_t abort_at; // the progress callback aborts at this row count, if not 0
  enum rows_abort_how abort_how;
  int abort_cut;       // the row handler aborts at row first_cut
  unsigned long *sums; // if not NULL: sum after each row, up to ROWS_MAX_SUMS rows
};

struct rows_ctx {
  zsv_parser p;
  struct rows_ctl ctl;
  size_t rows;
  size_t last_cells; // cells in the last row
  unsigned long sum;
  unsigned long overflow_sum; // cut rows' remainders, from overflow_row_handler
  size_t last_cum;            // zsv_cum_scanned_length() at the last row
  size_t first_cut;           // 1-based index of the first row given at or after the first cut row, or 0
  enum zsv_status stat;       // the parse's result
};

static struct rows_ctx rows_seen;

static void rows_row(void *ctx) {
  (void)ctx;
  size_t n = zsv_cell_count(rows_seen.p);
  rows_seen.rows++;
  rows_seen.last_cells = n;
  rows_seen.sum = rows_seen.sum * 31 + n + 1;
  for (size_t i = 0; i < n; i++)
    rows_seen.sum = sum_cell(rows_seen.sum, zsv_get_cell(rows_seen.p, i));
  if (rows_seen.ctl.abort_cut && rows_seen.first_cut == rows_seen.rows)
    zsv_abort(rows_seen.p);
  if (rows_seen.ctl.sums && rows_seen.rows <= ROWS_MAX_SUMS)
    rows_seen.ctl.sums[rows_seen.rows - 1] = rows_seen.sum;
  rows_seen.last_cum = zsv_cum_scanned_length(rows_seen.p);
}

#ifdef ZSV_EXTRAS
static int rows_progress(void *ctx, size_t cumulative_row_count) {
  (void)ctx;
  if (cumulative_row_count != rows_seen.ctl.abort_at)
    return 0;
  if (rows_seen.ctl.abort_how != ROWS_ABORT_RETURN)
    zsv_abort(rows_seen.p);
  if (rows_seen.ctl.abort_how == ROWS_ABORT_RETURN)
    return 2;
  return rows_seen.ctl.abort_how != ROWS_ABORT_CALL_ONLY; // CALL_ONLY: the zsv_abort() alone stops
}
#endif

static void rows_overflow_row(void *parser) {
  size_t n = zsv_cell_count(parser);
  rows_seen.overflow_sum = rows_seen.overflow_sum * 31 + n + 1;
  for (size_t i = 0; i < n; i++)
    rows_seen.overflow_sum = sum_cell(rows_seen.overflow_sum, zsv_get_cell(parser, i));
}

static void rows_pull_row(void) {
  rows_row(NULL);
}

// quiet; records first_cut at the first truncation warning, which comes before the cut row is given
static int rows_errprintf(void *ctx, const char *format, ...) {
  (void)ctx;
  if (!rows_seen.first_cut && !strncmp(format, "Warning: row ", strlen("Warning: row ")))
    rows_seen.first_cut = rows_seen.rows + 1;
  return 0;
}

// parse input with opts (engine, buffer, header and row-limit options), rows_row as the row handler and
// the controls in ctl (may be NULL)
static int rows_run(struct zsv_opts opts, enum parse_mode mode, const char *input, size_t len,
                    const struct rows_ctl *ctl, struct rows_ctx *out) {
  struct mem_input in = {(const unsigned char *)input, len, 0};
  memset(&rows_seen, 0, sizeof(rows_seen));
  if (ctl)
    rows_seen.ctl = *ctl;
#ifdef ZSV_EXTRAS
  if (rows_seen.ctl.abort_at) {
    opts.progress.rows_interval = 1;
    opts.progress.callback = rows_progress;
  }
#endif
  opts.errprintf = rows_errprintf;
  opts.row_handler = rows_row;
  opts.read = mem_read;
  opts.stream = &in;
  if (!(rows_seen.p = zsv_new(&opts)))
    return fail("rows: zsv_new");
  enum zsv_status stat = parse_all(rows_seen.p, mode, &in, rows_pull_row);
  zsv_delete(rows_seen.p);
  rows_seen.stat = stat;
  *out = rows_seen;
#ifdef ZSV_EXTRAS
  if (opts.max_rows && (stat == zsv_status_max_rows_read || stat == zsv_status_cancelled))
    return 0; // zsv_parse_more() stopped at the limit; zsv_next_row() reports done
#endif
  if ((rows_seen.ctl.abort_at || rows_seen.ctl.abort_cut) && stat == zsv_status_cancelled)
    return 0;
  return stat == zsv_status_ok ? 0 : fail("rows: parse failed");
}

// zsv_parse_bytes() + zsv_finish() gives the rows zsv_parse_more() gives: no empty row after a final
// row end, and an empty last cell after a final delimiter
static int test_finish_bytes(void) {
  static const struct {
    const char *s;
    size_t rows;       // rows zsv_parse_more() gives
    size_t last_cells; // cells in the last row
  } cases[] = {
    {"a,b\n1,2\n", 2, 2},        {"a,b\r\n1,2\r\n", 2, 2}, {"a,b\n1,", 2, 2},     {"a,b\n1,2", 2, 2},
    {"a,b\n\"x\"\n", 2, 1},      {"a,b\n\n", 2, 1},        {"\n", 1, 1},          {"a,b\r", 1, 2},
    {"a,b\n1,\"\"", 2, 2},       {"a,b\n1,\n", 2, 2},      {"a,b\n1,\r\n", 2, 2}, {"a,b\n1,\"a\"\"b", 2, 2},
    {"a,b\n\"a\"\"b\"\"", 2, 1}, // unterminated last cell holding ""
  };
  char padded[256];
  for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
    for (int pad = 0; pad < 2; pad++) { // pad: past the 64-byte SIMD block
      int n = snprintf(padded, sizeof(padded), "%s%s",
                       pad ? "0123456789,0123456789,0123456789,0123456789,"
                             "0123456789,0123456789,0123456789\n"
                           : "",
                       cases[c].s);
      unsigned long first_sum = 0; // cell values must not depend on the engine
      for (size_t e = 0; e < sizeof(parse_engines); e++) {
        struct rows_ctx more, bytes;
        struct zsv_opts opts;
        memset(&opts, 0, sizeof(opts));
        opts.scan_engine = parse_engines[e];
        opts.keep_empty_header_rows = 1;
        if (rows_run(opts, PARSE_MORE, padded, (size_t)n, NULL, &more) ||
            rows_run(opts, PARSE_BYTES, padded, (size_t)n, NULL, &bytes))
          return 1;
        if (more.rows != cases[c].rows + (size_t)pad || more.last_cells != cases[c].last_cells ||
            bytes.rows != more.rows || bytes.sum != more.sum) {
          fprintf(stderr, "  input %zu, pad %d, engine %u: parse_more %zu rows, parse_bytes %zu\n", c, pad,
                  parse_engines[e], more.rows, bytes.rows);
          return fail("finish-bytes: rows differ from zsv_parse_more()");
        }
        if (e == 0)
          first_sum = more.sum;
        else if (more.sum != first_sum) {
          fprintf(stderr, "  input %zu, pad %d: engine %u cell values differ from engine %u\n", c, pad,
                  parse_engines[e], parse_engines[0]);
          return fail("finish-bytes: cell values differ between engines");
        }
      }
    }
  return 0;
}

/* ---- a row cut at the buffer size, pulled with zsv_next_row() ---- */

enum cut_pull_shape {
  CUT_PULL_MID,    // one cut row between short rows
  CUT_PULL_HEADER, // the cut row is the header
  CUT_PULL_RUN,    // three cut rows in a row
  CUT_PULL_LAST,   // the cut row is the last, without a row end
  CUT_PULL_QUOTED, // the cut row's long cell is quoted and holds a row end; quoted cells follow it
  CUT_PULL_SHAPES
};

// a header and short rows up to prefix bytes, the cut rows (a cell of long_len bytes each), then short rows
static char *cut_pull_input(enum cut_pull_shape shape, size_t prefix, size_t long_len, size_t *len) {
  size_t cap = prefix + 3 * (long_len + 32) + 64;
  char *s = malloc(cap);
  if (!s)
    return NULL;
  size_t n = 0;
  if (shape != CUT_PULL_HEADER) {
    n = (size_t)snprintf(s, cap, "a,b\n");
    while (n + 4 <= prefix)
      n += (size_t)snprintf(s + n, cap - n, "%c,%c\n", 'a' + (int)(n % 26), 'A' + (int)(n % 26));
    while (n < prefix) // a row end before the cut row's head
      s[n++] = '\n';
  }
  for (int r = 0; r < (shape == CUT_PULL_RUN ? 3 : 1); r++) {
    n += (size_t)snprintf(s + n, cap - n, shape == CUT_PULL_QUOTED ? "%d,\"q\nq" : "%d,", r + 1);
    memset(s + n, 'l', long_len);
    n += long_len;
    if (shape == CUT_PULL_QUOTED)
      n += (size_t)snprintf(s + n, cap - n, "\",t1,\"t\n2\"");
    if (shape == CUT_PULL_LAST)
      break;
    s[n++] = '\n';
  }
  if (shape != CUT_PULL_LAST)
    n += (size_t)snprintf(s + n, cap - n, "2,y\n3,z\n");
  *len = n;
  return s;
}

/*
 * One cut-pull case: zsv_parse_more() and zsv_next_row() with opts and ctl (may be NULL), limited by
 * opts.max_rows or aborted by the progress callback, on input of total rows. Both give the same rows,
 * remainders and offsets: the first expect rows of the unlimited run (full_sums). An abort cancels both; a
 * limit reached ends zsv_parse_more() (or zsv_finish()) with max_rows_read and zsv_next_row() with done
 */
static size_t cut_pull_max_rows(const struct zsv_opts *opts) {
#ifdef ZSV_EXTRAS
  return opts->max_rows;
#else
  (void)opts;
  return 0;
#endif
}

static int cut_pull_compare(struct zsv_opts opts, const char *input, size_t len, const struct rows_ctl *ctl,
                            size_t expect, const unsigned long *full_sums, size_t total, const char *what) {
  struct rows_ctx more, pull;
  if (rows_run(opts, PARSE_MORE, input, len, ctl, &more) || rows_run(opts, PARSE_PULL, input, len, ctl, &pull))
    return 1;
  size_t abort_at = ctl ? ctl->abort_at : 0;
  enum zsv_status want_more = zsv_status_ok, want_pull = zsv_status_ok; // parse_all() maps done to ok
  if (abort_at && abort_at <= total)
    want_more = want_pull = zsv_status_cancelled;
#ifdef ZSV_EXTRAS
  else if (opts.max_rows && opts.max_rows <= total)
    want_more = zsv_status_max_rows_read;
#endif
  if (pull.rows != more.rows || pull.sum != more.sum || pull.overflow_sum != more.overflow_sum ||
      pull.last_cum != more.last_cum || more.rows != expect || more.sum != (expect ? full_sums[expect - 1] : 0) ||
      more.stat != want_more || pull.stat != want_pull) {
    fprintf(stderr,
            "  %s: max_rows %zu, abort at %zu: %zu rows pulled, %zu pushed, %zu expected, statuses %d/%d, "
            "expected %d/%d\n",
            what, cut_pull_max_rows(&opts), abort_at, pull.rows, more.rows, expect, more.stat, pull.stat, want_more,
            want_pull);
    return 1;
  }
  return 0;
}

/*
 * One cut-pull input with one engine; case: bit 0 keeps empty header rows, bit 1 ignores the first row.
 * zsv_next_row() and zsv_parse_more() give the same rows; a row handler abort at the cut row, and (with
 * ZSV_EXTRAS) every row limit and progress abort (returned, or through zsv_abort()) at, around and past
 * the cut rows, stop both after the same rows. Each input row counts once
 */
static int cut_pull_case(const char *input, size_t len, unsigned char engine, unsigned k) {
  static unsigned long full_sums[ROWS_MAX_SUMS];
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = engine;
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2;
  opts.overflow_row_handler = rows_overflow_row;
  opts.keep_empty_header_rows = k & 1;
  opts.rows_to_ignore = k >> 1;
  struct rows_ctx full;
  struct rows_ctl ctl = {.sums = full_sums};
  if (rows_run(opts, PARSE_MORE, input, len, &ctl, &full) || full.rows > ROWS_MAX_SUMS ||
      cut_pull_compare(opts, input, len, NULL, full.rows, full_sums, full.rows, "all"))
    return 1;
  if (full.overflow_sum && !full.first_cut) // a cut row's rest reached overflow_row_handler
    return fail("cut-pull: no truncation warning for a cut row");

  // a row handler that aborts at the cut row (or the first row given after it) stops both there, before
  // overflow_row_handler sees that row's rest; also with a progress callback (EXTRAS) that returns 0 there
  for (int with_progress = 0; with_progress < 2 && full.first_cut && full.first_cut <= full.rows; with_progress++) {
    struct rows_ctx more, pull;
    struct rows_ctl at_cut = {.abort_cut = 1, .abort_at = with_progress ? SIZE_MAX : 0};
    if (rows_run(opts, PARSE_MORE, input, len, &at_cut, &more) ||
        rows_run(opts, PARSE_PULL, input, len, &at_cut, &pull))
      return 1;
    if (more.rows != full.first_cut || more.sum != full_sums[more.rows - 1] || pull.rows != more.rows ||
        pull.sum != more.sum || pull.overflow_sum != more.overflow_sum || more.stat != zsv_status_cancelled ||
        pull.stat != zsv_status_cancelled) {
      fprintf(stderr, "  abort at the cut row: %zu rows pushed, %zu pulled, %zu expected; statuses %d/%d\n", more.rows,
              pull.rows, full.first_cut, more.stat, pull.stat);
      return 1;
    }
  }
#ifdef ZSV_EXTRAS
  // row counts: the ignored row and skipped empty rows before the first row given, the rows up to the
  // first cut row, the cut rows and the rows after
  struct zsv_opts kept = opts;
  kept.keep_empty_header_rows = 1;
  struct rows_ctx full_kept;
  if (rows_run(kept, PARSE_MORE, input, len, NULL, &full_kept))
    return 1;
  size_t before = opts.rows_to_ignore + full_kept.rows - full.rows;
  size_t cut_at = before + (full.first_cut ? full.first_cut : 1), total = before + full.rows;
  size_t limits[] = {1,          2,          3,          cut_at - 1, cut_at, cut_at + 1,
                     cut_at + 2, cut_at + 3, cut_at + 4, total - 1,  total,  total + 1};
  for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
    size_t m = limits[i];
    if (!m)
      continue;
    size_t expect = m <= before ? 0 : m - before < full.rows ? m - before : full.rows;
    struct zsv_opts limited = opts;
    limited.max_rows = m;
    struct rows_ctl returned = {.abort_at = m}, called = {.abort_at = m, .abort_how = ROWS_ABORT_CALL},
                    call_only = {.abort_at = m, .abort_how = ROWS_ABORT_CALL_ONLY};
    if (cut_pull_compare(limited, input, len, NULL, expect, full_sums, total, "row limit") ||
        cut_pull_compare(opts, input, len, &returned, expect, full_sums, total, "progress abort") ||
        cut_pull_compare(opts, input, len, &called, expect, full_sums, total, "progress zsv_abort()") ||
        cut_pull_compare(opts, input, len, &call_only, expect, full_sums, total, "progress zsv_abort(), 0"))
      return 1;
  }
#endif
  return 0;
}

/*
 * zsv_next_row() gives the rows zsv_parse_more() gives when rows are cut at the buffer size: the cut
 * row's head as one row, the same remainder to overflow_row_handler and the same offsets. Cut rows at
 * and around buffer boundaries, in a run, as the header and as the last row without a row end; each
 * engine and cut_pull_case() case
 */
static int test_cut_pull(void) {
  static const size_t prefixes[] = {0, 5, 100, BUFF_SIZE - 3, BUFF_SIZE - 1, BUFF_SIZE, BUFF_SIZE + 7};
  static const size_t long_lens[] = {BUFF_SIZE - 2, BUFF_SIZE, BUFF_SIZE + 1, 2 * BUFF_SIZE, 3 * BUFF_SIZE + 5};
  for (int shape = 0; shape < CUT_PULL_SHAPES; shape++)
    for (size_t pi = 0; pi < sizeof(prefixes) / sizeof(prefixes[0]); pi++)
      for (size_t li = 0; li < sizeof(long_lens) / sizeof(long_lens[0]); li++) {
        size_t len;
        char *input = cut_pull_input((enum cut_pull_shape)shape, prefixes[pi], long_lens[li], &len);
        if (!input)
          return fail("cut-pull: malloc");
        for (size_t e = 0; e < sizeof(parse_engines); e++)
          for (unsigned k = 0; k < 4; k++)
            if (cut_pull_case(input, len, parse_engines[e], k)) {
              fprintf(stderr, "  shape %d, prefix %zu, long row %zu, engine %u, case %u\n", shape, prefixes[pi],
                      long_lens[li], parse_engines[e], k);
              free(input);
              return fail("cut-pull: rows differ");
            }
        free(input);
      }
  return 0;
}

/* ---- zsv_abort() between pulled rows ---- */

// zsv_abort() before the first zsv_next_row() or after any row returned: no further row, then cancelled;
// with and without an inserted header row, each engine
static int test_pull_abort(void) {
  static const char *const inputs[] = {"a,b\n1,2\n3,4\n", "a,b\n1,2\n3,4"};
  for (size_t i = 0; i < sizeof(inputs) / sizeof(*inputs); i++)
    for (size_t e = 0; e < sizeof(parse_engines); e++)
      for (int ins = 0; ins < 2; ins++)
        for (size_t after = 0; after <= 3 + (size_t)ins; after++) { // to the last row
          struct mem_input in = {(const unsigned char *)inputs[i], strlen(inputs[i]), 0};
          struct zsv_opts opts;
          memset(&opts, 0, sizeof(opts));
          opts.scan_engine = parse_engines[e];
          opts.insert_header_row = ins ? "h1,h2" : NULL;
          opts.read = mem_read;
          opts.stream = &in;
          zsv_parser p = zsv_new(&opts);
          if (!p)
            return fail("pull-abort: zsv_new");
          size_t rows = 0;
          enum zsv_status stat = zsv_status_row;
          while (rows < after && (stat = zsv_next_row(p)) == zsv_status_row)
            rows++;
          zsv_abort(p);
          if (stat == zsv_status_row)
            stat = zsv_next_row(p);
          enum zsv_status again = zsv_next_row(p);
          zsv_delete(p);
          if (rows != after || stat != zsv_status_cancelled || again != zsv_status_cancelled) {
            fprintf(stderr, "  input %zu, engine %u, insert %d, abort after %zu rows: %zu rows, statuses %d %d\n", i,
                    parse_engines[e], ins, after, rows, stat, again);
            return fail("pull-abort: a row or status after zsv_abort()");
          }
        }
#ifdef ZSV_EXTRAS
  // zsv_abort() after the row at the max_rows limit: done, as push reports max_rows_read
  for (size_t i = 0; i < sizeof(inputs) / sizeof(*inputs); i++)
    for (size_t e = 0; e < sizeof(parse_engines); e++)
      for (size_t limit = 1; limit <= 3; limit++) {
        struct mem_input in = {(const unsigned char *)inputs[i], strlen(inputs[i]), 0};
        struct zsv_opts opts;
        memset(&opts, 0, sizeof(opts));
        opts.scan_engine = parse_engines[e];
        opts.max_rows = limit;
        opts.read = mem_read;
        opts.stream = &in;
        zsv_parser p = zsv_new(&opts);
        if (!p)
          return fail("pull-abort: zsv_new");
        size_t rows = 0;
        while (rows < limit && zsv_next_row(p) == zsv_status_row)
          rows++;
        zsv_abort(p);
        enum zsv_status stat = zsv_next_row(p);
        enum zsv_status again = zsv_next_row(p);
        zsv_delete(p);
        if (rows != limit || stat != zsv_status_done || again != zsv_status_done) {
          fprintf(stderr, "  input %zu, engine %u, max_rows %zu: %zu rows, statuses %d %d\n", i, parse_engines[e],
                  limit, rows, stat, again);
          return fail("pull-abort: zsv_abort() at the max_rows limit");
        }
      }
#endif
  return 0;
}

/* ---- zsv_abort() in push mode ---- */

static struct {
  zsv_parser p;
  size_t abort_at; // the cell handler aborts at this cell count; 0: never
  size_t cells, rows, reads;
  size_t reads_at_abort; // reads when the abort came; SIZE_MAX: no abort yet
  size_t late_calls;     // handler calls after the abort, from a buffer read after it
} push_abort;

static size_t push_abort_read(void *buff, size_t n, size_t size, void *in) {
  push_abort.reads++;
  return mem_read(buff, n, size, in);
}

static void push_abort_note(void) {
  if (push_abort.reads > push_abort.reads_at_abort)
    push_abort.late_calls++;
}

static void push_abort_cell(void *ctx, unsigned char *s, size_t n) {
  (void)ctx, (void)s, (void)n;
  push_abort_note();
  if (++push_abort.cells == push_abort.abort_at) {
    zsv_abort(push_abort.p);
    push_abort.reads_at_abort = push_abort.reads;
  }
}

static void push_abort_row(void *ctx) {
  (void)ctx;
  push_abort_note();
  push_abort.rows++;
}

static zsv_parser push_abort_new(const char *input, size_t len, struct mem_input *in, unsigned char engine,
                                 size_t max_rows, char overflow_error) {
  *in = (struct mem_input){(const unsigned char *)input, len, 0};
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = engine;
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2;
  opts.keep_empty_header_rows = 1; // no header phase: the cell handler runs from the first row
#ifdef ZSV_EXTRAS
  opts.max_rows = max_rows;
#else
  (void)max_rows;
#endif
  if (overflow_error) {
    opts.max_columns = 1;
    opts.overflow_error = 1;
    opts.errf = fopen("/dev/null", "w");
    opts.errclose = (int (*)(void *))fclose;
  }
  opts.read = push_abort_read;
  opts.stream = in;
  opts.cell_handler = push_abort_cell;
  opts.row_handler = push_abort_row;
  memset(&push_abort, 0, sizeof(push_abort));
  push_abort.reads_at_abort = SIZE_MAX;
  return push_abort.p = zsv_new(&opts);
}

// After zsv_abort(), zsv_parse_more(), zsv_parse_bytes() and zsv_finish() read no further input, call no
// handler for it and return zsv_status_cancelled (zsv_status_overflow after an overflow_error abort): an
// abort before the first call, and a cell handler abort at each cell of rows that span buffer ends (the
// rest of the aborted row may still be delivered from its buffer); one zsv_parse_bytes() call of the whole
// input makes the handler calls zsv_parse_more() makes. After max_rows a further call parses
// nothing (the fast engine would scan from stale offsets)
static int test_push_abort(void) {
  // 9700 bytes: rows across the ends of 4096-byte buffers, each with its first cell (10 bytes) whole in
  // the buffer where the row starts
  enum {
    ROWS = 100,
    ROW_LEN = 97,
    CELLS = 2 * ROWS
  };
  static char input[ROWS * ROW_LEN];
  for (size_t r = 0; r < ROWS; r++) {
    memset(input + r * ROW_LEN, 'a' + r % 26, ROW_LEN - 1);
    input[r * ROW_LEN + 10] = ',';
    input[r * ROW_LEN + ROW_LEN - 1] = '\n';
  }
  struct mem_input in;
  static const unsigned char bytes[] = "x,y\n";
  for (size_t e = 0; e < sizeof(parse_engines); e++) {
    size_t cut_short = 0;                    // aborts in a row that then ended in a later buffer
    for (size_t at = 0; at <= CELLS; at++) { // at 0: zsv_abort() before the first zsv_parse_more()
      zsv_parser p = push_abort_new(input, sizeof(input), &in, parse_engines[e], 0, 0);
      if (!p)
        return fail("push-abort: zsv_new");
      push_abort.abort_at = at;
      if (!at) {
        zsv_abort(p);
        push_abort.reads_at_abort = 0;
      }
      enum zsv_status stat;
      while ((stat = zsv_parse_more(p)) == zsv_status_ok)
        ;
      enum zsv_status again = zsv_parse_more(p);
      enum zsv_status by_bytes = zsv_parse_bytes(p, bytes, sizeof(bytes) - 1);
      enum zsv_status fin = zsv_finish(p);
      zsv_delete(p);
      size_t row_of_abort = (at + 1) / 2; // rows up to the aborted one; 0 for at 0
      if (push_abort.rows < row_of_abort)
        cut_short++;
      if (stat != zsv_status_cancelled || again != zsv_status_cancelled || by_bytes != zsv_status_cancelled ||
          fin != zsv_status_cancelled || push_abort.late_calls || push_abort.rows > row_of_abort ||
          push_abort.rows + 1 < row_of_abort) {
        fprintf(stderr, "  engine %u, abort at cell %zu: %zu rows, %zu late calls, statuses %d %d %d %d\n",
                parse_engines[e], at, push_abort.rows, push_abort.late_calls, stat, again, by_bytes, fin);
        return fail("push-abort: a handler call or status after zsv_abort()");
      }
      // the whole input in one zsv_parse_bytes() call: the handler calls zsv_parse_more() gave
      size_t cells = push_abort.cells, rows = push_abort.rows;
      if (!(p = push_abort_new(input, sizeof(input), &in, parse_engines[e], 0, 0)))
        return fail("push-abort: zsv_new");
      push_abort.abort_at = at;
      if (!at)
        zsv_abort(p);
      stat = zsv_parse_bytes(p, (const unsigned char *)input, sizeof(input));
      fin = zsv_finish(p);
      zsv_delete(p);
      if (stat != zsv_status_cancelled || fin != zsv_status_cancelled || push_abort.cells != cells ||
          push_abort.rows != rows) {
        fprintf(stderr, "  engine %u, abort at cell %zu: parse_bytes %zu cells, %zu rows; parse_more %zu, %zu\n",
                parse_engines[e], at, push_abort.cells, push_abort.rows, cells, rows);
        return fail("push-abort: zsv_parse_bytes() handler calls after zsv_abort()");
      }
    }
    if (!cut_short) // the case above for a row that spans a buffer end: input layout check
      return fail("push-abort: no abort fell in a row that spans a buffer end");

#ifdef ZSV_EXTRAS
    { // max_rows: a further zsv_parse_more() reads nothing
      zsv_parser p = push_abort_new(input, sizeof(input), &in, parse_engines[e], 5, 0);
      if (!p)
        return fail("push-abort: zsv_new");
      enum zsv_status stat;
      while ((stat = zsv_parse_more(p)) == zsv_status_ok)
        ;
      size_t reads = push_abort.reads;
      enum zsv_status again = zsv_parse_more(p);
      zsv_delete(p);
      if (stat != zsv_status_max_rows_read || again != zsv_status_cancelled || push_abort.reads != reads ||
          push_abort.rows != 5) {
        fprintf(stderr, "  engine %u, max_rows: %zu rows, statuses %d %d\n", parse_engines[e], push_abort.rows, stat,
                again);
        return fail("push-abort: zsv_parse_more() after max_rows");
      }
    }
#endif

    // an overflow_error abort: each later call reports the overflow again
    zsv_parser p = push_abort_new(input, sizeof(input), &in, parse_engines[e], 0, 1);
    if (!p)
      return fail("push-abort: zsv_new");
    enum zsv_status stat;
    while ((stat = zsv_parse_more(p)) == zsv_status_ok)
      ;
    enum zsv_status again = zsv_parse_more(p);
    enum zsv_status by_bytes = zsv_parse_bytes(p, bytes, sizeof(bytes) - 1);
    enum zsv_status fin = zsv_finish(p);
    zsv_delete(p);
    if (stat != zsv_status_overflow || again != zsv_status_overflow || by_bytes != zsv_status_overflow ||
        fin != zsv_status_overflow) {
      fprintf(stderr, "  engine %u, overflow_error: statuses %d %d %d %d\n", parse_engines[e], stat, again, by_bytes,
              fin);
      return fail("push-abort: a call after an overflow_error abort");
    }
  }
  return 0;
}

/* ---- cell_handler after a header phase ---- */

static struct {
  zsv_parser p;
  char log[1 << 16];
  size_t len;
  int full;
} hcells;

static void hcells_put(const unsigned char *s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] != '"') { // the log drops quotes: compat unquotes cells and the fast engine keeps them raw
      if (hcells.len + 1 >= sizeof(hcells.log)) {
        hcells.full = 1;
        return;
      }
      hcells.log[hcells.len++] = (char)s[i];
    }
}

static void hcells_cell(void *ctx, unsigned char *s, size_t n) {
  (void)ctx;
  hcells_put((const unsigned char *)"[", 1);
  hcells_put(s, n);
  hcells_put((const unsigned char *)"]", 1);
}

static void hcells_row(void *ctx) {
  (void)ctx;
  char n[32]; // "#<stored cell count>\n"
  hcells_put((const unsigned char *)n, (size_t)snprintf(n, sizeof(n), "#%zu\n", zsv_cell_count(hcells.p)));
}

// warnings (a cut row's number) go to the log
static int hcells_errprintf(void *ctx, const char *format, ...) {
  (void)ctx;
  char msg[256];
  va_list ap;
  va_start(ap, format);
  int n = vsnprintf(msg, sizeof(msg), format, ap);
  va_end(ap);
  if (n > 0)
    hcells_put((const unsigned char *)msg, (size_t)n < sizeof(msg) ? (size_t)n : sizeof(msg) - 1);
  return n;
}

// a row of len bytes, cells of 10, cut at the buffer size
static size_t hcells_long_row(char *buff, size_t size, size_t len, const char *eol) {
  if (len + 3 > size)
    return 0;
  for (size_t i = 0; i < len; i++)
    buff[i] = i % 11 == 10 ? ',' : 'z';
  return len + (size_t)snprintf(buff + len, size - len, "%s", eol);
}

// header-phase rows (prefix), the header, then rows; quoted cells every 7th row. cut_shape: 1, the 6th row is
// cut at the buffer size; 2, the header is cut
static size_t hcells_input(char *buff, size_t size, const char *prefix, size_t pad, const char *eol, int cut_shape) {
  size_t n = (size_t)snprintf(buff, size, "%s%.*s", prefix, (int)pad,
                              "0123456789012345678901234567890123456789012345678901234567890123456789");
  if (cut_shape == 2)
    n += hcells_long_row(buff + n, size - n, BUFF_SIZE + 100, eol);
  else
    n += (size_t)snprintf(buff + n, size - n, "h1,h2,h3%s", eol);
  for (size_t r = 0; r < 300 && n < size; r++) {
    if (r == 5 && cut_shape == 1)
      n += hcells_long_row(buff + n, size - n, BUFF_SIZE + 100, eol);
    else if (r % 7 == 3)
      n += (size_t)snprintf(buff + n, size - n, "r%zu,\"q,%zu\",%.*s%s", r, r, (int)(r % 23), "abcdefghijklmnopqrstuvw",
                            eol);
    else
      n +=
        (size_t)snprintf(buff + n, size - n, "r%zu,%.*s,x%s", r, (int)(r % 31), "abcdefghijklmnopqrstuvwxyz01234", eol);
  }
  return n < size ? n : size;
}

// The fast engine calls cell_handler for every cell the compat engine calls it for, when a header phase
// (empty header rows, rows_to_ignore, header_span) ends mid-buffer: at any offset in a 64-byte block or
// the scalar tail, LF and CRLF, through zsv_parse_more() and zsv_parse_bytes(); with a cut row after it, or a cut
// header
static int test_header_cells(void) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
  static const struct {
    const char *prefix;
    char keep;
    unsigned ignore, span;
  } phases[] = {
    {"", 1, 0, 0},           // no header phase
    {"\n,\n", 0, 0, 0},      // empty header rows
    {"j1\nj2\n", 1, 2, 0},   // rows_to_ignore
    {"j1\n\n", 0, 1, 0},     // rows_to_ignore, then an empty header row
    {"j\"1\nj2\n", 1, 2, 0}, // a stray quote: compat parses from it, header end included
    {"g1,g2,g3\n", 1, 0, 2}, // header_span
  };
  static char input[20480];
  static char first[sizeof(hcells.log)];
  for (size_t ph = 0; ph < sizeof(phases) / sizeof(phases[0]); ph++)
    for (size_t pad = 0; pad < 70; pad += 3)
      for (int crlf = 0; crlf < 2; crlf++)
        for (int cut_shape = 0; cut_shape < 3; cut_shape++)
          for (int utf8 = 0; utf8 < 2; utf8++) // UTF-8 replacement: the loop does per-cell work from the start
            for (enum parse_mode mode = PARSE_MORE; mode <= PARSE_BYTES; mode++) {
              size_t len = hcells_input(input, sizeof(input), phases[ph].prefix, pad, crlf ? "\r\n" : "\n", cut_shape);
              size_t first_len = 0;
              for (size_t e = 0; e < sizeof(parse_engines); e++) {
                struct mem_input in = {(const unsigned char *)input, len, 0};
                struct zsv_opts opts;
                memset(&opts, 0, sizeof(opts));
                opts.scan_engine = parse_engines[e];
                opts.buffsize = BUFF_SIZE;
                opts.max_row_size = BUFF_SIZE / 2;
                opts.keep_empty_header_rows = phases[ph].keep;
                opts.malformed_utf8_replace = utf8 ? '?' : 0;
                opts.rows_to_ignore = phases[ph].ignore;
                opts.header_span = phases[ph].span;
                opts.read = mem_read;
                opts.stream = &in;
                opts.cell_handler = hcells_cell;
                opts.row_handler = hcells_row;
                opts.errprintf = hcells_errprintf;
                hcells.len = 0;
                hcells.full = 0;
                zsv_parser p = hcells.p = zsv_new(&opts);
                if (!p)
                  return fail("header-cells: zsv_new");
                enum zsv_status stat = parse_all(p, mode, &in, NULL);
                zsv_delete(p);
                if (stat != zsv_status_ok || hcells.full)
                  return fail("header-cells: parse failed");
                hcells.log[hcells.len] = '\0';
                if (cut_shape && !strstr(hcells.log, "truncated"))
                  return fail("header-cells: no row was cut");
                if (e == 0) {
                  memcpy(first, hcells.log, hcells.len);
                  first_len = hcells.len;
                } else if (hcells.len != first_len || memcmp(first, hcells.log, first_len)) {
                  size_t at = 0;
                  while (at < first_len && at < hcells.len && first[at] == hcells.log[at])
                    at++;
                  fprintf(
                    stderr,
                    "  phase %zu, pad %zu, crlf %d, cut_shape %d, utf8 %d, mode %d: engine %u differs at byte %zu\n",
                    ph, pad, crlf, cut_shape, utf8, (int)mode, parse_engines[e], at);
                  return fail("header-cells: cell_handler calls differ from the compat engine");
                }
              }
            }
#endif
  return 0;
}

static struct {
  zsv_parser p;
  size_t cells, rows;
  size_t abort_row; // the row handler aborts at this row; 0: never
} hstop;

static void hstop_cell(void *ctx, unsigned char *s, size_t n) {
  (void)ctx, (void)s, (void)n;
  hstop.cells++;
}

static void hstop_row(void *ctx) {
  (void)ctx;
  if (++hstop.rows == hstop.abort_row)
    zsv_abort(hstop.p);
}

#ifdef ZSV_EXTRAS
static int hstop_progress(void *ctx, size_t cumulative_row_count) {
  (void)ctx;
  return cumulative_row_count == 3; // the header, after two empty rows
}
#endif

// A zsv_abort() from the row handler for the header that ends a header phase, or a progress callback that
// cancels at it, ends the parse there: the handoff that the header's cell_handler needs does not undo it
static int test_header_cells_stop(void) {
  static char input[20480];
  size_t len = hcells_input(input, sizeof(input), "\n,\n", 0, "\n", 0);
  for (size_t e = 0; e < sizeof(parse_engines); e++)
    for (int by_progress = 0; by_progress < 2; by_progress++) {
      struct mem_input in = {(const unsigned char *)input, len, 0};
      struct zsv_opts opts;
      memset(&opts, 0, sizeof(opts));
      opts.scan_engine = parse_engines[e];
      opts.buffsize = BUFF_SIZE;
      opts.max_row_size = BUFF_SIZE / 2;
      opts.errprintf = quiet_errprintf;
      opts.read = mem_read;
      opts.stream = &in;
      opts.cell_handler = hstop_cell;
      opts.row_handler = hstop_row;
      memset(&hstop, 0, sizeof(hstop));
      if (by_progress) {
#ifdef ZSV_EXTRAS
        opts.progress.rows_interval = 1;
        opts.progress.callback = hstop_progress;
#else
        continue;
#endif
      } else
        hstop.abort_row = 1;
      if (!(hstop.p = zsv_new(&opts)))
        return fail("header-cells-stop: zsv_new");
      enum zsv_status stat = parse_all(hstop.p, PARSE_MORE, &in, NULL);
      size_t kept = zsv_cell_count(hstop.p); // the aborted row keeps its cells, as in compat
      zsv_delete(hstop.p);
      if (stat != zsv_status_cancelled || hstop.rows != 1 || hstop.cells != 3 || kept != 3) {
        fprintf(stderr, "  engine %u, by_progress %d: status %d, %zu rows, %zu cells, %zu kept\n", parse_engines[e],
                by_progress, stat, hstop.rows, hstop.cells, kept);
        return fail("header-cells-stop: the parse went on after the header, or the row lost its cells");
      }
    }
  return 0;
}

// header_span over rows whose cells are all empty: the merged header has empty cells (UBSan: no null
// pointer arithmetic), then the data rows follow
static int test_collate_empty(void) {
  static const char input[] = ",\n,\na,b\n";
  for (size_t e = 0; e < sizeof(parse_engines); e++) {
    struct mem_input in = {(const unsigned char *)input, sizeof(input) - 1, 0};
    struct zsv_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.scan_engine = parse_engines[e];
    opts.keep_empty_header_rows = 1;
    opts.header_span = 2;
    opts.read = mem_read;
    opts.stream = &in;
    opts.cell_handler = hcells_cell;
    opts.row_handler = hcells_row;
    hcells.len = 0;
    hcells.full = 0;
    zsv_parser p = hcells.p = zsv_new(&opts);
    if (!p)
      return fail("collate-empty: zsv_new");
    enum zsv_status stat = parse_all(p, PARSE_MORE, &in, NULL);
    zsv_delete(p);
    hcells.log[hcells.len] = '\0';
    if (stat != zsv_status_ok || strcmp(hcells.log, "[][]#2\n[a][b]#2\n")) {
      fprintf(stderr, "  engine %u: status %d, log:\n%s", parse_engines[e], stat, hcells.log);
      return fail("collate-empty: wrong rows");
    }
  }
  return 0;
}

/* ---- absolute row offsets ---- */

// a header, a short row, a row of long_len bytes, short rows; eol between rows; the last row ends with eol if
// last_eol. Returns the length
static size_t offs_input(char *s, size_t cap, size_t long_len, int long_first, const char *eol, int last_eol) {
  size_t n = 0;
  if (!long_first)
    n += (size_t)snprintf(s + n, cap - n, "a,b%s1,2%s", eol, eol);
  for (size_t i = 0; i < long_len; i++)
    s[n++] = i ? 'x' : 'L';
  n += (size_t)snprintf(s + n, cap - n, ",y%s3,4%s5,6%s", eol, eol, last_eol ? eol : "");
  return n;
}

/*
 * Parse input with offset_run() and check each given row's offsets against the input: row k is line k + skip
 * (the rows that rows_to_ignore and header_span take), starts at the line's start and (unless it is cut at the
 * buffer size) ends at the line's end; after the parse, zsv_cum_scanned_length() is the input length
 */
static int offs_check(const char *input, size_t len, unsigned char engine, enum parse_mode mode, int fixed,
                      unsigned rows_to_ignore, unsigned header_span) {
  static struct offset_ctx got;
  struct offset_hdr hdr = {rows_to_ignore, header_span, 1, (char)fixed};
  if (offset_run(engine, mode, NULL, &hdr, 0, 0, (const unsigned char *)input, len, &got))
    return 1;
  size_t skip = rows_to_ignore + (header_span > 1 ? header_span - 1 : 0), line = 0, rows = 0;
  for (size_t pos = 0; pos < len; line++) {
    const char *nl = memchr(input + pos, '\n', len - pos);
    size_t next = nl ? (size_t)(nl - input) + 1 : len;
    size_t end = nl ? next - 1 - (next >= 2 + pos && input[next - 2] == '\r') : len;
    if (line >= skip) {
      size_t r = rows++;
      if (r < got.rows && (got.start[r] != pos || (end - pos < BUFF_SIZE && got.cum[r] != end))) {
        fprintf(stderr, "  row %zu: offsets %zu..%zu, expected %zu..%zu (fixed %d, ignore %u, span %u)\n", r,
                got.start[r], got.cum[r], pos, end, fixed, rows_to_ignore, header_span);
        return fail("offsets: wrong row offsets");
      }
    }
    pos = next;
  }
  if (got.rows != rows || got.final != len) {
    fprintf(stderr, "  %zu rows, expected %zu; final offset %zu, expected %zu\n", got.rows, rows, got.final, len);
    return fail("offsets: wrong row count or final offset");
  }
  return 0;
}

// each given row's start and end, and the final offset, are input positions: after rows cut at the buffer size
// (once or more; a returned pulled cut row too), with an unterminated last row, and with an unclosed quote at
// the end of input (the parser closes it); in each engine and parse mode, in header phases, and in fixed mode
// (push parsing only)
static int test_offsets(void) {
  static char input[4 * BUFF_SIZE + 64];
  static const size_t long_lens[] = {BUFF_SIZE, BUFF_SIZE + 1, 3 * BUFF_SIZE + 5};
  static const char *const tails[] = {
    "a,b\n1,\"x", "a,b\n1,\"x\"\"y\"\"z", "a,b\n1,\"x\"", "a,b\n1,\"x\"\"", "a,b\n1,\"\"", "a,\"b", "\"a",
  };
  for (size_t e = 0; e < sizeof(parse_engines); e++)
    for (enum parse_mode m = PARSE_MORE; m <= PARSE_PULL; m++) {
      for (size_t li = 0; li < sizeof(long_lens) / sizeof(long_lens[0]); li++)
        for (int shape = 0; shape < 6; shape++) { // bit 0: final eol; bit 1: CRLF; 4: the long row first
          size_t len =
            offs_input(input, sizeof(input), long_lens[li], shape >= 4, shape & 2 ? "\r\n" : "\n", shape & 1);
          if (offs_check(input, len, parse_engines[e], m, 0, 0, 0) ||
              offs_check(input, len, parse_engines[e], m, 0, 1, 0) || // the cut row ignored when it is first
              offs_check(input, len, parse_engines[e], m, 0, 0, 2) ||
              // fixed mode (one engine), which the pull parser refuses
              (e == 0 && m != PARSE_PULL && offs_check(input, len, parse_engines[e], m, 1, 0, 0))) {
            fprintf(stderr, "  engine %u, mode %d, long row %zu, shape %d\n", parse_engines[e], m, long_lens[li],
                    shape);
            return 1;
          }
        }
      for (size_t t = 0; t < sizeof(tails) / sizeof(tails[0]); t++)
        if (offs_check(tails[t], strlen(tails[t]), parse_engines[e], m, 0, 0, 0)) {
          fprintf(stderr, "  engine %u, mode %d, input %s\n", parse_engines[e], m, tails[t]);
          return 1;
        }
      // an unclosed quoted cell to the end of a full buffer, after a row end in the same buffer
      for (int pairs = 0; pairs < 2; pairs++) {
        size_t len = (size_t)snprintf(input, sizeof(input), "a,b\n1,\"");
        for (; len < BUFF_SIZE; len++)
          input[len] = pairs && len % 3 ? '"' : 'x';
        if (offs_check(input, len, parse_engines[e], m, 0, 0, 0)) {
          fprintf(stderr, "  engine %u, mode %d, unclosed quote to the buffer end, pairs %d\n", parse_engines[e], m,
                  pairs);
          return 1;
        }
      }
    }
  return 0;
}

/* ---- header_span with cut rows and uneven rows ---- */

static struct {
  zsv_parser p;
  char log[512];
  size_t len;
} coll;

static void coll_put(const char *s, size_t n) {
  if (n > sizeof(coll.log) - 1 - coll.len)
    n = sizeof(coll.log) - 1 - coll.len;
  memcpy(coll.log + coll.len, s, n);
  coll.len += n;
  coll.log[coll.len] = '\0';
}

// each cell as [value], a run of more than 8 x's as x{count}, "*" after a cell the parser marks quoted
static void coll_row(void *ctx) {
  (void)ctx;
  for (size_t i = 0, n = zsv_cell_count(coll.p); i < n; i++) {
    struct zsv_cell c = zsv_get_cell(coll.p, i);
    coll_put("[", 1);
    for (size_t j = 0; j < c.len;) {
      size_t run = 0;
      while (j + run < c.len && c.str[j + run] == 'x')
        run++;
      if (run > 8) {
        char b[32];
        coll_put(b, (size_t)snprintf(b, sizeof(b), "x{%zu}", run));
        j += run;
      } else
        coll_put((const char *)c.str + j++, 1);
    }
    coll_put(c.quoted ? "]*" : "]", c.quoted ? 2 : 1);
  }
  coll_put("\n", 1);
}

static void coll_pull_row(void) {
  coll_row(NULL);
}

// header rows collated by header_span: every header row counts toward the span, a cut header row with its head
// (the rest is dropped), and a later header row may have more cells than earlier ones; with rows_to_ignore and
// an inserted header row; header_span 1 is a plain header row
static int test_collate_cut(void) {
  static char long_row[5000 + 1];
  memset(long_row, 'x', 5000);
  static const struct {
    const char *head, *rest; // input: head, long_row (if rest), rest
    unsigned span, ignore;
    const char *insert, *expect;
  } cases[] = {
    {"a,b\n", ",y\ne,f\n1,2\n", 3, 0, NULL, "[a x{4096} e]*[b f]*\n[1][2]\n"},
    {"", ",y\nc,d\ne,f\n", 2, 0, NULL, "[x{4096} c]*[d]*\n[e][f]\n"},
    {"skip\na,b\n", ",y\ne,f\n1,2\n", 3, 1, NULL, "[a x{4096} e]*[b f]*\n[1][2]\n"},
    {"a\nc,d\ne,f\n1,2\n", NULL, 3, 0, NULL, "[a c e]*[d f]*\n[1][2]\n"},
    {"a\nc,\"d\"\"q\"\ne,\"f\"\n1,2\n", NULL, 3, 0, NULL, "[a c e]*[d\"q f]*\n[1][2]\n"},
    {"skip\na,b\nc,d\n1,2\n", NULL, 2, 1, NULL, "[a c]*[b d]*\n[1][2]\n"},
    {"a,b\n1,2\n", NULL, 2, 0, "h1,h2", "[h1 a]*[h2 b]*\n[1][2]\n"},
    {"a,b\nc,d\n", NULL, 1, 0, NULL, "[a][b]\n[c][d]\n"},
  };
  static char input[8192];
  for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
    int n = snprintf(input, sizeof(input), "%s%s%s", cases[c].head, cases[c].rest ? long_row : "",
                     cases[c].rest ? cases[c].rest : "");
    for (size_t e = 0; e < sizeof(parse_engines); e++)
      for (enum parse_mode m = PARSE_MORE; m <= PARSE_PULL; m++) {
        struct mem_input in = {(const unsigned char *)input, (size_t)n, 0};
        struct zsv_opts opts;
        mem_opts_init(&opts, parse_engines[e], &in, coll_row);
        opts.header_span = cases[c].span;
        opts.rows_to_ignore = cases[c].ignore;
        opts.insert_header_row = cases[c].insert;
        coll.len = 0;
        coll.log[0] = '\0';
        if (!(coll.p = zsv_new(&opts)))
          return fail("collate-cut: zsv_new");
        enum zsv_status stat = parse_all(coll.p, m, &in, coll_pull_row);
        zsv_delete(coll.p);
        if (stat != zsv_status_ok || strcmp(coll.log, cases[c].expect)) {
          fprintf(stderr, "  case %zu, engine %u, mode %d: status %d, rows:\n%s  expected:\n%s", c, parse_engines[e], m,
                  stat, coll.log, cases[c].expect);
          return fail("collate-cut: wrong header or rows");
        }
      }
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

/* ---- fixed-width mode: zsv_finish(), max_rows and the pull parser ---- */

#define FX_PIECE_WHOLE SIZE_MAX // fx_run(): zsv_parse_bytes() takes all of the input in one call

static size_t fx_offsets[] = {2, 4}; // the cell ends the inputs below are built for

struct fx_ctx {
  zsv_parser p;
  size_t rows;
  unsigned long sum;
  size_t last_start; // zsv_cum_scanned_length() - zsv_row_length_raw_bytes() at the last row
  size_t completed;  // completed callback calls
};

static void fx_row(void *ctx) {
  struct fx_ctx *fx = ctx;
  size_t n = zsv_cell_count(fx->p);
  fx->rows++;
  fx->sum = fx->sum * 31 + n + 1;
  for (size_t i = 0; i < n; i++)
    fx->sum = sum_cell(fx->sum, zsv_get_cell(fx->p, i));
  fx->last_start = zsv_cum_scanned_length(fx->p) - zsv_row_length_raw_bytes(fx->p);
}

#ifdef ZSV_EXTRAS
static void fx_completed(void *ctx, int code) {
  (void)code;
  ((struct fx_ctx *)ctx)->completed++;
}
#endif

struct fx_result {
  enum zsv_status stat; // the first status other than ok and no_more_input, from the parse or zsv_finish()
  size_t rows;
  unsigned long sum;
  size_t last_start;
  size_t final_cum;     // zsv_cum_scanned_length() after zsv_finish()
  size_t refinish_rows; // rows a second zsv_finish() gave
  size_t completed;
};

// parse input fixed-width with fx_offsets if fixed, else as CSV. piece 0: zsv_parse_more(), else zsv_parse_bytes()
// piece bytes at a time. Then zsv_finish() twice
static int fx_run(struct zsv_opts opts, int fixed, size_t piece, const char *input, size_t len, struct fx_result *out) {
  struct mem_input in = {(const unsigned char *)input, len, 0};
  struct fx_ctx fx = {0};
  opts.buffsize = BUFF_SIZE;
  opts.max_row_size = BUFF_SIZE / 2;
  opts.errprintf = quiet_errprintf;
  opts.row_handler = fx_row;
  opts.ctx = &fx;
  opts.read = mem_read;
  opts.stream = &in;
#ifdef ZSV_EXTRAS
  opts.completed.callback = fx_completed;
  opts.completed.ctx = &fx;
#endif
  if (!(fx.p = zsv_new(&opts)))
    return fail("fixed: zsv_new");
  enum zsv_status stat = fixed ? zsv_set_fixed_offsets(fx.p, 2, fx_offsets) : zsv_status_ok;
  if (piece == FX_PIECE_WHOLE)
    piece = len ? len : 1;
  if (!piece)
    while (stat == zsv_status_ok)
      stat = zsv_parse_more(fx.p);
  else
    for (size_t pos = 0; stat == zsv_status_ok && pos < len; pos += piece)
      stat = zsv_parse_bytes(fx.p, in.s + pos, len - pos < piece ? len - pos : piece);
  enum zsv_status fstat = zsv_finish(fx.p);
  out->stat = stat != zsv_status_ok && stat != zsv_status_no_more_input ? stat : fstat;
  out->rows = fx.rows;
  out->sum = fx.sum;
  out->last_start = fx.last_start;
  out->final_cum = zsv_cum_scanned_length(fx.p);
  zsv_finish(fx.p);
  out->refinish_rows = fx.rows - out->rows;
  out->completed = fx.completed;
  zsv_delete(fx.p);
  return 0;
}

#define FX_LONG_ROWS 1500 // "ab12\n" rows: input over BUFF_SIZE

// fixed-width: zsv_parse_bytes() (whole or in pieces) + zsv_finish() gives the rows zsv_parse_more() gives,
// unterminated last row included, at its input position; a second zsv_finish() gives nothing; the completed
// callback runs once
static int test_fixed_finish(void) {
  static const struct {
    const char *s;
    size_t rows;
  } cases[] = {
    {"ab12\ncd34", 2},
    {"ab12\ncd34\n", 2},
    {"ab12\r\ncd34", 2},
    {"ab12\r\ncd34\r\n", 2},
    {"ab12\rcd34", 2},
    {"ab12\rcd34\r", 2},
    {"ab12", 1},
    {"", 0},
    {"a", 1},
    {"ab12\n\ncd", 3},
    {NULL, FX_LONG_ROWS + 1}, // FX_LONG_ROWS rows, then "zz9"
  };
  static const size_t pieces[] = {0, FX_PIECE_WHOLE, 1, 3, 7, 1000};
  char *long_input = malloc(FX_LONG_ROWS * 5 + 4);
  if (!long_input)
    return fail("fixed-finish: malloc");
  for (size_t r = 0; r < FX_LONG_ROWS; r++)
    memcpy(long_input + r * 5, "ab12\n", 5);
  memcpy(long_input + FX_LONG_ROWS * 5, "zz9", 4);
  int rc = 0;
  for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]) && !rc; c++) {
    const char *s = cases[c].s ? cases[c].s : long_input;
    size_t len = strlen(s);
    size_t last_start = len; // the unterminated last row's start, or len
    while (last_start && !strchr("\r\n", s[last_start - 1]))
      last_start--;
    if (last_start == len)
      last_start = 0; // terminated: not checked
    unsigned long more_sum = 0;
    for (size_t k = 0; k < sizeof(pieces) / sizeof(pieces[0]) && !rc; k++) {
      struct zsv_opts opts;
      struct fx_result r;
      memset(&opts, 0, sizeof(opts));
      if (fx_run(opts, 1, pieces[k], s, len, &r))
        return 1;
      if (k == 0)
        more_sum = r.sum;
      if (r.stat != zsv_status_ok || r.rows != cases[c].rows || r.sum != more_sum || r.final_cum != len ||
          (last_start && r.last_start != last_start)) {
        fprintf(stderr,
                "  input %zu, piece %zu: status %d, %zu rows (expected %zu), sum %s, final cum %zu of %zu, "
                "last row at %zu (expected %zu)\n",
                c, pieces[k], (int)r.stat, r.rows, cases[c].rows, r.sum == more_sum ? "same" : "differs", r.final_cum,
                len, r.last_start, last_start);
        rc = fail("fixed-finish: rows differ from zsv_parse_more()");
      } else if (r.refinish_rows)
        rc = fail("fixed-finish: a second zsv_finish() gave rows");
#ifdef ZSV_EXTRAS
      else if (r.completed != 1)
        rc = fail("fixed-finish: completed callback not called once");
#endif
    }
  }
  free(long_input);
  return rc;
}

#ifdef ZSV_EXTRAS
enum {
  FX_LIMIT_ROWS = 8,
  FX_LIMIT_ROW_LEN = 6,         // the longest short row, "a7,07\n" as CSV; the fixed-width row is a byte shorter
  FX_CUT_LEN = BUFF_SIZE + 904, // a row longer than the buffer, row end included
  FX_LIMIT_SHAPES = 4           // see test_fixed_limit()
};

// fixed-width and CSV input holding the same rows give the same row count and parse status under these options
static int fx_limit_case(const char *fixed_in, size_t fn, const char *csv_in, size_t cn, int shape, size_t max_rows,
                         size_t ignore, size_t span, size_t piece) {
  struct zsv_opts opts;
  struct fx_result f, d;
  memset(&opts, 0, sizeof(opts));
  opts.max_rows = max_rows;
  opts.rows_to_ignore = ignore;
  opts.header_span = span;
  opts.keep_empty_header_rows = 1;
  if (fx_run(opts, 1, piece, fixed_in, fn, &f) || fx_run(opts, 0, piece, csv_in, cn, &d))
    return 1;
  if (f.rows == d.rows && f.stat == d.stat && (ignore || span || max_rows > FX_LIMIT_ROWS || f.rows == max_rows))
    return 0;
  fprintf(stderr,
          "  shape %d, max_rows %zu, rows_to_ignore %zu, header_span %zu, %s: fixed %zu rows status %d, CSV %zu "
          "rows status %d\n",
          shape, max_rows, ignore, span, piece ? "parse_bytes" : "parse_more", f.rows, (int)f.stat, d.rows,
          (int)d.stat);
  return fail("fixed-limit: max_rows differs from CSV");
}

// fixed-width max_rows: the same row count and parse status as CSV with the same rows, with rows_to_ignore,
// header_span, zsv_parse_more() and zsv_parse_bytes(). Shapes: 0 plain; 1 row 3 cut at the buffer size; 2 no
// final row end; 3 the last row fills the buffer and ends the input
static int test_fixed_limit(void) {
  char *fixed_in = malloc(FX_LIMIT_ROWS * FX_LIMIT_ROW_LEN + FX_CUT_LEN + 1);
  char *csv_in = malloc(FX_LIMIT_ROWS * FX_LIMIT_ROW_LEN + FX_CUT_LEN + 1);
  if (!fixed_in || !csv_in) {
    free(fixed_in);
    free(csv_in);
    return fail("fixed-limit: malloc");
  }
  int rc = 0;
  for (int shape = 0; shape < FX_LIMIT_SHAPES && !rc; shape++) {
    size_t fn = 0, cn = 0;
    for (int r = 0; r < FX_LIMIT_ROWS; r++) {
      size_t long_len = shape == 1 && r == 3 ? FX_CUT_LEN - 1 : shape == 3 && r == FX_LIMIT_ROWS - 1 ? BUFF_SIZE : 0;
      if (long_len) {
        memset(fixed_in + fn, 'x', long_len);
        memset(csv_in + cn, 'x', long_len);
        fn += long_len, cn += long_len;
      } else {
        fn += (size_t)snprintf(fixed_in + fn, FX_LIMIT_ROW_LEN, "a%d%02d", r, r);
        cn += (size_t)snprintf(csv_in + cn, FX_LIMIT_ROW_LEN + 1, "a%d,%02d", r, r);
      }
      if (r < FX_LIMIT_ROWS - 1 || shape < 2)
        fixed_in[fn++] = csv_in[cn++] = '\n';
    }
    for (size_t max_rows = 1; max_rows <= FX_LIMIT_ROWS + 1 && !rc; max_rows++)
      for (size_t ignore = 0; ignore <= 2 && !rc; ignore += 2)
        for (size_t span = 0; span <= 2 && !rc; span += 2)
          for (int bytes = 0; bytes <= 1 && !rc; bytes++)
            rc = fx_limit_case(fixed_in, fn, csv_in, cn, shape, max_rows, ignore, span, bytes ? FX_PIECE_WHOLE : 0);
  }
  free(fixed_in);
  free(csv_in);
  return rc;
}
#endif

// fixed-width offsets and the pull parser: zsv_next_row() after zsv_set_fixed_offsets(), and the reverse, return
// zsv_status_invalid_option; no fixed-width row is given
static int test_fixed_pull(void) {
  static const char input[] = "ab12\ncd34\n";
  for (int set_first = 0; set_first <= 1; set_first++) {
    struct mem_input in = {(const unsigned char *)input, sizeof(input) - 1, 0};
    struct zsv_opts opts;
    memset(&opts, 0, sizeof(opts));
    opts.errprintf = quiet_errprintf;
    opts.read = mem_read;
    opts.stream = &in;
    zsv_parser p = zsv_new(&opts);
    if (!p)
      return fail("fixed-pull: zsv_new");
    int rc = 0;
    if (set_first) {
      if (zsv_set_fixed_offsets(p, 2, fx_offsets) != zsv_status_ok)
        rc = fail("fixed-pull: zsv_set_fixed_offsets() failed");
      else if (zsv_next_row(p) != zsv_status_invalid_option || zsv_next_row(p) != zsv_status_invalid_option)
        rc = fail("fixed-pull: zsv_next_row() after zsv_set_fixed_offsets() not refused");
    } else if (zsv_next_row(p) != zsv_status_row)
      rc = fail("fixed-pull: zsv_next_row()");
    else if (zsv_set_fixed_offsets(p, 2, fx_offsets) != zsv_status_invalid_option ||
             zsv_cell_count(p) != 1) // still the CSV row
      rc = fail("fixed-pull: zsv_set_fixed_offsets() after zsv_next_row() not refused");
    zsv_delete(p);
    if (rc)
      return rc;
  }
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
    {"insert-offset", test_insert_offset},
    {"cut-skip", test_cut_skip},
    {"finish-bytes", test_finish_bytes},
    {"cut-pull", test_cut_pull},
    {"pull-abort", test_pull_abort},
    {"push-abort", test_push_abort},
    {"header-cells", test_header_cells},
    {"header-cells-stop", test_header_cells_stop},
    {"collate-empty", test_collate_empty},
    {"offsets", test_offsets},
    {"collate-cut", test_collate_cut},
    {"fixed-finish", test_fixed_finish},
#ifdef ZSV_EXTRAS
    {"fixed-limit", test_fixed_limit},
#endif
    {"fixed-pull", test_fixed_pull},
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
