// Differential test of the fast engine against compat across zsv_parse_bytes() chunk sizes.
// Each input is fed to the fast engine in chunks of every size from 1 to MAX_CHUNK; its rows,
// cells and final status must equal those compat gives for the whole input in one call.
// Modes: plain cells, cells with a cell_handler (the fast engine's per-cell path), and skip-cells
// (row count only), each with ',', '\t' and ';' as the delimiter. The fast engine stores quoted
// cells raw: the test unquotes a copy with zsv_cell_unquote_raw(), so it compares values. Of the
// quoted flags it checks one: with a delimiter other than ',', compat must flag a cell holding a
// comma (writers that skip the quoting check depend on it).
//
// A row longer than the buffer is checked too: its rest, which overflow_row_handler sees, must match.
//
// On a build without a SIMD fast engine (no ZSV_FAST_PARSER_AVAILABLE) the fast engine is compat,
// so the test compares compat with compat.
//
// Known difference, not covered: with malformed_utf8_replace, compat removes a cell's quotes before
// it checks UTF-8 and the fast engine checks the raw cell, so "\xc3"\x82 is one valid character
// under compat and two replacement characters under the fast engine.
//
// Usage: test_fast_chunk_parity [-v] [-r <iterations> <seed>] [file...]
//   Checks the built-in cases and the long row, then <iterations> random inputs, then each file.
//   -v prints both outputs and the input of each mismatch.
// Exit status: 0 if every run matches, 1 on a mismatch, 2 on a setup error.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zsv.h>
#include <zsv/utils/cell_unquote.h>
#include <zsv/utils/rng.h>

#define MAX_CHUNK 300
#define RANDOM_MAX_LEN 400    // longer than several 64-byte blocks, so rows cross blocks and chunks
#define CUT_THEN_ROW_LEN 5000 // one row longer than the smallest buffer, then a short row
#define CUT_ROW_LEN (2 * ZSV_MIN_SCANNER_BUFFSIZE + 1000) // cut twice by the smallest buffer
#define STREAM_READ_SIZE 61                               // the streaming run's largest read, under one 64-byte block
#define MAX_REPORTED 20                                   // stop the random run after this many mismatched runs
#define EXIT_MISMATCH 1
#define EXIT_SETUP 2

enum mode {
  MODE_CELLS,
  MODE_CELL_HANDLER,
  MODE_SKIP,
  MODE_COUNT
};
static const char *mode_name[MODE_COUNT] = {"cells", "cell_handler", "skip"};
static const char delimiters[] = {',', '\t', ';'};

struct out {
  char *s;
  size_t len, cap;
};

static void out_add(struct out *o, const void *p, size_t n) {
  if (o->len + n + 1 > o->cap) {
    size_t cap = (o->len + n + 1) * 2;
    char *s = realloc(o->s, cap);
    if (!s) {
      fprintf(stderr, "Out of memory!\n");
      exit(EXIT_SETUP);
    }
    o->s = s;
    o->cap = cap;
  }
  if (n)
    memcpy(o->s + o->len, p, n);
  o->len += n;
  o->s[o->len] = '\0';
}

struct run {
  zsv_parser parser;
  enum mode mode;
  char delimiter;
  unsigned char engine;
  char cut; // smallest buffer, with malformed-UTF-8 repair: rows cut at the buffer reach overflow_row_handler
  struct out out;
  struct out handler_lens;    // MODE_CELL_HANDLER: the length of each cell_handler call in the current row
  char last_quoted;           // the quoted flag of the last cell of the last row
  const unsigned char *input; // streaming run: the input, the bytes read so far and the largest read
  size_t input_len, input_read, read_size;
};

static int handler_mismatches; // rows whose cell_handler calls differ from their stored cells

static struct run *overflow_run; // overflow_row_handler is passed the parser, not ctx

static void cell_handler(void *ctx, unsigned char *s, size_t n) {
  (void)s;
  out_add(&((struct run *)ctx)->handler_lens, &n, sizeof(n));
}

/* zsv_parse_more() input: at most read_size bytes per call */
static size_t stream_read(void *restrict buff, size_t n, size_t size, void *restrict stream) {
  struct run *r = stream;
  size_t want = n * size, left = r->input_len - r->input_read;
  if (want > left)
    want = left;
  if (want > r->read_size)
    want = r->read_size;
  memcpy(buff, r->input + r->input_read, want);
  r->input_read += want;
  return want;
}

/* the parser's warnings (e.g. skipped empty header rows) are the same for both engines */
static int quiet_errprintf(void *ctx, const char *format, ...) {
  (void)ctx, (void)format;
  return 0;
}

