/*
 * Copyright (C) 2021 Tai Chi Minh Ralph Eastwood (self), Matt Wong (Guarnerix Inc dba Liquidaty)
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ZSV_MIN_SCANNER_BUFFSIZE
#define ZSV_MIN_SCANNER_BUFFSIZE 4096
#endif

#include "zsv.h"
#include <zsv/utils/compiler.h>
#ifdef ZSV_EXTRAS
#include <zsv/utils/arg.h>
#endif

static struct zsv_cell zsv_get_cell_1(zsv_parser parser, size_t ix);
static struct zsv_cell zsv_get_cell_with_overwrite(zsv_parser parser, size_t col_ix);
#include "zsv_internal.c"

#ifndef ZSV_VERSION
#define ZSV_VERSION "unknown"
#endif

ZSV_EXPORT
const char *zsv_lib_version(void) {
  return ZSV_VERSION;
}

#include "zsv_strencode.c"

/*
 * Whether the unterminated quoted cell at cell_start (pending bytes, leading quote included) holds a `""`
 * pair after its leading quote. Runs once, at end of input
 */
static char zsv_has_quote_pair(const struct zsv_scanner *scanner, size_t pending) {
  const unsigned char *s = scanner->buff.buff + scanner->cell_start;
  for (size_t i = 1; i + 1 < pending; i++)
    if (s[i] == '"' && s[i + 1] == '"')
      return 1;
  return 0;
}

/*
 * Report a row too long for the parse buffer. Returns zsv_status_overflow (and
 * aborts) if zsv_overflow_is_error(); otherwise warns, once per row, and returns zsv_status_ok
 */
ZSV_NOINLINE ZSV_COLD static enum zsv_status zsv_row_truncated(struct zsv_scanner *scanner) {
  if (zsv_overflow_is_error(scanner)) {
    scanner->errprintf(scanner->errf, "Error: row %zu truncated (exceeds buffer size %zu)\n", scanner->data_row_count,
                       scanner->buff.size);
    zsv_overflow_fail(scanner);
    return zsv_status_overflow;
  }
  if (!scanner->buffer_exceeded) // once per row: a row spanning several buffers is cut at each
    scanner->errprintf(scanner->errf, "Warning: row %zu truncated\n", scanner->data_row_count);
  return zsv_status_ok;
}

/**
 * When we parse a chunk, if it was not the first parse call, we might have a partial
 * row at the end of our buffer that must be moved. The reason we do this at the beginning
 * of a parse and not at the end of the prior parse is so that between chunks, the input
 * chunk remains available in a contiguous block of one or more rows
 */
// __attribute__((always_inline))
inline static enum zsv_status scanner_pre_parse(struct zsv_scanner *scanner, size_t *capacityp) {
  scanner->last = '\0';
  if (VERY_LIKELY(scanner->old_bytes_read)) {
    scanner->last = scanner->buff.buff[scanner->old_bytes_read - 1];
    if (scanner->row_start < scanner->old_bytes_read) {
      size_t len = scanner->old_bytes_read - scanner->row_start;
      memmove(scanner->buff.buff, scanner->buff.buff + scanner->row_start, len);
      scanner->partial_row_length = len;
    } else {
      scanner->cell_start = 0;
      scanner->row_start = 0;
      zsv_clear_cell(scanner);
    }
    scanner->cell_start -= scanner->row_start;
    for (size_t i2 = 0; i2 < scanner->row.used; i2++)
      scanner->row.cells[i2].str -= scanner->row_start;
    scanner->row_start = 0;
    scanner->old_bytes_read = 0;
  }

  scanner->cum_scanned_length += scanner->scanned_length - scanner->partial_row_length;

  size_t capacity = scanner->buff.size - scanner->partial_row_length;
  if (VERY_UNLIKELY(capacity == 0)) {
    // our row size was too small to fit a single row of data
    enum zsv_status stat = zsv_row_truncated(scanner);
    if (stat != zsv_status_ok)
      return stat;
    if (scanner->mode == ZSV_MODE_FIXED) {
      if (VERY_UNLIKELY(row_fx(scanner, scanner->buff.buff, 0, scanner->buff.size)))
        return zsv_status_cancelled;
      scanner->data_row_count--; // no row count here, as below: the row's rest counts at its row end
    } else {
      // no row count here: the cut row counts once, at its row end (zsv_throwaway_row() via row_dl())
      zsv_cut_cell(scanner);
      row_dl_handle(scanner);
      if (VERY_UNLIKELY(row_dl_done(scanner) != zsv_status_ok))
        return zsv_status_cancelled;
    }

    // throw away the next row end
    scanner->buffer_exceeded = 1;
    scanner->opts.row_handler = zsv_throwaway_row;
    scanner->opts.cell_handler = NULL; // its ctx is not the parser; zsv_throwaway_row() restores it
    scanner->opts.ctx = scanner;

    size_t cut = scanner->partial_row_length; // the cut row's bytes, dropped from the buffer
    scanner->partial_row_length = 0;
    scanner->cell_start = 0;
    capacity = scanner->buff.size;
    if (scanner->pull.now) { // zsv_pull_row() took the cut row: zsv_next_row() returns it before the next read
      scanner->pull.cum_adjust += cut; // its offsets stay those of the cut row until then
      return zsv_status_row;
    }
    scanner->cum_scanned_length += cut;
  }
  if (capacityp)
    *capacityp = capacity;
  return zsv_status_ok;
}

