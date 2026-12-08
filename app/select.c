/*
 * Copyright (C) 2025 Liquidaty and zsv contributors. All rights reserved.
 *
 * This file is part of zsv/lib, distributed under the MIT license as defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <assert.h>
#ifndef _WIN32
#include <sys/types.h> // off_t
#endif
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>

// Added for pthreads and parallel I/O management
#include <pthread.h>
#include <string.h> // memcpy, free, etc.

#define ZSV_COMMAND select
#include "zsv_command.h"

#include <zsv/utils/writer.h>
#include <zsv/utils/utf8.h>
#include <zsv/utils/string.h>
#include <zsv/utils/cell_unquote.h>
#include <zsv/utils/mem.h>
#include <zsv/utils/memmem.h>
#include <zsv/utils/arg.h>
#include <zsv/utils/os.h>
#include <zsv/utils/file.h>
#include <zsv/utils/rng.h>
#include "utils/chunk.h"

#include "select/internal.h" // various defines and structs
#include "select/usage.c"    // zsv_select_usage()
#include "select/fixed.c"    // auto_detect_fixed_column_sizes()
#include "utils/cat.c"

// zsv_select_add_search(), zsv_select_search_str_delete()
#include "select/search.c"

// struct zsv_select_regex, zsv_select_add_regex(), zsv_select_regexs_delete()
#include "select/regex.c"

// zsv_select_cell_clean(), zsv_select_row_search_hit(), zsv_select_output_cell(),
// zsv_select_row_in_population(), zsv_select_row_limit()
#include "select/processing.c"

// zsv_select_add_exclusion(), zsv_select_get_header_name(),
// zsv_select_check_exclusions_are_indexes()
#include "select/selection.c"

// zsv_select_add_rename(), zsv_select_apply_renames(), zsv_select_renames_delete()
#include "select/rename.c"

#ifndef ZSV_NO_PARALLEL
#include "select/parallel.c" // zsv_parallel_data_new(), zsv_parallel_data_delete()

#define ZSV_SELECT_PARALLEL_MIN_BYTES (1024 * 1024 * 2) // don't parallelize if < 2 MB of data (after header)
#define ZSV_SELECT_PARALLEL_BUFFER_SZ (1024 * 1024 * 8) // to do: make customizable or dynamic

__attribute__((always_inline)) static inline void zsv_select_data_row_engine(void *ctx, const char fast_engine,
                                                                             const char clean_once);

static void zsv_select_data_row_parallel_done(void *ctx) {
  struct zsv_select_data *data = ctx;
  data->next_row_start = zsv_cum_scanned_length(data->parser) - zsv_row_length_raw_bytes(data->parser);
  zsv_abort(data->parser);
  data->cancelled = 1;
}
// one row handler per engine and data->cleaned use, chosen when it is installed, so the row handler tests neither
__attribute__((always_inline)) static inline void zsv_select_data_row_parallel_engine(void *ctx, const char fast_engine,
                                                                                      const char clean_once) {
  struct zsv_select_data *data = ctx;
  zsv_select_data_row_engine(ctx, fast_engine, clean_once);

  if (UNLIKELY((off_t)zsv_cum_scanned_length(data->parser) >= data->end_offset_limit)) {
    // parse one more row to get accurate next-row start
    zsv_set_row_handler(data->parser, zsv_select_data_row_parallel_done);
  }
}

static void zsv_select_data_row_parallel(void *ctx) {
  zsv_select_data_row_parallel_engine(ctx, 0, 0);
}

static void zsv_select_data_row_parallel_fast(void *ctx) {
  zsv_select_data_row_parallel_engine(ctx, 1, 0);
}

// data->cleaned is set only with a cleaner or a search, each of which falls back to compat
ZSV_COLD static void zsv_select_data_row_parallel_clean_once(void *ctx) {
  zsv_select_row_clean_overwrites(ctx);
  zsv_select_data_row_parallel_engine(ctx, 0, 1);
}

static void (*zsv_select_parallel_row_handler(const struct zsv_select_data *data))(void *) {
  return data->cleaned       ? zsv_select_data_row_parallel_clean_once
         : data->fast_engine ? zsv_select_data_row_parallel_fast
                             : zsv_select_data_row_parallel;
}

/*
 * A chunk parser's error output: fprintf to the main parser's errf (stderr if none), as the library prints when
 * errprintf is not set (select does not set it). Silent while quiet is set
 */
struct zsv_select_chunk_err {
  FILE *f;
  char quiet;
};

static int zsv_select_chunk_errprintf(void *ctx, const char *fmt, ...) {
  struct zsv_select_chunk_err *err = ctx;
  if (err->quiet)
    return 0;
  va_list argv;
  va_start(argv, fmt);
  int n = vfprintf(err->f, fmt, argv);
  va_end(argv);
  return n;
}

/*
 * Give a chunk parser the main parser's --fixed or --fixed-auto offsets, if any. The main parser has printed their
 * warnings; on failure, print one error
 */
static enum zsv_status zsv_select_chunk_set_fixed(struct zsv_select_data *data, struct zsv_select_chunk_err *err,
                                                  int chunk_id) {
  if (!data->fixed.count)
    return zsv_status_ok;
  err->quiet = 1;
  enum zsv_status stat = zsv_set_fixed_offsets(data->parser, data->fixed.count, data->fixed.offsets);
  err->quiet = 0;
  if (stat != zsv_status_ok)
    zsv_select_chunk_errprintf(err, "Chunk %d: fixed-width offsets: %s\n", chunk_id,
                               (const char *)zsv_parse_status_desc(stat));
  return stat;
}

