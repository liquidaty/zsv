// Differential test of the fast engine against compat across zsv_parse_bytes() chunk sizes.
// Each input is fed to the fast engine in chunks of every size from 1 to MAX_CHUNK; its rows,
// cells and final status must equal those compat gives for the whole input in one call.
// Modes: plain cells, cells with a cell_handler (the fast engine's per-cell path), and skip-cells
// (row count only). The fast engine stores quoted cells raw: the test unquotes a copy with
// zsv_cell_unquote_raw(), so it compares values and does not compare the cells' quoted flags.
//
// Usage: test_fast_chunk_parity [-v] [-r <iterations> <seed>] [file...]
//   Checks the built-in cases, then <iterations> random inputs, then each file.
//   -v prints both outputs and the input of each mismatch.
// Exit status: 0 if every run matches, 1 on a mismatch, 2 on a setup error.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zsv.h>
#include <zsv/utils/cell_unquote.h>

#define MAX_CHUNK 300
#define RANDOM_MAX_LEN 400 // longer than several 64-byte blocks, so rows cross blocks and chunks
#define MAX_REPORTED 20    // stop the random run after this many mismatched runs
#define EXIT_MISMATCH 1
#define EXIT_SETUP 2

enum mode {
  MODE_CELLS,
  MODE_CELL_HANDLER,
  MODE_SKIP,
  MODE_COUNT
};
static const char *mode_name[MODE_COUNT] = {"cells", "cell_handler", "skip"};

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
  struct out out;
};

static void cell_handler(void *ctx, unsigned char *s, size_t n) {
  (void)ctx, (void)s, (void)n;
}

/* appends the row as [value#len|value#len...] */
static void row_handler(void *ctx) {
  struct run *r = ctx;
  out_add(&r->out, "[", 1);
  size_t n = r->mode == MODE_SKIP ? 0 : zsv_cell_count(r->parser);
  for (size_t i = 0; i < n; i++) {
    struct zsv_cell c = zsv_get_cell(r->parser, i);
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
  }
  out_add(&r->out, "]\n", 2);
}

static enum zsv_status parse(struct run *r, unsigned char engine, const unsigned char *in, size_t len, size_t chunk) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof opts);
  opts.scan_engine = engine;
  opts.keep_empty_header_rows = 1; // the empty-header-row check sees no cells in skip mode (api.h)
  opts.row_handler = row_handler;
  opts.ctx = r;
  if (r->mode == MODE_CELL_HANDLER)
    opts.cell_handler = cell_handler;
  r->out.len = 0;
  if (!(r->parser = zsv_new(&opts))) {
    fprintf(stderr, "Unable to create parser\n");
    exit(EXIT_SETUP);
  }
  if (r->mode == MODE_SKIP)
    zsv_set_skip_cells(r->parser, 1);
  enum zsv_status stat = zsv_status_ok;
  for (size_t off = 0; off < len && stat == zsv_status_ok; off += chunk)
    stat = zsv_parse_bytes(r->parser, in + off, len - off < chunk ? len - off : chunk);
  if (stat == zsv_status_ok)
    stat = zsv_finish(r->parser);
  zsv_delete(r->parser);
  r->parser = NULL;
  return stat;
}

static int verbose;

static void print_escaped(const unsigned char *s, size_t len) {
  for (size_t i = 0; i < len; i++)
    printf(s[i] == '\n' ? "\\n" : s[i] == '\r' ? "\\r" : s[i] == '\\' ? "\\\\" : "%c", s[i]);
  printf("\n");
}

/* returns the number of mismatched runs */
static int check_input(const char *label, const unsigned char *in, size_t len) {
  int bad = 0;
  for (enum mode m = 0; m < MODE_COUNT; m++) {
    struct run want = {.mode = m}, got = {.mode = m};
    enum zsv_status want_stat = parse(&want, ZSV_SCAN_ENGINE_COMPAT, in, len, len ? len : 1);
    size_t max_chunk = len < MAX_CHUNK ? len : MAX_CHUNK;
    for (size_t chunk = 1; chunk <= max_chunk; chunk++) {
      enum zsv_status got_stat = parse(&got, ZSV_SCAN_ENGINE_FAST, in, len, chunk);
      if (got_stat != want_stat || got.out.len != want.out.len ||
          (want.out.len && memcmp(got.out.s, want.out.s, want.out.len))) {
        bad++;
        printf("MISMATCH %s mode=%s chunk=%zu status compat=%d fast=%d\n", label, mode_name[m], chunk, (int)want_stat,
               (int)got_stat);
        if (verbose)
          printf("--- compat\n%s--- fast\n%s", want.out.s ? want.out.s : "", got.out.s ? got.out.s : "");
      }
    }
    free(want.out.s);
    free(got.out.s);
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
};

/* returns the number of mismatched runs, up to about MAX_REPORTED */
static int check_random(unsigned long iterations, unsigned seed) {
  // dense quotes; sparse quotes with long cells; CRLF
  static const char *alphabets[] = {"ab,,\"\"\n\r ", "abcdefghijklmnopqrstuvwxyz,,\n\"", "abcdefgh,\"\r\n\r\n"};
  int bad = 0;
  srand(seed);
  for (unsigned long it = 0; it < iterations && bad < MAX_REPORTED; it++) {
    unsigned char in[RANDOM_MAX_LEN];
    const char *alphabet = alphabets[rand() % (int)(sizeof(alphabets) / sizeof(alphabets[0]))];
    int alphabet_len = (int)strlen(alphabet);
    size_t len = (size_t)(rand() % RANDOM_MAX_LEN) + 1;
    for (size_t k = 0; k < len; k++)
      in[k] = (unsigned char)alphabet[rand() % alphabet_len];
    char label[48];
    snprintf(label, sizeof(label), "random-%u-%lu", seed, it);
    bad += check_input(label, in, len);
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
    bad += check_input(label, (const unsigned char *)cases[i], strlen(cases[i]));
  }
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
    bad += check_input(argv[argi], buf, len);
    free(buf);
  }
  if (bad)
    printf("%d mismatched runs\n", bad);
  return bad ? EXIT_MISMATCH : 0;
}
