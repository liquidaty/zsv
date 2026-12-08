/*
 * Copyright (C) 2021 Tai Chi Minh Ralph Eastwood (self), Matt Wong (Guarnerix Inc dba Liquidaty)
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h> // uint32_t

#ifdef ZSV_EXTRAS
#include <time.h>
#endif

#include <zsv/utils/utf8.h>
#include <zsv/utils/compiler.h>
#include <zsv/utils/string.h>
#include <zsv/utils/cell_unquote.h>

#if !defined(__AVX2__) // -mavx2 compiler flag not present
#define ZSV_NO_AVX
#define zsv_mask_t uint16_t
#define VECTOR_BYTES 16
#define NEXT_BIT __builtin_ffs
#if defined(__AVX__)
#include <emmintrin.h>
#define zsv_mask_t uint16_t
#define VECTOR_BYTES 16
#define NEXT_BIT __builtin_ffs
#define movemask_pseudo(x) _mm_movemask_epi8((__m128i)x)
#endif
#elif defined(HAVE_AVX512)
#ifndef __AVX512BW__
#error AVX512 requested, but __AVX512BW__ macro not defined
#else
#include <immintrin.h>
#define VECTOR_BYTES 64
#define zsv_mask_t uint64_t
#define movemask_pseudo(x) _mm512_movepi8_mask((__m512i)x)
#define NEXT_BIT __builtin_ffsll
#endif
#elif defined(__AVX2__) // have avx2, not avx512
#include <immintrin.h>
#define VECTOR_BYTES 32
#define zsv_mask_t uint32_t
#define movemask_pseudo(x) _mm256_movemask_epi8((__m256i)x)
#define NEXT_BIT __builtin_ffs
#else
#define ZSV_NO_AVX
#define zsv_mask_t uint16_t
#define VECTOR_BYTES 16
#define NEXT_BIT __builtin_ffs
#endif

typedef unsigned char zsv_uc_vector __attribute__((vector_size(VECTOR_BYTES)));

struct zsv_row {
  size_t used, allocated, overflow;
  struct zsv_cell *cells;
};

struct collate_header {
  struct {
    unsigned char *buff;
    size_t used;
  } buff;
  size_t *lengths; // length PLUS 1 of each cell
  size_t column_count;
};

struct zsv_scan_delim_regs {
  size_t i;
  size_t bytes_chunk_end;
  size_t bytes_read;
  char delimiter;
  unsigned char c;
  char skip_next_delim;
  int quote;
  size_t mask_total_offset;
  zsv_mask_t mask;
  int mask_last_start;
  unsigned char location;
};

struct zsv_scan_fixed_regs {
  char xx; // to do
};

#ifdef ZSV_EXTRAS
#include <inttypes.h>
#include <sqlite3.h>

#define ZSV_OVERWRITE_NO_ROW SIZE_MAX

struct zsv_overwrite_entry {
  size_t col_ix;
  size_t offset; // of the value in zsv_overwrite.row.values
  size_t len;
  char quoted;
};

struct zsv_overwrite {
  struct zsv_overwrite_data odata; // the source's first entry not yet loaded
  void *ctx;
  enum zsv_status (*next)(void *ctx, struct zsv_overwrite_data *odata);
  enum zsv_status (*close)(void *ctx);
  // cache: the lowest row that may still have an overwrite: row.row_ix while row.count > 0, else odata.row_ix, or
  // ZSV_OVERWRITE_NO_ROW when none are left. Set only by zsv_scanner_init() and zsv_overwrite_load()
  size_t next_row;
  // the entries of one row, so that cells can be read in any order
  struct {
    size_t row_ix;                       // ZSV_OVERWRITE_NO_ROW before the first load
    struct zsv_overwrite_entry *entries; // sorted by col_ix; one per column (the source's first)
    size_t count;
    size_t allocated;
    unsigned char *values; // NULL until a non-empty value is loaded
    size_t values_len;
    size_t values_allocated;
  } row;
  unsigned char out_of_memory : 1; // set with abort; see zsv_cancelled_status()
};
#endif

struct zsv_scanner {
  char last;
  struct {
    unsigned char *buff; // provided by caller
    size_t size;         // provided by caller
  } buff;

  size_t cell_start;
  unsigned char quoted : 7; // bitfield of ZSV_PARSER_QUOTE_XXX flags
  unsigned char buffer_exceeded : 1;

  unsigned char waiting_for_end : 1;
  unsigned char checked_bom : 1;
  unsigned char free_buff : 1;
  unsigned char finished : 1;
  unsigned char had_bom : 1;
  unsigned char abort : 1;
  unsigned char have_cell : 1;
  unsigned char started : 1;

  unsigned char skip_cells : 1; // fast engine: skip cell storage, just count rows
  // set while the fast engine's skip-cells loop runs; zsv_scan() clears it when the scan returns
  unsigned char skip_scanning : 1;
  // set while the fast engine's cell loop runs with no per-cell work (no cell_handler, column filter or
  // UTF-8 check); zsv_scan() clears it when the scan returns
  unsigned char plain_scanning : 1;
  // set, with abort, by zsv_fast_handoff(): the loop's abort check then has zsv_scan() parse on from
  // the next row (fast_stop()). Valid only while skip_scanning or plain_scanning
  unsigned char handoff : 1;
  // set when opts.overflow_error aborted the parse; see zsv_cancelled_status()
  unsigned char overflow_failed : 1;
  // set at each cut (zsv_cut_cell()): the cut fell at a cell start, so offset 0 of the rest starts a cell.
  // Read only while buffer_exceeded
  unsigned char cut_at_cell_start : 1;

  /* Column filter for the fast engine. When non-NULL, only columns
   * with needed_cols[col_ix] != 0 get full processing (quote normalization,
   * UTF-8 encoding, cell_handler). Other columns get a raw placeholder.
   * Array length must be >= max_columns. */
  unsigned char *needed_cols;
  unsigned int needed_cols_count; // length of needed_cols array

  size_t quote_close_position;