/*
 * ZSV_SELECT_CHUNK_ALLOC(site, chunk_id, alloc): an allocation in a -j chunk, a fault-injection point for tests.
 * - release builds: expands to (alloc)
 * - test builds, compiled with -DZSV_SELECT_TEST_CHUNK_ALLOC (app/test/Makefile's test-select-chunk-alloc only):
 *   if the environment variable ZSV_SELECT_TEST_FAIL is <site><chunk id>, e.g. p2, the allocation at that site in
 *   that chunk yields NULL without allocating
 * Sites: 'w' (writer), 'p' (parser), 'c' (cleaned-cell cache), 'r' (search regexs)
 */
#ifdef ZSV_SELECT_TEST_CHUNK_ALLOC
static char zsv_select_test_chunk_alloc_fails(char site, int chunk_id) {
  const char *s = getenv("ZSV_SELECT_TEST_FAIL");
  return s && *s == site && atoi(s + 1) == chunk_id;
}
#define ZSV_SELECT_CHUNK_ALLOC(site, chunk_id, alloc)                                                                  \
  (zsv_select_test_chunk_alloc_fails(site, chunk_id) ? NULL : (alloc))
#else
#define ZSV_SELECT_CHUNK_ALLOC(site, chunk_id, alloc) (alloc)
#endif

static void *zsv_select_process_chunk_internal(struct zsv_chunk_data *cdata) {
  if (cdata->start_offset >= cdata->end_offset) {
    cdata->skip = 1;
    return NULL;
  }

  struct zsv_select_data data = {0}; // local, non-shared zsv_select_data instance

  // the main data as it was before any data row: the main thread changes its own copy while workers run
  memcpy(&data, cdata->setup, sizeof(data));
  data.parallel_data = NULL; // clear parallel data pointer in local copy
  data.raw_cell = NULL;      // the copy's own scratch, freed below
  data.out_of_memory = 0;
  data.raw_cell_size = 0;
  data.cancelled = 0; // necessary in case we are re-running due to incorrect chunk start

  struct zsv_opts opts = {0};
  opts.max_columns = cdata->opts->max_columns;
  opts.max_row_size = cdata->opts->max_row_size;
  opts.buffsize = cdata->opts->buffsize; // the main parser's: where rows are cut, and the limit on --fixed offsets
  opts.delimiter = cdata->opts->delimiter;
  opts.no_quotes = cdata->opts->no_quotes;
  opts.verbose = cdata->opts->verbose;
  opts.malformed_utf8_replace = cdata->opts->malformed_utf8_replace;
  struct zsv_select_chunk_err err = {cdata->opts->errf ? cdata->opts->errf : stderr, 0};
  opts.errprintf = zsv_select_chunk_errprintf;
  opts.errf = &err; // not closed: errf is the main parser's
  opts.progress = cdata->opts->progress;
  opts.scan_engine = cdata->opts->scan_engine;
#ifndef ZSV_NO_ONLY_CRLF
  opts.only_crlf_rowend = cdata->opts->only_crlf_rowend;
#endif

  // set up input
  FILE *stream = fopen(data.input_path, "rb");
  if (!stream) {
    cdata->status = zsv_status_error;
    return NULL;
  }
  fseeko(stream, cdata->start_offset, SEEK_SET);

  // set up output
  struct zsv_csv_writer_options writer_opts = {0};

#ifdef ZSV_PARALLEL_TEMPFILE
  cdata->tmp_output_filename = zsv_get_temp_filename("zsl");
  // fopen(NULL, ...) is undefined; the !writer_opts.stream check below reports it
  writer_opts.stream = cdata->tmp_output_filename ? fopen(cdata->tmp_output_filename, "wb") : NULL;
#else
  if (!(cdata->tmp_f = zsv_memfile_open(ZSV_SELECT_PARALLEL_BUFFER_SZ)) &&
      !(cdata->tmp_f = zsv_memfile_open(ZSV_SELECT_PARALLEL_BUFFER_SZ / 2)) &&
      !(cdata->tmp_f = zsv_memfile_open(ZSV_SELECT_PARALLEL_BUFFER_SZ / 4)) &&
      !(cdata->tmp_f = zsv_memfile_open(ZSV_SELECT_PARALLEL_BUFFER_SZ / 8)))
    cdata->tmp_f = zsv_memfile_open(0);
  writer_opts.stream = cdata->tmp_f;
  writer_opts.write = (size_t(*)(const void *restrict, size_t, size_t, void *restrict))zsv_memfile_write;
#endif

  if (!writer_opts.stream) {
    cdata->status = zsv_status_memory;
    fclose(stream);
    return NULL;
  }
  data.csv_writer = ZSV_SELECT_CHUNK_ALLOC('w', cdata->id, zsv_writer_new(&writer_opts));
  // the copy's own cache, freed below
  char cleaned_ok =
    !data.cleaned ||
    (data.cleaned = ZSV_SELECT_CHUNK_ALLOC('c', cdata->id, calloc(data.opts->max_columns, sizeof(*data.cleaned))));
  char regexs_ok = 1;
#ifdef HAVE_PCRE2_8
  // the copy's own compiled regexs, for thread safety; freed below
  if (data.search_regexs)
    regexs_ok =
      !!(data.search_regexs = ZSV_SELECT_CHUNK_ALLOC('r', cdata->id, zsv_select_regexs_dup(data.search_regexs)));
#endif

  // initialize parser
  opts.stream = stream;
  opts.row_handler = zsv_select_parallel_row_handler(&data);
  opts.ctx = &data;
  data.end_offset_limit = cdata->end_offset - cdata->start_offset; // set chunk boundary
  data.parser = ZSV_SELECT_CHUNK_ALLOC('p', cdata->id, zsv_new(&opts));

  // process
  enum zsv_status setup_stat;
  if (!cleaned_ok || !regexs_ok || !data.csv_writer || !data.parser) {
    zsv_select_chunk_errprintf(&err, "Chunk %d: out of memory\n", cdata->id);
    setup_stat = zsv_status_memory;
  } else
    setup_stat = zsv_select_chunk_set_fixed(&data, &err, cdata->id);
  enum zsv_status status = setup_stat;
  while (status == zsv_status_ok && !zsv_signal_interrupted && !data.cancelled)
    status = zsv_parse_more(data.parser);

#ifndef ZSV_NOPARALLEL
  if (!data.next_row_start && data.parser)
    // unlikely, but maybe conceivable if chunk split was not accurate and
    // a correctly-split chunk's last row entirely ate the next incorrectly-split chunk
    data.next_row_start = zsv_cum_scanned_length(data.parser) + 1;
#endif

  // clean up
  zsv_delete(data.parser);
  free(data.raw_cell);
  zsv_select_cleaned_delete(data.cleaned, data.opts->max_columns);
#ifdef HAVE_PCRE2_8
  zsv_select_regexs_delete(data.search_regexs);
#endif
  fflush(stream);
  fclose(stream);
  // a failed write to the chunk's temp output (e.g. disk full during a memfile
  // spill) means the merged output would be silently truncated
  enum zsv_writer_status wstat = zsv_writer_delete(data.csv_writer);
#ifdef ZSV_PARALLEL_TEMPFILE
  if (fclose(writer_opts.stream) && wstat == zsv_writer_status_ok)
    wstat = zsv_writer_status_error;
#endif
  cdata->actual_next_row_start = data.next_row_start + cdata->start_offset;
  cdata->status = setup_stat != zsv_status_ok     ? setup_stat
                  : data.out_of_memory            ? zsv_status_memory
                  : wstat == zsv_writer_status_ok ? zsv_status_ok
                                                  : zsv_status_error;
  return NULL;
}

