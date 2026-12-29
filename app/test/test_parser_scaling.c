// Checks that parsing takes time linear in the input size, for inputs that repeat one byte. Each input is
// a prefix, n repeats of the byte and a suffix. The test counts work rather than time: control-flow edges in
// zsv.c (built with -fsanitize-coverage=trace-pc) plus the bytes it passes to memory functions (sec/work_count.h).
// Doubling n twice doubles the added work if the cost is linear, and quadruples it if quadratic.
// Exit status is 1 if any input is superlinear.
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zsv.h>

#define REPEATS 4096     // at the smallest size; even, so that quotes stay paired at each size
#define SIZES 3          // REPEATS, 2 * REPEATS and 4 * REPEATS
#define MAX_GROWTH 2.8   // linear is 2, quadratic is 4
#define MIN_BYTE_WORK 16 // ignore growth when the work per input byte is below this
#define MAX_REPORTS 30   // print no more than this many superlinear inputs
#define TAIL_ROWS 40     // short rows after the input: they put its last tokens inside a full SIMD vector
#define TAIL_ROW "1,2\n"
#define AFFIX_MAX 8 // upper bound on the length of a prefix or a suffix
#define INPUT_MAX ((REPEATS << (SIZES - 1)) + 2 * AFFIX_MAX + TAIL_ROWS * (sizeof(TAIL_ROW) - 1))
#define COUNTOF(a) (sizeof(a) / sizeof(*(a)))

unsigned long long zsv_work;
void __sanitizer_cov_trace_pc(void);
void __sanitizer_cov_trace_pc(void) {
  zsv_work++;
}

struct config {
  const char *name;
  struct zsv_opts opts;
  size_t chunk; // if not 0, feed zsv_parse_bytes() chunks of this size
  char pull;
  char fixed;
  char filter; // set a column filter, as select does
};

static void on_row(void *ctx) {
  (void)ctx;
}

static void on_cell(void *ctx, unsigned char *s, size_t n) {
  (void)ctx;
  (void)s;
  (void)n;
}

// messages about truncated rows are expected
static int no_print(void *ctx, const char *fmt, ...) {
  (void)ctx;
  (void)fmt;
  return 0;
}

#define COMPAT .opts.scan_engine = ZSV_SCAN_ENGINE_COMPAT
#define FAST .opts.scan_engine = ZSV_SCAN_ENGINE_FAST
#define SMALL_BUFF .opts.buffsize = 4096, .opts.max_row_size = 2048
static const struct config configs[] = {
  {"compat", COMPAT},
  {"fast", FAST},
  {"compat, pull", COMPAT, .pull = 1},
  {"compat, replace utf8", COMPAT, .opts.malformed_utf8_replace = '?'},
  {"compat, remove utf8", COMPAT, .opts.malformed_utf8_replace = -1},
  {"fast, replace utf8", FAST, .opts.malformed_utf8_replace = '?'},
  {"compat, column filter", COMPAT, .filter = 1},
  {"fast, column filter", FAST, .filter = 1},
  {"compat, cell handler", COMPAT, .opts.cell_handler = on_cell},
  {"fast, cell handler", FAST, .opts.cell_handler = on_cell},
  {"compat, chunks", COMPAT, .chunk = 4096},
  {"fast, chunks", FAST, .chunk = 4096},
  {"compat, 17-byte chunks", COMPAT, .chunk = 17},
  {"fast, 17-byte chunks", FAST, .chunk = 17},
  {"compat, small buffer", COMPAT, SMALL_BUFF},
  {"fast, small buffer", FAST, SMALL_BUFF},
  {"compat, pull, small buffer", COMPAT, SMALL_BUFF, .pull = 1},
  {"compat, only crlf", COMPAT, .opts.only_crlf_rowend = 1},
  {"compat, no quotes", COMPAT, .opts.no_quotes = 1},
  {"fast, no quotes", FAST, .opts.no_quotes = 1},
  {"compat, semicolon", COMPAT, .opts.delimiter = ';'},
  {"fast, semicolon", FAST, .opts.delimiter = ';'},
  {"compat, header span", COMPAT, .opts.header_span = 3},
  {"fast, header span", FAST, .opts.header_span = 3},
  {"compat, unlimited header span", COMPAT, .opts.header_span = UINT_MAX},
  {"fast, unlimited header span", FAST, .opts.header_span = UINT_MAX},
  {"fixed", COMPAT, .fixed = 1},
  {"fixed, 17-byte chunks", COMPAT, .fixed = 1, .chunk = 17},
};

struct input {
  const unsigned char *p;
  size_t n;
};