// quote_close_position of an unquoted cell that only-crlf mode flags for quoting (see zsv_only_crlf_unquoted_cell())
#define ZSV_QCP_UNQUOTED SIZE_MAX
  struct zsv_opts opts;

  size_t row_start;
  struct zsv_row row;

  size_t scanned_length;
  size_t cum_scanned_length;
  size_t partial_row_length;

  size_t (*read)(void *buff, size_t n, size_t size, void *in);
  void *in;

  size_t (*filter)(void *ctx, unsigned char *buff, size_t bytes_read);
  void *filter_ctx;

  size_t buffer_end;
  size_t old_bytes_read; // only non-zero if we must shift upon next parse_more()

  const char *insert_string;

  size_t empty_header_rows;

  struct zsv_opts opts_orig;

#define ZSV_MODE_DELIM 0
#define ZSV_MODE_FIXED 1
#define ZSV_MODE_DELIM_PULL 2
#define ZSV_MODE_DELIM_FAST ZSV_SCAN_ENGINE_FAST
#define ZSV_MODE_COMPAT ZSV_SCAN_ENGINE_COMPAT
  unsigned char mode;
  struct {
    unsigned *offsets; // 0-based position of each cell end. offset[0] = end of first cell
    unsigned count;    // number of offsets
  } fixed;

  struct collate_header *collate_header;
  size_t data_row_count; /* 0 = in header row; 1 = first data row */
  struct zsv_cell (*get_cell)(zsv_parser parser, size_t ix);

  struct {
    union {
      struct zsv_scan_delim_regs delim;
      struct zsv_scan_fixed_regs fixed;
    } *regs;
    enum zsv_status stat; // last status
    unsigned char *buff;
    size_t bytes_read;
    size_t row_used;
    size_t inserted_len; // the inserted header row's bytes, out of cum_scanned_length before the next input read
    unsigned char now;
  } pull;

  int (*errprintf)(void *ctx, const char *format, ...);
  void *errf;
  int (*errclose)(void *ctx);

#ifdef ZSV_EXTRAS
  struct {
    size_t cum_row_count; /* total number of rows read */
    time_t last_time;     /* last time from which to check seconds_interval */
    size_t max_rows;      /* max rows to read, including header row(s) */
  } progress;
  struct zsv_overwrite overwrite;
#endif
};

void collate_header_destroy(struct collate_header **chp) {
  if (*chp) {
    struct collate_header *ch = *chp;
    free(ch->buff.buff);
    free(ch->lengths);
    free(ch);
    *chp = NULL;
  }
}

/* collate_header_append(): return err */
static int collate_header_append(struct zsv_scanner *scanner, struct collate_header **chp) {
  if (!*chp) {
    if ((*chp = calloc(1, sizeof(struct collate_header))))
      (*chp)->lengths = calloc(scanner->row.allocated, sizeof(*(*chp)->lengths));
    if (!(*chp) || !(*chp)->lengths) {
      free(*chp);
      *chp = NULL;
      scanner->errprintf(scanner->errf, "Out of memory!\n");
      return -1;
    }
  }
  struct collate_header *ch = *chp;
  size_t this_row_size = 0;
  size_t column_count = zsv_cell_count(scanner);
  for (size_t i = 0; i < column_count; i++) // the merged header holds values: unquote raw fast-engine cells
    if (zsv_cell_is_raw_quoted(&scanner->row.cells[i]))
      zsv_cell_unquote_raw(&scanner->row.cells[i]);
  for (size_t i = 0, j = column_count; i < j; i++) {
    struct zsv_cell c = zsv_get_cell_1(scanner, i);
    if (c.len)
      this_row_size += c.len + 1; // +1: terminating null or delim
  }
  size_t new_row_size = ch->buff.used + this_row_size;
  if (new_row_size > 0) {
    unsigned char *new_row = realloc(ch->buff.buff, new_row_size);
    if (!new_row) {
      scanner->errprintf(scanner->errf, "Out of memory!\n");
      return -1;
    }

    // now: splice the new row into the old row, starting with the last cell
    // e.g. prior row = A1.B1.C1.
    //      this row =  A2.B2.C2.
    //      new_row =   A1.B1.C1..........
    // starting with last cell in this row, move the old data, then splice new:
    //      new_row =   A1.B1.C1.......C2.
    //      new_row =   A1.B1.C1....C1 C2.
    //      new_row =   A1.B1.C1.B2.C1 C2.
    //      new_row =   A1.B1.B1 B2.C1 C2.
    //      new_row =   A1.A2.B1 B2.C1 C2.
    //      new_row =   A1 A2.B1 B2.C1 C2.

    size_t new_row_end = ch->buff.used + this_row_size;
    size_t old_row_end = ch->buff.used;
    ch->buff.used += this_row_size;
    ch->buff.buff = new_row;

    for (size_t i = column_count; i > 0; i--) {
      struct zsv_cell c = zsv_get_cell_1(scanner, i - 1);
      // copy new row's cell value to end
      if (c.len) {
        memcpy(new_row + new_row_end - c.len - 1, c.str, c.len);
        new_row[new_row_end - 1] = ' ';
        new_row_end = new_row_end - c.len - 1;
      }

      // move prior cell value
      size_t old_cell_len = ch->lengths[i - 1]; // old_cell_len includes delim
      if (old_cell_len) {
        // need memmove, not memcpy
        memmove(new_row + new_row_end - old_cell_len, new_row + old_row_end - old_cell_len, old_cell_len);
        old_row_end -= old_cell_len;
        new_row_end -= old_cell_len;
      }
      if (c.len)
        ch->lengths[i - 1] += c.len + 1;
    }
  }
  if (column_count > ch->column_count)
    ch->column_count = column_count;
  return 0;
}

__attribute__((always_inline)) static inline void zsv_clear_cell(struct zsv_scanner *scanner) {
  scanner->quoted = 0;
}

static int zsv_count_malformed(void *ctx, const unsigned char *s, size_t n, size_t offset) {
  (void)s;
  (void)n;
  (void)offset;
  ++*(size_t *)ctx;
  return 0;
}

