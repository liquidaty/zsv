/*
 * Copyright (C) 2023 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <limits.h>
#include <time.h>

#include <jsonwriter.h>
#ifndef ZSV_NO_TOON
#include <toonwriter.h>
#include <json2toon.h>
#endif

#include <sqlite3.h>
extern sqlite3_module CsvModule;

#include <zsv/utils/compiler.h>
#include <zsv/utils/mem.h>
#include <zsv/utils/string.h>
#include <zsv/utils/writer.h>
#ifndef ZSV_NO_TOON
#include <zsv/utils/file.h>
#include <zsv/utils/output.h>
#endif

#define ZSV_COMMAND compare
#include "zsv_command.h"

#include "compare.h"
#include "compare_internal.h"

#include "compare_unique_colname.c"
#include "compare_added_column.c"
#include "compare_sort.c"
#include "utils/column_range.h"

#define ZSV_COMPARE_OUTPUT_TYPE_JSON 'j'
#define ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE 'e'

#define ZSV_COMPARE_REDLINE_VERSION "1"

#include "compare_redline.h"

// Column name lookup for --columns: searches parser header row
struct zsv_compare_colname_lookup_ctx {
  zsv_parser parser;
  unsigned col_count;
};

static unsigned zsv_compare_colname_lookup(const char *name, size_t len, unsigned start_after, void *ctx) {
  struct zsv_compare_colname_lookup_ctx *c = ctx;
  for (unsigned i = 0; i < c->col_count; i++) {
    if (i + 1 <= start_after)
      continue;
    struct zsv_cell cell = zsv_get_cell_trimmed(c->parser, i);
    if (cell.len == len && zsv_strincmp(cell.str, cell.len, (const unsigned char *)name, len) == 0)
      return i + 1; // 1-based
  }
  return 0;
}

static const char *zsv_compare_colname_at(unsigned col_1based, size_t *len, void *ctx) {
  struct zsv_compare_colname_lookup_ctx *c = ctx;
  if (col_1based == 0 || col_1based > c->col_count)
    return NULL;
  struct zsv_cell cell = zsv_get_cell_trimmed(c->parser, col_1based - 1);
  if (cell.len == 0)
    return NULL;
  *len = cell.len;
  return (const char *)cell.str;
}

static struct zsv_compare_key **zsv_compare_key_add(struct zsv_compare_key **next, const char *s, int *err) {
  struct zsv_compare_key *k = calloc(1, sizeof(*k));
  if (!k)
    *err = 1;
  else {
    k->name = s;
    *next = k;
    next = &k->next;
  }
  return next;
}

/*
 * Writer dispatch: compare emits JSON, or -- unless built with ZSV_NO_TOON --
 * TOON (selected via --toon or the get_default_output_format() default).
 * jsonwriter and toonwriter share a drop-in push API, so with TOON enabled each
 * op dispatches on writer.toon (the two handles share one union). Handle
 * creation/teardown (which differ) is handled inline at
 * zsv_compare_output_begin/_free.
 */
#ifdef ZSV_NO_TOON
static void cw_object_key(struct zsv_compare_data *d, const char *k) {
  jsonwriter_object_key(d->writer.handle.jsw, k);
}
static void cw_null(struct zsv_compare_data *d) {
  jsonwriter_null(d->writer.handle.jsw);
}
static void cw_strn(struct zsv_compare_data *d, const unsigned char *s, size_t len) {
  jsonwriter_strn(d->writer.handle.jsw, s, len);
}
static void cw_int(struct zsv_compare_data *d, size_t n) {
  jsonwriter_int(d->writer.handle.jsw, n);
}
static void cw_start_object(struct zsv_compare_data *d) {
  jsonwriter_start_object(d->writer.handle.jsw);
}
static void cw_end_object(struct zsv_compare_data *d) {
  jsonwriter_end_object(d->writer.handle.jsw);
}
static void cw_start_array(struct zsv_compare_data *d) {
  jsonwriter_start_array(d->writer.handle.jsw);
}
static void cw_end_array(struct zsv_compare_data *d) {
  jsonwriter_end_array(d->writer.handle.jsw);
}
static void cw_end(struct zsv_compare_data *d) {
  jsonwriter_end(d->writer.handle.jsw);
}
#else
static void cw_object_key(struct zsv_compare_data *d, const char *k) {
  if (d->writer.toon)
    toonwriter_object_key(d->writer.handle.toonw, k);
  else
    jsonwriter_object_key(d->writer.handle.jsw, k);
}
static void cw_null(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_null(d->writer.handle.toonw);
  else
    jsonwriter_null(d->writer.handle.jsw);
}
static void cw_strn(struct zsv_compare_data *d, const unsigned char *s, size_t len) {
  if (d->writer.toon)
    toonwriter_strn(d->writer.handle.toonw, s, len);
  else
    jsonwriter_strn(d->writer.handle.jsw, s, len);
}
static void cw_int(struct zsv_compare_data *d, size_t n) {
  if (d->writer.toon)
    toonwriter_int(d->writer.handle.toonw, n);
  else
    jsonwriter_int(d->writer.handle.jsw, n);
}
static void cw_start_object(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_start_object(d->writer.handle.toonw);
  else
    jsonwriter_start_object(d->writer.handle.jsw);
}
static void cw_end_object(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_end_object(d->writer.handle.toonw);
  else
    jsonwriter_end_object(d->writer.handle.jsw);
}
static void cw_start_array(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_start_array(d->writer.handle.toonw);
  else
    jsonwriter_start_array(d->writer.handle.jsw);
}
static void cw_end_array(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_end_array(d->writer.handle.toonw);
  else
    jsonwriter_end_array(d->writer.handle.jsw);
}
static void cw_end(struct zsv_compare_data *d) {
  if (d->writer.toon)
    toonwriter_end(d->writer.handle.toonw);
  else
    jsonwriter_end(d->writer.handle.jsw);
}
#endif

static void zsv_compare_output_property_name(struct zsv_compare_data *data, int new_row, char skip) {
  if (new_row)
    data->writer.cell_ix = 0;
  else
    data->writer.cell_ix++;
  if (!skip) {
    if (data->writer.cell_ix < data->writer.properties.used)
      cw_object_key(data, data->writer.properties.names[data->writer.cell_ix]);
    else
      cw_object_key(data, "Error missing key!");
  }
}

static void zsv_compare_output_strn(struct zsv_compare_data *data, const unsigned char *s, size_t len, int new_row,
                                    int quoted) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON) {
    if (data->writer.object && s == NULL) {
      zsv_compare_output_property_name(data, new_row, 1);
      return;
    }
    if (data->writer.object)
      zsv_compare_output_property_name(data, new_row, 0);
    if (s == NULL)
      cw_null(data);
    else
      cw_strn(data, s, len);
  } else {
    if (s == NULL)
      zsv_writer_cell_blank(data->writer.handle.csv, ZSV_WRITER_SAME_ROW);
    else
      zsv_writer_cell(data->writer.handle.csv, new_row, s, len, quoted);
  }
}

static void zsv_compare_output_str(struct zsv_compare_data *data, const unsigned char *s, int new_row, int quoted) {
  zsv_compare_output_strn(data, s, s ? strlen((const char *)s) : 0, new_row, quoted);
}