static void *zsv_select_process_chunk(void *arg) {
  struct zsv_chunk_data *cdata = (struct zsv_chunk_data *)arg;
  return zsv_select_process_chunk_internal(cdata);
}
#endif // ZSV_NO_PARALLEL

__attribute__((always_inline)) static inline void zsv_select_output_cells(struct zsv_select_data *data, char first,
                                                                          const char fast_engine,
                                                                          const char clean_once) {
  // a local bound: zsv_writer_cell() is an external call, after which the compiler would reload the field
  const unsigned int cnt = data->output_cols_count;
  for (unsigned int i = 0; i < cnt; i++) {
    struct zsv_cell cell = zsv_select_output_cell(data, i, fast_engine, clean_once);
    zsv_writer_cell(data->csv_writer, first, cell.str, cell.len, cell.quoted);
    first = 0;
  }
}

// zsv_select_output_data_row(): output row data (No change needed)
__attribute__((always_inline)) static inline void zsv_select_output_data_row(struct zsv_select_data *data,
                                                                             const char fast_engine,
                                                                             const char clean_once) {
  unsigned int cnt = data->output_cols_count;

  /* Fast path: when no per-cell transforms are needed and cells don't
   * require quoting checks, write the entire row in one call. */
  if (LIKELY(!data->prepend_line_number && !data->any_clean && data->distinct != ZSV_SELECT_DISTINCT_MERGE) &&
      LIKELY(cnt <= 256)) {
    struct zsv_cell row_cells[256]; /* stack-allocated; 256 cols max */
    unsigned int n = cnt;
    int all_raw = 1;
    for (unsigned int i = 0; i < n; i++) {
      row_cells[i] = zsv_get_cell(data->parser, data->out2in[i].ix);
      if (row_cells[i].quoted)
        all_raw = 0;
    }
    if (LIKELY(all_raw)) {
      zsv_writer_row_raw(data->csv_writer, row_cells, n);
      return;
    }
  }

  /* Slow path: per-cell processing with cleaning, merging, etc. */
  char first = 1;
  if (data->prepend_line_number) {
    zsv_writer_cell_zu(data->csv_writer, first, data->data_row_count);
    first = 0;
  }
  zsv_select_output_cells(data, first, fast_engine, clean_once);
}

// zsv_select_data_row_sample(), zsv_select_sample_*(): --sample-size. Included here, after
// zsv_select_output_data_row(), which the sampling row handler emits through
#include "select/sample.c"

__attribute__((always_inline)) static inline void zsv_select_data_row_engine(void *ctx, const char fast_engine,
                                                                             const char clean_once) {
  struct zsv_select_data *data = ctx;
  if (UNLIKELY(zsv_cell_count(data->parser) == 0 || data->cancelled))
    return;

  if (LIKELY(zsv_select_row_in_population(data, clean_once))) {
    char output = 1;
    if (UNLIKELY(data->sample_every_n || data->sample_pct != 0)) {
      output = 0;
      if (data->sample_every_n && data->data_row_count % data->sample_every_n == 1)
        output = 1;
      if (data->sample_pct != 0 && zsv_rng_below(&data->sample.rng, 1000000) < data->sample.pct_threshold)
        output = 1;
    }
    if (LIKELY(output))
      zsv_select_output_data_row(data, fast_engine, clean_once);
  }
  zsv_select_row_limit(data);
}

static void zsv_select_data_row(void *ctx) {
  zsv_select_data_row_engine(ctx, 0, 0);
}

static void zsv_select_data_row_fast(void *ctx) {
  zsv_select_data_row_engine(ctx, 1, 0);
}

// data->cleaned is set only with a cleaner or a search, each of which falls back to compat
ZSV_COLD static void zsv_select_data_row_clean_once(void *ctx) {
  zsv_select_row_clean_overwrites(ctx);
  zsv_select_data_row_engine(ctx, 0, 1);
}

static void zsv_select_print_header_row(struct zsv_select_data *data) {
  if (data->no_header)
    return;
  zsv_writer_cell_prepend(data->csv_writer, (const unsigned char *)data->prepend_header);
  if (data->prepend_line_number)
    zsv_writer_cell_s(data->csv_writer, 1, (const unsigned char *)"#", 0);
  for (unsigned int i = 0; i < data->output_cols_count; i++) {
    unsigned char *header_name = zsv_select_get_header_name(data, data->out2in[i].ix);
    zsv_writer_cell_s(data->csv_writer, i == 0 && !data->prepend_line_number, header_name, 1);
  }
  zsv_writer_cell_prepend(data->csv_writer, NULL);
}