/* Apply the malformed-UTF8 policy to one cell and fire the per-cell handler.
 * Callers gate on (malformed_utf8_replace || malformed_utf8_handler).
 * malformed_utf8_replace holds negative sentinels in a plain char, which is
 * unsigned on some targets (e.g. gcc/ARM Linux): compare via signed char.
 * The handler is not fired for overflow cells (scanner->row.used is the index
 * this cell is about to occupy), though replacement still applies to them. */
// always_inline: callers outside the hot path (zsv_cut_cell(), the pull parser) otherwise have gcc stop inlining it,
// which costs ~4% cycles in the fast engine. do not remove without benchmarking!
__attribute__((always_inline)) static inline size_t zsv_cell_encode_utf8(struct zsv_scanner *scanner, unsigned char *s,
                                                                         size_t n) {
  signed char replace = (signed char)scanner->opts.malformed_utf8_replace;
  char count_it = scanner->opts.malformed_utf8_handler != NULL && scanner->row.used < scanner->row.allocated;
  size_t bad = 0;
  if (replace) // a replacement char, or REMOVE (DO_NOT_REPLACE was normalized to 0 at init)
    n = zsv_strencode(s, n, replace < 0 ? 0 : (unsigned char)replace, count_it ? zsv_count_malformed : NULL, &bad);
  else if (count_it) // leave the bytes untouched, but still count
    bad = zsv_strencode_validate(s, n, NULL, NULL);
  if (bad && count_it)
    scanner->opts.malformed_utf8_handler(scanner->opts.malformed_utf8_handler_ctx, scanner->row.used, bad);
  return n;
}

/*
 * Only-crlf mode flags an unquoted cell holding a lone \r or \n for quoting. Such a cell, which did not start with a
 * quote, gets quote_close_position ZSV_QCP_UNQUOTED: cell_dl() then strips nothing from it, including a one-byte cell,
 * which a quote_close_position of 0 would send down the quoted easy path (0 + 1 == n)
 */
static inline void zsv_only_crlf_unquoted_cell(struct zsv_scanner *scanner) {
  if (!(scanner->quoted & (ZSV_PARSER_QUOTE_UNCLOSED | ZSV_PARSER_QUOTE_CLOSED)))
    scanner->quote_close_position = ZSV_QCP_UNQUOTED;
}

/*
 * Hand a cell, with the quote flags in scanner->quoted, to the cell handler and store it in the row, or count it as a
 * column overflow. The flags are read after the handler call: taking them as an argument costs cell_dl() about 0.2%
 * more instructions
 */
__attribute__((always_inline)) static inline void zsv_cell_store(struct zsv_scanner *scanner, unsigned char *s,
                                                                 size_t n) {
  if (UNLIKELY(scanner->opts.cell_handler != NULL))
    scanner->opts.cell_handler(scanner->opts.ctx, s, n);
  if (VERY_LIKELY(scanner->row.used < scanner->row.allocated)) {
    struct zsv_row *row = &scanner->row;
    struct zsv_cell c = {s, n, scanner->opts.no_quotes ? 1 : scanner->quoted, 0};
    row->cells[row->used++] = c;
  } else
    scanner->row.overflow++;
  scanner->have_cell = 1;
}

// always_inline has a noticeable impact. do not remove without benchmarking!
__attribute__((always_inline)) static inline void cell_dl(struct zsv_scanner *scanner, unsigned char *s, size_t n) {
  // handle quoting
  if (VERY_LIKELY(!scanner->buffer_exceeded)) {
    if (UNLIKELY(scanner->quoted > 0)) {
      if (LIKELY(scanner->quote_close_position + 1 == n)) {
        if (LIKELY((scanner->quoted & ZSV_PARSER_QUOTE_EMBEDDED) == 0)) {
          // easy and usual case: no embedded double-quotes
          // just remove surrounding quotes from content (n >= 2 enforced
          // by EOF fix-up in zsv_finish, and by the parser state machine
          // in scan-loop call sites)
          s++;
          n -= 2;
        } else { // embedded dbl-quotes to remove
          s++;
          n--;
          // remove dbl-quotes. TO DO: consider adding option to skip this
          for (size_t i = 0; i + 1 < n; i++) {
            if (s[i] == '"' && s[i + 1] == '"') {
              if (n > i + 2)
                memmove(s + i + 1, s + i + 2, n - i - 2);
              n--;
            }
          }
          n--;
        }
      } else {
        // neither 0 nor ZSV_QCP_UNQUOTED: the cell started with a quote
        if (scanner->quote_close_position + 1 > 1) {
          // the first char was a quote, and we have content after the closing quote
          // the solution below is a generalized on that will work
          // for the easy and usual case, but by handling separately
          // we avoid the memmove in the easy / usual case
          memmove(s + 1, s, scanner->quote_close_position);
          s += 2;
          n -= 2;
          if (UNLIKELY((scanner->quoted & ZSV_PARSER_QUOTE_EMBEDDED) != 0)) {
            // remove dbl-quotes
            for (size_t i = 0; i + 1 < n; i++) {
              if (s[i] == '"' && s[i + 1] == '"') {
                if (n > i + 2)
                  memmove(s + i + 1, s + i + 2, n - i - 2);
                n--;
              }
            }
          }
        }
      }
    } else if (UNLIKELY(scanner->opts.delimiter != ',')) {
      if (memchr(s, ',', n))
        scanner->quoted = ZSV_PARSER_QUOTE_NEEDED;
    }
    // end quote handling

    if (scanner->opts.malformed_utf8_replace || scanner->opts.malformed_utf8_handler)
      n = zsv_cell_encode_utf8(scanner, s, n);
  }
  zsv_cell_store(scanner, s, n);
  zsv_clear_cell(scanner);
}

/*
 * The length of s without a trailing incomplete UTF-8 sequence
 */
static size_t zsv_utf8_whole_len(const unsigned char *s, size_t n) {
  size_t lead = n;
  while (lead && n - lead < 3 && ZSV_UTF8_SUBSEQUENT_CHAR_OK(s[lead - 1]))
    lead--;
  if (!lead--) // no lead byte: leave the bytes as they are
    return n;
  size_t charlen = ZSV_UTF8_CHARLEN_NOERR(s[lead]);
  return n - lead < charlen ? lead : n;
}

