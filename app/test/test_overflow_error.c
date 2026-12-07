/*
 * Tests of `overflow_error` through the library API:
 * - pull mode (zsv_next_row) returns zsv_status_overflow for a wide row mid-file
 *   and for a wide final row with no trailing newline, after handing back the rows
 *   before it
 * - an inserted header row (insert_header_row) exactly the size of the parse buffer
 *   fails with the option on (the row end needs one more byte), and is cut with the
 *   option off without writing past the buffer (run under ASan to check the latter)
 * - push mode (zsv_parse_bytes) returns zsv_status_overflow for a wide row mid-input,
 *   delivers only the rows before it, and zsv_finish then returns zsv_status_overflow too;
 *   (ZSV_EXTRAS) the same holds when the wide row is also the max_rows row
 * - an unclosed quoted cell that fills the parse buffer, given to zsv_parse_bytes,
 *   makes zsv_finish return zsv_status_overflow, and (ZSV_EXTRAS) zsv_finish
 *   reports that status once to the completed callback
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zsv.h>

#define TEST_MAX_COLS 8
#define TEST_BUFFSIZE 4096

static int discard_err(void *ctx, const char *fmt, ...) {
  (void)ctx;
  (void)fmt;
  return 0;
}

static FILE *tmpfile_with(const char *s) {
  FILE *f = tmpfile();
  if (!f) {
    perror("tmpfile");
    return NULL;
  }
  if (fputs(s, f) == EOF) {
    perror("fputs");
    fclose(f);
    return NULL;
  }
  rewind(f);
  return f;
}

static int pull_case(const char *label, const char *data, size_t want_rows) {
  FILE *f = tmpfile_with(data);
  if (!f)
    return 1;

  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.stream = f;
  opts.max_columns = TEST_MAX_COLS;
  opts.overflow_error = 1;
  opts.errprintf = discard_err;

  zsv_parser parser = zsv_new(&opts);
  if (!parser) {
    fclose(f);
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    return 1;
  }

  size_t got_rows = 0;
  enum zsv_status st;
  while ((st = zsv_next_row(parser)) == zsv_status_row)
    got_rows++;
  enum zsv_status st2 = zsv_next_row(parser); /* stays failed */

  zsv_delete(parser);
  fclose(f);

  if (got_rows != want_rows || st != zsv_status_overflow || st2 != zsv_status_overflow) {
    fprintf(stderr, "FAIL [%s]: rows=%zu status=%d then %d, want rows=%zu status=%d\n", label, got_rows, st, st2,
            want_rows, zsv_status_overflow);
    return 1;
  }
  return 0;
}

static void count_row(void *ctx) {
  (*(size_t *)ctx)++;
}

static int push_case(const char *label, size_t max_rows) {
  static const char data[] = "a,b\n1,2\n1,2,3,4,5,6,7,8,9\n3,4\n";
  size_t rows = 0;
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.max_columns = TEST_MAX_COLS;
  opts.overflow_error = 1;
  opts.errprintf = discard_err;
  opts.row_handler = count_row;
  opts.ctx = &rows;
#ifdef ZSV_EXTRAS
  opts.max_rows = max_rows;
#else
  (void)max_rows;
#endif

  zsv_parser parser = zsv_new(&opts);
  if (!parser) {
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    return 1;
  }
  enum zsv_status st = zsv_parse_bytes(parser, (const unsigned char *)data, sizeof(data) - 1);
  enum zsv_status st2 = zsv_finish(parser);
  zsv_delete(parser);
  if (rows != 2 || st != zsv_status_overflow || st2 != zsv_status_overflow) {
    fprintf(stderr, "FAIL [%s]: rows=%zu parse=%d finish=%d, want rows=2 parse=%d finish=%d\n", label, rows, st, st2,
            zsv_status_overflow, zsv_status_overflow);
    return 1;
  }
  return 0;
}

