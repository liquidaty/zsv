/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define ZSV_COMMAND 2tsv
#include "zsv_command.h"

#include <zsv/utils/utf8.h>
#include <zsv/utils/cell_unquote.h>

enum zsv_2tsv_status {
  zsv_2tsv_status_ok = 0,
  zsv_2tsv_status_out_of_memory
};

#define ZSV_2TSV_BUFF_SIZE 65536

struct static_buff {
  char *buff; // will be ZSV_2TSV_BUFF_SIZE
  size_t used;
  FILE *stream;
};

struct zsv_2tsv_data {
  zsv_parser parser;
  struct static_buff out;
  unsigned char convert_to_space : 1;
  unsigned char _ : 7;
};

__attribute__((always_inline)) static inline void zsv_2tsv_flush(struct static_buff *b) {
  fwrite(b->buff, b->used, 1, b->stream);
  b->used = 0;
}

static inline void zsv_2tsv_write(struct static_buff *b, const unsigned char *s, size_t n) {
  if (n) {
    if (VERY_UNLIKELY(n + b->used > ZSV_2TSV_BUFF_SIZE)) {
      zsv_2tsv_flush(b);
      if (VERY_UNLIKELY(n > ZSV_2TSV_BUFF_SIZE)) { // n too big, so write directly
        fwrite(s, n, 1, b->stream);
        return;
      }
    }
    // n + used < buff size
    memcpy(b->buff + b->used, s, n);
    b->used += n;
  }
}

// zsv_to_tsv(): convert, if necessary, to text suitable for tab-delimited output.
// - return NULL if nothing to convert
// - else, return allocated char * of converted tsv (caller must free), and update *lenp
// - on error, set *err
__attribute__((always_inline)) static inline unsigned char *zsv_to_tsv(const unsigned char *utf8, size_t *len,
                                                                       enum zsv_2tsv_status *err,
                                                                       char convert_to_space) {
  // replace tab, newline and lf with \t, \n or \r or backslash
  size_t do_convert = 0;
  for (size_t i = 0; i < *len; i++) {
    if (UNLIKELY(utf8[i] == '\t' || utf8[i] == '\n' || utf8[i] == '\r' || utf8[i] == '\\'))
      do_convert++;
  }
  if (LIKELY(do_convert == 0))
    return NULL;

  unsigned char *converted = malloc(*len + do_convert + 1);
  if (!converted)
    *err = zsv_2tsv_status_out_of_memory;
  else {
    size_t j = 0;
    for (size_t i = 0; i < *len; i++) {
      if (UNLIKELY(utf8[i] == '\t' || utf8[i] == '\n' || utf8[i] == '\r' || utf8[i] == '\\')) {
        if (convert_to_space)
          converted[j++] = utf8[i] == '\\' ? '\\' : ' ';
        else {
          converted[j++] = '\\';
          converted[j++] = utf8[i] == '\t' ? 't' : utf8[i] == '\n' ? 'n' : utf8[i] == '\r' ? 'r' : '\\';
        }
      } else
        converted[j++] = utf8[i];
    }
    converted[j] = '\0';
    *len = j;
  }
  return converted;
}

__attribute__((always_inline)) static inline void zsv_2tsv_cell(struct zsv_2tsv_data *data, unsigned char *utf8_value,
                                                                size_t len, char no_newline_or_slash,
                                                                char convert_to_space) {
  // output cell contents (converted if necessary)
  if (len) {
    enum zsv_2tsv_status err = zsv_2tsv_status_ok;
    if (VERY_LIKELY(no_newline_or_slash && !memchr(utf8_value, '\t', len))) {
      zsv_2tsv_write(&data->out, utf8_value, len);
      return;
    }

    // if we're here, there either definitely an embedded tab, or maybe an embedded \n or \r
    unsigned char *converted = zsv_to_tsv(utf8_value, &len, &err, convert_to_space);
    if (converted != NULL) {
      zsv_2tsv_write(&data->out, converted, len);
      free(converted);
    } else if (UNLIKELY(err))
      fprintf(stderr, "Out of memory!\n");
    else
      zsv_2tsv_write(&data->out, utf8_value, len);
  }
}

// unquote: the parser may use the fast engine, which stores a quoted cell raw (quotes kept); unquoting in place
// only shortens the cell, and each cell is read once
// contiguous: the row's cells lie in one span of the parse buffer, which one search checks for \n, \r and \\;
// overwritten cells point elsewhere, so each cell is then checked by itself
__attribute__((always_inline)) static inline void zsv_2tsv_row_cells(void *ctx, const char unquote,
                                                                     const char contiguous) {
  struct zsv_2tsv_data *data = ctx;
  unsigned int cols = zsv_cell_count(data->parser);
  if (cols) {
    struct zsv_cell cell = zsv_get_cell(data->parser, 0);
    char no_newline_or_slash = 0;
    if (contiguous) {
      struct zsv_cell end = zsv_get_cell(data->parser, cols - 1);
      unsigned char *start = cell.str;
      size_t row_len = end.str + end.len - start;
      if (LIKELY(!(memchr(start, '\n', row_len) || memchr(start, '\r', row_len) || memchr(start, '\\', row_len))))
        no_newline_or_slash = 1;
    }

    const char convert_to_space = data->convert_to_space;
    if (unquote && zsv_cell_is_raw_quoted(&cell))
      zsv_cell_unquote_raw(&cell);
    zsv_2tsv_cell(ctx, cell.str, cell.len, no_newline_or_slash, convert_to_space);
    for (unsigned int i = 1; i < cols; i++) {
      zsv_2tsv_write(&data->out, (const unsigned char *)"\t", 1);
      cell = zsv_get_cell(data->parser, i);
      if (unquote && zsv_cell_is_raw_quoted(&cell))
        zsv_cell_unquote_raw(&cell);
      zsv_2tsv_cell(ctx, cell.str, cell.len, no_newline_or_slash, convert_to_space);
    }
  }
  zsv_2tsv_write(&data->out, (const unsigned char *)"\n", 1);
}