static void zsv_compare_output_zu(struct zsv_compare_data *data, size_t n, int new_row) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON) {
    if (data->writer.object)
      zsv_compare_output_property_name(data, new_row, 0);
    cw_int(data, n);
  } else
    zsv_writer_cell_zu(data->writer.handle.csv, ZSV_WRITER_NEW_ROW, data->row_count);
}

static void zsv_compare_header_str(struct zsv_compare_data *data, const unsigned char *s, int new_row, int quoted) {
  if (!(data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON && data->writer.object))
    zsv_compare_output_str(data, s, new_row, quoted);
  else {
    // we will output as JSON objects, so save the property names for later use
    if (data->writer.properties.used + 1 < data->writer.properties.allocated)
      data->writer.properties.names[data->writer.properties.used++] = strdup(s ? (const char *)s : "");
    else
      fprintf(stderr, "zsv_compare_header_str: insufficient header names allocation adding %s!\n", s);
  }
}

static void zsv_compare_allocate_properties(struct zsv_compare_data *data, unsigned count) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON && data->writer.object && count > 0) {
    if ((data->writer.properties.names = malloc(count * sizeof(*data->writer.properties.names))))
      data->writer.properties.allocated = count;
  }
}

static void zsv_compare_json_row_start(struct zsv_compare_data *data) {
  if (data->writer.object)
    cw_start_object(data);
  else
    cw_start_array(data);
}

static void zsv_compare_json_row_end(struct zsv_compare_data *data) {
  if (data->writer.object)
    cw_end_object(data);
  else
    cw_end_array(data);
}

static void zsv_compare_output_tuple(struct zsv_compare_data *data, struct zsv_compare_input *key_input,
                                     const unsigned char *colname,
                                     struct zsv_cell *values, // in original input order
                                     char is_key) {
  // print ID | Column | Value 1 | ... | Value N
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON)
    zsv_compare_json_row_start(data);

  // TO DO: output ID values
  if (!data->keys) // id is effectively just row number
    zsv_compare_output_zu(data, data->row_count, ZSV_WRITER_NEW_ROW);
  else {
    for (unsigned idx = 0; idx < key_input->key_count; idx++) {
      struct zsv_cell *c = &key_input->keys[idx].value;
      zsv_compare_output_strn(data, c->str, c->len, idx == 0 ? ZSV_WRITER_NEW_ROW : ZSV_WRITER_SAME_ROW, c->quoted);
    }
  }

  // output additional columns
  for (struct zsv_compare_added_column *ac = data->added_columns; ac; ac = ac->next) {
    if (!ac->input) {
      if (data->writer.type != ZSV_COMPARE_OUTPUT_TYPE_JSON)
        zsv_compare_output_str(data, NULL, ZSV_WRITER_SAME_ROW, 0);
    } else {
      struct zsv_cell c = data->get_cell(ac->input, ac->col_ix);
      zsv_compare_output_strn(data, c.str, c.len, ZSV_WRITER_SAME_ROW, c.quoted);
    }
  }

  // output column name of this cell
  zsv_compare_output_str(data, colname, ZSV_WRITER_SAME_ROW, 1);

  for (unsigned i = 0; i < data->input_count; i++) {
    struct zsv_compare_input *input = &data->inputs[i];
    if ((input->done || !input->row_loaded) && !is_key) { // no data for this input
      zsv_compare_output_str(data, NULL, ZSV_WRITER_SAME_ROW, 0);
    } else {
      struct zsv_cell *value = &values[i];
      zsv_compare_output_strn(data, value->str, value->len, ZSV_WRITER_SAME_ROW, value->quoted);
    }
  }

  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON)
    zsv_compare_json_row_end(data);
}

static const unsigned char *zsv_compare_combined_key_names(struct zsv_compare_data *data) {
  if (!data->combined_key_names) {
    size_t len = 2;

    for (unsigned key_ix = 0; key_ix < data->key_count; key_ix++) {
      struct zsv_compare_key *key = &data->keys[key_ix];
      if (key && key->name)
        len += strlen(key->name) + 1;
    }
    if ((data->combined_key_names = calloc(1, len))) {
      unsigned char *start = NULL;
      for (unsigned key_ix = 0; key_ix < data->key_count; key_ix++) {
        struct zsv_compare_key *key = &data->keys[key_ix];
        if (key && key->name) {
          if (start) {
            *start = (unsigned char)'|';
            start++;
          } else
            start = data->combined_key_names;
          strcpy((char *)start, key->name);
          start += strlen((char *)start);
        }
      }
    }
  }
  return data->combined_key_names;
}

static void zsv_compare_collect_row(struct zsv_compare_data *data, unsigned last_ix);

// True if a and b both parse as numbers differing by less than the configured tolerance
static int zsv_compare_within_tolerance(struct zsv_compare_data *data, struct zsv_cell a, struct zsv_cell b) {
  if (!(data->tolerance.value > 0) || a.len >= ZSV_COMPARE_MAX_NUMBER_BUFF_LEN ||
      b.len >= ZSV_COMPARE_MAX_NUMBER_BUFF_LEN)
    return 0;
  char sa[ZSV_COMPARE_MAX_NUMBER_BUFF_LEN], sb[ZSV_COMPARE_MAX_NUMBER_BUFF_LEN];
  double da, db;
  memcpy(sa, a.str ? a.str : (const unsigned char *)"", a.len);
  sa[a.len] = '\0';
  memcpy(sb, b.str ? b.str : (const unsigned char *)"", b.len);
  sb[b.len] = '\0';
  return !zsv_strtod_exact(sa, &da) && !zsv_strtod_exact(sb, &db) && fabs(da - db) < data->tolerance.value;
}

static void zsv_compare_print_row(struct zsv_compare_data *data,
                                  const unsigned last_ix // last input ix in inputs_to_sort
) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
    zsv_compare_collect_row(data, last_ix);
    return;
  }
  struct zsv_compare_input *key_input = data->inputs_to_sort[0];

  // for now, output format is simple: for each value,
  // output a single scalar if the values are the same,
  // and a tuple if they differ
  struct zsv_cell *values = calloc(data->input_count, sizeof(*values));
  if (!values) {
    data->status = zsv_compare_status_memory;
    return;
  }