/*
 * At a cut (a row longer than the buffer, see overflow_row_handler in common.h), store the cell in progress,
 * truncated to the bytes in the buffer, as the row's last cell. At the first cut the cell is unquoted (as
 * zsv_cell_unquote_raw() does: "" after the closing quote is kept) and a character split by the cut is dropped;
 * at later cuts the piece is stored raw, as cell_dl() stores the rest's cells. The quote state is left for the
 * scan of the rest. The cell may be unquoted in place: the row is delivered, or returned by zsv_next_row(), before
 * the next read
 */
ZSV_NOINLINE ZSV_COLD static void zsv_cut_cell(struct zsv_scanner *scanner) {
  size_t end = scanner->buff.size;
  // by the last byte, not cell_start, which the fast engine's skip loop keeps at the row start
  scanner->cut_at_cell_start =
    scanner->buff.buff[end - 1] == scanner->opts.delimiter && !(scanner->quoted & ZSV_PARSER_QUOTE_UNCLOSED);
  // skip_cells: the fast engine's skip loop keeps cell_start at the row start and stores no cells
  if (scanner->cut_at_cell_start || scanner->skip_cells)
    return;
  struct zsv_cell c = {scanner->buff.buff + scanner->cell_start, end - scanner->cell_start, 0, 0};
  if (!scanner->buffer_exceeded) {
    if (scanner->opts.no_quotes <= 0 && *c.str == '"')
      zsv_cell_unquote_raw(&c);
    c.len = zsv_utf8_whole_len(c.str, c.len);
    if (scanner->opts.malformed_utf8_replace || scanner->opts.malformed_utf8_handler)
      c.len = zsv_cell_encode_utf8(scanner, c.str, c.len);
  }
  // the stored flags: writers check whether to quote. The scan of the rest needs the quote state back
  unsigned char quoted = scanner->quoted;
  scanner->quoted = c.quoted | ZSV_PARSER_QUOTE_NEEDED;
  zsv_cell_store(scanner, c.str, c.len);
  scanner->quoted = quoted;
}

static void ignore_header_rows(void *ctx);

/*
 * Whether an oversize row fails under opts.overflow_error: rows discarded by
 * rows_to_ignore, and the rest of a row already truncated, only warn
 */
static char zsv_overflow_is_error(const struct zsv_scanner *scanner) {
  return scanner->opts.overflow_error && scanner->opts.row_handler != ignore_header_rows && !scanner->buffer_exceeded;
}

static void zsv_overflow_skip_row(void *ctx) {
  (void)ctx;
}

/*
 * Fail the current row under opts.overflow_error: abort, and keep the row from
 * reaching the row handler, the progress callback or the max_rows check. The
 * row-end code then returns zsv_status_cancelled as for any abort, and the API
 * functions report it as zsv_status_overflow (zsv_cancelled_status()). This
 * keeps the scan loops' code the same as without the option
 */
ZSV_NOINLINE ZSV_COLD static void zsv_overflow_fail(struct zsv_scanner *scanner) {
  scanner->abort = 1;
  scanner->overflow_failed = 1;
  scanner->opts.row_handler = zsv_overflow_skip_row;
#ifdef ZSV_EXTRAS
  scanner->opts.progress.callback = NULL;
  scanner->progress.max_rows = 0;
#endif
}

/*
 * Report a row that had more cells than max_columns: fail it (see
 * zsv_overflow_fail()) if zsv_overflow_is_error(); otherwise warn
 */
ZSV_NOINLINE ZSV_COLD static void zsv_row_overflow(struct zsv_scanner *scanner) {
  size_t count = scanner->row.allocated + scanner->row.overflow;
  scanner->row.overflow = 0;
  if (zsv_overflow_is_error(scanner)) {
    scanner->errprintf(scanner->errf, "Error: number of columns (%zu) exceeds row max (%zu) in row %zu\n", count,
                       scanner->row.allocated, scanner->data_row_count);
    zsv_overflow_fail(scanner);
  } else
    scanner->errprintf(scanner->errf, "Warning: number of columns (%zu) exceeds row max (%zu)\n", count,
                       scanner->row.allocated);
}

/*
 * The status to report for an aborted parse: zsv_status_memory if buffering a row's overwrites ran out of memory,
 * zsv_status_overflow if zsv_overflow_fail() caused the abort, otherwise zsv_status_cancelled
 */
static enum zsv_status zsv_cancelled_status(const struct zsv_scanner *scanner) {
#ifdef ZSV_EXTRAS
  if (scanner->overwrite.out_of_memory)
    return zsv_status_memory;
#endif
  return scanner->overflow_failed ? zsv_status_overflow : zsv_status_cancelled;
}

/*
 * Pass the row to the row handler, after reporting any column overflow
 */
__attribute__((always_inline)) static inline void row_dl_handle(struct zsv_scanner *scanner) {
  if (VERY_UNLIKELY(scanner->row.overflow))
    zsv_row_overflow(scanner);
  if (VERY_LIKELY(scanner->opts.row_handler != NULL)) // TO DO: disallow row_handler to be null; if null, set to dummy
    scanner->opts.row_handler(scanner->opts.ctx);
  // Note: scanner->data_row_count will be incremented AFTER this call
  //       in order to accommodate pull parsing, in which case incrementing here
  //       would be too early
}

/*
 * After the row handler: zsv_status_cancelled if aborted, else clear the row
 */
__attribute__((always_inline)) static inline enum zsv_status row_dl_done(struct zsv_scanner *scanner) {
  if (VERY_UNLIKELY(scanner->abort))
    return zsv_status_cancelled;
  scanner->have_cell = 0;
  scanner->row.used = 0;
  return zsv_status_ok;
}

/*
 * Row end: the row handler, then the row count (progress callback, max_rows)
 */
