static inline char row_fx(struct zsv_scanner *scanner, unsigned char *buff, size_t row_start, size_t row_end) {
  size_t cell_start = row_start;
  size_t row_length = row_end - row_start;
  // cells and count in locals: a store through cells could alias scanner->row.used, which would make the compiler
  // reload them for every cell. size_t, as row.used is, avoids a widening per cell. A cell handler sees the cells
  // stored so far
  struct zsv_cell *cells = scanner->row.cells;
  size_t count = scanner->fixed.count;
  for (size_t i = 0; i < count; i++) {
    size_t cell_end = row_start + (scanner->fixed.offsets[i] > row_length ? row_length : scanner->fixed.offsets[i]);
    size_t cell_length = cell_end - cell_start;
    unsigned char *s = buff + cell_start;
    if (UNLIKELY(scanner->opts.cell_handler != NULL)) {
      scanner->row.used = i;
      scanner->opts.cell_handler(scanner->opts.ctx, s, cell_length);
      cells = scanner->row.cells;
    }
    struct zsv_cell c = {s, cell_length, 1, 0};
    cells[i] = c;

    cell_start = cell_end;
  }
  scanner->row.used = count;
  if (VERY_LIKELY(scanner->opts.row_handler != NULL))
    scanner->opts.row_handler(scanner->opts.ctx);
  scanner->row.used = 0;
  scanner->data_row_count++;
  return scanner->abort;
}

#ifdef ZSV_EXTRAS
/*
 * row_fx(), then the row count toward max_rows, as row_dl() does: every row, header phases included
 */
static char row_fx_counted(struct zsv_scanner *scanner, unsigned char *buff, size_t row_start, size_t row_end) {
  char abort = row_fx(scanner, buff, row_start, row_end);
  if (++scanner->progress.cum_row_count == scanner->progress.max_rows)
    scanner->abort = abort = 1;
  return abort;
}

/*
 * The status of a parse that row_fx_counted() stopped: zsv_status_max_rows_read at the max_rows limit (also after an
 * abort in that row, as row_dl() does), else that of the abort
 */
ZSV_NOINLINE ZSV_COLD static enum zsv_status zsv_fixed_stop_status(const struct zsv_scanner *scanner) {
  if (scanner->progress.max_rows && scanner->progress.cum_row_count == scanner->progress.max_rows)
    return zsv_status_max_rows_read;
  return zsv_cancelled_status(scanner);
}
#else // no max_rows
#define row_fx_counted row_fx
#define zsv_fixed_stop_status zsv_cancelled_status
#endif

/*
 * A row end at buff[i]: the row handler gets the row from row_start. Returns zsv_status_ok, or the status that stops
 * the parse. count_rows (a constant in each caller) selects row_fx_counted()
 */
static ZSV_ALWAYS_INLINE enum zsv_status fixed_row_end(struct zsv_scanner *scanner, unsigned char *buff, size_t i,
                                                       const char count_rows) {
  scanner->scanned_length = i;
  if (VERY_UNLIKELY(count_rows ? row_fx_counted(scanner, buff, scanner->row_start, i)
                               : row_fx(scanner, buff, scanner->row_start, i)))
    return count_rows ? zsv_fixed_stop_status(scanner) : zsv_status_cancelled;
  scanner->row_start = i + 1;
  return zsv_status_ok;
}

/*
 * The fixed-width scan loop. Without count_rows a row costs only row_fx()
 */