#define ZSV_COMPARE_MISSING "Missing"

  // if we don't have data from every input, then output "Missing" for missing inputs
  char got_missing = 0;
  for (unsigned i = 0; i < data->input_count; i++) {
    struct zsv_compare_input *input = data->inputs_to_sort[i];
    if (i > last_ix) {
      got_missing = 1;
      unsigned input_ix = input->index;
      values[input_ix].str = (unsigned char *)ZSV_COMPARE_MISSING;
      values[input_ix].len = strlen(ZSV_COMPARE_MISSING);
    }
  }
  if (got_missing) {
    const unsigned char *key_names =
      data->print_key_col_names ? zsv_compare_combined_key_names(data) : (const unsigned char *)"<key>";
    zsv_compare_output_tuple(data, key_input, key_names, values, 1);
    // reset values
    memset(values, 0, data->input_count * sizeof(*values));
  }

  // for each output column
  zsv_compare_unique_colname *output_col = data->output_colnames_first;
  for (unsigned output_ix = 0; output_ix < data->output_colcount && output_col != NULL;
       output_ix++, output_col = output_col->next) {
    if (output_col->is_key)
      continue;

    char different = 0;
    unsigned first_input_ix = 0;
    for (unsigned i = 0; i <= last_ix; i++) {
      struct zsv_compare_input *input = data->inputs_to_sort[i];
      if (input->done || !input->row_loaded)
        continue;

      unsigned input_ix = input->index;
      if (i == 0)
        first_input_ix = input_ix;

      unsigned col_ix_plus_1 = input->out2in[output_ix];
      if (col_ix_plus_1 == 0)
        values[input_ix].len = 0;
      else {
        unsigned input_col_ix = col_ix_plus_1 - 1;
        if (!output_col)
          output_col = input->output_colnames[input_col_ix];
        values[input_ix] = data->get_cell(input, input_col_ix);
        if (i > 0 && !different &&
            data->cmp(data->cmp_ctx, values[first_input_ix], values[input_ix], data, input_col_ix) &&
            !zsv_compare_within_tolerance(data, values[first_input_ix], values[input_ix]))
          different = 1;
      }
    }

    if (different) {
      zsv_compare_output_tuple(data, key_input, output_col->name, values, 0);
      if (data->diff_count < INT_MAX)
        data->diff_count++;
    }
  }
  free(values);
}

static void zsv_compare_input_free(struct zsv_compare_input *input) {
  zsv_delete(input->parser);
  zsv_compare_unique_colnames_delete(&input->colnames);
  if (input->added)
    sqlite3_zsv_list_remove(input->path);
  free(input->out2in);
  if (input->stream)
    fclose(input->stream);
  free(input->output_colnames);
  free(input->keys);
  if (input->sort_stmt) {
    sqlite3_finalize(input->sort_stmt);
  }
}

static enum zsv_compare_status zsv_compare_set_inputs(struct zsv_compare_data *data, unsigned input_count) {
  if (!input_count || !(data->inputs = calloc(input_count, sizeof(*data->inputs))) ||
      !(data->inputs_to_sort = calloc(input_count, sizeof(*data->inputs_to_sort))))
    return zsv_compare_status_memory;
  data->input_count = input_count;
  for (unsigned i = 0; i < input_count; i++) {
    struct zsv_compare_input *input = &data->inputs[i];
    input->index = i;
    data->inputs_to_sort[i] = input;
    if (data->key_count) {
      if (!(input->keys = calloc(data->key_count, sizeof(*input->keys))))
        return zsv_compare_status_memory;

      input->key_count = data->key_count;
      unsigned j = 0;
      for (struct zsv_compare_key *key = data->keys; key; key = key->next)
        input->keys[j++].key = key;
    }
  }
  return zsv_compare_status_ok;
}

static int zsv_compare_cell(void *ctx, struct zsv_cell c1, struct zsv_cell c2, void *data, unsigned col_ix);

/*
 * Redline-mode JSON output (`--redline`); #included as part of this translation
 * unit. See compare_redline.h for the data model.
 */
#include "compare_redline.c"

#ifndef ZSV_NO_TOON
/* TOON redline: compare_redline.c always writes JSON via handle.jsw; for TOON output
 * that jsonwriter streams into json2toon (below), which emits TOON to stdout. */
static int zsv_compare_toon_sink(const char *s, size_t len, void *file) {
  FILE *f = file;
  return fwrite(s, 1, len, f) == len ? 0 : -1;
}
static size_t zsv_compare_j2t_feed(const void *restrict ptr, size_t size, size_t nmemb, void *restrict j2t) {
  return json2toon_feed((json2toon_t *)j2t, ptr, size * nmemb) == JSON2TOON_OK ? nmemb : 0;
}
#endif

static void zsv_compare_output_begin(struct zsv_compare_data *data) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
#ifndef ZSV_NO_TOON
    if (data->writer.toon) {
      if (!(data->writer.j2t =
              json2toon_new(zsv_compare_toon_sink, stdout,
                            &(const json2toon_options){.get_temp_filename = zsv_get_temp_filename_excl})) ||
          !(data->writer.handle.jsw = jsonwriter_new_stream(zsv_compare_j2t_feed, data->writer.j2t)))
        data->status = zsv_compare_status_memory;
    } else
#endif
      if (!(data->writer.handle.jsw = jsonwriter_new(stdout)))
      data->status = zsv_compare_status_memory;
    /* Emit nothing yet — all output deferred to zsv_compare_emit_redline */
    return;
  }
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON) {
    int ok;
#ifndef ZSV_NO_TOON
    if (data->writer.toon)
      ok = (data->writer.handle.toonw = toonwriter_new(
              stdout, &(struct toonwriter_opts){.get_temp_filename = zsv_get_temp_filename_excl})) != NULL;
    else
#endif
    {
      ok = (data->writer.handle.jsw = jsonwriter_new(stdout)) != NULL; // to do: data->out
      if (ok && data->writer.compact)
        jsonwriter_set_option(data->writer.handle.jsw, jsonwriter_option_compact);
    }
    if (!ok)
      data->status = zsv_compare_status_memory;
    else
      cw_start_array(data);
  } else {
    if (!(data->writer.handle.csv = zsv_writer_new(NULL)))
      data->status = zsv_compare_status_memory;
  }

  if (data->status == zsv_compare_status_ok) {
    unsigned header_col_count = (data->key_count ? data->key_count : 1) + // match keys
                                2 +                                       // column name and column value
                                data->input_count +                       // input names
                                data->added_colcount;                     // added columns

    zsv_compare_allocate_properties(data, header_col_count);

    // write header row
    if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON && !data->writer.object)
      cw_start_array(data);

    // write keys
    if (!data->keys) // id is effectively just row number
      zsv_compare_header_str(data, (const unsigned char *)"Row #", ZSV_WRITER_NEW_ROW, 0);
    else {
      for (struct zsv_compare_key *key_name = data->keys; key_name; key_name = key_name->next)
        zsv_compare_header_str(data, (const unsigned char *)key_name->name,
                               key_name == data->keys ? ZSV_WRITER_NEW_ROW : ZSV_WRITER_SAME_ROW, 1);
    }

    // write additional column names
    for (struct zsv_compare_added_column *ac = data->added_columns; ac; ac = ac->next)
      zsv_compare_header_str(data, ac->colname->name, ZSV_WRITER_SAME_ROW, 1);

    // write "Column"
    zsv_compare_header_str(data, (const unsigned char *)"Column", ZSV_WRITER_SAME_ROW, 0);

    // write input name(s)
    for (unsigned i = 0; i < data->input_count; i++) {
      struct zsv_compare_input *input = &data->inputs[i];
      zsv_compare_header_str(data, (const unsigned char *)input->path, ZSV_WRITER_SAME_ROW, 1);
    }

    if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON && !data->writer.object)
      cw_end_array(data);
  }
}

