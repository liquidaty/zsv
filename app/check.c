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
  unsigned char *row_text; // zsv_check_row_overwritten(): the row as CSV, for --display-row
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

static void zsv_check_row(void *ctx) {
  struct zsv_check_data *data = ctx;
  size_t column_count = zsv_cell_count(data->parser);
  unsigned const char *row_start = NULL;
  size_t row_len;
  if (column_count != data->column_count) {
    fprintf(data->out, "Row %zu column count (%zu) differs from header (%zu)", data->row_ix, column_count,
            data->column_count);
    data->err = 1;
    if (data->display_row && column_count > 0) {
      row_start = zsv_get_cell(data->parser, 0).str;
      struct zsv_cell last_cell = zsv_get_cell(data->parser, column_count - 1);
      row_len = (last_cell.str + last_cell.len - row_start);
      fprintf(data->out, ": %.*s", (int)row_len, row_start);
    }
    fprintf(data->out, "\n");
  }
  if (data->check_utf8) {
    if (!row_start) {
      row_start = zsv_get_cell(data->parser, 0).str;
      struct zsv_cell last_cell = zsv_get_cell(data->parser, column_count - 1);
      row_len = (last_cell.str + last_cell.len - row_start);
    }
    if (row_len > 0 && !UTF8VALIDATOR(row_start, row_len)) {
      data->err = 1;
      fprintf(data->out, "Row %zu invalid utf8", data->row_ix);
      if (data->display_row)
        fprintf(data->out, ": %.*s", (int)row_len, row_start);
      fprintf(data->out, "\n");
    }
  }
  data->row_ix++;
}

// append a cell to data->row_text, CSV-quoted if needed; returns 0 if out of memory
// (zsv_csv_quote() quotes only on commas and allocates per cell; check accepts other delimiters).
// A cell the fast engine stored raw is already in CSV form and is copied as is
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
  char quote = 0;
  if (!zsv_cell_is_raw_quoted(&c))
    for (size_t i = 0; i < c.len && !quote; i++)
      quote = c.str[i] == '"' || c.str[i] == '\n' || c.str[i] == '\r' || c.str[i] == data->delimiter;
  if (quote)
    *o++ = '"';
  for (size_t i = 0; i < c.len; i++) {
    if (quote && c.str[i] == '"')
      *o++ = '"';
    *o++ = c.str[i];
  }
  if (quote)
    *o++ = '"';
  data->row_text_len = (size_t)(o - data->row_text);
  return 1;
}

// zsv_check_row_overwrite() for a row with an overwrite: an overwritten cell's value lies outside the parse buffer
// and the overwrite cursor only moves forward, so each cell is read once: checked by itself and, with --display-row,
// written as CSV into row_text
ZSV_NOINLINE static void zsv_check_row_overwritten(void *ctx) {
  struct zsv_check_data *data = ctx;
  size_t column_count = zsv_cell_count(data->parser);
  char overwritten = 0, invalid_utf8 = 0, row_text_ok = data->display_row;
  data->row_text_len = 0;
  for (size_t i = 0; i < column_count; i++) {
    struct zsv_cell c = zsv_get_cell(data->parser, i);
    if (c.overwritten)
      overwritten = 1;
    if (data->check_utf8 && !invalid_utf8 && c.len && !UTF8VALIDATOR(c.str, c.len))
      invalid_utf8 = 1;
    if (row_text_ok)
      row_text_ok = zsv_check_row_text_add(data, c, i == 0);
  }
  if (!overwritten) {
    zsv_check_row(ctx);
    return;
  }
  if (data->display_row && !row_text_ok) {
    zsv_printerr(1, "Out of memory!");
    data->err = 1;
  }
  if (column_count != data->column_count) {
    fprintf(data->out, "Row %zu column count (%zu) differs from header (%zu)", data->row_ix, column_count,
            data->column_count);
    data->err = 1;
    if (row_text_ok && column_count > 0)
      fprintf(data->out, ": %.*s", (int)data->row_text_len, data->row_text);
    fprintf(data->out, "\n");
  }
  if (invalid_utf8) {
    data->err = 1;
    fprintf(data->out, "Row %zu invalid utf8", data->row_ix);
    if (row_text_ok)
      fprintf(data->out, ": %.*s", (int)data->row_text_len, data->row_text);
    fprintf(data->out, "\n");
  }
  data->row_ix++;
}

// zsv_check_row() for a parser with an overwrite source. A row with no overwrite goes to zsv_check_row(), whose
// single span is valid for it; once no overwrites are left, zsv_check_row() becomes the row handler
static void zsv_check_row_overwrite(void *ctx) {
  struct zsv_check_data *data = ctx;
  enum zsv_row_overwrite s = zsv_row_overwrite_status(data->parser);
  if (VERY_LIKELY(s == zsv_row_overwrite_none))
    zsv_check_row(ctx);
  else if (s == zsv_row_overwrite_none_left) {
    zsv_set_row_handler(data->parser, zsv_check_row);
    zsv_check_row(ctx);
  } else
    zsv_check_row_overwritten(ctx);
}

static void zsv_check_header(void *ctx) {
  struct zsv_check_data *data = ctx;
  data->column_count = zsv_cell_count(data->parser);
  data->row_ix++;
  zsv_set_row_handler(data->parser, data->overwrites ? zsv_check_row_overwrite : zsv_check_row);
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

static void zsv_check_cleanup(struct zsv_check_data *data) {
  free(data->row_text);
  if (data->in && data->in != stdin)
    fclose(data->in);
  if (data->out && data->out != stdout)
    fclose(data->out);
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
    zsv_check_cleanup(&data);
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
    enum zsv_status status;
    while (!zsv_signal_interrupted && (status = zsv_parse_more(data.parser)) == zsv_status_ok)
      ;
    zsv_finish(data.parser);
    zsv_delete(data.parser);
  }
  zsv_check_cleanup(&data);
  if (!err)
    err = data.err;
  return err;
}