/**
 * apply --header-row option
 */
static enum zsv_status zsv_insert_string(struct zsv_scanner *scanner) {
  // to do: replace below with
  // return parse_bytes(scanner, bytes, len);
  size_t len = strlen(scanner->insert_string);
  size_t room = scanner->buff.size - scanner->partial_row_length; // >= 1: called before input fills the buffer
  // the row end below needs one byte
  if (len >= room) {
    if (scanner->opts.overflow_error) {
      enum zsv_status stat = zsv_row_truncated(scanner);
      if (stat != zsv_status_ok)
        return stat;
    }
    len = room - 1;
  }
  unsigned char *row_end = scanner->buff.buff + scanner->partial_row_length + len;
  memcpy(row_end - len, scanner->insert_string, len);
  *row_end = '\n';
  // zsv_scan() adds partial_row_length
  enum zsv_status stat = zsv_scan(scanner, scanner->buff.buff, len + 1);
  // the inserted row is not input: scanner_pre_parse() adds its bytes back (size_t wraps). Pull mode: a
  // pulled row may still be current, so the subtraction waits in pull.cum_adjust for zsv_next_row_more()
  if (scanner->mode == ZSV_MODE_DELIM_PULL)
    scanner->pull.cum_adjust -= len + 1;
  else
    scanner->cum_scanned_length -= len + 1;
  scanner->insert_string = NULL;
  if (VERY_UNLIKELY(stat == zsv_status_cancelled))
    stat = zsv_cancelled_status(scanner);
  return stat;
}

/*
 * Read the next chunk of input into the buffer after scanner_pre_parse() and parse it
 */
static enum zsv_status zsv_read_and_scan(struct zsv_scanner *scanner) {
  size_t capacity = scanner->buff.size - scanner->partial_row_length;
  size_t bytes_read;
  if (VERY_UNLIKELY(scanner->checked_bom == 0)) {
#ifdef ZSV_EXTRAS
    // initialize progress timer
    if (scanner->opts.progress.seconds_interval)
      scanner->progress.last_time = time(NULL);
#endif
    size_t bom_len = strlen(ZSV_BOM);
    scanner->checked_bom = 1;
    if ((bytes_read = scanner->read(scanner->buff.buff, 1, bom_len, scanner->in)) == bom_len &&
        !memcmp(scanner->buff.buff, ZSV_BOM, bom_len)) {
      // have bom. disregard what we just read
      bytes_read = scanner->read(scanner->buff.buff, 1, capacity, scanner->in);
      scanner->had_bom = 1;
    } else { // no BOM. keep the bytes we just read
      // bytes_read = bom_len + scanner->read(scanner->buff.buff + bom_len, 1, capacity - bom_len, scanner->in);
      if (bytes_read == bom_len) // maybe we only read < 3 bytes
        bytes_read += scanner->read(scanner->buff.buff + bom_len, 1, capacity - bom_len, scanner->in);
    }
  } else // already checked bom. read as usual
    bytes_read = scanner->read(scanner->buff.buff + scanner->partial_row_length, 1, capacity, scanner->in);
  scanner->started = 1;
  if (VERY_UNLIKELY(scanner->filter != NULL))
    bytes_read = scanner->filter(scanner->filter_ctx, scanner->buff.buff + scanner->partial_row_length, bytes_read);
  if (VERY_LIKELY(bytes_read)) {
    enum zsv_status stat = zsv_scan(scanner, scanner->buff.buff, bytes_read);
    if (VERY_UNLIKELY(stat == zsv_status_cancelled))
      stat = zsv_cancelled_status(scanner);
    return stat;
  }

  scanner->scanned_length = scanner->partial_row_length;
  return zsv_status_no_more_input;
}

/**
 * Read the next chunk of data from our input stream and parse it, calling our
 * custom handlers as each cell and row are parsed
 */