/* appends the row as [value#len|value#len...] */
/* overflow: the rest of a cut row, which both engines store raw */
static void append_row(struct run *r, char overflow) {
  const char *start = overflow ? "overflow[" : "[";
  out_add(&r->out, start, strlen(start));
  size_t n = r->mode == MODE_SKIP ? 0 : zsv_cell_count(r->parser);
  // cell_handler sees each stored cell once, with its length. Cut rows are excluded (its pieces skip it)
  if (r->mode == MODE_CELL_HANDLER && !r->cut) {
    const size_t *lens = (const size_t *)(const void *)r->handler_lens.s;
    char same = r->handler_lens.len == n * sizeof(*lens);
    for (size_t i = 0; same && i < n; i++)
      same = lens[i] == zsv_get_cell(r->parser, i).len;
    if (!same)
      handler_mismatches++;
  }
  r->handler_lens.len = 0;
  for (size_t i = 0; i < n; i++) {
    struct zsv_cell c = zsv_get_cell(r->parser, i);
    if (!overflow && i + 1 == n)
      r->last_quoted = c.quoted;
    if (i)
      out_add(&r->out, "|", 1);
    size_t at = r->out.len;
    out_add(&r->out, c.str, c.len);
    if (zsv_cell_is_raw_quoted(&c)) { // unquote the copy: the parser's buffer stays as parsed
      c.str = (unsigned char *)r->out.s + at;
      zsv_cell_unquote_raw(&c);
      r->out.len = at + c.len;
    }
    char len_str[32];
    out_add(&r->out, len_str, (size_t)snprintf(len_str, sizeof(len_str), "#%zu", c.len));
    // compat flags a cell holding a comma for quoting when the delimiter is not a comma (writers that
    // skip the quoting check rely on it): mark a missing flag, which the fast engine's output lacks
    if (r->engine == ZSV_SCAN_ENGINE_COMPAT && !overflow && r->delimiter != ',' && !c.quoted &&
        memchr(c.str, ',', c.len))
      out_add(&r->out, "!unflagged", strlen("!unflagged"));
  }
  out_add(&r->out, "]\n", 2);
}

static void row_handler(void *ctx) {
  append_row(ctx, 0);
}

static void overflow_row_handler(void *parser) {
  (void)parser;
  append_row(overflow_run, 1);
}

/* parses in with zsv_parse_bytes() in pieces of chunk bytes or, with stream set, with zsv_parse_more() reading at
 * most chunk bytes at a time */
static enum zsv_status parse(struct run *r, unsigned char engine, const unsigned char *in, size_t len, size_t chunk,
                             char stream) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof opts);
  opts.scan_engine = r->engine = engine;
  opts.delimiter = r->delimiter;
  if (r->mode == MODE_SKIP) // the empty-header-row check sees no cells in skip mode (api.h)
    opts.keep_empty_header_rows = 1;
  opts.row_handler = row_handler;
  opts.errprintf = quiet_errprintf;
  opts.ctx = r;
  if (r->mode == MODE_CELL_HANDLER)
    opts.cell_handler = cell_handler;
  if (r->cut) {
    opts.buffsize = ZSV_MIN_SCANNER_BUFFSIZE;
    opts.max_row_size = ZSV_MIN_SCANNER_BUFFSIZE / 2; // a larger max_row_size enlarges the buffer
    opts.malformed_utf8_replace = '?';
    opts.overflow_row_handler = overflow_row_handler;
    overflow_run = r;
  }
  if (stream) {
    r->input = in, r->input_len = len, r->input_read = 0, r->read_size = chunk;
    opts.read = stream_read;
    opts.stream = r;
  }
  r->out.len = r->handler_lens.len = 0;
  if (!(r->parser = zsv_new(&opts))) {
    fprintf(stderr, "Unable to create parser\n");
    exit(EXIT_SETUP);
  }
  if (r->mode == MODE_SKIP)
    zsv_set_skip_cells(r->parser, 1);
  enum zsv_status stat = zsv_status_ok;
  if (stream) {
    while ((stat = zsv_parse_more(r->parser)) == zsv_status_ok)
      ;
    if (stat == zsv_status_no_more_input)
      stat = zsv_status_ok;
  } else
    for (size_t off = 0; off < len && stat == zsv_status_ok; off += chunk)
      stat = zsv_parse_bytes(r->parser, in + off, len - off < chunk ? len - off : chunk);
  if (stat == zsv_status_ok)
    stat = zsv_finish(r->parser);
  zsv_delete(r->parser);
  r->parser = NULL;
  return stat;
}

static int verbose;

/* prints s with \n, \r, \\ and bytes outside printable ASCII escaped */
static void print_escaped(const void *p, size_t len) {
  const unsigned char *s = p;
  for (size_t i = 0; i < len; i++) {
    if (s[i] == '\n')
      printf("\\n");
    else if (s[i] == '\r')
      printf("\\r");
    else if (s[i] == '\\')
      printf("\\\\");
    else if (s[i] < ' ' || s[i] > '~')
      printf("\\x%02x", s[i]);
    else
      putchar(s[i]);
  }
  printf("\n");
}