__attribute__((always_inline)) static inline enum zsv_status row_dl(struct zsv_scanner *scanner) {
  row_dl_handle(scanner);
#ifdef ZSV_EXTRAS
  scanner->progress.cum_row_count++;
  if (VERY_UNLIKELY(scanner->opts.progress.rows_interval &&
                    scanner->progress.cum_row_count % scanner->opts.progress.rows_interval == 0)) {
    char ok;
    if (!scanner->opts.progress.seconds_interval)
      ok = 1;
    else {
      // using timer_create() would be better, but is not currently supported on
      // all platforms, so the fallback is to poll
      time_t now = time(NULL);
      if (now > scanner->progress.last_time &&
          (unsigned int)(now - scanner->progress.last_time) >= scanner->opts.progress.seconds_interval) {
        ok = 1;
        scanner->progress.last_time = now;
      } else
        ok = 0;
    }
    // a nonzero return aborts; 0 keeps an earlier zsv_abort()
    if (ok && scanner->opts.progress.callback)
      scanner->abort |=
        scanner->opts.progress.callback(scanner->opts.progress.ctx, scanner->progress.cum_row_count) != 0;
#ifndef NDEBUG
    if (scanner->abort)
      scanner->errprintf(scanner->errf, "ZSV parsing aborted at %zu\n", scanner->progress.cum_row_count);
#endif
  }
  if (VERY_UNLIKELY(scanner->progress.max_rows > 0)) {
    if (VERY_UNLIKELY(scanner->progress.cum_row_count == scanner->progress.max_rows)) {
      scanner->abort = 1;
      scanner->row.used = 0;
      return zsv_status_max_rows_read;
    }
  }

#endif
  return row_dl_done(scanner);
}

__attribute__((always_inline)) static inline enum zsv_status cell_and_row_dl(struct zsv_scanner *scanner,
                                                                             unsigned char *s, size_t n) {
  cell_dl(scanner, s, n);
  return row_dl(scanner);
}

#ifndef movemask_pseudo
/*
  provide our own pseudo-movemask, which sets the 1 bit for each corresponding
  non-zero value in the vector (as opposed to real movemask which sets the bit
  only for each corresponding non-zero highest-bit value in the vector)
*/

#if defined(__EMSCRIPTEN__) && defined(__SSE2__)
#include <wasm_simd128.h>
#define movemask_pseudo(x) wasm_i8x16_bitmask(x)