static void zsv_compare_output_end(struct zsv_compare_data *data) {
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
    if (data->writer.handle.jsw)
      zsv_compare_emit_redline(data);
    if (data->status == zsv_compare_status_no_more_input)
      data->status = zsv_compare_status_ok;
    return;
  }
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON) {
    if (data->writer.handle.jsw) // union of same-representation pointers: non-null test works for jsw or toonw
      cw_end(data);
  } else {
    zsv_writer_flush(data->writer.handle.csv);
  }
  if (data->status == zsv_compare_status_no_more_input)
    data->status = zsv_compare_status_ok;
}

static enum zsv_status zsv_compare_next_unsorted_row(struct zsv_compare_input *input) {
  return zsv_next_row(input->parser);
}

static struct zsv_cell zsv_compare_get_unsorted_cell(struct zsv_compare_input *input, unsigned ix) {
  return zsv_get_cell_trimmed(input->parser, ix);
}

static unsigned zsv_compare_get_unsorted_colcount(struct zsv_compare_input *input) {
  return zsv_cell_count(input->parser);
}

static enum zsv_compare_status input_init_unsorted(struct zsv_compare_data *data, struct zsv_compare_input *input,
                                                   struct zsv_opts *opts,
                                                   struct zsv_prop_handler *custom_prop_handler) {
  if (!(input->stream = fopen(input->path, "rb"))) {
    perror(input->path);
    return zsv_compare_status_error;
  }
  struct zsv_opts these_opts = *opts;
  these_opts.stream = input->stream;
  enum zsv_status stat = zsv_new_with_properties(&these_opts, custom_prop_handler, input->path, &input->parser);
  if (stat != zsv_status_ok)
    return zsv_compare_status_error;

  if (data->next_row(input) != zsv_status_row)
    return zsv_compare_status_error;

  return zsv_compare_status_ok;
}

// Column-range mode: wraps the unsorted callbacks to present only a subset of columns
static struct zsv_cell zsv_compare_get_colrange_cell(struct zsv_compare_input *input, unsigned ix) {
  return zsv_get_cell_trimmed(input->parser, input->col_range_start + ix);
}

static unsigned zsv_compare_get_colrange_colcount(struct zsv_compare_input *input) {
  return input->col_range_count;
}

zsv_compare_handle zsv_compare_new(void) {
  zsv_compare_handle z = calloc(1, sizeof(*z));
#if defined(ZSV_COMPARE_CMP_FUNC) && defined(ZSV_COMPARE_CMP_CTX)
  zsv_compare_set_comparison(z, ZSV_COMPARE_CMP_FUNC, ZSV_COMPARE_CMP_CTX);
#else
  zsv_compare_set_comparison(z, zsv_compare_cell, NULL);
#endif
  z->output_colnames_next = &z->output_colnames;

  z->next_row = zsv_compare_next_unsorted_row;
  z->get_cell = zsv_compare_get_unsorted_cell;
  z->get_column_name = zsv_compare_get_unsorted_cell;
  z->get_column_count = zsv_compare_get_unsorted_colcount;
  z->input_init = input_init_unsorted;

  z->output_begin = zsv_compare_output_begin;
  z->output_end = zsv_compare_output_end;
  /* Unchanged rows are included by default; --only-changed-rows clears this */
  z->writer.include_unchanged_rows = 1;
  /* z->parse_opt left NULL: stock zsv has no custom options */
  return z;
}

static void zsv_compare_set_sorted_callbacks(struct zsv_compare_data *data) {
  data->next_row = zsv_compare_next_sorted_row;
  data->get_cell = zsv_compare_get_sorted_cell;
  data->get_column_name = zsv_compare_get_sorted_colname;
  data->get_column_count = zsv_compare_get_sorted_colcount;
  data->input_init = input_init_sorted;
}

static enum zsv_compare_status zsv_compare_init_sorted(struct zsv_compare_data *data) {
  int rc;
  // to do: use sql_internal.h interface
  const char *db_url = data->sort_in_memory ? "file::memory:" : "";
  if ((rc = sqlite3_open_v2(db_url, &data->sort_db, SQLITE_OPEN_URI | SQLITE_OPEN_READWRITE, NULL)) == SQLITE_OK &&
      data->sort_db && (rc = sqlite3_create_module(data->sort_db, "csv", &CsvModule, 0) == SQLITE_OK)) {
    zsv_compare_set_sorted_callbacks(data);
    return zsv_compare_status_ok;
  }
  return zsv_compare_status_error;
}

/**
 * Close and delete the output writer, recording any output failure in
 * data->status. Idempotent (handles are cleared), and separate from
 * zsv_compare_data_free() so the caller can observe the status *before* it
 * latches an exit code: an output error surfaces only when the writer is torn
 * down, which is otherwise after that point.
 */
static void zsv_compare_writer_close(struct zsv_compare_data *data) {
  if (data->writer.closed) // called again from zsv_compare_data_free()
    return;
  data->writer.closed = 1;
  if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
    // redline always writes JSON via jsw; delete it first so its buffer flushes,
    // then (for TOON) finish/flush the JSON->TOON conversion to stdout.
    if (data->writer.handle.jsw) {
      jsonwriter_delete(data->writer.handle.jsw);
      data->writer.handle.jsw = NULL;
    }
#ifndef ZSV_NO_TOON
    if (data->writer.j2t) {
      // otherwise a spill or sink failure yields a well-formed but truncated
      // document with a success status
      int rc = json2toon_finish(data->writer.j2t);
      if (rc != JSON2TOON_OK) {
        fprintf(stderr, "TOON output failed at byte %zu: %s\n", json2toon_error_offset(data->writer.j2t),
                json2toon_strerror(rc));
        if (data->status == zsv_compare_status_ok)
          data->status = zsv_compare_status_error;
      }
      json2toon_delete(data->writer.j2t);
      data->writer.j2t = NULL;
    }
#endif
  } else if (data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON) {
#ifndef ZSV_NO_TOON
    if (data->writer.toon) {
      if (data->writer.handle.toonw) {
        // sticky and otherwise silent: an I/O failure (a short write to stdout,
        // or a failed spill of an oversized array to a temp file) would exit 0
        // having written nothing or a truncated document. Flush first so the
        // tail is included.
        toonwriter_flush(data->writer.handle.toonw);
        if (toonwriter_error(data->writer.handle.toonw) != toonwriter_status_ok) {
          fprintf(stderr, "TOON output failed (error %i)\n", (int)toonwriter_error(data->writer.handle.toonw));
          if (data->status == zsv_compare_status_ok)
            data->status = zsv_compare_status_error;
        }
        toonwriter_delete(data->writer.handle.toonw);
        data->writer.handle.toonw = NULL;
      }
    } else
#endif
      if (data->writer.handle.jsw) {
      jsonwriter_delete(data->writer.handle.jsw);
      data->writer.handle.jsw = NULL;
    }
  } else if (data->writer.handle.csv) {
    zsv_writer_delete(data->writer.handle.csv);
    data->writer.handle.csv = NULL;
  }
  if (data->writer.tmp) { /* --redline scratch (closed here on every path) */
    fclose(data->writer.tmp);
    data->writer.tmp = NULL;
  }
  // Every writer above emits to stdout; without this a full disk or a closed
  // descriptor exits 0 having emitted nothing or a truncated document.
  // ferror() as well as fflush(): a write that already failed leaves the buffer
  // drained (and a block >= BUFSIZ bypasses the buffer entirely), so by exit
  // there is often nothing left to flush and fflush() alone returns 0.
  int flush_failed = fflush(stdout);
  if (flush_failed || ferror(stdout)) {
    if (flush_failed)
      perror(APPNAME);
    else
      fprintf(stderr, "%s: error writing to stdout\n", APPNAME); // errno may be stale
    clearerr(stdout);
    if (data->status == zsv_compare_status_ok)
      data->status = zsv_compare_status_error;
  }
}