ZSV_EXPORT
enum zsv_status zsv_parse_more(struct zsv_scanner *scanner) {
  enum zsv_status stat;
  if (VERY_UNLIKELY(scanner->abort)) // e.g. zsv_abort() before the first call, or mid-row at a buffer end
    return zsv_cancelled_status(scanner);
  if (VERY_UNLIKELY(scanner->insert_string != NULL) && (stat = zsv_insert_string(scanner)) != zsv_status_ok)
    return stat; // e.g. overflow, or the inserted header was the last row allowed

  stat = scanner_pre_parse(scanner, NULL);
  if (stat != zsv_status_ok)
    return stat;
  return zsv_read_and_scan(scanner);
}

ZSV_EXPORT
enum zsv_status zsv_set_column_filter(zsv_parser parser, const unsigned int *col_indices, unsigned int count) {
  if (parser->needed_cols) {
    free(parser->needed_cols);
    parser->needed_cols = NULL;
    parser->needed_cols_count = 0;
  }
  if (!col_indices || !count)
    return zsv_status_ok;

  unsigned int max_col = parser->row.allocated;
  parser->needed_cols = calloc(max_col, 1);
  if (!parser->needed_cols)
    return zsv_status_memory;
  parser->needed_cols_count = max_col;
  for (unsigned int i = 0; i < count; i++) {
    if (col_indices[i] < max_col)
      parser->needed_cols[col_indices[i]] = 1;
  }
  return zsv_status_ok;
}

ZSV_EXPORT
void zsv_set_skip_cells(zsv_parser parser, int skip) {
  if (!skip)
    zsv_skip_cells_off(parser);
  else // after a skip-off in the same row handler, zsv_scan() resumes from the next row in skip mode
    parser->skip_cells = 1;
}

ZSV_EXPORT
void zsv_abort(zsv_parser parser) {
  char limit_reached = parser->abort; // with pull.stat done: max_rows ended the parse (push: max_rows_read)
  parser->abort = 1;
  parser->handoff = 0; // a handoff from the same row handler must not undo this
  // zsv_next_row() returns no further row after an abort. Between rows, before the first row or after the
  // last row of input, pull.stat carries the abort to the per-row path, which tests no abort flag. A scan in
  // progress sets pull.stat when it returns; zsv_next_row_more() handles an abort while pull.stat is ok
  // (after a returned cut row, or a scan that ended mid-row)
  if (parser->pull.stat == zsv_status_row || (parser->pull.stat == zsv_status_done && !limit_reached) ||
      !parser->pull.regs)
    parser->pull.stat = zsv_status_cancelled;
}

ZSV_EXPORT
char zsv_row_is_blank(zsv_parser parser) {
  return zsv_internal_row_is_blank(parser);
}

static void zsv_pull_row(void *ctx) {
  zsv_parser parser = ctx;
  parser->pull.now = 1;
  parser->pull.row_used = parser->row.used;
}

/*
 * zsv_next_row() after the pull scanner returned something other than a row:
 * read and parse more input, finish at end of input, map statuses
 */
ZSV_NOINLINE static enum zsv_status zsv_next_row_more(zsv_parser parser) {
  if (VERY_UNLIKELY(parser->pull.stat == zsv_status_ok && parser->abort)) { // zsv_abort() after a returned cut row
    parser->pull.now = 0;
    parser->pull.stat = zsv_status_cancelled;
  }
  if (VERY_UNLIKELY(parser->pull.stat == zsv_status_ok)) {
    parser->cum_scanned_length += parser->pull.cum_adjust; // deferred by zsv_insert_string(), scanner_pre_parse()
    parser->pull.cum_adjust = 0;
    if (VERY_UNLIKELY(parser->pull.now)) { // the cut row below was returned: read on, past scanner_pre_parse()
      parser->pull.now = 0;
      parser->row.used = 0;
      parser->pull.stat = zsv_read_and_scan(parser);
    }
    while (parser->pull.stat == zsv_status_ok)
      parser->pull.stat = zsv_parse_more(parser); // should return zsv_status_row or zsv_status_no_more_input
    if (VERY_LIKELY(parser->pull.stat == zsv_status_row)) {
      if (VERY_UNLIKELY(parser->pull.now)) { // a cut row from scanner_pre_parse(), which leaves pull.now set
        parser->row.used = parser->pull.row_used;
        parser->pull.stat = zsv_status_ok;
      }
      return zsv_status_row;
    }
  }

  switch (parser->pull.stat) {
  case zsv_status_no_more_input: {
    // overflow and cancelled stay; max_rows_read at the last row maps to done
    enum zsv_status stat = zsv_finish(parser);
    parser->pull.stat = stat == zsv_status_overflow || stat == zsv_status_cancelled ? stat : zsv_status_done;
    break;
  }
#ifdef ZSV_EXTRAS
  case zsv_status_max_rows_read:
    parser->pull.stat = zsv_status_done;
    break;
#endif
  case zsv_status_cancelled:
    parser->pull.stat = zsv_cancelled_status(parser);
    break;
  default:
    break;
  }
  if (parser->pull.now) { // zsv_pull_row() took a row before the parse stopped: return it, the status next
    parser->pull.now = 0;
    parser->row.used = parser->pull.row_used;
    return zsv_status_row;
  }
  return parser->pull.stat;
}