#ifndef ZSV_NO_PARALLEL
static int zsv_setup_parallel_chunks(struct zsv_select_data *data, const char *path, size_t header_row_end) {
  if (data->num_chunks <= 1 || !path || !strcmp(path, "-")) {
    data->run_in_parallel = 0;
    return 0;
  }

  struct zsv_chunk_position *offsets =
    zsv_guess_file_chunks(path, data->num_chunks, ZSV_SELECT_PARALLEL_MIN_BYTES, header_row_end + 1
#ifndef ZSV_NO_ONLY_CRLF
                          ,
                          data->opts->only_crlf_rowend
#endif
    );
  if (!offsets)
    return -1; // fall back to serial

  if (!(data->parallel_data = zsv_parallel_data_new(data->num_chunks)) ||
      !(data->parallel_data->setup = malloc(sizeof(*data)))) {
    zsv_parallel_data_delete(data->parallel_data);
    data->parallel_data = NULL;
    zsv_free_chunks(offsets);
    fprintf(stderr, "Insufficient memory to parallelize!\n");
    return zsv_status_memory;
  }

  data->run_in_parallel = 1;
  data->parallel_data->main_data = data;
  data->end_offset_limit = offsets[0].end;

  for (unsigned int i = 0; i < data->num_chunks; i++) {
    data->parallel_data->chunk_data[i].start_offset = offsets[i].start;
    data->parallel_data->chunk_data[i].end_offset = offsets[i].end;
    if (data->opts->verbose)
      fprintf(stderr, "Chunk %i: %zu - %zu\n", i, (size_t)offsets[i].start, (size_t)offsets[i].end);
  }
  zsv_free_chunks(offsets);
  return 0;
}
#endif // ZSV_NO_PARALLEL

/*
 * zsv_select_cleaned_new(): allocate data->cleaned if a data row can read a non-empty cell twice with a cleaner that
 * rewrites it in place (--unescape, -w, -e): a search, or an input column output more than once (--merge reads a
 * source column only for an empty output cell, and never outputs it); or if overwrites, a search and any cleaning
 * are all on (see struct zsv_select_cleaned). Returns nonzero if out of memory.
 * Keep in step with zsv_select_cleaned_new() in select-pull.c. The repeated-column scan is not shared: the two
 * commands' out2in entries are different types
 */
ZSV_COLD static int zsv_select_cleaned_new(struct zsv_select_data *data) {
  const unsigned max = data->opts->max_columns;
  if (!(data->cleaned = calloc(max, sizeof(*data->cleaned))))
    return 1;
  if (data->search_strings
#ifdef HAVE_PCRE2_8
      || data->search_regexs
#endif
  )
    return 0;
  // count each output column's input index in the entry's row stamp, still 0 after calloc(): a second count is a
  // repeated column. The memset below restores the stamps
  char repeated = 0;
  for (unsigned i = 0; i < data->output_cols_count && !repeated; i++) {
    unsigned ix = data->out2in[i].ix;
    if (ix < max)
      repeated = data->cleaned[ix].row++ != 0;
  }
  if (repeated)
    memset(data->cleaned, 0, max * sizeof(*data->cleaned));
  else {
    free(data->cleaned);
    data->cleaned = NULL;
  }
  return 0;
}

static void zsv_select_header_finish(struct zsv_select_data *data) {
  if (zsv_select_set_output_columns(data)) {
    data->header_failed = 1;
    data->cancelled = 1;
    return;
  }

  // apply --rename directives after projection/-x/distinct have resolved against the original
  // input names, but before any output is written (so a failed rename yields no partial output)
  if (zsv_select_apply_renames(data)) {
    data->header_failed = 1;
    data->cancelled = 1;
    return;
  }

  if ((data->unescape || data->clean_white || data->embedded_lineend ||
       (data->any_clean && zsv_select_overwrites_on(data->opts) &&
        (data->search_strings
#ifdef HAVE_PCRE2_8
         || data->search_regexs
#endif
         ))) &&
      zsv_select_cleaned_new(data)) {
    zsv_printerr(1, "Out of memory!");
    data->header_failed = 1;
    data->cancelled = 1;
    return;
  }

  // The header has now validated, so it is safe to create the output. For -o, the file is opened
  // here (not at arg-parse time), so a header-phase error above never creates or truncates it (F1b).
  if (data->output_filename && !(data->writer_opts->stream = fopen(data->output_filename, "wb"))) {
    zsv_printerr(1, "Unable to open %s", data->output_filename);
    data->header_failed = 1;
    data->cancelled = 1;
    return;
  }
  data->csv_writer = zsv_writer_new(data->writer_opts);
  if (!data->csv_writer) {
    data->header_failed = 1;
    data->cancelled = 1;
    return;
  }
  zsv_writer_set_temp_buff(data->csv_writer, data->writer_buff, sizeof(data->writer_buff));
  data->header_finished = 1;

  /* Set column filter for fast engine: only process columns we need */
  if (data->output_cols_count > 0 && !data->search_strings
#ifdef HAVE_PCRE2_8
      && !data->search_regexs
#endif
  ) {
    unsigned int *needed = malloc(data->output_cols_count * sizeof(*needed));
    if (needed) {
      for (unsigned int i = 0; i < data->output_cols_count; i++)
        needed[i] = data->out2in[i].ix;
      zsv_set_column_filter(data->parser, needed, data->output_cols_count);
      free(needed);
    }
  }

#ifndef ZSV_NO_PARALLEL
  // set up parallelization; on error, fall back to serial
  // TO DO: option to exit on error (instead of fall back)
  if (data->input_path && data->num_chunks > 1) {
    size_t header_row_end = zsv_cum_scanned_length(data->parser);
    zsv_setup_parallel_chunks(data, data->input_path, header_row_end);
  }
  if (data->opts->verbose)
    fprintf(stderr, "Running %s\n", data->run_in_parallel ? "parallel" : "single-threaded");

  if (data->run_in_parallel) {
    struct zsv_parallel_data *pdata = data->parallel_data;
    zsv_select_print_header_row(data);

    // start worker threads
    memcpy(pdata->setup, data, sizeof(*data));
    for (unsigned int i = 1; i < data->num_chunks; i++) {
      struct zsv_chunk_data *cdata = &pdata->chunk_data[i];
      cdata->id = i;
      cdata->opts = data->opts;
      cdata->setup = pdata->setup;

      int create_status = pthread_create(&pdata->threads[i - 1], NULL, zsv_select_process_chunk, cdata);
      if (create_status != 0) {
        data->cancelled = 1;
        zsv_printerr(1, "Error creating worker thread for chunk %d: %s", i, strerror(create_status));
        return;
      }
    }

    // main thread processes chunk 1
    zsv_set_row_handler(data->parser, zsv_select_parallel_row_handler(data));
  } else
#endif
  {
    // no parallelization
    zsv_select_print_header_row(data);
    zsv_set_row_handler(data->parser, data->sample.size   ? data->cleaned ? zsv_select_data_row_sample_clean_once
                                                                          : zsv_select_data_row_sample
                                      : data->cleaned     ? zsv_select_data_row_clean_once
                                      : data->fast_engine ? zsv_select_data_row_fast
                                                          : zsv_select_data_row);
  }
}