static void zsv_compare_data_free(struct zsv_compare_data *data) {
  zsv_compare_redline_free(data->redline, data->input_count, data->output_colcount);
  data->redline = NULL;
  zsv_compare_writer_close(data); // no-op if the caller already closed it

  for (unsigned i = 0; i < data->input_count; i++)
    zsv_compare_input_free(&data->inputs[i]);
  free(data->inputs);
  free(data->combined_key_names);
  free(data->inputs_to_sort);
  for (unsigned i = 0; i < data->writer.properties.used; i++)
    free(data->writer.properties.names[i]);
  free(data->writer.properties.names);

  if (data->sort) {
    if (data->sort_db)
      sqlite3_close(data->sort_db);
  }

  zsv_compare_added_column_delete(data->added_columns);

  zsv_compare_unique_colnames_delete(&data->output_colnames);
  zsv_compare_unique_colnames_delete(&data->added_colnames);

  for (struct zsv_compare_key *next, *key = data->keys; key; key = next) {
    next = key->next;
    free(key);
  }
}

void zsv_compare_delete(zsv_compare_handle z) {
  if (z) {
    zsv_compare_data_free(z);
    free(z);
  }
}

void zsv_compare_set_comparison(struct zsv_compare_data *data, zsv_compare_cell_func cmp, void *cmp_ctx) {
  data->cmp = cmp;
  data->cmp_ctx = cmp_ctx;
}

static int zsv_compare_cell(void *ctx, struct zsv_cell c1, struct zsv_cell c2, void *data, unsigned col_ix) {
  (void)(ctx);
  (void)(data);
  (void)(col_ix);
  return zsv_strincmp(c1.str, c1.len, c2.str, c2.len);
}

static enum zsv_compare_status zsv_compare_advance(struct zsv_compare_data *data) {
  // advance each input (if not row_loaded) to their next row
  char got = 0;
  char failed = 0; // an input whose parse stopped on an error
  for (unsigned i = 0; i < data->input_count; i++) {
    struct zsv_compare_input *input = &data->inputs[i];
    if (input->done)
      continue;

    if (input->row_loaded) {
      got = 1;
      continue;
    }
    enum zsv_status stat = data->next_row(input);
    if (stat != zsv_status_row) {
      input->done = 1;
      if (zsv_parse_failed(stat))
        failed = 1;
    } else {
      for (unsigned idx = 0; idx < input->key_count; idx++)
        input->keys[idx].value = data->get_cell(input, input->keys[idx].col_ix);
      input->row_loaded = 1;
      got = 1;
    }
  }
  if (failed)
    return zsv_compare_status_error;
  return got ? zsv_compare_status_ok : zsv_compare_status_no_more_input;
}

static int zsv_compare_keys_only(const struct zsv_compare_input *x, const struct zsv_compare_input *y) {
  if (!x->row_loaded && !y->row_loaded)
    return 0;
  if (!x->row_loaded)
    return 1;
  if (!y->row_loaded)
    return -1;

  int cmp = 0;
  for (unsigned i = 0; !cmp && i < x->key_count && i < y->key_count; i++)
    // for multibyte input, the input must be also sorted lexicographically
    // to avoid potential mismatches
    // see e.g. https://stackoverflow.com/questions/4611302/sorting-utf-8-strings
    cmp = zsv_strincmp(x->keys[i].value.str, x->keys[i].value.len, y->keys[i].value.str, y->keys[i].value.len);

  if (cmp == 0 && x->key_count != y->key_count)
    return (x->key_count < y->key_count) ? -1 : 1;

  return cmp;
}

static int zsv_compare_inputp_cmp(const void *inputpx, const void *inputpy) {
  const struct zsv_compare_input *x = *(const struct zsv_compare_input **)inputpx;
  const struct zsv_compare_input *y = *(const struct zsv_compare_input **)inputpy;

  const int cmp = zsv_compare_keys_only(x, y);
  if (cmp == 0) {
    if (x->index < y->index)
      return -1;
    if (x->index > y->index)
      return 1;
  }
  return cmp;
}

static enum zsv_compare_status zsv_compare_next(struct zsv_compare_data *data) {
  data->status = zsv_compare_advance(data);
  if (data->status != zsv_compare_status_ok)
    return data->status;

  data->row_count++;
  // sort the inputs by ID value first, and input position second
  // for as many inputs have the same smallest ID values, output them as a group
  // and set input->row_loaded to 0
  qsort(data->inputs_to_sort, data->input_count, sizeof(*data->inputs_to_sort), zsv_compare_inputp_cmp);

  // find the next subset of inputs with identical id values and process those inputs
  unsigned last = 0;
  struct zsv_compare_input *min_input = data->inputs_to_sort[0];
  for (unsigned tmp_i = 1; tmp_i < data->input_count; tmp_i++) {
    struct zsv_compare_input *tmp = data->inputs_to_sort[tmp_i];
    if (!tmp->row_loaded)
      continue;
    if (!zsv_compare_keys_only(min_input, tmp)) { // keys are the same
      last = tmp_i;
      continue;
    }

    // keys are different
    break;
  }

  // print row, unless --require-all-inputs was given and this row's key is not present in every input.
  // last + 1 == input_count means the group with the smallest key spans all inputs (qsort places any
  // not-loaded/done inputs after the loaded ones, so a full span implies every input matched this key).
  if (!data->require_all_inputs || last + 1 == data->input_count)
    zsv_compare_print_row(data, last);

  // reset row_loaded
  for (unsigned tmp = 0; tmp <= last; tmp++)
    data->inputs_to_sort[tmp]->row_loaded = 0;

  return zsv_compare_status_ok;
}

/* Help topics for `zsv help compare <topic>` (see compare_help.c). */
#include "compare_help.c"