/**
 * For pull parsing, use zsv_next_row(). Not quite as fast as push parsing, but pretty close
 * @return zsv_status_row on success
 */
ZSV_EXPORT
enum zsv_status zsv_next_row(zsv_parser parser) {
  if (VERY_UNLIKELY(!parser->pull.regs)) {
    if (parser->started)
      return zsv_status_error; // error: already started a push parser
    if (!(parser->pull.regs = calloc(1, sizeof(*parser->pull.regs))))
      return zsv_status_memory;
    parser->mode = ZSV_MODE_DELIM_PULL;
    zsv_set_row_handler(parser, zsv_pull_row);
    zsv_set_context(parser, parser);
    if (parser->insert_string != NULL && parser->pull.stat == zsv_status_ok) // not after zsv_abort()
      parser->pull.stat = zsv_insert_string(parser);
    if (parser->pull.stat == zsv_status_row)
      return parser->pull.stat;
  }
  if (VERY_LIKELY(parser->pull.stat == zsv_status_row))
    parser->pull.stat = zsv_scan_delim_pull(parser, parser->pull.buff, parser->pull.bytes_read);
  if (VERY_LIKELY(parser->pull.stat == zsv_status_row))
    return zsv_status_row;
  return zsv_next_row_more(parser);
}

// to do: rename to zsv_column_count(). rename all other zsv_hand to just zsv_
ZSV_EXPORT
size_t zsv_cell_count(zsv_parser parser) {
  return parser->row.used;
}

ZSV_EXPORT
void zsv_set_row_handler(zsv_parser parser, void (*row_handler)(void *ctx)) {
  if (parser->opts.row_handler == parser->opts_orig.row_handler)
    parser->opts.row_handler = row_handler;
  parser->opts_orig.row_handler = row_handler;
}

ZSV_EXPORT
void zsv_set_context(zsv_parser parser, void *ctx) {
  if (parser->opts.ctx == parser->opts_orig.ctx)
    parser->opts.ctx = ctx;
  parser->opts_orig.ctx = ctx;
}

ZSV_EXPORT
void zsv_set_read(zsv_parser parser, size_t (*read_func)(void *restrict, size_t n, size_t size, void *restrict)) {
  parser->read = read_func;
}

ZSV_EXPORT
void zsv_set_input(zsv_parser parser, void *in) {
  parser->in = in;
}

ZSV_EXPORT
char zsv_quoted(zsv_parser parser) {
  return parser->quoted || parser->opts.no_quotes;
}

static struct zsv_cell zsv_get_cell_1(zsv_parser parser, size_t ix) {
  if (VERY_LIKELY(ix < parser->row.used))
    return parser->row.cells[ix];

  struct zsv_cell c = {0, 0, 0, 0};
  return c;
}

// to do: benchmark returning zsv_cell struct vs just a zsv_cell pointer
ZSV_EXPORT
struct zsv_cell zsv_get_cell(zsv_parser parser, size_t ix) {
  return parser->get_cell(parser, ix);
}

/**
 * `zsv_get_cell_len()` is not needed in most cases, but may be useful in
 * restrictive cases such as when calling from Javascript into wasm
 */
ZSV_EXPORT
size_t zsv_get_cell_len(zsv_parser parser, size_t ix) {
  if (ix < parser->row.used)
    return parser->row.cells[ix].len;
  return 0;
}