/* returns the number of mismatched runs */
static int check_input(const char *label, const unsigned char *in, size_t len, char cut) {
  int bad = 0;
  for (size_t d = 0; d < sizeof(delimiters); d++)
    for (enum mode m = 0; m < MODE_COUNT; m++) {
      struct run want = {.mode = m, .delimiter = delimiters[d], .cut = cut}, got = want;
      enum zsv_status want_stat = parse(&want, ZSV_SCAN_ENGINE_COMPAT, in, len, len ? len : 1, 0);
      size_t max_chunk = len < MAX_CHUNK ? len : MAX_CHUNK;
      // chunk sizes 1 to max_chunk through zsv_parse_bytes(), then one zsv_parse_more() run
      for (size_t chunk = 1; chunk <= max_chunk + 1; chunk++) {
        char stream = chunk > max_chunk;
        enum zsv_status got_stat =
          parse(&got, ZSV_SCAN_ENGINE_FAST, in, len, stream ? STREAM_READ_SIZE : chunk, stream);
        if (got_stat != want_stat || got.out.len != want.out.len ||
            (want.out.len && memcmp(got.out.s, want.out.s, want.out.len))) {
          bad++;
          printf("MISMATCH %s delimiter=%d mode=%s %s=%zu status compat=%d fast=%d\n", label, delimiters[d],
                 mode_name[m], stream ? "read" : "chunk", stream ? (size_t)STREAM_READ_SIZE : chunk, (int)want_stat,
                 (int)got_stat);
          if (verbose) {
            printf("--- compat\n");
            print_escaped(want.out.s, want.out.len);
            printf("--- fast\n");
            print_escaped(got.out.s, got.out.len);
          }
        }
      }
      free(want.out.s);
      free(got.out.s);
      free(want.handler_lens.s);
      free(got.handler_lens.s);
    }
  if (bad && verbose) {
    printf("INPUT %s: ", label);
    print_escaped(in, len);
  }
  return bad;
}

static const char *cases[] = {
  "a,b\n1,x\"y,2\n3,4\n",                    /* stray quote mid-cell */
  "a,b\n\"q\"x\"y,2\n3,4\n",                 /* stray quote after a closing quote */
  "a,b\n\"q\"\"r\",x\"y\"z\n3,\"4\"\n",      /* escaped pair, then stray pair mid-cell */
  "a,b\r\n1,x\"y\r\n\"3\",4\r\n",            /* CRLF */
  "a,b\n1,x\"y,2\n3,4",                      /* last row without a row end */
  "a,b\n1,2\n3,x\"",                         /* stray quote as the last byte */
  "a,b\n1,x\"\n\"3\",\"4\n5\"\n",            /* stray quote before a row end, then a quoted LF */
  "a\"b,c\nd,e\"f\n\"g\",h\n",               /* stray quote in the header row */
  "a,b\n1,x\"y\"\"z,\"w,v\"\n\"p\"\"\",q\n", /* stray quote, then quoted cell with a delimiter */
  "h\n\"a\"b\"c\"\nd\n",                     /* text and quotes after a closing quote */
  "h\nx\"\"\"y\n\"z\"\n",                    /* run of quotes mid-cell */
  "h,i\n\"a,b\",c\"d\r\n\"e\r\nf\",g\r\n",   /* stray quote, then a quoted CRLF */
  "\r \n\"\"\"b,\n\n,\r",                    /* unclosed quoted cell holding "" at the end of input */
  "\"a,b\"",                                 /* quoted last cell holding a comma, no row end */
  "x\t\"a,b\"",                              /* the same after a tab */
  "h\n\"a,b\"",                              /* the same in the second row */
  "x;\"a;b\",\"c,d\"",                       /* quoted cells holding ';' and ',', no row end */
};

/*
 * After a cut row, compat scans the rest of the buffer while the fast engine stays selected. An unquoted last
 * cell holding a comma, at the end of input under a tab delimiter, must keep the quoting flag compat gives it.
 * Returns the number of failed runs
 */
static int check_cut_then_row(void) {
  static unsigned char in[CUT_THEN_ROW_LEN + 32];
  size_t len = (size_t)snprintf((char *)in, sizeof(in), "h1\th2\n1\t");
  for (; len < CUT_THEN_ROW_LEN; len++)
    in[len] = 'a';
  static const char tail[] = "\nm,n\tx,y";
  memcpy(in + len, tail, sizeof(tail) - 1);
  len += sizeof(tail) - 1;
  int bad = check_input("cut-then-row", in, len, 1);
  for (size_t chunk = 1; chunk <= MAX_CHUNK; chunk++) {
    struct run r = {.mode = MODE_CELLS, .delimiter = '\t', .cut = 1};
    if (parse(&r, ZSV_SCAN_ENGINE_FAST, in, len, chunk, 0) != zsv_status_ok || !r.last_quoted) {
      bad++;
      printf("MISMATCH cut-then-row chunk=%zu: last cell quoted=%d, expected nonzero\n", chunk, (int)r.last_quoted);
    }
    free(r.out.s);
    free(r.handler_lens.s);
  }
  return bad;
}