const char **zsv_compare_extra_usage = NULL;
static int compare_usage(void) {
  static const char *usage[] = {
    "Usage: " ZSV_USAGE_PROG " " APPNAME " [options] <file.csv>...",
    "",
    "Options:",
    "  -h,--help          : show usage",
    "  -k,--key <colname> : specify a column to match rows on",
    "                       can be specified multiple times",
    "  -a,--add <colname> : specify an additional column to output",
    "                       will use the [first input] source",
    "                       cannot be combined with --redline",
    "  --sort             : sort on keys before comparing",
    "  --sort-in-memory   : for sorting,  use in-memory instead of temporary db",
    "                       (see https://www.sqlite.org/inmemorydb.html)",
    "  --tolerance <value>: ignore differences where both values are numeric",
    "                       strings with values differing by less than the given",
    "                       amount e.g. --tolerance 0.01 will ignore differences",
    "                       of numeric strings such as 123.45 vs 123.44",
    "  --json             : output as JSON",
    "  --json-compact     : output as compact JSON",
    "  --json-object      : output as an array of objects",
#ifndef ZSV_NO_TOON
    "  --toon             : output as TOON, an array of objects (https://github.com/toon-format/spec)",
    "  --redline          : output a self-contained redline document (JSON by default,",
    "                       or TOON with --toon or when the AI_AGENT env var is non-blank)",
#else
    "  --redline          : output a self-contained redline document (JSON)",
#endif
    "                       (see `" ZSV_USAGE_PROG " help " APPNAME " redline` for schema)",
    NULL,
  };
  static const char *usage2[] = {
    "  --only-changed-rows: (with --redline) emit only rows that have a diff",
    "                       (by default, unchanged/matched rows are also emitted)",
    "  --include-tolerated: (with --redline) emit tolerated diffs as arrays",
    "  --columns <spec>   : compare column ranges within a single file",
    "                       spec uses 'v' or 'vs' to separate ranges, '-' or ':'",
    "                       as range delimiters. 1-based columns.",
    "                       e.g. --columns 2v15 or --columns \"2-14 vs 15-27\"",
    "  --print-key-colname: when outputting key column diffs,",
    "                       print column name instead of <key>",
    "  --require-all-inputs: ignore rows whose key is not present in every input,",
    "                       i.e. compare only the intersection of keys (an inner",
    "                       join across all inputs). Alias: --intersect",
    "  -e,--exit-code     : return < 0 on error, else the number of differences found",
    "",
    "NOTES",
    "",
    "  If no keys are specified, each row from each input is compared to the",
    "  row in the corresponding position in each other input (all the first rows",
    "  from each input are compared to each other, all the second rows are compared to",
    "  each other, etc).",
    "",
    "  If one or more key is specified, each input is assumed to already be",
    "  lexicographically sorted in ascending order; this is a necessary condition",
    "  for the output to be correct (unless the --sort option is used). However, it",
    "  is not required for each input to contain the same population of row keys.",
    "  (Use --require-all-inputs to ignore rows whose key is missing from any input.)",
    "",
    "  The --sort option uses sqlite3 (unindexed) sort and is intended to be a",
    "  convenience rather than performance feature. If you need high performance",
    "  sorting, other solutions, such as a multi-threaded parallel sort, are likely",
    "  superior. For handling quoted data, `2tsv` can be used to convert to a delimited",
    "  format without quotes, that can be directly parsed with common UNIX utilities",
    "  (such as `sort`), and `select --unescape` can be used to convert back",
    "",
    "  In --redline mode, the `generated_at` timestamp honors the",
    "  SOURCE_DATE_EPOCH environment variable (UNIX epoch seconds) so that output",
    "  can be made reproducible; if it is unset or invalid, the current time is used.",
    NULL,
  };

  zsv_print_usage(usage);
  if (zsv_compare_extra_usage != NULL)
    zsv_print_usage(zsv_compare_extra_usage);
  zsv_print_usage(usage2);

  static const char *topics[] = {
    "",
    "Help topics:",
    "  redline            : --redline output format (schema, narrative)",
    "  redline-schema     : --redline output format (JSON Schema, Draft 2020-12)",
    "",
    "  Usage: " ZSV_USAGE_PROG " help " APPNAME " <topic>",
    NULL,
  };
  zsv_print_usage(topics);

  return 0;
}

/* Customization hook: invoked once on the freshly-created handle so a host can
 * override the output_begin/output_end/parse_opt members (e.g. to add --redline
 * rendering). No-op in stock zsv. */
#ifndef ZSV_COMPARE_CUSTOMIZE
#define ZSV_COMPARE_CUSTOMIZE(data) ((void)(data))
#endif

int ZSV_MAIN_FUNC(ZSV_COMMAND)(int argc, const char *argv[], struct zsv_opts *opts,
                               struct zsv_prop_handler *custom_prop_handler) {
  if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
    compare_usage();
    return argc < 2 ? 1 : 0;
  }

  for (int i = 1; i < argc - 1; i++) {
    if (!strcmp(argv[i], "--help-topic"))
      return zsv_compare_print_help_topic(argv[i + 1]);
  }

  // temporarily hold the input file names
  const char **input_filenames = calloc(argc, sizeof(*input_filenames));
  if (!input_filenames)
    return zsv_compare_status_memory;

  zsv_compare_handle data = zsv_compare_new();
  if (!data) {
    free(input_filenames);
    return zsv_compare_status_memory;
  }
  ZSV_COMPARE_CUSTOMIZE(data);

  int err = 0;
  const char *column_ranges_spec = NULL;
  // initialization starts here. to do: make this a separate function
  unsigned input_count = 0;
  int saw_json = 0, saw_redline = 0;
#ifndef ZSV_NO_TOON
  int saw_toon = 0;
#endif
  struct zsv_compare_key **next_key = &data->keys;
  struct zsv_compare_added_column **added_column_next = &data->added_columns;
  for (int arg_i = 1; data->status == zsv_compare_status_ok && !err && arg_i < argc; arg_i++) {
    const char *arg = argv[arg_i];
#include <zsv/utils/arg.h>
    if (!strcmp(arg, "--columns")) {
      const char *next_arg = zsv_next_arg(++arg_i, argc, argv, &err);
      if (next_arg)
        column_ranges_spec = next_arg;
    } else if (!strcmp(arg, "-k") || !strcmp(arg, "--key")) {
      const char *next_arg = zsv_next_arg(++arg_i, argc, argv, &err);
      if (next_arg) {
        next_key = zsv_compare_key_add(next_key, next_arg, &err);
        data->key_count++;
      }
    } else if (!strcmp(arg, "-a") || !strcmp(arg, "--add")) {
      const char *next_arg = zsv_next_arg(++arg_i, argc, argv, &err);
      if (next_arg) {
        zsv_compare_unique_colname *colname;
        if ((data->status = zsv_compare_unique_colname_add(&data->added_colnames, (const unsigned char *)next_arg,
                                                           strlen(next_arg), &colname)) == zsv_compare_status_ok) {
          // add to linked list for use after all data->output_colnames are allocated
          added_column_next = zsv_compare_added_column_add(added_column_next, colname, &data->status);
          if (data->status == zsv_compare_status_ok)
            data->added_colcount++;
        }
      }
    } else if (!strcmp(arg, "--tolerance")) {
      const char *next_arg = zsv_next_arg(++arg_i, argc, argv, &err);
      if (next_arg) {
        if (zsv_strtod_exact(next_arg, &data->tolerance.value))
          fprintf(stderr, "Invalid numeric value: %s\n", next_arg), err = 1;
        else if (data->tolerance.value < 0)
          fprintf(stderr, "Tolerance must be greater than zero (got %s)\n", next_arg), err = 1;
        else {
          data->tolerance.original = data->tolerance.value;
          data->tolerance.value = nextafterf(data->tolerance.value, INFINITY);
        }
      }
    } else if (!strcmp(arg, "--sort")) {
      data->sort = 1;
    } else if (!strcmp(arg, "--exit-code") || !strcmp(arg, "-e")) {
      data->return_count = 1;
    } else if (!strcmp(arg, "--json")) {
      data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON;
      saw_json = 1;
    } else if (!strcmp(arg, "--json-object")) {
      data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON;
      data->writer.object = 1;
      saw_json = 1;
    } else if (!strcmp(arg, "--json-compact")) {
      data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON;
      data->writer.compact = 1;
      saw_json = 1;
    } else if (!strcmp(arg, "--redline") || !strcmp(arg, "--json-redline")) { // --json-redline: legacy alias
      data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE;
      saw_redline = 1;
#ifndef ZSV_NO_TOON
    } else if (!strcmp(arg, "--toon")) {
      data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON;
      data->writer.object = 1; // --toon == --json-object rendered as TOON
      data->writer.toon = 1;
      saw_toon = 1;
#endif
    } else if (!strcmp(arg, "-o") || !strcmp(arg, "--output")) {
      const char *next_arg = zsv_next_arg(++arg_i, argc, argv, &err);
      if (next_arg)
        data->writer.output_path = next_arg;
    } else if (!strcmp(arg, "--only-changed-rows")) {
      data->writer.include_unchanged_rows = 0;
    } else if (!strcmp(arg, "--include-tolerated")) {
      data->writer.include_tolerated = 1;
    } else if (!strcmp(arg, "--print-key-colname")) {
      data->print_key_col_names = 1;
    } else if (!strcmp(arg, "--require-all-inputs") || !strcmp(arg, "--intersect")) {
      data->require_all_inputs = 1;
    } else if (data->parse_opt && data->parse_opt(data, arg, &arg_i, argc, argv, &err)) {
      ; /* option consumed by a host-provided custom handler (e.g. --redline) */
    } else if (zsv_arg_is_option(arg))
      err = zsv_err_unrecognized_option(arg);
    else
      input_filenames[input_count++] = arg;
  }

  if (!err && data->added_colcount > 0 && data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
    fprintf(stderr, "Error: -a/--add cannot be combined with --redline."
                    " All input columns are already emitted under --redline.\n");
    err = 1;
  }

  // --redline is the output type; any --json/--toon merely selects its encoding, so
  // force the type here regardless of the order the flags were given in.
  if (!err && saw_redline)
    data->writer.type = ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE;