static size_t read_input(void *buff, size_t size, size_t count, void *stream) {
  struct input *in = stream;
  size_t n = size * count < in->n ? size * count : in->n;
  memcpy(buff, in->p, n);
  in->p += n;
  in->n -= n;
  return n;
}

// returns the work done to parse the input
static unsigned long long parse(const struct config *c, const unsigned char *s, size_t n) {
  struct input in = {s, n};
  struct zsv_opts opts = c->opts;
  if (!opts.buffsize) {
    opts.buffsize = 4 * INPUT_MAX;
    opts.max_row_size = 2 * INPUT_MAX;
  }
  opts.errprintf = no_print;
  opts.row_handler = c->pull ? NULL : on_row;
  opts.stream = &in;
  opts.read = read_input;

  static size_t offsets[] = {2, 10, 40};
  unsigned column = 1;
  zsv_parser z = zsv_new(&opts);
  if (!z || (c->fixed && zsv_set_fixed_offsets(z, COUNTOF(offsets), offsets) != zsv_status_ok) ||
      (c->filter && zsv_set_column_filter(z, &column, 1) != zsv_status_ok)) {
    fprintf(stderr, "%s: unable to set up the parser\n", c->name);
    exit(2);
  }

  zsv_work = 0;
  if (c->pull)
    while (zsv_next_row(z) == zsv_status_row)
      ;
  else {
    if (c->chunk)
      for (size_t i = 0; i < n; i += c->chunk)
        zsv_parse_bytes(z, s + i, n - i < c->chunk ? n - i : c->chunk);
    else
      while (zsv_parse_more(z) == zsv_status_ok)
        ;
    zsv_finish(z);
  }
  unsigned long long work = zsv_work;
  zsv_delete(z);
  return work;
}

static size_t append(unsigned char *buff, size_t used, const char *s) {
  size_t n = strlen(s);
  memcpy(buff + used, s, n);
  return used + n;
}

static size_t make_input(unsigned char *buff, const char *prefix, char byte, size_t repeats, const char *suffix,
                         int tail_rows) {
  size_t used = append(buff, 0, prefix);
  memset(buff + used, byte, repeats);
  used = append(buff, used + repeats, suffix);
  while (tail_rows--)
    used = append(buff, used, TAIL_ROW);
  return used;
}

static void print_escaped(const char *s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] > ' ' && s[i] <= '~')
      putchar(s[i]);
    else
      printf("\\x%02x", (unsigned char)s[i]);
}

int main(void) {
  static const char bytes[] = {'"', ',', '\n', '\r', 'a', '\x80', '\xe2', ';'};
  static const char prefixes[][AFFIX_MAX] = {"", "\"", "a", "h,", "\"a\"", "h,\""};
  static const char suffixes[][AFFIX_MAX] = {"", "\n", "\"\n", "\"x\n", "\",z\n"};
  static unsigned char buff[INPUT_MAX];
  unsigned inputs = 0, superlinear = 0;

  for (size_t c = 0; c < COUNTOF(configs); c++)
    for (size_t b = 0; b < COUNTOF(bytes); b++)
      for (size_t p = 0; p < COUNTOF(prefixes); p++)
        for (size_t s = 0; s < COUNTOF(suffixes); s++)
          for (int tail_rows = 0; tail_rows <= TAIL_ROWS; tail_rows += TAIL_ROWS) {
            double work[SIZES];
            size_t n = 0;
            for (int i = 0; i < SIZES; i++) {
              n = make_input(buff, prefixes[p], bytes[b], (size_t)REPEATS << i, suffixes[s], tail_rows);
              work[i] = (double)parse(&configs[c], buff, n);
            }
            inputs++;
            if (work[2] <= MIN_BYTE_WORK * (double)n || work[2] - work[1] <= MAX_GROWTH * (work[1] - work[0]))
              continue;
            if (superlinear++ >= MAX_REPORTS)
              continue;
            printf("  %s: prefix [", configs[c].name);
            print_escaped(prefixes[p], strlen(prefixes[p]));
            printf("] byte [");
            print_escaped(&bytes[b], 1);
            printf("] suffix [");
            print_escaped(suffixes[s], strlen(suffixes[s]));
            printf("] tail rows %d: work per byte %.0f, growth %.2f\n", tail_rows, work[2] / (double)n,
                   (work[2] - work[1]) / (work[1] - work[0]));
          }
  if (superlinear)
    printf("%u of %u inputs are superlinear\n", superlinear, inputs);
  else
    printf("test_parser_scaling: %u inputs, all linear\n", inputs);
  return superlinear != 0;
}