ZSV_EXPORT
enum zsv_row_overwrite zsv_row_overwrite_status(zsv_parser parser) {
#ifdef ZSV_EXTRAS
  struct zsv_overwrite *ow = &parser->overwrite;
  size_t row_ix = parser->data_row_count;
  // most rows: the next overwrite is in a later row, so this row's cells are all from the input
  if (VERY_LIKELY(ow->next_row > row_ix))
    return ow->next_row == ZSV_OVERWRITE_NO_ROW ? zsv_row_overwrite_none_left : zsv_row_overwrite_none;
  if (parser->get_cell != zsv_get_cell_with_overwrite) // overwrites are not applied in this phase (header rows)
    return zsv_row_overwrite_none;
  if (ow->row_buf.row_ix != row_ix)
    zsv_overwrite_load(parser, row_ix);
  if (ow->row_buf.mask || ow->row_buf.count)
    return zsv_row_overwrite_this_row;
  return ow->next_row == ZSV_OVERWRITE_NO_ROW ? zsv_row_overwrite_none_left : zsv_row_overwrite_none;
#else
  (void)parser;
  return zsv_row_overwrite_none_left;
#endif
}

ZSV_EXPORT
unsigned char *zsv_get_cell_str(zsv_parser parser, size_t ix) {
  struct zsv_cell c = zsv_get_cell_1(parser, ix);
  return c.len ? c.str : NULL;
}

ZSV_EXPORT enum zsv_status zsv_set_fixed_offsets(zsv_parser parser, size_t count, size_t *offsets) {
  if (!count) {
    parser->errprintf(parser->errf, "Fixed offset count must be greater than zero\n");
    return zsv_status_invalid_option;
  }
  if (!offsets) {
    parser->errprintf(parser->errf, "zsv_set_fixed_offsets: invalid NULL offsets argument\n");
    return zsv_status_invalid_option;
  }
  if (offsets[0] == 0)
    parser->errprintf(parser->errf, "Warning: first cell width is zero\n");
  for (size_t i = 1; i < count; i++) {
    if (offsets[i - 1] > offsets[i]) {
      parser->errprintf(parser->errf, "Invalid offset %zu may not exceed prior offset %zu\n", offsets[i],
                        offsets[i - 1]);
      return zsv_status_invalid_option;
    } else if (offsets[i - 1] == offsets[i])
      parser->errprintf(parser->errf, "Warning: offset %zu repeated, will always yield empty cell\n", offsets[i - 1]);
  }

  if (count > parser->row.allocated) {
    parser->errprintf(parser->errf, "Fixed offset count %zu exceeds max columns %zu\n", count, parser->row.allocated);
    return zsv_status_invalid_option;
  }
  if (offsets[count - 1] > parser->buff.size) {
    parser->errprintf(parser->errf, "Offset %zu exceeds total buffer size %zu\n", offsets[count - 1],
                      parser->buff.size);
    return zsv_status_invalid_option;
  }
  if (parser->cum_scanned_length) {
    parser->errprintf(parser->errf, "Scanner mode cannot be changed after parsing has begun\n");
    return zsv_status_invalid_option;
  }

  free(parser->fixed.offsets);
  parser->fixed.offsets = calloc(count, sizeof(*parser->fixed.offsets));
  if (parser->fixed.offsets == NULL) {
    parser->errprintf(parser->errf, "Out of memory!\n");
    return zsv_status_memory;
  }
  parser->fixed.count = count;
  for (unsigned i = 0; i < count; i++)
    parser->fixed.offsets[i] = offsets[i];

  parser->mode = ZSV_MODE_FIXED;
  parser->checked_bom = 1;

  set_callbacks(parser, 1);

  return zsv_status_ok;
}

ZSV_EXPORT
int zsv_peek(zsv_parser z) {
  if (z->scanned_length + 1 < z->buff.size)
    return z->buff.buff[z->scanned_length + 1];
  return -1;
}

/**
 * Create a zsv parser
 * @param opts
 * @returns parser handle
 */
ZSV_EXPORT
zsv_parser zsv_new(struct zsv_opts *opts) {
  struct zsv_opts tmp;
  if (!opts) {
    opts = &tmp;
    memset(opts, 0, sizeof(*opts));
  }

  if (!opts->max_row_size)
    opts->max_row_size = ZSV_ROW_MAX_SIZE_DEFAULT;
  if (!opts->max_columns)
    opts->max_columns = ZSV_MAX_COLS_DEFAULT;
  if (opts->delimiter == '\n' || opts->delimiter == '\r' || opts->delimiter == '"') {
    int (*errprintf)(void *, const char *fmt, ...) = opts->errprintf ? opts->errprintf : zsv_generic_fprintf;
    errprintf(opts->errf ? opts->errf : stderr, "Invalid delimiter\n");
    return NULL;
  }
  struct zsv_scanner *scanner = calloc(1, sizeof(*scanner));
  if (scanner) {
    if (zsv_scanner_init(scanner, opts)) {
      zsv_delete(scanner);
      scanner = NULL;
    }
  }
  return scanner;
}