#ifndef ZSV_NO_TOON
  // --json and --toon select conflicting output encodings.
  if (!err && saw_toon && saw_json) {
    fprintf(stderr, "Error: --toon cannot be combined with --json, --json-object, or --json-compact.\n");
    err = 1;
  }

  // The --redline output is JSON by default; it is TOON when --toon is given, or -- when
  // neither --json nor --toon is given -- when get_default_output_format() (the AI_AGENT
  // environment default) selects TOON. No other output type is affected by that default.
  if (!err && saw_redline)
    data->writer.toon = saw_toon || (!saw_json && get_default_output_format() == zsv_output_format_toon);
#endif

    /* A host-provided document renderer (writer.redline_render) turns the redline
     * into an HTML/XLSX document; it owns the output format, so it is mutually
     * exclusive with the stdout output-format flags and requires an -o destination.
     * redline_render is always 0 in stock zsv, so these checks are no-ops there. */
#ifndef ZSV_NO_TOON
  if (!err && data->writer.redline_render && (saw_json || saw_redline || saw_toon)) {
    fprintf(stderr, "Error: document rendering cannot be combined with --json, --json-object,"
                    " --json-compact, --redline, or --toon.\n");
    err = 1;
  }
#else
  if (!err && data->writer.redline_render && (saw_json || saw_redline)) {
    fprintf(stderr, "Error: document rendering cannot be combined with --json, --json-object,"
                    " --json-compact, or --redline.\n");
    err = 1;
  }
