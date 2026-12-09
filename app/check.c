/*
 * Copyright (C) 2025 Liquidaty and zsv contributors. All rights reserved.
 *
 * This file is part of zsv/lib, distributed under the MIT license as defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <errno.h>

#define ZSV_COMMAND check
#include "zsv_command.h"

#define _GNU_SOURCE 1
#include <stdlib.h>
#include <string.h>
#include <zsv/utils/arg.h>
#include <zsv/utils/err.h>
#include <zsv/utils/cell_unquote.h>

#ifdef USE_SIMDUTF
#include "check/simdutf_wrapper.h"
#define USAGE_APPNAME APPNAME " (simdutf8)"
#else
#include "check/utf8.c"
#define USAGE_APPNAME APPNAME
#endif

struct zsv_check_data {
  FILE *in;
  FILE *out;
  const char *input_path;
  zsv_parser parser;
  size_t row_ix;
  size_t column_count;
  int err;
  unsigned char *row_text; // zsv_check_row_cells(): the row as CSV, for --display-row
  size_t row_text_len;
  size_t row_text_cap;
  unsigned char delimiter;
  unsigned char display_row : 1;
  unsigned char check_utf8 : 1;
  unsigned char overwrites : 1; // an overwrite source is open (-1): overwritten cells are not in the parse buffer
  unsigned char _ : 5;
};

#ifdef USE_SIMDUTF
#define UTF8VALIDATOR simdutf_is_valid_utf8
#else
#define UTF8VALIDATOR utf8_is_valid
#endif

// append a cell's value to data->row_text, CSV-quoted if needed; returns 0 if out of memory
// (zsv_csv_quote() quotes only on commas and allocates per cell; check accepts other delimiters)
static char zsv_check_row_text_add(struct zsv_check_data *data, struct zsv_cell c, char first) {
  size_t need = data->row_text_len + 3 + c.len * 2; // delimiter, two quotes, each byte possibly doubled
  if (need > data->row_text_cap) {
    size_t cap = need > data->row_text_cap * 2 ? need : data->row_text_cap * 2;
    unsigned char *t = realloc(data->row_text, cap);
    if (!t)
      return 0;
    data->row_text = t;
    data->row_text_cap = cap;
  }
  unsigned char *o = data->row_text + data->row_text_len;
  if (!first)
    *o++ = data->delimiter;
  if (c.len) {
    const unsigned char *p = c.str, *end = c.str + c.len;
    while (p < end && *p != '"' && *p != '\n' && *p != '\r' && *p != data->delimiter)
      p++;
    if (p == end) { // no quoting needed
      memcpy(o, c.str, c.len);
      o += c.len;
    } else { // quoted: copy up to and including each quote, then add one
      *o++ = '"';
      for (p = c.str; p < end;) {
        const unsigned char *q = memchr(p, '"', (size_t)(end - p));
        size_t k = (size_t)((q ? q + 1 : end) - p);
        memcpy(o, p, k);
        o += k;
        p += k;
        if (q)
          *o++ = '"';
      }
      *o++ = '"';
    }
  }
  data->row_text_len = (size_t)(o - data->row_text);
  return 1;
}

// write ": " and row_text; fwrite takes a size_t length, where a %.*s precision is an int
static void zsv_check_print_row_text(struct zsv_check_data *data) {
  fputs(": ", data->out);
  fwrite(data->row_text, 1, data->row_text_len, data->out);
}

/*
 * Check a row cell by cell and report each issue; with --display-row, show the row as CSV built from its cell
 * values (the compat engine unquotes in place, so the input bytes of a quoted row are gone). Reads each cell once,
 * so it also serves rows with overwrites. Runs for rows that fail zsv_check_row(), rows with an overwrite, and
 * every row of a header with no cells
 */
