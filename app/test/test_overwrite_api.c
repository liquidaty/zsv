/*
 * Overwrites through the library API (opts.overwrite) with a custom source:
 * - cells read in any order, and read again, get their overwrite
 * - the source reuses one value buffer, so the parser must keep its own copy
 * - entries within a row may be in any column order; of duplicates, the first wins
 * - an empty value is an overwrite; a column past the row's last cell is ignored
 * - zsv_row_overwrite_status() is right before and after reading cells
 * - push and pull parsing give the same result
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zsv.h>

struct entry {
  size_t row, col;
  const char *val;
};

/* row 1: unsorted columns, a duplicate; row 2: an empty value; row 3: a column past the row's cells */
static const struct entry entries[] = {
  {0, 1, "B"}, {1, 2, "Z"}, {1, 0, "X"}, {1, 0, "dup"}, {2, 1, ""}, {3, 5, "past"},
};
#define ENTRY_COUNT (sizeof(entries) / sizeof(entries[0]))

struct source {
  size_t next_ix;
  char buff[16]; // every value goes through this one buffer, as a database cursor's would
};

static enum zsv_status source_open(void *ctx) {
  ((struct source *)ctx)->next_ix = 0;
  return zsv_status_ok;
}

static enum zsv_status source_next(void *ctx, struct zsv_overwrite_data *odata) {
  struct source *s = ctx;
  memset(s->buff, '#', sizeof(s->buff)); // clobber the previous value
  if (s->next_ix >= ENTRY_COUNT) {
    odata->have = 0;
    return zsv_status_ok;
  }
  const struct entry *e = &entries[s->next_ix++];
  odata->row_ix = e->row;
  odata->col_ix = e->col;
  odata->val.len = strlen(e->val);
  memcpy(s->buff, e->val, odata->val.len);
  odata->val.str = (unsigned char *)s->buff;
  odata->val.quoted = 0;
  return zsv_status_ok;
}

static enum zsv_status source_close(void *ctx) {
  (void)ctx;
  return zsv_status_ok;
}

struct run {
  zsv_parser parser;
  size_t row_ix;
  char out[256];
  size_t out_len;
};

static void out_s(struct run *r, const char *s, size_t len) {
  if (r->out_len + len < sizeof(r->out)) {
    memcpy(r->out + r->out_len, s, len);
    r->out_len += len;
    r->out[r->out_len] = '\0';
  }
}

static void out_status(struct run *r) {
  static const char *names[] = {"none", "this", "left"};
  const char *n = names[zsv_row_overwrite_status(r->parser)];
  out_s(r, n, strlen(n));
}

/* each row: status, cells 2, 0, 0, 1 (an overwritten cell marked with *), status again */
static void row_handler(void *ctx) {
  struct run *r = ctx;
  static const size_t order[] = {2, 0, 0, 1};
  out_status(r);
  out_s(r, ":", 1);
  for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
    struct zsv_cell c = zsv_get_cell(r->parser, order[i]);
    out_s(r, (const char *)c.str, c.len);
    out_s(r, c.overwritten ? "*," : ",", c.overwritten ? 2 : 1);
  }
  out_status(r);
  out_s(r, "\n", 1);
  r->row_ix++;
}

static int run_case(const char *label, char pull) {
  static const char *want = "this:c,a,a,B*,this\n"
                            "this:Z*,X*,X*,2,this\n"
                            "this:6,4,4,*,this\n"
                            "this:9,7,7,8,this\n"
                            "left:,,,,left\n";
  FILE *f = tmpfile();
  if (!f) {
    perror("tmpfile");
    return 1;
  }
  fputs("a,b,c\n1,2,3\n4,5,6\n7,8,9\n\n", f);
  rewind(f);

  struct source src = {0};
  struct run r = {0};
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.stream = f;
  opts.keep_empty_header_rows = 1;
  opts.overwrite.ctx = &src;
  opts.overwrite.open = source_open;
  opts.overwrite.next = source_next;
  opts.overwrite.close = source_close;
  if (!pull) {
    opts.row_handler = row_handler;
    opts.ctx = &r;
  }
  int err = 0;
  if (!(r.parser = zsv_new(&opts))) {
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    err = 1;
  } else {
    if (pull) {
      while (zsv_next_row(r.parser) == zsv_status_row)
        row_handler(&r);
    } else {
      while (zsv_parse_more(r.parser) == zsv_status_ok)
        ;
      zsv_finish(r.parser);
    }
    zsv_delete(r.parser);
    if (strcmp(r.out, want)) {
      fprintf(stderr, "FAIL [%s]: got\n%s\nwant\n%s", label, r.out, want);
      err = 1;
    }
  }
  fclose(f);
  return err;
}

int main(void) {
  int failures = 0;
  failures += run_case("push", 0);
  failures += run_case("pull", 1);
  return failures ? 1 : 0;
}