/*
 * Fixed-width mode at end of input: the row after the last row end, if any (it holds no CR or LF: the scan ended a
 * row at each). zsv_parse_bytes() leaves it at [row_start, old_bytes_read); scanner_pre_parse(), at a read that found
 * no more input, moved it to [0, partial_row_length)
 */
static enum zsv_status zsv_finish_fixed(struct zsv_scanner *scanner) {
  size_t row_end = scanner->old_bytes_read ? scanner->old_bytes_read : scanner->partial_row_length;
  if (row_end > scanner->row_start && row_fx_counted(scanner, scanner->buff.buff, scanner->row_start, row_end)) {
    enum zsv_status stat = zsv_fixed_stop_status(scanner);
    return stat == zsv_status_cancelled ? zsv_cancelled_status(scanner) : stat;
  }
  return zsv_status_ok;
}

ZSV_EXPORT
enum zsv_status zsv_finish(struct zsv_scanner *scanner) {
  enum zsv_status stat = zsv_status_ok;
  if (!scanner)
    return zsv_status_error;
  size_t cell_end = scanner->scanned_length; // the last cell's end; the EOF fix-up below may move it
  if (!scanner->abort && scanner->mode != ZSV_MODE_FIXED) {
    /* EOF fix-up: if we ran out of input while still inside an unclosed
     * quoted cell, virtually close it so cell_dl sees a consistent state.
     * `pending` is the cell length signaled by whichever counter is set:
     * partial_row_length (multi-chunk parses carrying data forward) or
     * scanned_length (single-chunk parses where partial_row_length is 0).
     *
     * For a stray single `"` (pending < 2) the input is malformed; drop
     * the quoted flag so the byte is emitted as plain content.
     *
     * A pending quote is the closing quote at EOF: no following byte can
     * pair with it (see zsv_scan_delim.c's chunk-boundary resolution).
     * Handle this before the EMBEDDED case, which also matches such cells.
     *
     * Otherwise we synthesize a virtual closing quote and let cell_dl
     * strip the surrounding quotes via its easy fast-path. cell_dl's
     * easy path only adjusts pointer/length (no reads past the cell),
     * so the synthesized closing quote at offset `pending` is never
     * actually accessed.
     *
     * For the EMBEDDED case, however, cell_dl's `""`-collapse loop
     * reads up to s[n-1] — i.e. one byte past the original valid input
     * — which causes a heap-buffer-overflow on a tightly-sized scanner
     * buffer. To produce the same cell content the easy path would
     * produce when the over-read happened to land on a zero byte (no
     * spurious extra `""` match), we do the de-escape ourselves in
     * place, then have cell_dl run the easy fast-path on a synthetic
     * envelope sized to the de-escaped content. The cell's quoted flags
     * are preserved (CLOSED|NEEDED) so downstream writers re-quote on
     * output. */
    if (scanner->quoted & ZSV_PARSER_QUOTE_UNCLOSED) {
      size_t pending = scanner->partial_row_length > scanner->cell_start
                         ? scanner->partial_row_length - scanner->cell_start
                       : scanner->scanned_length > scanner->cell_start ? scanner->scanned_length - scanner->cell_start
                                                                       : 0;
      if (pending > 0) {
        if (pending < 2) {
          scanner->quoted = 0;
        } else if (scanner->quoted & ZSV_PARSER_QUOTE_PENDING) {
          /* EOF resolves the pending quote as the closing quote. */
          scanner->quoted =
            (scanner->quoted & ~(ZSV_PARSER_QUOTE_UNCLOSED | ZSV_PARSER_QUOTE_PENDING)) | ZSV_PARSER_QUOTE_CLOSED;
          scanner->quote_close_position = pending - 1;
          cell_end = scanner->cell_start + pending;
        } else if ((scanner->quoted & ZSV_PARSER_QUOTE_EMBEDDED) ||
                   (scanner->mode == ZSV_MODE_DELIM_FAST && zsv_has_quote_pair(scanner, pending))) {
          /* for an unfinished cell the fast engine sets only UNCLOSED: look for a `""` pair itself */
          /* In-place de-escape of `""` pairs in the cell interior
           * (everything after the leading `"`). After this, cell_dl's
           * easy fast-path sees a `"<de-escaped>"`-shaped envelope of
           * length 2+out and strips both surrounding quotes via
           * `s++; n -= 2`, yielding a cell view of exactly <de-escaped>
           * bytes. The synthetic trailing `"` is never read. */
          unsigned char *inner = scanner->buff.buff + scanner->cell_start + 1;
          size_t inner_len = pending - 1;
          size_t out = 0;
          for (size_t i = 0; i < inner_len; i++) {
            inner[out++] = inner[i];
            if (i + 1 < inner_len && inner[i] == '"' && inner[i + 1] == '"')
              i++;
          }
          cell_end = scanner->cell_start + 2 + out;
          scanner->quote_close_position = 1 + out;
          /* Drop EMBEDDED so cell_dl picks the easy path; keep CLOSED
           * and NEEDED so writers see the cell as needing re-quoting. */
          scanner->quoted = (scanner->quoted | ZSV_PARSER_QUOTE_CLOSED | ZSV_PARSER_QUOTE_NEEDED) &
                            ~(ZSV_PARSER_QUOTE_UNCLOSED | ZSV_PARSER_QUOTE_PENDING | ZSV_PARSER_QUOTE_EMBEDDED);
        } else {
          int quote = '"';
          scanner->quoted |= ZSV_PARSER_QUOTE_CLOSED;
          scanner->quoted &= ~ZSV_PARSER_QUOTE_UNCLOSED;
          scanner->quote_close_position = pending;
          if (scanner->buff.buff[scanner->cell_start + pending - 1] != quote)
            cell_end++;
        }
      }
    }
    if (scanner->quoted != 0 && scanner->quote_close_position + 1 > 1 && // not 0 or ZSV_QCP_UNQUOTED
        scanner->cell_start + scanner->quote_close_position >= scanner->buff.size) {
      // the below does not work if !scanner->free_buff
      // use scanner_pre_parse() instead to shift the row over
      // then append '"' to the end
      size_t new_end = scanner->buff.size - scanner->row_start;
      if (new_end >= scanner->buff.size) {
        // row_start == 0: buffer entirely full, nothing to shift; truncate in place
        if ((stat = zsv_row_truncated(scanner)) != zsv_status_ok)
          goto finish;
        new_end = scanner->buff.size - 1;
      } else {
        size_t shift = scanner->row_start;
        stat = scanner_pre_parse(scanner, NULL);
        if (stat != zsv_status_ok)
          return stat;
        scanner->scanned_length -= shift; // the row moved to the buffer start
      }
      // qcp is relative to cell_start; cell_end (here at or past new_end+1, also when the row moved) must not
      // exceed new_end+1 so that cell_dl's easy path (qcp+1 == n) is taken and no read past buffer
      if (cell_end > new_end + 1)
        cell_end = new_end + 1;
      scanner->quote_close_position = new_end - scanner->cell_start;
      scanner->buff.buff[new_end] = '"';
      /*
      size_t new_size = scanner->cell_start + scanner->quote_close_position + 1;

      void *mem = realloc(scanner->buff.buff, new_size);
      if (!mem)
        return zsv_status_memory;
      scanner->buff.buff = mem;
      scanner->buff.size = new_size;
      */
    }
  }

finish:
  if (!scanner->finished) {
    scanner->finished = 1;
    if (!scanner->abort && scanner->mode == ZSV_MODE_FIXED)
      stat = zsv_finish_fixed(scanner);
    else if (!scanner->abort) {
      // at cell_start: an empty last cell after a delimiter (a stored cell), or nothing after a row end
      if (cell_end > scanner->cell_start || (cell_end == scanner->cell_start && scanner->row.used)) {
#ifdef ZSV_FAST_PARSER_AVAILABLE
        // detects a closed quoted cell the fast engine scanned: it starts with a quote and has no quote flags
        // (compat flags every cell that starts with a quote). Store it raw, as the fast loop stores its cells:
        // cell_dl() would flag a comma in it for quoting, and zsv_cell_is_raw_quoted() needs quoted 0
        if (scanner->mode == ZSV_MODE_DELIM_FAST && !scanner->quoted && !scanner->buffer_exceeded &&
            cell_end > scanner->cell_start && scanner->buff.buff[scanner->cell_start] == '"')
          fast_store_cell_slow(scanner, scanner->buff.buff + scanner->cell_start, cell_end - scanner->cell_start);
        else
#endif
          cell_dl(scanner, scanner->buff.buff + scanner->cell_start, cell_end - scanner->cell_start);
      }
      // the fast engine's SIMD path leaves have_cell set after a block that ends a row: also require a
      // stored cell. buffer_exceeded: a cut row whose rest ended at a buffer end, where it was cut again:
      // its row end
      if ((scanner->have_cell && (scanner->row.used || scanner->row.overflow)) || scanner->buffer_exceeded) {
        enum zsv_status row_stat = row_dl(scanner); // cancelled, or max_rows_read as from zsv_parse_more()
        if (row_stat != zsv_status_ok)
          stat = row_stat == zsv_status_cancelled ? zsv_cancelled_status(scanner) : row_stat;
      }
    } else if (stat == zsv_status_ok) // aborted before this call
      stat = zsv_cancelled_status(scanner);
#ifdef ZSV_EXTRAS
    if (scanner->opts.completed.callback)
      scanner->opts.completed.callback(scanner->opts.completed.ctx, stat);
#endif
  }
  return stat;
}