static void zsv_select_header_row(void *ctx) {
  struct zsv_select_data *data = ctx;

  if (data->cancelled)
    return;

  unsigned int cols = zsv_cell_count(data->parser);
  unsigned int max_header_ix = 0;
  for (unsigned int i = 0; i < cols; i++) {
    struct zsv_cell cell = zsv_get_cell(data->parser, i);
    if (zsv_cell_is_raw_quoted(&cell)) // header names are values: unquote the fast engine's raw cell
      zsv_cell_unquote_raw(&cell);
    if (UNLIKELY(data->any_clean != 0))
      cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
    if (i < data->opts->max_columns) {
      if (!(data->header_names[i] = zsv_memdup(cell.str, cell.len))) {
        zsv_printerr(1, "Out of memory!");
        data->header_name_count = i; // free the names already copied
        data->header_failed = 1;
        data->cancelled = 1;
        return;
      }
      max_header_ix = i + 1;
    }
  }

  // in case we want to make this an option later
  char trim_trailing_columns = 1;
  if (!trim_trailing_columns)
    max_header_ix = cols;

  if (max_header_ix > data->header_name_count)
    data->header_name_count = max_header_ix;

  zsv_select_header_finish(data);
}

static enum zsv_status zsv_select_cleanup(struct zsv_select_data *data) {
  enum zsv_status stat = zsv_status_ok;
  if (data->opts->stream && data->opts->stream != stdin)
    fclose(data->opts->stream);

  if (data->csv_writer && zsv_writer_delete(data->csv_writer) != zsv_writer_status_ok)
    stat = zsv_status_error;
  zsv_select_sample_free(&data->sample);
  zsv_select_search_str_delete(data->search_strings);
  zsv_select_renames_delete(data->renames);
#ifdef HAVE_PCRE2_8
  zsv_select_regexs_delete(data->search_regexs);
#endif

  if (data->distinct == ZSV_SELECT_DISTINCT_MERGE) {
    for (unsigned int i = 0; i < data->output_cols_count; i++) {
      for (struct zsv_select_uint_list *next, *ix = data->out2in[i].merge.indexes; ix; ix = next) {
        next = ix->next;
        free(ix);
      }
    }
  }
  free(data->out2in);

  for (unsigned int i = 0; i < data->header_name_count; i++)
    free(data->header_names[i]);
  free(data->header_names);

  free(data->fixed.offsets);
  free(data->raw_cell);
  zsv_select_cleaned_delete(data->cleaned, data->opts->max_columns);

#ifndef ZSV_NO_PARALLEL
  if (data->run_in_parallel)
    zsv_parallel_data_delete(data->parallel_data);
#endif
  return stat;
}

#define ARG_require_val(tgt, conv_func)                                                                                \
  do {                                                                                                                 \
    if (++arg_i >= argc) {                                                                                             \
      stat = zsv_printerr(1, "%s option requires parameter", argv[arg_i - 1]);                                         \
      goto zsv_select_main_done;                                                                                       \
    }                                                                                                                  \
    tgt = conv_func(argv[arg_i]);                                                                                      \
  } while (0)