#endif
  if (!err && data->writer.redline_render && !data->writer.output_path) {
    fprintf(stderr, "Error: --redline requires -o <file> (format inferred from the"
                    " .html or .xlsx extension).\n");
    err = 1;
  }

  struct zsv_opts original_default_opts;
  struct zsv_prop_handler original_default_custom_prop_handler;
  if (data->sort) {
    if (!data->key_count) {
      fprintf(stderr, "Error: --sort requires one or more keys\n");
      data->status = zsv_compare_status_error;
    } else {
      original_default_opts = zsv_get_default_opts();
      zsv_set_default_opts(*opts);

      if (custom_prop_handler) {
        original_default_custom_prop_handler = zsv_get_default_custom_prop_handler();
        zsv_set_default_custom_prop_handler(*custom_prop_handler);
      }

      if (data->status == zsv_compare_status_ok)
        data->status = zsv_compare_init_sorted(data);
    }
  }

  char *colrange_label1 = NULL;
  char *colrange_label2 = NULL;

  if (column_ranges_spec && data->status == zsv_compare_status_ok && !err) {
    if (input_count != 1) {
      fprintf(stderr, "Error: --columns requires exactly one input file\n");
      err = 1;
    } else if (data->sort) {
      fprintf(stderr, "Error: --sort is not supported with --columns\n");
      err = 1;
    } else {
      struct zsv_column_range cr1, cr2;
      // Open the file to read headers for column name resolution
      const char *filename = input_filenames[0];
      int parsed = 0;
      FILE *temp_stream = fopen(filename, "rb");
      if (temp_stream) {
        struct zsv_opts temp_opts = *opts;
        temp_opts.stream = temp_stream;
        zsv_parser temp_parser = NULL;
        if (zsv_new_with_properties(&temp_opts, custom_prop_handler, filename, &temp_parser) == zsv_status_ok) {
          if (zsv_next_row(temp_parser) == zsv_status_row) {
            struct zsv_compare_colname_lookup_ctx lookup_ctx = {temp_parser, zsv_cell_count(temp_parser)};
            parsed = (zsv_column_range_parse_ex(column_ranges_spec, &cr1, &cr2, zsv_compare_colname_lookup, &lookup_ctx,
                                                zsv_compare_colname_at, &lookup_ctx) == 0);
          }
          zsv_delete(temp_parser);
        }
        fclose(temp_stream);
      }
      if (!parsed) {
        fprintf(stderr,
                "Invalid --columns spec. Use e.g. 2v15, \"2-14 vs 15-27\" (1-based columns), or column names\n");
        err = 1;
      } else {
        // Set up two virtual inputs from the single file
        input_count = 2;

        if ((data->status = zsv_compare_set_inputs(data, 2)) == zsv_compare_status_ok) {
          for (unsigned ix = 0; ix < 2 && data->status == zsv_compare_status_ok; ix++) {
            struct zsv_compare_input *input = &data->inputs[ix];
            struct zsv_column_range *cr = (ix == 0) ? &cr1 : &cr2;
            input->path = filename;
            input->col_range_start = cr->start;
            input->col_range_count = cr->count;
            data->status = input_init_unsorted(data, input, opts, custom_prop_handler);
          }

          // Switch to column-range callbacks for cell access and column count
          data->get_cell = zsv_compare_get_colrange_cell;
          data->get_column_name = zsv_compare_get_colrange_cell;
          data->get_column_count = zsv_compare_get_colrange_colcount;

          // Set descriptive labels for output headers
          asprintf(&colrange_label1, "columns %u-%u", cr1.start + 1, cr1.start + cr1.count);
          asprintf(&colrange_label2, "columns %u-%u", cr2.start + 1, cr2.start + cr2.count);
          if (colrange_label1)
            data->inputs[0].path = colrange_label1;
          if (colrange_label2)
            data->inputs[1].path = colrange_label2;
        }
      }
    }
  }

  if (err && data->status == zsv_compare_status_ok)
    data->status = zsv_compare_status_error;
  else if (!input_count)
    data->status = zsv_compare_status_error;
  else if (column_ranges_spec) {
    // Column-range inputs already initialized above
  } else if (data->status == zsv_compare_status_ok) {
    if ((data->status = zsv_compare_set_inputs(data, input_count)) == zsv_compare_status_ok) {
      // initialize parsers
      for (unsigned ix = 0; data->status == zsv_compare_status_ok && ix < input_count; ix++) {
        struct zsv_compare_input *input = &data->inputs[ix];
        input->path = input_filenames[ix];
        data->status = data->input_init(data, input, opts, custom_prop_handler);
      }
    }
  }

  if (data->status == zsv_compare_status_ok) {
    // find keys
    for (unsigned i = 0; data->status == zsv_compare_status_ok && i < data->input_count; i++) {
      struct zsv_compare_input *input = &data->inputs[i];
      if ((input->col_count = data->get_column_count(input))) {
        if (!(input->output_colnames = calloc(input->col_count, sizeof(*input->output_colnames)))) {
          data->status = zsv_compare_status_memory;
          break;
        }
      }

      unsigned found_keys = 0;
      for (unsigned j = 0; j < input->col_count && !input->done && data->status == zsv_compare_status_ok; j++) {
        struct zsv_cell colname = data->get_column_name(input, j);
        const unsigned char *colname_s = colname.str;
        unsigned colname_len = colname.len;
        zsv_compare_unique_colname *input_col;
        data->status = zsv_compare_unique_colname_add(&input->colnames, colname_s, colname_len, &input_col);
        if (data->status != zsv_compare_status_ok)
          break;

        if (input_col) {
          // now that we know this colname+instance_num is unique to this input
          // check if it is a key
          for (unsigned key_ix = 0; found_keys < input->key_count && key_ix < input->key_count; key_ix++) {
            struct zsv_compare_input_key *k = &input->keys[key_ix];
            if (!k->found &&
                !zsv_strincmp(colname_s, colname_len, (const unsigned char *)k->key->name, strlen(k->key->name))) {
              k->found = 1;
              found_keys++;
              k->col_ix = j;
              input_col->is_key = 1;
              break;
            }
          }

          // add it to the output
          int added = 0;
          zsv_compare_unique_colname *output_col = zsv_compare_unique_colname_add_if_not_found(
            &data->output_colnames, colname_s, colname_len, input_col->instance_num, &added);
          if (!output_col) // error
            data->status = zsv_compare_status_error;
          else {
            if (added) {
              if (*data->output_colnames_next)
                (*data->output_colnames_next)->next = output_col;
              if (!data->output_colnames_first)
                data->output_colnames_first = output_col;

              *data->output_colnames_next = output_col;
              output_col->is_key = input_col->is_key;
              data->output_colnames_next = &output_col->next;
              output_col->output_ix = data->output_colcount++;
            }
            input->output_colnames[j] = output_col;
          }
        }
      }

      if (found_keys != data->key_count) {
        fprintf(stderr, "Unable to find the following keys in %s: ", input->path);
        for (unsigned int j = 0; j < input->key_count; j++) {
          struct zsv_compare_input_key *k = &input->keys[j];
          if (!k->found)
            fprintf(stderr, "\n  %s", k->key->name);
        }
        fprintf(stderr, "\n");
        data->status = zsv_compare_status_error;
      }
    }

    if (data->status == zsv_compare_status_ok) {
      if (data->output_colcount == 0)
        data->status = zsv_compare_status_no_data;
    }

    char started = 0;
    if (data->status == zsv_compare_status_ok) {
      started = 1;
      data->output_begin(data);

      // match output colnames to added columns
      for (struct zsv_compare_added_column *ac = data->added_columns; ac; ac = ac->next) {
        zsv_compare_unique_colname col = {0};
        col.name = ac->colname->name;
        col.name_len = ac->colname->name_len;
        col.instance_num = ac->colname->instance_num;
        ac->output_colname = sglib_zsv_compare_unique_colname_find_member(data->output_colnames, &col);
        if (!ac->output_colname)
          fprintf(stderr, "Warning: added column %.*s not found in any input\n", (int)col.name_len, col.name);
      }

      // assign out2in mappings
      for (unsigned i = 0; data->status == zsv_compare_status_ok && i < data->input_count; i++) {
        struct zsv_compare_input *input = &data->inputs[i];
        if (input->done)
          continue;
        if (!(input->out2in = calloc(data->output_colcount, sizeof(*input->out2in))))
          data->status = zsv_compare_status_memory;
        else {
          for (unsigned j = 0; j < input->col_count; j++) {
            zsv_compare_unique_colname *output_col = input->output_colnames[j];
            if (output_col) {
              input->out2in[output_col->output_ix] = j + 1;

              // check if this should be the source of any additional columns
              for (struct zsv_compare_added_column *ac = data->added_columns; ac; ac = ac->next) {
                if (!ac->input && ac->output_colname) {
                  if (output_col == ac->output_colname) {
                    ac->input = input;
                    ac->col_ix = j;
                  }
                }
              }
            }
          }
        }
      }
    }

    // allocate redline-mode state (after out2in is populated)
    if (data->status == zsv_compare_status_ok && data->writer.type == ZSV_COMPARE_OUTPUT_TYPE_JSON_REDLINE) {
      data->redline = zsv_compare_redline_new(data->input_count, data->output_colcount);
      if (!data->redline)
        data->status = zsv_compare_status_memory;
    }

    // assertions
    if (data->status == zsv_compare_status_ok) {
      int ok = 0;
      for (unsigned i = 0; i < data->input_count; i++)
        if (!data->inputs[i].done)
          ok++;

      if (ok < 2) {
        fprintf(stderr, "Compare requires at least two non-empty inputs\n");
        data->status = zsv_compare_status_error;
      }
    }

    // next, compare each row
    while (data->status == zsv_compare_status_ok && zsv_compare_next(data) == zsv_compare_status_ok)
      ;
    if (started)
      data->output_end(data);
  }

  // must precede the exit-code latch below: an output failure (short write,
  // failed TOON spill) is only detected when the writer is closed
  zsv_compare_writer_close(data);

  err = data->status == zsv_compare_status_ok ? 0 : 1;

  if (data->sort) {
    zsv_set_default_opts(original_default_opts); // restore default options
    if (custom_prop_handler)
      zsv_set_default_custom_prop_handler(original_default_custom_prop_handler);
  }

  if (data->return_count) {
    if (err)
      err = -1;
    else
      err = data->diff_count;
  }
  // Restore original path pointers before delete (labels were allocated separately)
  if (column_ranges_spec && data->input_count >= 2) {
    data->inputs[0].path = input_filenames[0];
    data->inputs[1].path = input_filenames[0];
  }

  free(input_filenames);
  free(colrange_label1);
  free(colrange_label2);

  zsv_compare_delete(data);
  return err;
}