static ZSV_ALWAYS_INLINE enum zsv_status zsv_scan_fixed_rows(struct zsv_scanner *scanner, unsigned char *buff,
                                                             size_t bytes_read, const char count_rows) {
  bytes_read += scanner->partial_row_length;
  unsigned char c;
  size_t bytes_chunk_end = bytes_read >= sizeof(zsv_uc_vector) ? bytes_read - sizeof(zsv_uc_vector) + 1 : 0;

  scanner->partial_row_length = 0;

  // dl_v and qt_v are unused, we just leave them to reuse vec_delims()
  zsv_uc_vector dl_v;
  memset(&dl_v, 0, sizeof(zsv_uc_vector));
  zsv_uc_vector nl_v;
  memset(&nl_v, '\n', sizeof(zsv_uc_vector));
  zsv_uc_vector cr_v;
  memset(&cr_v, '\r', sizeof(zsv_uc_vector));
  zsv_uc_vector qt_v;
  memset(&qt_v, 0, sizeof(zsv_uc_vector));
  zsv_mask_t mask = 0;
  size_t mask_last_start = 0;

  scanner->buffer_end = bytes_read;
  for (size_t i = scanner->partial_row_length;; i++) {
    if (UNLIKELY(mask == 0)) {
      if (LIKELY(i < bytes_chunk_end))
        // skip token-free vectors; mask is relative to the vector where vec_delims stopped
        i += vec_delims(buff + i, bytes_read - i, &dl_v, &nl_v, &cr_v, &qt_v, &mask);
      if (mask == 0) // fewer than sizeof(zsv_uc_vector) bytes left: scan them bytewise
        for (size_t i2 = i; i2 < bytes_read; i2++)
          if (buff[i2] == '\n' || buff[i2] == '\r')
            mask |= (zsv_mask_t)1 << (i2 - i);
      if (UNLIKELY(mask == 0))
        break;
      mask_last_start = i;
    }

    size_t next_offset = NEXT_BIT(mask);
    i = mask_last_start + next_offset - 1;
    mask = clear_lowest_bit(mask);

    c = buff[i];
    if (LIKELY(c == '\n')) {
      if (scanner_last == '\r') { // ignore; we are outside a cell and last char was rowend
        scanner->row_start = i + 1;
      } else { // this is a row end
        enum zsv_status stat = fixed_row_end(scanner, buff, i, count_rows);
        if (VERY_UNLIKELY(stat != zsv_status_ok))
          return stat;
      }
    } else if (UNLIKELY(c == '\r')) {
      enum zsv_status stat = fixed_row_end(scanner, buff, i, count_rows);
      if (VERY_UNLIKELY(stat != zsv_status_ok))
        return stat;
    }
  }

  scanner->scanned_length = bytes_read; // as zsv_scan_delim(): scanner_pre_parse() counts input from it

  // save bytes_read-- we will need to shift any remaining partial row
  // before we read next from our input. however, we intentionally refrain
  // from doing this until the next parse_more() call, so that the entirety
  // of all rows parsed thus far are still available until that next call
  scanner->old_bytes_read = bytes_read;
  return zsv_status_ok;
}

#ifdef ZSV_EXTRAS
// a separate copy of the loop, so that the one without max_rows makes no per-row count test
ZSV_NOINLINE static enum zsv_status zsv_scan_fixed_counted(struct zsv_scanner *scanner, unsigned char *buff,
                                                           size_t bytes_read) {
  return zsv_scan_fixed_rows(scanner, buff, bytes_read, 1);
}
#endif

/*
 * A chunk that is shorter than the partial row before it: if it holds no row end, only extend the partial row, and
 * return 1. Scanning the partial row again for each such chunk would cost its length times the number of chunks
 */
ZSV_NOINLINE ZSV_COLD static char zsv_fixed_extend_partial_row(struct zsv_scanner *scanner, const unsigned char *buff,
                                                               size_t bytes_read) {
  const unsigned char *chunk = buff + scanner->partial_row_length;
  if (memchr(chunk, '\n', bytes_read) || memchr(chunk, '\r', bytes_read))
    return 0;
  scanner->old_bytes_read = scanner->scanned_length = scanner->buffer_end = scanner->partial_row_length + bytes_read;
  scanner->partial_row_length = 0;
  return 1;
}

// Not inlined: inside zsv_scan() its code changed the register allocation of the fast engine there, costing
// --parser fast about 0.8% more instructions
ZSV_NOINLINE static enum zsv_status zsv_scan_fixed(struct zsv_scanner *scanner, unsigned char *buff,
                                                   size_t bytes_read) {
#ifdef ZSV_EXTRAS
  if (VERY_UNLIKELY(scanner->progress.max_rows))
    return zsv_scan_fixed_counted(scanner, buff, bytes_read);
#endif
  return zsv_scan_fixed_rows(scanner, buff, bytes_read, 0);
}

/*
 * zsv_finish() in fixed-width mode. The row after the last row end, if any. It holds no CR or LF, because the scan
 * ends a row at each. zsv_parse_bytes() leaves it at [row_start, old_bytes_read); scanner_pre_parse(), at a read that
 * found no more input, moved it to [0, partial_row_length). With buffer_exceeded it is the rest of a cut row, which
 * ends here even when empty, as in zsv_finish()'s CSV path
 */
static enum zsv_status zsv_finish_fixed(struct zsv_scanner *scanner) {
  size_t row_end = scanner->old_bytes_read ? scanner->old_bytes_read : scanner->partial_row_length;
  if ((row_end > scanner->row_start || scanner->buffer_exceeded) &&
      row_fx_counted(scanner, scanner->buff.buff, scanner->row_start, row_end))
    return zsv_fixed_stop_status(scanner);
  return zsv_status_ok;
}