ZSV_NOINLINE ZSV_COLD static void zsv_check_row_cells(void *ctx) {
  struct zsv_check_data *data = ctx;
  size_t column_count = zsv_cell_count(data->parser);
  char invalid_utf8 = 0, row_text_ok = data->display_row;
  data->row_text_len = 0;
  for (size_t i = 0; i < column_count; i++) {
    struct zsv_cell c = zsv_get_cell(data->parser, i);
    if (zsv_cell_is_raw_quoted(&c))
      zsv_cell_unquote_raw(&c);
    if (data->check_utf8 && !invalid_utf8 && c.len && !UTF8VALIDATOR(c.str, c.len))
      invalid_utf8 = 1;
    if (row_text_ok)
      row_text_ok = zsv_check_row_text_add(data, c, i == 0);
  }
  char count_differs = column_count != data->column_count;
  if ((count_differs || invalid_utf8) && data->display_row && !row_text_ok) {
    zsv_printerr(1, "Out of memory!");
    data->err = 1;
  }
  if (count_differs) {
    fprintf(data->out, "Row %zu column count (%zu) differs from header (%zu)", data->row_ix, column_count,
            data->column_count);
    data->err = 1;
    if (row_text_ok && column_count > 0)
      zsv_check_print_row_text(data);
    fprintf(data->out, "\n");
  }
  if (invalid_utf8) {
    data->err = 1;
    fprintf(data->out, "Row %zu invalid utf8", data->row_ix);
    if (row_text_ok)
      zsv_check_print_row_text(data);
    fprintf(data->out, "\n");
  }
  data->row_ix++;
}

// a row whose cells are all in the parse buffer: one utf8 check over the span from its first cell to its last.
// A row that fails a check goes to zsv_check_row_cells(). Inlined into each row handler that checks rows
static ZSV_ALWAYS_INLINE void zsv_check_row_span(void *ctx) {
  struct zsv_check_data *data = ctx;
  size_t column_count = data->column_count; // equal to the row's cell count past the next test
  if (VERY_UNLIKELY(zsv_cell_count(data->parser) != column_count)) {
    zsv_check_row_cells(ctx);
    return;
  }
  if (data->check_utf8) {
    // column_count > 0: zsv_check_header() does not install this handler for a header with no cells
    unsigned const char *row_start = zsv_get_cell(data->parser, 0).str;
    struct zsv_cell last_cell = zsv_get_cell(data->parser, column_count - 1);
    size_t row_len = (size_t)(last_cell.str + last_cell.len - row_start);
    if (row_len > 0 && !UTF8VALIDATOR(row_start, row_len)) {
      zsv_check_row_cells(ctx);
      return;
    }
  }
  data->row_ix++;
}

static void zsv_check_row(void *ctx) {
  zsv_check_row_span(ctx);
}

// zsv_check_row() for a parser with an overwrite source. A row with no overwrite goes to zsv_check_row_span(),
// whose single span is valid for it; once no overwrites are left, zsv_check_row() becomes the row handler
static void zsv_check_row_overwrite(void *ctx) {
  struct zsv_check_data *data = ctx;
  enum zsv_row_overwrite s = zsv_row_overwrite_status(data->parser);
  if (VERY_LIKELY(s == zsv_row_overwrite_none))
    zsv_check_row_span(ctx);
  else if (s == zsv_row_overwrite_none_left) {
    zsv_set_row_handler(data->parser, zsv_check_row);
    zsv_check_row(ctx);
  } else
    zsv_check_row_cells(ctx);
}

static void zsv_check_header(void *ctx) {
  struct zsv_check_data *data = ctx;
  data->column_count = zsv_cell_count(data->parser);
  data->row_ix++;
  zsv_set_row_handler(data->parser, !data->column_count ? zsv_check_row_cells
                                    : data->overwrites  ? zsv_check_row_overwrite
                                                        : zsv_check_row);
}