static int insert_header_case(const char *label, char overflow_error, enum zsv_status want) {
  FILE *f = tmpfile_with("1,2\n");
  if (!f)
    return 1;
  char *header = malloc(TEST_BUFFSIZE + 1);
  if (!header) {
    fclose(f);
    fprintf(stderr, "FAIL [%s]: out of memory\n", label);
    return 1;
  }
  memset(header, 'h', TEST_BUFFSIZE);
  header[TEST_BUFFSIZE] = '\0';

  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.stream = f;
  opts.buffsize = TEST_BUFFSIZE;
  opts.max_row_size = TEST_BUFFSIZE / 2;
  opts.insert_header_row = header;
  opts.overflow_error = overflow_error;
  opts.errprintf = discard_err;

  int rc = 0;
  zsv_parser parser = zsv_new(&opts);
  if (!parser) {
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    rc = 1;
  } else {
    enum zsv_status st;
    while ((st = zsv_parse_more(parser)) == zsv_status_ok)
      ;
    if (st != want) {
      fprintf(stderr, "FAIL [%s]: status=%d, want %d\n", label, st, want);
      rc = 1;
    }
    zsv_delete(parser);
  }
  free(header);
  fclose(f);
  return rc;
}

#ifdef ZSV_EXTRAS
struct completed_calls {
  int count;
  int last_status;
};

static void count_completed(void *ctx, int status) {
  struct completed_calls *calls = ctx;
  calls->count++;
  calls->last_status = status;
}
#endif

static int finish_truncated_case(const char *label) {
  unsigned char *data = malloc(TEST_BUFFSIZE);
  if (!data) {
    fprintf(stderr, "FAIL [%s]: out of memory\n", label);
    return 1;
  }
  memset(data, 'x', TEST_BUFFSIZE);
  data[0] = '"';

  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.buffsize = TEST_BUFFSIZE;
  opts.max_row_size = TEST_BUFFSIZE / 2;
  opts.overflow_error = 1;
  opts.errprintf = discard_err;
#ifdef ZSV_EXTRAS
  struct completed_calls calls = {0};
  opts.completed.callback = count_completed;
  opts.completed.ctx = &calls;
#endif

  int rc = 0;
  zsv_parser parser = zsv_new(&opts);
  if (!parser) {
    fprintf(stderr, "FAIL [%s]: zsv_new failed\n", label);
    rc = 1;
  } else {
    enum zsv_status st = zsv_parse_bytes(parser, data, TEST_BUFFSIZE);
    enum zsv_status st2 = zsv_finish(parser);
    if (st != zsv_status_ok || st2 != zsv_status_overflow) {
      fprintf(stderr, "FAIL [%s]: parse=%d finish=%d, want %d and %d\n", label, st, st2, zsv_status_ok,
              zsv_status_overflow);
      rc = 1;
    }
#ifdef ZSV_EXTRAS
    if (calls.count != 1 || calls.last_status != zsv_status_overflow) {
      fprintf(stderr, "FAIL [%s]: completed callback calls=%d status=%d, want 1 and %d\n", label, calls.count,
              calls.last_status, zsv_status_overflow);
      rc = 1;
    }
#endif
    zsv_delete(parser);
  }
  free(data);
  return rc;
}

int main(void) {
  int failures = 0;
  failures += pull_case("pull mid-file", "a,b\n1,2\n1,2,3,4,5,6,7,8,9\n3,4\n", 2);
  failures += pull_case("pull final row", "a,b\n1,2\n1,2,3,4,5,6,7,8,9", 2);
  failures += push_case("push mid-input", 0);
  failures += push_case("push, wide row is the max_rows row", 3);
  failures += insert_header_case("insert header exact fit, on", 1, zsv_status_overflow);
  failures += insert_header_case("insert header exact fit, off", 0, zsv_status_no_more_input);
  failures += finish_truncated_case("finish: unclosed quote fills buffer");
  return failures ? 1 : 0;
}
