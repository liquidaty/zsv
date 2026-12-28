/* Undo and redo of cell edits and of row and column inserts and deletes: u and <ctrl>r, <ctrl>z and
 * <ctrl>y in edit mode, <ctrl>o u and <ctrl>o <ctrl>r in either (see zsvsheet_struct_key()), or
 * :undo and :redo */

// Set the step's cell to the value on its other side. Returns NULL if done, else why not
static const char *zsvsheet_undo_cell(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib,
                                      const struct zsvsheet_undo_step *step, char undo, const char **note) {
  struct zsvsheet_display_info *di = &state->display_info;
  const unsigned char *value = undo ? step->old_value : step->new_value;
  const size_t len = undo ? step->old_len : step->new_len;
  const size_t screen_col = step->col + zsvsheet_ui_buffer_data_col_offset(uib);
  const char has_file = zsvsheet_ui_buffer_has_file(uib);
  if (has_file) {
    if (undo && step->fresh_data_id == uib->data_id)
      zsvsheet_edits_remove(&uib->edits, step->row, step->col); // the file holds the value
    else if (zsvsheet_edits_set(&uib->edits, step->row, step->col, value, len))
      return "Out of memory";
  }
  if (!has_file || !step->row) { // the header, which a reload leaves in place, or a buffer held whole
    if (zsvsheet_screen_buffer_write_cell_w_len(uib->buffer, step->row, screen_col, value, len) !=
        zsvsheet_priv_status_ok) {
      if (!has_file)
        return "Out of memory";
      *note = "out of memory: the value is not shown";
    }
  } else
    di->update_buffer = 1;

  zsvsheet_move_to_raw_row(di, uib, step->row);
  if (zsvsheet_ui_buffer_col_hidden(uib, screen_col))
    *note = "in a hidden column";
  zsvsheet_move_hor_to(di, screen_col);
  if (state->compare.active)
    zsvsheet_apply_compare_attrs(uib, &state->compare);
  return NULL;
}

// Exchange uib's state with the one on the other side of the step's insert or delete. Returns NULL
// if done, else why not, which may be in err
static const char *zsvsheet_undo_struct_op(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib,
                                           struct zsvsheet_undo_step *step, char undo, const char **note, char *err,
                                           size_t errsz) {
  struct zsvsheet_struct_op op = step->op;
  if (undo)
    op.kind = op.kind == zsvsheet_struct_op_insert ? zsvsheet_struct_op_delete : zsvsheet_struct_op_insert;
  if (op.axis == zsvsheet_struct_axis_col && state->compare.active) // it holds column positions
    return "columns cannot change while :compare is on";

  // read the other file's header first, so a failure leaves uib as it was
  struct zsvsheet_data_reader reader;
  const char *failed = NULL;
  if (zsvsheet_data_reader_open(&reader, uib, step->state->data_filename, &step->state->zsv_opts, err, errsz))
    failed = err;
  else if (zsv_next_row(reader.parser) != zsv_status_row)
    failed = "unable to read the data";
  else {
    zsvsheet_ui_buffer_swap_state(uib, step->state);
    if (zsvsheet_ui_buffer_show_header(uib, reader.parser) != zsvsheet_priv_status_ok)
      *note = "out of memory: the header is not fully shown";
    const char *op_note = zsvsheet_struct_op_show(state, uib, &op);
    if (op_note)
      *note = op_note;
  }
  zsvsheet_data_reader_close(&reader);
  return failed;
}

static const char *zsvsheet_undo_step_name(const struct zsvsheet_undo_step *step) {
  if (!step->state)
    return "cell edit";
  const char insert = step->op.kind == zsvsheet_struct_op_insert;
  if (step->op.axis == zsvsheet_struct_axis_row)
    return insert ? "row insert" : "row delete";
  return insert ? "column insert" : "column delete";
}

static zsvsheet_status zsvsheet_undo_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_ui_buffer *uib = *state->display_info.ui_buffers.current;
  struct zsvsheet_undo *u = &uib->undo;
  const char undo = ctx->proc_id == zsvsheet_builtin_proc_undo;
  if (ctx->num_params) {
    zsvsheet_ui_buffer_set_statusf(uib, "Usage: :%s", undo ? "undo" : "redo");
    return zsvsheet_status_ok;
  }
  if (undo ? !u->pos : u->pos == u->count) {
    zsvsheet_ui_buffer_set_status(uib, undo ? "Nothing to undo" : "Nothing to redo");
    return zsvsheet_status_ok;
  }

  struct zsvsheet_undo_step *step = &u->items[undo ? u->pos - 1 : u->pos];
  char err[256];
  const char *note = NULL;
  const char *failed = step->state ? zsvsheet_undo_struct_op(state, uib, step, undo, &note, err, sizeof(err))
                                   : zsvsheet_undo_cell(state, uib, step, undo, &note);
  if (failed) {
    zsvsheet_ui_buffer_set_statusf(uib, "Not %s: %s", undo ? "undone" : "redone", failed);
    return zsvsheet_status_ok;
  }
  u->pos = undo ? u->pos - 1 : u->pos + 1;
  const size_t more = undo ? u->pos : u->count - u->pos;
  char more_text[48] = "";
  if (more)
    snprintf(more_text, sizeof(more_text), "; %zu more", more);
  zsvsheet_ui_buffer_set_statusf(uib, "%s %s%s%s%s", undo ? "Undid" : "Redid", zsvsheet_undo_step_name(step),
                                 note ? " " : "", note ? note : "", more_text);
  return zsvsheet_status_ok;
}