static int zsv_check_usage(void) {
  const char *zsv_check_usage_msg[] = {
    ZSV_USAGE_PROG " " USAGE_APPNAME ": check input for anomalies",
    "",
    "Usage: " ZSV_USAGE_PROG " " APPNAME " <filename>",
    "",
    "Options:",
    "  -o,--output <path> : output to specified file path",
    "  --display-row      : display the row contents with any reported issue",
    //    "  --utf8             : check for invalid utf8",
    // "  --all              : run all checks",
    "",
    "If no check options are provided, all checks are run",
    NULL,
  };
  zsv_print_usage(zsv_check_usage_msg);
  return 1;
}

// returns nonzero if writing the output failed
static int zsv_check_cleanup(struct zsv_check_data *data) {
  int err = 0;
  free(data->row_text);
  if (data->in && data->in != stdin)
    fclose(data->in);
  if (data->out) {
    if (fflush(data->out) == EOF || ferror(data->out)) // ferror: an earlier write failed
      err = zsv_printerr(1, "Error writing output");
    if (data->out != stdout && fclose(data->out) == EOF && !err)
      err = zsv_printerr(1, "Error writing output: %s", strerror(errno));
  }
  return err;
}

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *optsp,
                               struct zsv_prop_handler *custom_prop_handler) {
  if (argc < 1 || (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")))) {
    zsv_check_usage();
    return 0;
  }
  struct zsv_opts opts = *optsp;
  struct zsv_check_data data = {0};
  int err = 0;
  for (int arg_i = 1; !err && arg_i < argc; arg_i++) {
    const char *arg = argv[arg_i];
    if (!strcmp(arg, "--display-row"))
      data.display_row = 1;
    // else if (!strcmp(arg, "--utf8"))
    // data.check_utf8 = 1;
    else if (!strcmp(arg, "-o") || !strcmp(arg, "--output")) {
      if (data.out)
        err = zsv_printerr(1, "Output specified more than once");
      else {
        const char *fn = zsv_next_arg(++arg_i, argc, argv, &err);
        if (!(fn && *fn))
          err = zsv_printerr(1, "%s requires a filename value", arg);
        else if (!(data.out = fopen(fn, "wb"))) {
          err = errno;
          perror(fn);
        }
      }
    } else if (zsv_arg_is_option(arg)) {
      err = zsv_err_unrecognized_option(arg);
    } else if (!data.in) {
#ifndef NO_STDIN
      if (!strcmp(arg, "-"))
        data.in = stdin;
#endif
      if (!data.in) {
        if (!(data.in = fopen(arg, "rb"))) {
          err = 1;
          perror(arg);
        } else
          data.input_path = arg;
      }
    } else {
      fprintf(stderr, "Unrecognized option: %s\n", arg);
      err = 1;
    }
  }

  if (!err && !data.in) {
#ifndef NO_STDIN
    data.in = stdin;
#else
    fprintf(stderr, "Please specify an input file\n");
    err = 1;
#endif
  }

  if (err) {
    (void)zsv_check_cleanup(&data);
    return 1;
  }

  data.check_utf8 = 1;
  if (!data.out)
    data.out = stdout;
  opts.row_handler = zsv_check_header;
  opts.stream = data.in;
  opts.ctx = &data;
  if (zsv_new_with_properties(&opts, custom_prop_handler, data.input_path, &data.parser) != zsv_status_ok)
    err = 1;
  else {
    data.overwrites = opts.overwrite.open != NULL; // -1 found an overwrite source
    data.delimiter = (unsigned char)(opts.delimiter ? opts.delimiter : ',');
    // process the input data
    zsv_handle_ctrl_c_signal();
    enum zsv_status status = zsv_status_ok;
    while (!zsv_signal_interrupted && (status = zsv_parse_more(data.parser)) == zsv_status_ok)
      ;
    zsv_finish(data.parser);
    zsv_delete(data.parser);
    if (zsv_parse_failed(status))
      err = 1;
  }
  int write_err = zsv_check_cleanup(&data);
  if (!err)
    err = data.err;
  if (!err)
    err = write_err;
  return err;
}