#ifndef ZSV_NO_PARALLEL
static int zsv_merge_worker_outputs(struct zsv_select_data *data, FILE *dest_stream) {
  if (!data->run_in_parallel || !data->parallel_data)
    return 0;

  fflush(dest_stream);
#ifdef ZSV_PARALLEL_TEMPFILE
  int out_fd = fileno(dest_stream);
#endif
  int status = 0;

  for (unsigned int i = 0; i < data->num_chunks - 1; i++) {
    pthread_join(data->parallel_data->threads[i], NULL);

    struct zsv_chunk_data *next_chunk = &data->parallel_data->chunk_data[i + 1];
    off_t actual_next_row_start =
      i == 0 ? data->next_row_start : data->parallel_data->chunk_data[i].actual_next_row_start;
    off_t expected_next_row_start = next_chunk->start_offset;
    if (actual_next_row_start > expected_next_row_start) {
      if (data->opts->verbose) {
        fprintf(stderr, "Chunk overlap detected (Prev End: %zu, Next Start: %zu). Reprocessing chunk %d.\n",
                (size_t)actual_next_row_start, (size_t)expected_next_row_start, i + 1);
      }

      // clean up invalid results from the worker thread
      zsv_chunk_data_clear_output(next_chunk);

      // adjust the start offset to the actual next row start
      next_chunk->start_offset = actual_next_row_start;

      // reprocess synchronously on the main thread
      zsv_select_process_chunk_internal(next_chunk);

      if (next_chunk->status != zsv_status_ok) // reprocessing failed!
        status = zsv_status_error;
    }
  }

  // merge worker outputs into the destination stream
  for (unsigned int i = 1; i < data->num_chunks && status == 0; i++) {
    struct zsv_chunk_data *c = &data->parallel_data->chunk_data[i];
    if (c->skip)
      continue;
    if (c->status != zsv_status_ok) {
      // a worker that failed to set up left tmp_output_filename / tmp_f NULL,
      // which both arms below would then dereference
      status = zsv_status_error;
      break;
    }
#ifdef ZSV_PARALLEL_TEMPFILE
    int in_fd = open(c->tmp_output_filename, O_RDONLY);
    if (in_fd < 0) {
      zsv_printerr(1, "Error opening chunk %s: %s", c->tmp_output_filename, strerror(errno));
      status = zsv_status_error;
      break;
    }
    struct stat st;
    if (fstat(in_fd, &st) == 0) {
      long copied = zsv_concatenate_copy(out_fd, in_fd, st.st_size);
      if (copied != st.st_size) {
        zsv_printerr(1, "Warning: Partial copy chunk %d (%lli/%lli)", i, copied, (long long)st.st_size);
        status = zsv_status_error;
      }
    } else {
      status = zsv_status_error;
    }
    close(in_fd);
#else
    zsv_memfile_rewind(c->tmp_f);
    if (zsv_copy_filelike_ptr(
          c->tmp_f, (size_t(*)(void *restrict ptr, size_t size, size_t nitems, void *restrict stream))zsv_memfile_read,
          dest_stream,
          (size_t(*)(const void *restrict ptr, size_t size, size_t nitems, void *restrict stream))fwrite)) {
      perror("zsv temp mem file");
      status = zsv_status_error;
    }
#endif
  }
  return status;
}
#endif

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *opts,
                               struct zsv_prop_handler *custom_prop_handler) {
  if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    zsv_select_usage();
    return zsv_status_ok;
  }

  struct zsv_select_data data = {0};
  data.opts = opts;
  struct zsv_csv_writer_options writer_opts = zsv_writer_get_default_opts();
  int col_index_arg_i = 0;
  unsigned char *preview_buff = NULL;
  size_t preview_buff_len = 0;
  enum zsv_status stat = zsv_status_ok;

  for (int arg_i = 1; stat == zsv_status_ok && arg_i < argc; arg_i++) {
    const char *arg = argv[arg_i];
    if (!strcmp(arg, "--")) {
      col_index_arg_i = arg_i + 1;
      break;
    }

    if (!strcmp(arg, "-b") || !strcmp(arg, "--with-bom"))
      writer_opts.with_bom = 1;
    else if (!strcmp(arg, "--fixed-auto-max-lines"))
      ARG_require_val(data.fixed.max_lines, atoi);
    else if (!strcmp(arg, "--fixed-auto"))
      data.fixed.autodetect = 1;
    else if (!strcmp(arg, "--fixed")) {
      if (++arg_i >= argc) {
        stat = zsv_printerr(1, "--fixed requires val");
        goto zsv_select_main_done;
      }
      data.fixed.count = 1;
      for (const char *s = argv[arg_i]; *s; s++)
        if (*s == ',')
          data.fixed.count++;
      free(data.fixed.offsets);
      data.fixed.offsets = calloc(data.fixed.count, sizeof(*data.fixed.offsets));
      if (!data.fixed.offsets) {
        stat = zsv_printerr(1, "Out of memory!");
        goto zsv_select_main_done;
      }
      size_t count = 0;
      char *dup = strdup(argv[arg_i]), *tok;
      for (tok = strtok(dup, ","); tok && count < data.fixed.count; tok = strtok(NULL, ",")) {
        if (sscanf(tok, "%zu", &data.fixed.offsets[count++]) != 1)
          stat = zsv_printerr(1, "Invalid offset: %s", tok);
      }
      free(dup);
    } else if (!strcmp(arg, "--distinct"))
      data.distinct = 1;
    else if (!strcmp(arg, "--merge"))
      data.distinct = ZSV_SELECT_DISTINCT_MERGE;
    else if (!strcmp(arg, "-o") || !strcmp(arg, "--output")) {
      // defer opening the file until the header has validated (see header_finish), so a
      // header-phase error (bad column selector or --rename) never creates/truncates it (F1b)
      if (data.output_filename)
        stat = zsv_printerr(1, "Output specified twice");
      else
        ARG_require_val(data.output_filename, (const char *));
    } else if (!strcmp(arg, "-N") || !strcmp(arg, "--line-number"))
      data.prepend_line_number = 1;
    else if (!strcmp(arg, "-n"))
      data.use_header_indexes = 1;
    else if (!strcmp(arg, "-s") || !strcmp(arg, "--search")) {
      const char *v;
      ARG_require_val(v, (const char *));
      if (zsv_select_add_search(&data, v)) {
        zsv_printerr(1, "Out of memory!");
        stat = zsv_status_memory;
      }
    }
#ifdef HAVE_PCRE2_8
    else if (!strcmp(arg, "--regex-search")) {
      const char *v;
      ARG_require_val(v, (const char *));
      if (zsv_select_add_regex(&data, v)) {
        zsv_printerr(1, "Out of memory!");
        stat = zsv_status_memory;
      }
    }
#endif
    else if (!strcmp(arg, "-v") || !strcmp(arg, "--verbose"))
      data.verbose = 1;
    else if (!strcmp(arg, "--unescape"))
      data.unescape = 1;
    else if (!strcmp(arg, "-w") || !strcmp(arg, "--whitespace-clean"))
      data.clean_white = 1;
    else if (!strcmp(arg, "--whitespace-clean-no-newline")) {
      data.clean_white = 1;
      data.whitespace_clean_flags = 1;
    } else if (!strcmp(arg, "-W") || !strcmp(arg, "--no-trim"))
      data.no_trim_whitespace = 1;
    else if (!strcmp(arg, "--sample-every"))
      ARG_require_val(data.sample_every_n, atoi);
    else if (!strcmp(arg, "--sample-pct"))
      ARG_require_val(data.sample_pct, atof);
    else if (!strcmp(arg, "--sample-size") || !strcmp(arg, "--seed")) {
      const char *v;
      ARG_require_val(v, (const char *));
      stat = zsv_select_sample_arg(&data, arg, v);
    } else if (!strcmp(arg, "--prepend-header")) {
      int err = 0;
      data.prepend_header = zsv_next_arg(++arg_i, argc, argv, &err);
      if (err)
        stat = zsv_status_error;
    } else if (!strcmp(arg, "--no-header"))
      data.no_header = 1;
    else if (!strcmp(arg, "-H") || !strcmp(arg, "--head")) {
      int val;
      ARG_require_val(val, atoi);
      data.data_rows_limit = val + 1;
    } else if (!strcmp(arg, "-D") || !strcmp(arg, "--skip-data"))
      ARG_require_val(data.skip_data_rows, atoi);
#ifndef ZSV_NO_PARALLEL
    else if (!strcmp(arg, "-j") || !strcmp(arg, "--jobs"))
      ARG_require_val(data.num_chunks, atoi);
    else if (!strcmp(arg, "--parallel")) {
      data.num_chunks = zsv_get_number_of_cores();
      if (data.num_chunks < 2) {
        fprintf(stderr, "Warning: --parallel specified but only one core found; using -j 4 instead");
        data.num_chunks = 4;
      }
    }
#endif
    else if (!strcmp(arg, "-e")) {
      const char *v;
      ARG_require_val(v, (const char *));
      data.embedded_lineend = *v;
    } else if (!strcmp(arg, "-x")) {
      const char *v;
      ARG_require_val(v, (const char *));
      zsv_select_add_exclusion(&data, v);
    } else if (!strcmp(arg, "--rename")) {
      const char *v;
      ARG_require_val(v, (const char *));
      if (zsv_select_add_rename(&data, v))
        stat = zsv_status_error;
    } else if (zsv_arg_is_option(arg))
      stat = zsv_printerr(1, "Unrecognized argument: %s", arg);
    else if (!strcmp(arg, "-")) {
      /* bare '-' is the stdin sentinel; leave input_path NULL so stdin is used */
    } else if (data.input_path)
      stat = zsv_printerr(1, "Input specified twice");
    else
      data.input_path = arg;
  }

  if (stat != zsv_status_ok)
    goto zsv_select_main_done;

  // configuration & setup
  if (data.output_filename)
    writer_opts.stream = NULL; // opened later, in header_finish, once the header validates (F1b)
  else if (!writer_opts.stream)
    writer_opts.stream = stdout;
  if (data.use_header_indexes && (stat = zsv_select_check_exclusions_are_indexes(&data)))
    goto zsv_select_main_done;

  // these options read cell values, which the fast engine stores raw (quotes kept); with a delimiter other than
  // a comma, only compat marks a cell holding a comma for quoting; with '"' as the malformed-UTF-8 replacement,
  // replaced bytes in a raw cell would read as quoting (see zsv_opts_set_cmd_engine in app/utils/arg.c)
  if ((data.search_strings || (data.opts->delimiter && data.opts->delimiter != ',') ||
       data.opts->malformed_utf8_replace == '"'
#ifdef HAVE_PCRE2_8
       || data.search_regexs
#endif
       || data.embedded_lineend || data.clean_white || data.unescape || data.distinct == ZSV_SELECT_DISTINCT_MERGE) &&
      data.opts->scan_engine != ZSV_SCAN_ENGINE_COMPAT) {
    if (data.opts->scan_engine == ZSV_SCAN_ENGINE_FAST && data.opts->verbose)
      fprintf(
        stderr,
        "Note: select -t, -O, -u '\"', search, -e, -w, --unescape and --merge do not support --parser fast; using "
        "compat\n");
    data.opts->scan_engine = ZSV_SCAN_ENGINE_COMPAT;
  }
  data.fast_engine = zsv_opts_engine_is_fast(data.opts);