static void zsv_2tsv_row(void *ctx) {
  zsv_2tsv_row_cells(ctx, 0, 1);
}

static void zsv_2tsv_row_unquote(void *ctx) {
  zsv_2tsv_row_cells(ctx, 1, 1);
}

static void zsv_2tsv_row_overwrite(void *ctx) {
  zsv_2tsv_row_cells(ctx, 0, 0);
}

static void zsv_2tsv_row_unquote_overwrite(void *ctx) {
  zsv_2tsv_row_cells(ctx, 1, 0);
}

int zsv_2tsv_usage(int rc) {
  static const char *zsv_2tsv_usage_msg[] = {
    ZSV_USAGE_PROG " " APPNAME ": convert CSV to TSV (tab-delimited text) suitable for simple-delimiter",
    "          text processing. By default, embedded tabs or multilines will be escaped",
    "          to \\t, \\n or \\r, respectively",
    "",
    "Usage: " ZSV_USAGE_PROG " " APPNAME " [filename] [options]",
    "  e.g. " ZSV_USAGE_PROG " " APPNAME " < file.csv > file.tsv",
    "",
    "Options:",
    "  -o <file>         : save output to <file>",
    "  --convert-to-space: convert embedded \\t, \\n or \\r to space",
    NULL,
  };

  zsv_print_usage(zsv_2tsv_usage_msg);

  return rc;
}

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *optsp,
                               struct zsv_prop_handler *custom_prop_handler) {
  struct zsv_opts opts = *optsp;
  struct zsv_2tsv_data data = {0};
  const char *input_path = NULL;
  int err = 0;
  for (int i = 1; !err && i < argc; i++) {
    if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))
      return zsv_2tsv_usage(0);
    if (!strcmp(argv[i], "--convert-to-space"))
      data.convert_to_space = 1;
    else if (!strcmp(argv[i], "-o") || !strcmp(argv[i], "--output")) {
      if (++i >= argc)
        fprintf(stderr, "%s option requires a filename value\n", argv[i - 1]), err = 1;
      else if (data.out.stream && data.out.stream != stdout)
        fprintf(stderr, "Output file specified more than once\n"), err = 1;
      else if (!(data.out.stream = fopen(argv[i], "wb")))
        fprintf(stderr, "Unable to open for writing: %s\n", argv[i]), err = 1;
    } else if (zsv_arg_is_option(argv[i])) {
      err = zsv_err_unrecognized_option(argv[i]);
    } else {
      if (opts.stream)
        fprintf(stderr, "Input file specified more than once\n"), err = 1;
      else if (!strcmp(argv[i], "-"))
        ; /* bare '-' is the stdin sentinel; leave opts.stream unset (stdin default) */
      else if (!(opts.stream = fopen(argv[i], "rb")))
        fprintf(stderr, "Unable to open for reading: %s\n", argv[i]), err = 1;
      else
        input_path = argv[i];
    }
  }

  if (err) {
    goto exit_2tsv;
  }

  if (!opts.stream) {
#ifdef NO_STDIN
    fprintf(stderr, "Please specify an input file\n");
    err = 1;
    goto exit_2tsv;
#else
    opts.stream = stdin;
#endif
  }

  if (!data.out.stream)
    data.out.stream = stdout;

  // with '"' as the malformed-UTF-8 replacement, replaced bytes in a raw cell would read as quoting
  if (opts.malformed_utf8_replace == '"' && opts.scan_engine != ZSV_SCAN_ENGINE_COMPAT) {
    if (opts.scan_engine == ZSV_SCAN_ENGINE_FAST && opts.verbose)
      fprintf(stderr, "Note: 2tsv -u '\"' does not support --parser fast; using compat\n");
    opts.scan_engine = ZSV_SCAN_ENGINE_COMPAT;
  }
  // unquote only when the parser resolves to the fast engine, which stores a quoted cell raw
  const char fast_engine = zsv_opts_engine_is_fast(&opts);
  opts.row_handler = fast_engine ? zsv_2tsv_row_unquote : zsv_2tsv_row;
  opts.ctx = &data;
  if (zsv_new_with_properties(&opts, custom_prop_handler, input_path, &data.parser) == zsv_status_ok) {
    if (opts.overwrite.open) // -1 found an overwrite source: overwritten cells are not in the parse buffer
      zsv_set_row_handler(data.parser, fast_engine ? zsv_2tsv_row_unquote_overwrite : zsv_2tsv_row_overwrite);
    char output[ZSV_2TSV_BUFF_SIZE];
    data.out.buff = output;

    zsv_handle_ctrl_c_signal();
    enum zsv_status status = zsv_status_ok;
    while (!zsv_signal_interrupted && (status = zsv_parse_more(data.parser)) == zsv_status_ok)
      ;
    zsv_finish(data.parser);
    zsv_delete(data.parser);
    zsv_2tsv_flush(&data.out);
    if (zsv_parse_failed(status))
      err = 1;
  } else
    err = 1;

exit_2tsv:
  if (opts.stream && opts.stream != stdin)
    fclose(opts.stream);
  if (data.out.stream && data.out.stream != stdout)
    fclose(data.out.stream);
  return err;
}
