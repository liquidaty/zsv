/*
 * Selecting several cells: the select-up, -down, -left and -right procedures move the cursor and
 * extend a rectangle of cells from where it was, and the footer shows the rectangle's statistics.
 *
 * A selection lives as long as select keys follow one another. Any other key ends it by being
 * the latest key, so nothing has to clear it, and no key can change the data while it is up.
 */

static char zsvsheet_selection_is_live(const struct zsvsheet_sheet_context *state) {
  return state->selection.keypress && state->selection.keypress == state->keypress_count;
}

// Whether a selection was up when the key now being handled was pressed
static char zsvsheet_selection_was_live(const struct zsvsheet_sheet_context *state) {
  return state->selection.keypress && state->selection.keypress + 1 == state->keypress_count;
}

// Cells of a buffer: raw rows (0 = header) and screen columns, both ends included
struct zsvsheet_cell_range {
  size_t first_row, last_row;
  size_t first_col, last_col; // empty when first_col > last_col
};

static char zsvsheet_cell_range_has(const struct zsvsheet_cell_range *r, size_t row, size_t col) {
  return row >= r->first_row && row <= r->last_row && col >= r->first_col && col <= r->last_col;
}

// The cursor's cell: raw row and screen column
static struct zsvsheet_rowcol zsvsheet_cursor_cell(struct zsvsheet_ui_buffer *uib) {
  return (struct zsvsheet_rowcol){
    .row = zsvsheet_get_input_raw_row(&uib->input_offset, &uib->buff_offset, uib->cursor_row),
    .col = uib->buff_offset.col + uib->cursor_col,
  };
}

// The selected cells, from the anchor to the cursor, without the row-number column. Empty when
// there is no selection
static struct zsvsheet_cell_range zsvsheet_selection_range(const struct zsvsheet_sheet_context *state,
                                                           struct zsvsheet_ui_buffer *uib) {
  const struct zsvsheet_rowcol *anchor = &state->selection.anchor;
  const struct zsvsheet_rowcol cursor = zsvsheet_cursor_cell(uib);
  const size_t rownum_cols = zsvsheet_ui_buffer_rownum_cols(uib);
  if (!zsvsheet_selection_is_live(state))
    return (struct zsvsheet_cell_range){.first_col = 1};
  struct zsvsheet_cell_range r = {
    .first_row = cursor.row < anchor->row ? cursor.row : anchor->row,
    .last_row = cursor.row < anchor->row ? anchor->row : cursor.row,
    .first_col = cursor.col < anchor->col ? cursor.col : anchor->col,
    .last_col = cursor.col < anchor->col ? anchor->col : cursor.col,
  };
  if (r.first_col < rownum_cols)
    r.first_col = rownum_cols;
  return r;
}

// Move the cursor with move_cursor(di, dir), extending the selection, or starting one at the cursor
static zsvsheet_status zsvsheet_selection_extend(struct zsvsheet_sheet_context *state,
                                                 zsvsheet_status (*move_cursor)(struct zsvsheet_display_info *, bool),
                                                 bool dir) {
  struct zsvsheet_ui_buffer *uib = *state->display_info.ui_buffers.current;
  struct zsvsheet_selection *sel = &state->selection;
  if (!zsvsheet_selection_was_live(state))
    sel->anchor = zsvsheet_cursor_cell(uib);
  const zsvsheet_status stat = move_cursor(&state->display_info, dir);
  const struct zsvsheet_rowcol cursor = zsvsheet_cursor_cell(uib);
  const char one_cell = cursor.row == sel->anchor.row && cursor.col == sel->anchor.col;
  sel->keypress = one_cell ? 0 : state->keypress_count;
  return stat;
}

struct zsvsheet_selection_scan {
  struct zsvsheet_stats *stats;
  const struct zsvsheet_number_format *format;
  const struct zsvsheet_ui_buffer *uib;
  struct zsvsheet_cell_range range;
};

// Add the selected cells of one row of the screen buffer
static void zsvsheet_selection_add_buffer_row(const struct zsvsheet_selection_scan *scan, size_t buff_row) {
  for (size_t col = scan->range.first_col; col <= scan->range.last_col; col++) {
    const unsigned char *cell = zsvsheet_ui_buffer_col_hidden(scan->uib, col)
                                  ? NULL
                                  : zsvsheet_screen_buffer_cell_display(scan->uib->buffer, buff_row, col);
    if (cell)
      zsvsheet_stats_add(scan->stats, scan->format, cell, strlen((const char *)cell));
  }
}

// Add the selected cells of one row of the data file, with the edits pending on it (a read_data()
// row callback)
static void zsvsheet_selection_add_file_row(void *ctx, zsv_parser parser, size_t row) {
  const struct zsvsheet_selection_scan *scan = ctx;
  const struct zsvsheet_edits *e = &scan->uib->edits;
  const size_t col_offset = zsvsheet_ui_buffer_data_col_offset(scan->uib);
  const size_t cell_count = zsv_cell_count(parser);
  size_t edit = zsvsheet_edits_lower_bound(e, row, scan->range.first_col - col_offset);
  for (size_t col = scan->range.first_col; col <= scan->range.last_col; col++) {
    const size_t data_col = col - col_offset;
    struct zsv_cell c = data_col < cell_count ? zsv_get_cell(parser, data_col) : (struct zsv_cell){0};
    if (edit < e->count && e->items[edit].row == row && e->items[edit].col == data_col) {
      c.str = e->items[edit].value;
      c.len = e->items[edit].len;
      edit++;
    }
    if (!zsvsheet_ui_buffer_col_hidden(scan->uib, col))
      zsvsheet_stats_add(scan->stats, scan->format, c.str, c.len);
  }
}

// Compute the selection's statistics. Call once per select key, after any reload of the screen
// buffer. Rows come from the screen buffer if it holds them all, else from the data file
static void zsvsheet_selection_update_stats(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib) {
  struct zsvsheet_selection *sel = &state->selection;
  struct zsvsheet_selection_scan scan = {
    .stats = &sel->stats,
    .format = &state->number_format,
    .uib = uib,
    .range = zsvsheet_selection_range(state, uib),
  };
  size_t row = scan.range.first_row;
  memset(&sel->stats, 0, sizeof(sel->stats));
  if (scan.range.first_col > scan.range.last_col)
    return;
  if (!row) // the header is always row 0 of the screen buffer
    zsvsheet_selection_add_buffer_row(&scan, row++);
  if (row > scan.range.last_row)
    return;
  if (!zsvsheet_ui_buffer_has_file(uib) ||
      (row > uib->input_offset.row && scan.range.last_row < uib->input_offset.row + uib->buff_used_rows)) {
    for (; row <= scan.range.last_row; row++)
      zsvsheet_selection_add_buffer_row(&scan, row - uib->input_offset.row);
    return;
  }
  struct zsvsheet_opts opts = {
    .on_row = zsvsheet_selection_add_file_row,
    .on_row_ctx = &scan,
    .find_stop_rownum = scan.range.last_row,
  };
  if (read_data(&uib, NULL, row - 1, 0, state->display_info.header_span, &opts, state->custom_prop_handler)) {
    zsvsheet_ui_buffer_set_status(uib, "Unable to read the selected rows");
    sel->keypress = 0;
  }
}