#elif defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
static inline zsv_mask_t movemask_pseudo(zsv_uc_vector v) {
  // see https://stackoverflow.com/questions/11870910/
  static const uint8_t __attribute__((aligned(16)))
  _powers[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
  uint8x16_t mm_powers = vld1q_u8(_powers);

  // compute the mask from the input
  uint64x2_t imask = vpaddlq_u32(vpaddlq_u16(vpaddlq_u8(vandq_u8(v, mm_powers))));

  // Get the resulting bytes
  uint16_t mask;
  vst1q_lane_u8((uint8_t *)&mask + 0, (uint8x16_t)imask, 0);
  vst1q_lane_u8((uint8_t *)&mask + 1, (uint8x16_t)imask, 8);
  return mask;
}

#elif defined(__SSE2__)

typedef char zsv_c_vector __attribute__((vector_size(VECTOR_BYTES)));
#define movemask_pseudo(x) __builtin_ia32_pmovmskb128((zsv_c_vector)x)

#else

// slow path
#if defined(__EMSCRIPTEN__)
#warning                                                                                                               \
  "Compiling with emscripten, without using SIMD. To use SIMD, compile with -msse2 -msimd128 -experimental-wasm-simd and -I/path/to/emsdk/upstream/lib/clang/16.0.0/include"
#endif

static inline zsv_mask_t movemask_pseudo(zsv_uc_vector v) {
  zsv_mask_t mask = 0, tmp = 1;
  for (size_t i = 0; i < sizeof(zsv_uc_vector); i++) {
    mask |= (v[i] ? tmp : 0);
    tmp <<= 1;
  }

  return mask;
}

#endif // __EMSCRIPTEN__
#endif // ndef movemask_pseudo

#include "vector_delim.c"

#ifdef ZSV_SUPPORT_PULL_PARSER
#undef ZSV_SUPPORT_PULL_PARSER
#endif

#define ZSV_SCAN_DELIM zsv_scan_delim
#include "zsv_scan_delim.c"
#undef ZSV_SCAN_DELIM
#undef scanner_last

#define ZSV_SUPPORT_PULL_PARSER 1
#define ZSV_SCAN_DELIM zsv_scan_delim_pull
#include "zsv_scan_delim.c"

#include "zsv_scan_fixed.c"
#include "zsv_scan_delim_fast.c"

static enum zsv_status zsv_scan(struct zsv_scanner *scanner, unsigned char *buff, size_t bytes_read) {
  switch (scanner->mode) {
  case ZSV_MODE_FIXED:
    return zsv_scan_fixed(scanner, buff, bytes_read);
  case ZSV_MODE_DELIM_PULL:
    // return zsv_status_row or zsv_status_ok (next call to parse_more)
    return zsv_scan_delim_pull(scanner, buff, bytes_read);
  case ZSV_MODE_DELIM_FAST:
    // compat continues a cut row's remainder, and any cell it left with quote state beyond
    // UNCLOSED (the only state the fast engine carries between buffers)
    if (VERY_UNLIKELY(scanner->buffer_exceeded || (scanner->quoted & ~ZSV_PARSER_QUOTE_UNCLOSED)))
      return zsv_scan_delim(scanner, buff, bytes_read);
    enum zsv_status stat;
    // cancelled with handoff set: a row handler changed what the loop must do (fast_stop()). Parse the
    // rest of the buffer, from partial_row_length, with the current settings
    while (VERY_UNLIKELY((stat = zsv_scan_delim_fast(scanner, buff, bytes_read)) == zsv_status_cancelled &&
                         scanner->handoff)) {
      scanner->skip_scanning = scanner->plain_scanning = scanner->handoff = 0;
      bytes_read = scanner->buffer_end - scanner->partial_row_length;
    }
    scanner->skip_scanning = scanner->plain_scanning = scanner->handoff = 0;
    return stat;
  default:
    return zsv_scan_delim(scanner, buff, bytes_read);
  }
}

#define ZSV_BOM "\xef\xbb\xbf"

// optional: set a filter function to filter data before it is processed
// function should return the number of bytes to process. this may be smaller
// but may not be larger than the original number of bytes, and any data modification
// must be done in-place to *buff
enum zsv_status zsv_set_scan_filter(struct zsv_scanner *scanner,
                                    size_t (*filter)(void *ctx, unsigned char *buff, size_t bytes_read), void *ctx) {
  scanner->filter = filter;
  scanner->filter_ctx = ctx;
  return zsv_status_ok;
}

static void apply_callbacks(struct zsv_scanner *scanner) {
  if (UNLIKELY(scanner->opts.cell_handler != NULL)) {
    // call the user-provided cell() callback on each cell
    unsigned char saved_quoted = scanner->quoted;
    for (size_t i = 0, j = zsv_cell_count(scanner); i < j; i++) {
      struct zsv_cell c = zsv_get_cell_1(scanner, i);
      scanner->quoted = c.quoted;
      scanner->opts.cell_handler(scanner->opts.ctx, c.str, c.len);
    }
    scanner->quoted = saved_quoted;
  }
  // call the user-provided row() callback
  if (VERY_LIKELY(scanner->opts.row_handler != NULL))
    scanner->opts.row_handler(scanner->opts.ctx);
}

static void set_callbacks(struct zsv_scanner *scanner, char enter_data);

/*
 * From a row handler that the fast engine's loop called: stop the loop after this row, and have zsv_scan()
 * parse the rest of the buffer, from the next row, with the current settings
 */
static void zsv_fast_handoff(struct zsv_scanner *scanner) {
  if (!scanner->abort) {
    scanner->abort = 1;
    scanner->handoff = 1;
  }
}

/*
 * Turn skip_cells off. From a row handler called by the skip-cells loop, the loop parses the
 * rest of the buffer with cells from the next row; at any other time it takes effect at once
 */
static void zsv_skip_cells_off(struct zsv_scanner *scanner) {
  scanner->skip_cells = 0;
  if (scanner->skip_scanning)
    zsv_fast_handoff(scanner);
}

/*
 * A row is blank if every cell is empty. `""` is empty: compat stores it with length 0, the fast
 * engine raw (quotes kept, quoted == 0; compat and fixed mode set quoted on any cell with a quote)
 */
static char zsv_internal_row_is_blank(zsv_parser parser) {
  for (unsigned int i = 0; i < parser->row.used; i++) {
    const struct zsv_cell *c = &parser->row.cells[i];
    if (c->len && !(c->len == 2 && !c->quoted && c->str[0] == '"' && c->str[1] == '"'))
      return 0;
  }
  return 1;
}

static void skip_to_first_row_w_data(void *ctx) {
  struct zsv_scanner *scanner = ctx;
  if (LIKELY(zsv_internal_row_is_blank(scanner) == 0)) {
    scanner->opts.keep_empty_header_rows = 1;
    if (scanner->empty_header_rows) {
      scanner->errprintf(scanner->errf, "Warning: skipped %zu empty header rows; suggest using:\n  --skip-head %zu\n",
                         scanner->empty_header_rows, scanner->empty_header_rows + scanner->opts_orig.rows_to_ignore);
    }
    set_callbacks(scanner, 1);
    apply_callbacks(scanner);
  } else // entire row was empty
    scanner->empty_header_rows++;
}

static void ignore_header_rows(void *ctx) {
  struct zsv_scanner *scanner = ctx;
  if (scanner->opts.rows_to_ignore)
    scanner->opts.rows_to_ignore--;
  if (!scanner->opts.rows_to_ignore) {
    set_callbacks(scanner, 1);
    // the data phase starts with the next row (the header), which the end of this row's count makes row 0
    if (scanner->opts.row_handler == scanner->opts_orig.row_handler)
      scanner->data_row_count = (size_t)-1;
  }
}

static void collate_header_row(void *ctx) {
  struct zsv_scanner *scanner = ctx;
  if (scanner->opts.header_span) {
    --scanner->opts.header_span;

    // save this row

    // first, make sure this row has at least as many cells as the largest prior row
    if (scanner->collate_header) {
      for (size_t i = zsv_cell_count(scanner); i < scanner->row.allocated && i < scanner->collate_header->column_count;
           i++)
        memset(&scanner->row.cells[i], 0, sizeof(scanner->row.cells[i]));
      scanner->row.used = scanner->collate_header->column_count;
    }

    if (collate_header_append(scanner, &scanner->collate_header))
      scanner->abort = 1;
  }

  if (!scanner->opts.header_span) {
    // finished with header; combine all rows into a single row
    set_callbacks(scanner, 1);
    if (scanner->collate_header) {
      static unsigned char empty[1]; // the cells of a header with no values (collate_header->buff.buff is NULL)
      unsigned char *values = scanner->collate_header->buff.buff ? scanner->collate_header->buff.buff : empty;
      size_t offset = 0;
      for (size_t i = 0; i < scanner->collate_header->column_count; i++) {
        size_t len_plus1 = scanner->collate_header->lengths[i];
        scanner->row.cells[i].str = values + offset;
        if (len_plus1) {
          scanner->row.cells[i].len = len_plus1 - 1;
          scanner->row.cells[i].quoted = 1;
        } else
          scanner->row.cells[i].len = 0;
        offset += len_plus1;
      }
    }

    apply_callbacks(scanner); // the merged header's cells stay valid until zsv_delete() frees collate_header
  }
}

/*
 * Install the row handlers for the current header phase. enter_data: the header phases end here, so
 * restart the row count and store cells for the caller's header row
 */
static void set_callbacks(struct zsv_scanner *scanner, char enter_data) {
  if (scanner->opts.rows_to_ignore) {
    scanner->opts.row_handler = ignore_header_rows;
    scanner->opts.cell_handler = NULL;
    scanner->opts.ctx = scanner;
  } else if (scanner->mode != ZSV_MODE_FIXED && !scanner->opts.keep_empty_header_rows) {
    scanner->opts.row_handler = skip_to_first_row_w_data;
    scanner->opts.cell_handler = NULL;
    scanner->opts.ctx = scanner;
  } else if (scanner->opts.header_span > 1) {
    scanner->opts.row_handler = collate_header_row;
    scanner->opts.cell_handler = NULL;
    scanner->opts.ctx = scanner;
  } else {
#ifdef ZSV_EXTRAS
    if (scanner->overwrite.next_row != ZSV_OVERWRITE_NO_ROW)
      scanner->get_cell = zsv_get_cell_with_overwrite;
    else
#endif
      scanner->get_cell = zsv_get_cell_1;
    if (enter_data) {
      scanner->data_row_count = 0;
      zsv_skip_cells_off(scanner);
    }
    scanner->opts.row_handler = scanner->opts_orig.row_handler;
    scanner->opts.cell_handler = scanner->opts_orig.cell_handler;
    scanner->opts.ctx = scanner->opts_orig.ctx;
    if (scanner->plain_scanning && scanner->opts.cell_handler) // the running loop calls no cell handler
      zsv_fast_handoff(scanner);
  }
}

static void zsv_throwaway_row(void *ctx) {
  struct zsv_scanner *scanner = ctx;
  if (scanner->opts.overflow_row_handler != NULL) {
    if (zsv_cell_count(scanner) > 1 || zsv_get_cell_1(scanner, 0).len > 0)
      scanner->opts.overflow_row_handler(ctx); // the parser, not opts.ctx (see common.h)
  }
  scanner->buffer_exceeded = 0;
  set_callbacks(scanner, 0); // the phase in effect before the cut row
}

#ifdef ZSV_EXTRAS

// zsv_overwrite_load()'s growth path: room for one more entry and len more value bytes. Returns 0 if out of memory
ZSV_NOINLINE ZSV_COLD static int zsv_overwrite_grow(struct zsv_overwrite *ow, size_t len) {
  if (ow->row.count == ow->row.allocated) {
    size_t n = ow->row.allocated ? ow->row.allocated * 2 : 8;
    struct zsv_overwrite_entry *e = n > SIZE_MAX / sizeof(*e) ? NULL : realloc(ow->row.entries, n * sizeof(*e));
    if (!e)
      return 0;
    ow->row.entries = e;
    ow->row.allocated = n;
  }
  if (len > ow->row.values_allocated - ow->row.values_len) {
    if (len > SIZE_MAX / 2 - ow->row.values_len)
      return 0;
    size_t n = (ow->row.values_len + len) * 2;
    unsigned char *v = realloc(ow->row.values, n);
    if (!v)
      return 0;
    ow->row.values = v;
    ow->row.values_allocated = n;
  }
  return 1;
}

/*
 * Load row row_ix's overwrites from the source into ow->row, copying each value (the source's memory is only valid
 * until its next next() call). Of entries for one column, the first is kept. Out of memory: the entry is dropped and
 * the parse aborts with zsv_status_memory
 */
ZSV_NOINLINE static void zsv_overwrite_load(zsv_parser parser, size_t row_ix) {
  struct zsv_overwrite *ow = &parser->overwrite;
  struct zsv_overwrite_data *od = &ow->odata;
  ow->row.row_ix = row_ix;
  ow->row.count = ow->row.values_len = 0;
  while (od->have && od->row_ix < row_ix)
    ow->next(ow->ctx, od);
  for (; od->have && od->row_ix == row_ix; ow->next(ow->ctx, od)) {
    size_t i = ow->row.count;
    for (; i > 0 && ow->row.entries[i - 1].col_ix > od->col_ix; i--)
      ;
    if (i > 0 && ow->row.entries[i - 1].col_ix == od->col_ix)
      continue; // a later entry for a loaded column
    if ((ow->row.count == ow->row.allocated || od->val.len > ow->row.values_allocated - ow->row.values_len) &&
        !zsv_overwrite_grow(ow, od->val.len)) {
      if (!ow->out_of_memory) {
        parser->errprintf(parser->errf, "Out of memory!\n");
        ow->out_of_memory = 1;
        zsv_abort(parser);
      }
      continue;
    }
    if (i < ow->row.count) // a column below one already loaded
      memmove(ow->row.entries + i + 1, ow->row.entries + i, (ow->row.count - i) * sizeof(*ow->row.entries));
    ow->row.count++;
    struct zsv_overwrite_entry *e = &ow->row.entries[i];
    e->col_ix = od->col_ix;
    e->offset = ow->row.values_len;
    e->len = od->val.len;
    e->quoted = od->val.quoted;
    if (e->len)
      memcpy(ow->row.values + e->offset, od->val.str, e->len);
    ow->row.values_len += e->len;
  }
  ow->next_row = ow->row.count ? row_ix : od->have ? od->row_ix : ZSV_OVERWRITE_NO_ROW;
  if (ow->next_row == ZSV_OVERWRITE_NO_ROW)
    parser->get_cell = zsv_get_cell_1;
}

// the loaded row's entry for col_ix, or NULL. Entries are sorted with distinct columns, so entry i has a column >= i:
// col_ix can only be at an index <= col_ix, and is at col_ix itself when every lower column has an entry
static inline const struct zsv_overwrite_entry *zsv_overwrite_find(const struct zsv_overwrite *ow, size_t col_ix) {
  const struct zsv_overwrite_entry *e = ow->row.entries;
  size_t lo = 0, hi = ow->row.count;
  if (col_ix < hi) {
    if (e[col_ix].col_ix == col_ix)
      return e + col_ix;
    hi = col_ix;
  }
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (e[mid].col_ix < col_ix)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < ow->row.count && e[lo].col_ix == col_ix ? e + lo : NULL;
}

static struct zsv_cell zsv_get_cell_with_overwrite(zsv_parser parser, size_t col_ix) {
  if (VERY_LIKELY(col_ix < parser->row.used)) {
    size_t row_ix = parser->data_row_count;
    struct zsv_overwrite *ow = &parser->overwrite;
    if (VERY_LIKELY(ow->next_row > row_ix))
      return parser->row.cells[col_ix];
    if (ow->row.row_ix != row_ix)
      zsv_overwrite_load(parser, row_ix);
    const struct zsv_overwrite_entry *e = zsv_overwrite_find(ow, col_ix);
    if (!e)
      return parser->row.cells[col_ix];

    static unsigned char empty[1];
    // a value from the overwrite source: writers check whether to quote it
    struct zsv_cell c = {ow->row.values ? ow->row.values + e->offset : empty, e->len,
                         (char)(e->quoted | ZSV_PARSER_QUOTE_NEEDED), 1};
    return c;
  }
  struct zsv_cell c = {0, 0, 0, 0};
  return c;
}
#endif

static int zsv_scanner_init(struct zsv_scanner *scanner, struct zsv_opts *opts) {
  size_t need_buff_size = 0;
  scanner->errprintf = opts->errprintf ? opts->errprintf : zsv_generic_fprintf;
  scanner->errf = opts->errf ? opts->errf : stderr;
  scanner->errclose = opts->errclose;
  // via signed char: the sentinel is negative and plain char is unsigned on
  // some targets (e.g. gcc/ARM Linux), where a bare == -2 never matches
  if ((signed char)opts->malformed_utf8_replace == ZSV_MALFORMED_UTF8_DO_NOT_REPLACE)
    opts->malformed_utf8_replace = 0;
  if (opts->buff) { // the caller's allocation: it cannot be enlarged, so max_row_size does not apply
    if (opts->buffsize < ZSV_MIN_SCANNER_BUFFSIZE) {
      scanner->errprintf(scanner->errf, "Caller-supplied buffer size %zu is less than the minimum %u\n", opts->buffsize,
                         (unsigned)ZSV_MIN_SCANNER_BUFFSIZE);
      return 1;
    }
  } else if (opts->buffsize / 2 < opts->max_row_size) { // buffsize < 2 * max_row_size, without overflow
    size_t row = opts->max_row_size;
    need_buff_size = row + row < row ? SIZE_MAX : row + row; // SIZE_MAX (malloc fails) if size_t is 32-bit
  }
  opts->delimiter = opts->delimiter ? opts->delimiter : ',';
  if (opts->delimiter == '\n' || opts->delimiter == '\r' || opts->delimiter == '"') {
    scanner->errprintf(scanner->errf, "warning: ignoring illegal delimiter\n");
    opts->delimiter = ',';
  }

  if (opts->insert_header_row)
    scanner->insert_string = opts->insert_header_row;

  if (need_buff_size < ZSV_MIN_SCANNER_BUFFSIZE)
    need_buff_size = ZSV_MIN_SCANNER_BUFFSIZE;
  if (opts->buffsize < need_buff_size) {
    if (opts->buffsize > 0) {
      if (need_buff_size == ZSV_MIN_SCANNER_BUFFSIZE)
        scanner->errprintf(scanner->errf, "Increasing --buff-size to minimum %zu\n", need_buff_size);
      else
        scanner->errprintf(scanner->errf, "Increasing --buff-size to %zu to accommodate max-row-size of %u\n",
                           need_buff_size, opts->max_row_size);
    }
    opts->buffsize = need_buff_size;
  }
  if (opts->buffsize == 0)
    opts->buffsize = ZSV_DEFAULT_SCANNER_BUFFSIZE;
  else if (opts->buffsize < ZSV_MIN_SCANNER_BUFFSIZE)
    opts->buffsize = ZSV_MIN_SCANNER_BUFFSIZE;

  if (opts->scan_engine == ZSV_MODE_COMPAT)
    scanner->mode = ZSV_MODE_DELIM; /* force compat/standard engine */
  else if (opts->scan_engine)
    scanner->mode = opts->scan_engine;
#if defined(ZSV_FAST_PARSER_AVAILABLE) && defined(ZSV_DEFAULT_PARSER_FAST)
  else
    scanner->mode = ZSV_MODE_DELIM_FAST;
#endif

  scanner->in = opts->stream;
  if (!opts->read) {
    scanner->read = (zsv_generic_read)fread;
    if (!opts->stream)
      scanner->in = stdin;
  } else {
    scanner->read = opts->read;
    scanner->in = opts->stream;
  }
  scanner->buff.buff = opts->buff;
  scanner->buff.size = opts->buffsize;

  if (opts->buffsize && !opts->buff) {
    scanner->buff.buff = malloc(opts->buffsize);
    scanner->free_buff = 1;
  }

#ifdef ZSV_EXTRAS
  if (opts->max_rows)
    scanner->progress.max_rows = opts->max_rows;
#endif
  if (scanner->buff.buff) {
    scanner->opts = *opts;
    scanner->opts_orig = *opts;
    if (!scanner->opts.max_columns)
      scanner->opts.max_columns = 1024;
    scanner->get_cell = zsv_get_cell_1; // header phases: overflow_row_handler can read a cut row's cells
    if (!(scanner->row.allocated = scanner->opts.max_columns) ||
        !(scanner->row.cells = calloc(scanner->row.allocated, sizeof(*scanner->row.cells))))
      return 1;
#ifdef ZSV_EXTRAS
    // initialize overwrites before set_callbacks(), which installs the data phase's get_cell when no header
    // phase applies (keep_empty_header_rows, fixed mode)
    scanner->overwrite.next_row = scanner->overwrite.row.row_ix = ZSV_OVERWRITE_NO_ROW;
    if (scanner->opts.overwrite.open && !scanner->opts.overwrite.cancel) {
      if (scanner->opts.overwrite.open(scanner->opts.overwrite.ctx) != zsv_status_ok)
        return 1;
      scanner->overwrite.odata.have = 1;
      scanner->overwrite.next = scanner->opts.overwrite.next;
      scanner->overwrite.close = scanner->opts.overwrite.close;
      scanner->overwrite.ctx = scanner->opts.overwrite.ctx;
      // load the first overwrite
      scanner->overwrite.next(scanner->overwrite.ctx, &scanner->overwrite.odata);
      if (scanner->overwrite.odata.have)
        scanner->overwrite.next_row = scanner->overwrite.odata.row_ix;
    }
#endif
    set_callbacks(scanner, 1);
    return 0;
  }
  return 1;
}