ZSV_EXPORT
enum zsv_status zsv_delete(zsv_parser parser) {
  if (parser) {
    if (parser->free_buff && parser->buff.buff)
      free(parser->buff.buff);

    free(parser->row.cells);
    free(parser->fixed.offsets);
    free(parser->needed_cols);
    collate_header_destroy(&parser->collate_header);
    free(parser->pull.regs);

#ifdef ZSV_EXTRAS
    if (parser->overwrite.close) {
      parser->overwrite.close(parser->overwrite.ctx);
      parser->overwrite.ctx = NULL;
    }
    free(parser->overwrite.row_buf.entries);
    free(parser->overwrite.row_buf.values);
#endif

    if (parser->errclose)
      parser->errclose(parser->errf);
    free(parser);
  }
  return zsv_status_ok;
}

ZSV_EXPORT
const unsigned char *zsv_parse_status_desc(enum zsv_status status) {
  switch (status) {
  case zsv_status_ok:
    return (unsigned char *)"OK";
  case zsv_status_cancelled:
    return (unsigned char *)"User cancelled";
  case zsv_status_no_more_input:
    return (unsigned char *)"No more input";
  case zsv_status_invalid_option:
    return (unsigned char *)"Invalid option";
  case zsv_status_memory:
    return (unsigned char *)"Out of memory";
  case zsv_status_done:
    return (unsigned char *)"No more rows to pull";
  case zsv_status_row:
    return (unsigned char *)"Row successfully pulled";
  case zsv_status_error:
    return (unsigned char *)"Unexpected error";
  case zsv_status_nonstandard_csv:
    return (unsigned char *)"Non-standard CSV detected by fast SIMD engine";
  case zsv_status_overflow:
    return (unsigned char *)"Row exceeds the maximum column count or row size";
#ifdef ZSV_EXTRAS
  case zsv_status_max_rows_read:
    return (unsigned char *)"Maximum specified rows have been parsed";
#endif
  }
  return (unsigned char *)"Unknown";
}

