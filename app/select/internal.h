#include <sys/types.h> // Required for off_t

#ifndef ZSV_NO_PARALLEL
#include "parallel.h"
#endif
#include "sample.h"

#define ZSV_SELECT_MAX_COLS_DEFAULT 1024

struct zsv_select_search_str {
  struct zsv_select_search_str *next;
  const char *value;
  size_t len;
};

struct zsv_select_uint_list {
  struct zsv_select_uint_list *next;
  unsigned int value;
};

// one --rename <selector>=<newname> directive (see SPEC-zsv-select-rename.md)
struct zsv_select_rename {
  struct zsv_select_rename *next;
  char *selector;      // malloc'd copy of the text before the first '='; NULL when is_index
  const char *newname; // points into argv (the text after the first '='); outlives the command
  unsigned int index;  // 1-based input column index, when is_index
  char is_index;       // selector began with '#'
};

struct fixed {
  size_t *offsets;
  size_t count;
  size_t max_lines; // max lines to use to calculate offsets
  char autodetect;
};

struct zsv_select_data {
  const char *input_path;
  unsigned int current_column_ix;
  size_t data_row_count;

  struct zsv_opts *opts;
  zsv_parser parser;
  unsigned int errcount;

  unsigned int output_col_index; // num of cols printed in current row

  // output columns:
  const char **col_argv;
  int col_argc;
  char *cols_to_print; // better: bitfield

  struct {
    unsigned int ix; // index of the input column to be output
    struct {         // merge data: only used with --merge
      struct zsv_select_uint_list *indexes, **last_index;
    } merge;
  } *out2in; // array of .output_cols_count length; out2in[x] = y where x = output ix, y = input info

  unsigned int output_cols_count; // total count of output columns

#define MAX_EXCLUSIONS 1024
  const unsigned char *exclusions[MAX_EXCLUSIONS];
  unsigned int exclusion_count;

  unsigned int header_name_count;
  unsigned char **header_names;

  const char *prepend_header; // --prepend-header

  // --rename directives, in the order given (singly-linked list, appended via renames_tail)
  struct zsv_select_rename *renames, **renames_tail;

  char header_finished;

  char embedded_lineend;

  double sample_pct;               // --sample-pct
  unsigned sample_every_n;         // --sample-every
  struct zsv_select_sample sample; // --sample-size, --seed

  size_t data_rows_limit;
  size_t skip_data_rows;

  struct zsv_select_search_str *search_strings;
#ifdef HAVE_PCRE2_8
  struct zsv_select_regex *search_regexs;
#endif

  zsv_csv_writer csv_writer;
  struct zsv_csv_writer_options *writer_opts; // -> main()'s writer_opts; the writer is created (and
                                              // the -o file opened) in header_finish, after the
                                              // header validates, so a header-phase error never
                                              // creates or truncates the -o file (F1b)
  const char *output_filename;                // -o/--output path, or NULL for stdout
  unsigned char writer_buff[512];             // temp buffer for csv_writer (set in header_finish)

  size_t overflow_size;

  struct fixed fixed;

  // fast engine: a raw quoted cell that trimming or unquoting changes is built here, leaving the parser's buffer as is
  // for a repeated output column; one per thread (a parallel chunk starts with none)
  unsigned char *raw_cell;
  size_t raw_cell_size;

#ifndef ZSV_NO_PARALLEL
  unsigned num_chunks;
  off_t end_offset_limit;                  // Byte offset where the current parser instance should stop
  off_t next_row_start;                    // Actual byte offset of the last row that was processed
  struct zsv_parallel_data *parallel_data; // Pointer to the thread management structure
#endif

  // FLAGS
  unsigned char whitespace_clean_flags;

  unsigned char print_all_cols : 1;
  unsigned char use_header_indexes : 1;
  unsigned char no_trim_whitespace : 1;
  unsigned char cancelled : 1;
  unsigned char verbose : 1;
  unsigned char clean_white : 1;
  unsigned char prepend_line_number : 1;

  unsigned char any_clean : 1;
#define ZSV_SELECT_DISTINCT_MERGE 2
  unsigned char distinct : 2; // 1 = ignore subsequent cols, ZSV_SELECT_DISTINCT_MERGE = merge subsequent cols (first
                              // non-null value)
  unsigned char unescape : 1;
  unsigned char no_header : 1;       // --no-header
  unsigned char run_in_parallel : 1; // Flag if parallel mode is active
  unsigned char header_failed : 1;   // a header-phase error occurred; propagate a non-zero exit status
  unsigned char fast_engine : 1;     // the parser stores quoted cells raw (zsv_opts_engine_is_fast())
  unsigned char out_of_memory : 1;   // an allocation while processing rows failed; select stops with an error

  // a cache of the current data row's cleaned cells, by input index (below max_columns). --unescape, -w and -e
  // rewrite a cell's bytes in place, so a cell read twice in a row (a repeated input column, or a search) is cleaned
  // once; a search of a row with an overwrite reads each cell cleaned, as select-pull's search does. An entry is valid
  // while its row equals data_row_count. NULL unless a cell can be read twice with such a cleaner on, or overwrites, a
  // search and any cleaning (trimming included) are all on; then select installs the clean_once row handlers. One per
  // thread. Keep in step with select-pull.c's copy
  struct zsv_select_cleaned {
    size_t row;
    struct zsv_cell cell; // as a search and --merge read it: cleaned
    struct zsv_cell out;  // as output reads it: NUL bytes stripped from the ends, then cleaned
    unsigned char *buf;   // the copy cleaned for out, when the input cell has a NUL byte at an end
    size_t buf_size;      // (see zsv_select_cell_clean_entry())
  } *cleaned;
};

enum zsv_select_column_index_selection_type {
  zsv_select_column_index_selection_type_none = 0,
  zsv_select_column_index_selection_type_single,
  zsv_select_column_index_selection_type_range,
  zsv_select_column_index_selection_type_lower_bounded
};