/* returns the number of mismatched runs, up to about MAX_REPORTED */
static int check_random(unsigned long iterations, unsigned seed) {
  // dense quotes; sparse quotes with long cells; CRLF. Each holds every delimiter the test uses
  static const char *alphabets[] = {"ab,,\t;\"\"\n\r ", "abcdefghijklmnopqrstuvwxyz,,\t;\n\"",
                                    "abcdefgh,\t;\"\r\n\r\n"};
  int bad = 0;
  struct zsv_rng rng;
  zsv_rng_seed(&rng, seed);
  for (unsigned long it = 0; it < iterations && bad < MAX_REPORTED; it++) {
    unsigned char in[RANDOM_MAX_LEN];
    const char *alphabet = alphabets[zsv_rng_below(&rng, sizeof(alphabets) / sizeof(alphabets[0]))];
    size_t alphabet_len = strlen(alphabet);
    size_t len = (size_t)zsv_rng_below(&rng, RANDOM_MAX_LEN) + 1;
    for (size_t k = 0; k < len; k++)
      in[k] = (unsigned char)alphabet[zsv_rng_below(&rng, alphabet_len)];
    char label[48];
    snprintf(label, sizeof(label), "random-%u-%lu", seed, it);
    bad += check_input(label, in, len, 0);
  }
  return bad;
}

/* returns the file's contents (caller frees), or NULL */
static unsigned char *read_file(const char *path, size_t *lenp) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  unsigned char *buf = NULL;
  size_t len = 0, cap = 0, n;
  do {
    if (len == cap) {
      unsigned char *b = realloc(buf, cap = cap ? cap * 2 : 4096);
      if (!b) {
        free(buf);
        fclose(f);
        return NULL;
      }
      buf = b;
    }
    n = fread(buf + len, 1, cap - len, f);
    len += n;
  } while (n);
  int err = ferror(f);
  fclose(f);
  if (err) {
    free(buf);
    return NULL;
  }
  *lenp = len;
  return buf;
}

int main(int argc, char *argv[]) {
  int bad = 0, argi = 1;
  if (argi < argc && !strcmp(argv[argi], "-v"))
    verbose = 1, argi++;
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char label[32];
    snprintf(label, sizeof(label), "case-%zu", i);
    bad += check_input(label, (const unsigned char *)cases[i], strlen(cases[i]), 0);
  }
  { // a row cut twice at the buffer, ending without a row end in a cell with a malformed UTF-8 byte
    static unsigned char in[CUT_ROW_LEN + 16];
    static const char header[] = "h1,h2\n";
    size_t len = (size_t)snprintf((char *)in, sizeof(in), "%s1,", header);
    for (; len < CUT_ROW_LEN; len++)
      in[len] = (unsigned char)('a' + len % 26);
    // the last piece starts with a quote, which compat stores as data at a cut (flagged EMBEDDED)
    in[sizeof(header) - 1 + 2 * ZSV_MIN_SCANNER_BUFFSIZE] = '"';
    static const char tail[] = ",x\xffy";
    memcpy(in + len, tail, sizeof(tail) - 1);
    bad += check_input("cut-row", in, len + sizeof(tail) - 1, 1);
  }
  bad += check_cut_then_row();
  if (argi < argc && !strcmp(argv[argi], "-r")) {
    if (argi + 2 >= argc) {
      fprintf(stderr, "-r needs <iterations> <seed>\n");
      return EXIT_SETUP;
    }
    bad += check_random(strtoul(argv[argi + 1], NULL, 10), (unsigned)strtoul(argv[argi + 2], NULL, 10));
    argi += 3;
  }
  for (; argi < argc; argi++) {
    size_t len;
    unsigned char *buf = read_file(argv[argi], &len);
    if (!buf) {
      fprintf(stderr, "Unable to read %s\n", argv[argi]);
      return EXIT_SETUP;
    }
    bad += check_input(argv[argi], buf, len, 0);
    free(buf);
  }
  if (handler_mismatches)
    printf("%d rows whose cell_handler calls differ from their cells\n", handler_mismatches);
  bad += handler_mismatches;
  if (bad)
    printf("%d mismatched runs\n", bad);
  return bad ? EXIT_MISMATCH : 0;
}