ZSV_EXPORT
size_t zsv_scanned_length(zsv_parser parser) {
  return parser->scanned_length;
}

ZSV_EXPORT
size_t zsv_cum_scanned_length(zsv_parser parser) {
  return parser->cum_scanned_length + parser->scanned_length + (parser->had_bom ? strlen(ZSV_BOM) : 0);
}

ZSV_EXPORT
size_t zsv_row_length_raw_bytes(zsv_parser parser) {
  return parser->scanned_length - parser->row_start;
}

/**
 * @param parser parser handle
 * @param buff   the input buffer. Note: this buffer may not overlap with
 *               the parser buffer!
 * @param len    length of the input to parse
 */
enum zsv_status zsv_parse_bytes(struct zsv_scanner *scanner, const unsigned char *bytes, size_t len) {
  if (VERY_UNLIKELY(scanner->abort || scanner->finished))
    // e.g. after a cancel or the max-rows limit
    return zsv_cancelled_status(scanner);
  enum zsv_status stat;
  if (VERY_UNLIKELY(scanner->insert_string != NULL) && (stat = zsv_insert_string(scanner)) != zsv_status_ok)
    return stat; // as in zsv_parse_more()
  stat = zsv_status_ok;
  const unsigned char *cursor = bytes;
  while (len && stat == zsv_status_ok) {
    if (VERY_UNLIKELY(scanner->abort)) { // a cell or malformed-UTF-8 handler abort mid-row, at a chunk end
      stat = zsv_status_cancelled;
      break;
    }
    size_t capacity;
    if ((stat = scanner_pre_parse(scanner, &capacity)) != zsv_status_ok)
      break;
    size_t this_chunk_size = len > capacity ? capacity : len;
    memcpy(scanner->buff.buff + scanner->partial_row_length, cursor, this_chunk_size);
    cursor += this_chunk_size;
    len -= this_chunk_size;
    if (scanner->filter)
      this_chunk_size =
        scanner->filter(scanner->filter_ctx, scanner->buff.buff + scanner->partial_row_length, this_chunk_size);
    if (this_chunk_size)
      stat = zsv_scan(scanner, scanner->buff.buff, this_chunk_size);
  }
  if (VERY_UNLIKELY(stat == zsv_status_cancelled))
    stat = zsv_cancelled_status(scanner);
  return stat;
}
