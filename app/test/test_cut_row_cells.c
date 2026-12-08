/*
 * Tests of a cut row (a row longer than the parse buffer) through the library API, under both engines:
 * - the cell handler gets the caller's ctx for every cell, also on a row cut more than once
 * - push and pull mode deliver the cut row with its truncated last cell, unquoted
 * - with zsv_set_skip_cells() on after the header (fast engine), the cut row has no cells
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zsv.h>

#define TEST_BUFFSIZE 4096
#define TEST_MAX_ROW 1024
#define TEST_LONG 10000 /* longer than two buffers: the row is cut twice */

static int discard_err(void *ctx, const char *fmt, ...) {
  (void)ctx;
  (void)fmt;
  return 0;
}

/* a,b / 1,"<TEST_LONG x>",z / 2,y: row 1 is cut inside its quoted second cell */
static FILE *cut_row_file(void) {
  FILE *f = tmpfile();
  if (!f) {
    perror("tmpfile");
    return NULL;
  }
  fputs("a,b\n1,\"", f);
  for (int i = 0; i < TEST_LONG; i++)
    fputc('x', f);
  fputs("\",z\n2,y\n", f);
  rewind(f);
  return f;
}

static zsv_parser new_parser(FILE *f, unsigned char engine, void (*row_handler)(void *),
                             void (*cell_handler)(void *, unsigned char *, size_t), void *ctx) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.stream = f;
  opts.buffsize = TEST_BUFFSIZE;
  opts.max_row_size = TEST_MAX_ROW;
  opts.scan_engine = engine;
  opts.errprintf = discard_err;
  opts.row_handler = row_handler;
  opts.cell_handler = cell_handler;
  opts.ctx = ctx;
  return zsv_new(&opts);
}

struct push_data {
  zsv_parser parser;
  size_t cells;     /* cell handler calls */
  size_t wrong_ctx; /* cell handler calls with another ctx */
  size_t rows;
  size_t cut_len; /* the cut row's second cell */
  int cut_ok;     /* the cut row's second cell is all x */
  int skip;       /* zsv_set_skip_cells() on after the header: whether the cut row has cells */
  size_t rows_with_cells;
};

static struct push_data *the_push_data;

static void push_cell(void *ctx, unsigned char *s, size_t n) {
  (void)s;
  (void)n;
  the_push_data->cells++;
  if (ctx != the_push_data)
    the_push_data->wrong_ctx++;
}

static void push_row(void *ctx) {
  struct push_data *d = ctx;
  if (d->skip) {
    if (d->rows == 0) // as count does: the header is parsed with cells
      zsv_set_skip_cells(d->parser, 1);
    else if (d->rows == 1 && zsv_cell_count(d->parser)) // later rows: compat, which ignores skip_cells, may parse
      d->rows_with_cells++;
  } else if (d->rows == 1) {
    struct zsv_cell c = zsv_get_cell(d->parser, 1);
    d->cut_len = c.len;
    d->cut_ok = c.len > 0;
    for (size_t i = 0; i < c.len; i++)
      if (c.str[i] != 'x')
        d->cut_ok = 0;
  }
  d->rows++;
}

static int push_case(const char *label, unsigned char engine, int skip) {
  FILE *f = cut_row_file();
  if (!f)
    return 1;
  struct push_data d;
  memset(&d, 0, sizeof(d));
  d.skip = skip;
  the_push_data = &d;
  d.parser = new_parser(f, engine, push_row, skip ? NULL : push_cell, &d);
  if (!d.parser) {
    fclose(f);
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    return 1;
  }
  while (zsv_parse_more(d.parser) == zsv_status_ok)
    ;
  zsv_finish(d.parser);
  zsv_delete(d.parser);
  fclose(f);

  int fail = d.rows != 3;
  if (skip)
    fail |= d.rows_with_cells != 0;
  else
    fail |= d.wrong_ctx != 0 || d.cells == 0 || !d.cut_ok;
  if (fail) {
    fprintf(stderr, "FAIL [%s]: rows=%zu cells=%zu wrong_ctx=%zu cut cell len=%zu all x=%d cut row cells=%zu\n", label,
            d.rows, d.cells, d.wrong_ctx, d.cut_len, d.cut_ok, d.rows_with_cells);
    return 1;
  }
  return 0;
}

static int pull_case(const char *label, unsigned char engine) {
  FILE *f = cut_row_file();
  if (!f)
    return 1;
  zsv_parser parser = new_parser(f, engine, NULL, NULL, NULL);
  if (!parser) {
    fclose(f);
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    return 1;
  }
  size_t rows = 0, cut_len = 0;
  int cut_ok = 0;
  while (zsv_next_row(parser) == zsv_status_row) {
    if (rows == 1) {
      struct zsv_cell c = zsv_get_cell(parser, 1);
      cut_len = c.len;
      cut_ok = c.len > 0;
      for (size_t i = 0; i < c.len; i++)
        if (c.str[i] != 'x')
          cut_ok = 0;
    }
    rows++;
  }
  zsv_delete(parser);
  fclose(f);
  if (rows != 3 || !cut_ok) {
    fprintf(stderr, "FAIL [%s]: rows=%zu cut cell len=%zu all x=%d\n", label, rows, cut_len, cut_ok);
    return 1;
  }
  return 0;
}

int main(void) {
  int failed = 0;
  failed |= push_case("compat push", ZSV_SCAN_ENGINE_COMPAT, 0);
  failed |= push_case("fast push", ZSV_SCAN_ENGINE_FAST, 0);
  failed |= push_case("fast push, skip cells", ZSV_SCAN_ENGINE_FAST, 1);
  failed |= pull_case("compat pull", ZSV_SCAN_ENGINE_COMPAT);
  failed |= pull_case("fast pull", ZSV_SCAN_ENGINE_FAST);
  return failed;
}