#ifndef ZSV_NO_PARALLEL
  // -N, -D, -H, --sample-every and --sample-pct count or draw for each row in input order, which a chunk cannot
  // know: they run single-threaded
  if (data.num_chunks > 1 && (data.prepend_line_number || data.skip_data_rows || data.data_rows_limit ||
                              data.sample_every_n || data.sample_pct != 0)) {
    if (data.opts->verbose)
      fprintf(stderr, "Note: select -N, -D, -H, --sample-every and --sample-pct run single-threaded\n");
    data.num_chunks = 1;
  }
  if (data.num_chunks > 1) {
    enum zsv_chunk_status chstat = zsv_chunkable(data.input_path, data.opts);
    if (chstat != zsv_chunk_status_ok) {
      stat = zsv_printerr(1, "%s", zsv_chunk_status_str(chstat));
      goto zsv_select_main_done;
    }
  }
#endif

  // input stream
  if (data.input_path) {
    if (!(data.opts->stream = fopen(data.input_path, "rb")))
      stat = zsv_printerr(1, "Cannot open %s", data.input_path);
  } else {
#ifdef NO_STDIN
    stat = zsv_printerr(1, "Input file required");
    goto zsv_select_main_done;
#else
    data.opts->stream = stdin;
#endif
  }
  if (stat == zsv_status_ok && (data.sample.size || data.sample_pct != 0 || data.sample.have_seed))
    stat = zsv_select_sample_init(&data);
  if (stat != zsv_status_ok)
    goto zsv_select_main_done;

  // auto-fixed column detection
  if (data.fixed.autodetect) { // fixed-auto flag
    if (data.fixed.count)
      stat = zsv_printerr(1, "--fixed-auto cannot be used with --fixed");
    else {
      size_t bsz = 1024 * 256;
      if (!(preview_buff = calloc(bsz, 1)))
        stat = zsv_status_memory;
      else
        stat =
          auto_detect_fixed_column_sizes(&data.fixed, data.opts, preview_buff, bsz, &preview_buff_len, opts->verbose);
    }
  }
  if (stat != zsv_status_ok)
    goto zsv_select_main_done;

  // parser initialization
  if (col_index_arg_i) {
    data.col_argv = &argv[col_index_arg_i];
    data.col_argc = argc - col_index_arg_i;
  }

  if (!data.opts->max_columns)
    data.opts->max_columns = ZSV_SELECT_MAX_COLS_DEFAULT;

  data.header_names = calloc(data.opts->max_columns, sizeof(*data.header_names));
  data.out2in = calloc(data.opts->max_columns, sizeof(*data.out2in));
  // the writer is created later, in zsv_select_header_finish(), once the header has validated
  data.writer_opts = &writer_opts;

  if (!data.header_names || !data.out2in) {
    stat = zsv_status_memory;
    goto zsv_select_main_done;
  }

  // execution
  data.opts->row_handler = zsv_select_header_row;
  data.opts->ctx = &data;

  stat = zsv_new_with_properties(data.opts, custom_prop_handler, data.input_path, &data.parser);
  if (stat == zsv_status_ok) {
    data.any_clean = !data.no_trim_whitespace || data.clean_white || data.embedded_lineend || data.unescape;

    // apply fixed offsets (whether from --fixed arg or --fixed-auto detection)
    if (data.fixed.count &&
        (stat = zsv_set_fixed_offsets(data.parser, data.fixed.count, data.fixed.offsets)) != zsv_status_ok)
      data.cancelled = 1;

    zsv_handle_ctrl_c_signal();

    enum zsv_status p_stat = zsv_status_ok;
    if (data.sample.size && !data.sample.reservoir && !data.cancelled)
      p_stat = stat = zsv_select_sample_count(&data, preview_buff_len);
    if (p_stat == zsv_status_ok && preview_buff_len && !data.cancelled)
      p_stat = zsv_parse_bytes(data.parser, preview_buff, preview_buff_len);

    while (p_stat == zsv_status_ok && !zsv_signal_interrupted && !data.cancelled)
      p_stat = zsv_parse_more(data.parser);

    if (p_stat == zsv_status_no_more_input) {
      zsv_finish(data.parser);
#ifndef ZSV_NO_PARALLEL
      // unlikely, but maybe conceivable if chunk split was not accurate and
      // a correctly-split chunk's last row entirely ate the next incorrectly-split chunk
      if (data.run_in_parallel && !data.next_row_start)
        data.next_row_start = zsv_cum_scanned_length(data.parser) + 1;
#endif
    }
    // the sample is complete at end of input or at the -H limit, but not after an interrupt
    // or a failure: a partial reservoir is not a uniform sample
    if (data.sample.size && data.csv_writer && !data.sample.failed && !zsv_signal_interrupted &&
        zsv_select_parse_stopped_ok(p_stat)) {
      if (data.sample.reservoir) {
        enum zsv_status fstat_ = zsv_select_sample_flush(&data);
        if (fstat_ != zsv_status_ok && stat == zsv_status_ok)
          stat = fstat_;
      } else if (data.sample.want_remaining)
        fprintf(stderr, "Warning: input changed between passes; %zu fewer rows sampled than requested\n",
                data.sample.want_remaining);
    }
    zsv_delete(data.parser);

#ifndef ZSV_NO_PARALLEL
    if (data.run_in_parallel) {
      // explicitly flush and delete main writer before merge which uses raw fd.
      // stdout failures are reported once, by the seam in cli.c; escalate here
      // only for -o output, which nothing else covers
      if (data.csv_writer && zsv_writer_delete(data.csv_writer) != zsv_writer_status_ok && data.output_filename &&
          stat == zsv_status_ok)
        stat = zsv_printerr(1, "Error writing %s", data.output_filename);
      data.csv_writer = NULL;
      if (zsv_merge_worker_outputs(&data, writer_opts.stream) != 0)
        stat = zsv_status_error;
    }
#endif
  }

  // a header-phase error (bad column selector or --rename) must yield a non-zero exit status
  if (data.header_failed && stat == zsv_status_ok)
    stat = zsv_status_error;
  if (data.sample.failed && stat == zsv_status_ok)
    stat = zsv_printerr(1, "Out of memory while sampling");
  if (data.out_of_memory && stat == zsv_status_ok) // zsv_select_raw_cell_buff() reported it
    stat = zsv_status_memory;

  // empty input: no header row was parsed, so header_finish never opened the deferred -o file.
  // preserve the historical behavior of emitting an (empty) output file.
  if (data.output_filename && !data.header_finished && !data.header_failed && stat == zsv_status_ok &&
      !(writer_opts.stream = fopen(data.output_filename, "wb")))
    stat = zsv_printerr(1, "Unable to open %s", data.output_filename);

zsv_select_main_done:
  free(preview_buff);
  // a writer error against stdout is reported once, by the seam in cli.c
  // (which also excludes EPIPE); escalate here only for -o output
  if (zsv_select_cleanup(&data) != zsv_status_ok && data.output_filename && stat == zsv_status_ok)
    stat = zsv_printerr(1, "Error writing %s", data.output_filename);
  if (writer_opts.stream && writer_opts.stream != stdout) {
    // catches what only surfaces at close, e.g. the last buffered block hitting
    // a full disk
    if (fclose(writer_opts.stream) && data.output_filename && stat == zsv_status_ok)
      stat = zsv_printerr(1, "Error writing %s", data.output_filename);
  }
  return stat;
}
