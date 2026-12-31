#include <stdarg.h>
#include <sys/stat.h>
#include <zsv/utils/os.h>
#include <zsv/utils/prop.h>
#include <zsv/utils/writer.h>
#include "../utils/index.h"

#include "edits.h"

// Size of the edit prompt's buffer: a value may be one byte shorter
#define ZSVSHEET_EDIT_PROMPT_SIZE 4096

// Text of the edit prompt
#define ZSVSHEET_EDIT_PROMPT "Edit"

// In edit mode, the key that edits the cell's current value rather than replacing it
#define ZSVSHEET_KEY_EDIT_CURRENT KEY_F(2)

// Suffix zsv_mkstemp() replaces to name the temp file a save writes beside its target
#define ZSVSHEET_SAVE_TEMP_SUFFIX ".XXXXXX"

// Temp-file prefix for data files that hold committed edits (at most 3 chars on Windows)
#define ZSVSHEET_COMMIT_TEMP_PREFIX "zse"

// Writer hooks that index the rows as they are written, as transformation.c does
struct zsvsheet_export_index {
  struct zsv_index *ix;
  zsv_csv_writer writer;
  char failed;
};

static void zsvsheet_export_index_row(void *p) {
  struct zsvsheet_export_index *xi = p;
  if (zsv_index_add_row(xi->ix, zsv_writer_cum_bytes_written(xi->writer)) != zsv_index_status_ok)
    xi->failed = 1;
}

static void zsvsheet_export_index_end(void *p) {
  struct zsvsheet_export_index *xi = p;
  if (zsv_index_add_last_row(xi->ix, zsv_writer_cum_bytes_written(xi->writer)) != zsv_index_status_ok)
    xi->failed = 1;
  zsv_index_commit_rows(xi->ix);
}

// Parser warnings that mean cells were dropped (columns beyond max_columns, or a row
// longer than max_row_size); the parser reports these only as messages, so an export
// recognizes them by their format strings and stops rather than lose data
static const char *const zsvsheet_export_lossy_warnings[] = {"exceeds row max", "truncated"};

struct zsvsheet_export_warning {
  char warned;
  char msg[256];
};

static int zsvsheet_export_warn(void *ctx, const char *fmt, ...) {
  struct zsvsheet_export_warning *w = ctx;
  char lossy = 0;
  for (size_t i = 0; i < sizeof(zsvsheet_export_lossy_warnings) / sizeof(*zsvsheet_export_lossy_warnings); i++)
    lossy = lossy || strstr(fmt, zsvsheet_export_lossy_warnings[i]);
  if (lossy && !w->warned) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(w->msg, sizeof(w->msg), fmt, args);
    va_end(args);
    w->msg[strcspn(w->msg, "\r\n")] = '\0';
    w->warned = 1;
  }
  return 0;
}

// A parser that reads a buffer's data from its first row, the header
struct zsvsheet_data_reader {
  FILE *stream;
  zsv_parser parser;
  struct zsvsheet_export_warning warning;
};

// Open data_filename (NULL: uib's own file), read with opts. Returns 0, or -1 with the reason in
// err. Close r either way
static int zsvsheet_data_reader_open(struct zsvsheet_data_reader *r, struct zsvsheet_ui_buffer *uib,
                                     const char *data_filename, const struct zsv_opts *opts, char *err, size_t errsz) {
  memset(r, 0, sizeof(*r));
  const char *src = data_filename ? data_filename : uib->filename;
  struct zsv_opts o = *opts;
  if (!(o.stream = r->stream = zsv_fopen(src, "rb"))) {
    snprintf(err, errsz, "%s: %s", src, strerror(errno));
    return -1;
  }
  o.errprintf = zsvsheet_export_warn;
  o.errf = &r->warning;
  if (zsv_new_with_properties(&o, uib->custom_prop_handler, src, &r->parser) != zsv_status_ok) {
    snprintf(err, errsz, "unable to read %s", src);
    return -1;
  }
  return 0;
}

static void zsvsheet_data_reader_close(struct zsvsheet_data_reader *r) {
  zsv_delete(r->parser);
  if (r->stream)
    fclose(r->stream);
}

// Write an empty row of `cols` cells (at least one: a row needs a cell to be written)
static enum zsv_writer_status zsvsheet_export_blank_row(zsv_csv_writer w, size_t cols) {
  enum zsv_writer_status wstat = zsv_writer_status_ok;
  for (size_t i = 0; i < (cols ? cols : 1) && wstat == zsv_writer_status_ok; i++)
    wstat = zsv_writer_cell(w, i == 0, NULL, 0, 0);
  return wstat;
}

// Write the rows of the file-backed uib, with pending edits and op (if non-NULL) applied, to w
static int zsvsheet_export_file_rows(struct zsvsheet_ui_buffer *uib, zsv_csv_writer w, struct zsvsheet_struct_op *op,
                                     char *err, size_t errsz) {
  int rc = -1;
  const char *src = uib->data_filename ? uib->data_filename : uib->filename;
  struct zsvsheet_data_reader reader;
  if (zsvsheet_data_reader_open(&reader, uib, uib->data_filename, &uib->zsv_opts, err, errsz))
    goto out;
  const zsv_parser parser = reader.parser;
  const struct zsvsheet_export_warning *warning = &reader.warning;

  // the written file is read back with the same column limit, so no row may exceed it
  const size_t max_cols = zsvsheet_ui_buffer_max_cols(uib);
  const struct zsvsheet_struct_op *row_op = op && op->axis == zsvsheet_struct_axis_row ? op : NULL;
  const struct zsvsheet_struct_op *col_op = op && op->axis == zsvsheet_struct_axis_col ? op : NULL;
  // the row an inserted empty row goes before (SIZE_MAX: none), and the row a delete skips
  const size_t row_insert_at =
    row_op && row_op->kind == zsvsheet_struct_op_insert ? zsvsheet_struct_op_pos(row_op) : SIZE_MAX;
  const size_t row_delete_at = row_op && row_op->kind == zsvsheet_struct_op_delete ? row_op->at : SIZE_MAX;
  size_t header_cols = 0; // cells the header is written with: the width of an inserted row
  size_t widest = 0;      // cells in the widest row written
  size_t src_widest = 0;  // cells in the widest row read, pending edits included

  // rows arrive in order, so one pass over the sorted edits suffices
  const struct zsvsheet_edits *e = &uib->edits;
  size_t k = 0; // next edit to write
  char too_wide = 0;
  enum zsv_status zst = zsv_status_ok;
  enum zsv_writer_status wstat = zsv_writer_status_ok;
  size_t row = 0;
  for (;
       wstat == zsv_writer_status_ok && !warning->warned && !too_wide && (zst = zsv_next_row(parser)) == zsv_status_row;
       row++) {
    size_t n = zsv_cell_count(parser);
    size_t row_end = k; // edits [k, row_end) belong to this row
    while (row_end < e->count && e->items[row_end].row == row)
      row_end++;
    size_t cols = n ? n : 1; // a blank line is one empty cell
    if (row_end > k && e->items[row_end - 1].col >= cols)
      cols = e->items[row_end - 1].col + 1;
    src_widest = cols > src_widest ? cols : src_widest;
    if (row == row_insert_at) {
      const size_t insert_cols = row ? header_cols : cols;
      if ((wstat = zsvsheet_export_blank_row(w, insert_cols)) != zsv_writer_status_ok)
        break;
      widest = insert_cols > widest ? insert_cols : widest;
    }
    if (row == row_delete_at) {
      k = row_end; // the row's edits go with it
      continue;
    }

    // a column op changes only rows that have a cell at the cursor's column
    const char col_op_here = col_op && col_op->at < cols;
    const size_t col_insert_at =
      col_op_here && col_op->kind == zsvsheet_struct_op_insert ? zsvsheet_struct_op_pos(col_op) : SIZE_MAX;
    const size_t col_delete_at = col_op_here && col_op->kind == zsvsheet_struct_op_delete ? col_op->at : SIZE_MAX;
    const size_t out_cols = cols + (col_insert_at != SIZE_MAX) - (col_delete_at != SIZE_MAX);
    if (out_cols > max_cols) {
      too_wide = 1;
      break;
    }
    if (!out_cols) // its only cell was deleted
      wstat = zsvsheet_export_blank_row(w, 0);
    for (size_t j = 0, i = 0; j < out_cols && wstat == zsv_writer_status_ok; j++) { // j: written cell; i: source cell
      if (j == col_insert_at) {
        wstat = zsv_writer_cell(w, j == 0, NULL, 0, 0);
        continue;
      }
      if (i == col_delete_at)
        i++;
      while (k < row_end && e->items[k].col < i) // the edit of a deleted cell goes with it
        k++;
      if (k < row_end && e->items[k].col == i) {
        wstat = zsv_writer_cell(w, j == 0, e->items[k].value, e->items[k].len, 1);
        k++;
      } else {
        struct zsv_cell c = i < n ? zsv_get_cell(parser, i) : (struct zsv_cell){0};
        wstat = zsv_writer_cell(w, j == 0, c.str, c.len, c.quoted); // flags commas for any delimiter
      }
      i++;
    }
    k = row_end;                                         // an edit of a deleted last cell goes with it
    const size_t written_cols = out_cols ? out_cols : 1; // a blank line is one empty cell
    if (row == 0)
      header_cols = written_cols;
    widest = written_cols > widest ? written_cols : widest;
  }
  const char read_all = !warning->warned && !too_wide && wstat == zsv_writer_status_ok &&
                        (zst == zsv_status_done || zst == zsv_status_no_more_input);
  if (read_all && row == row_insert_at) { // after the last row
    wstat = zsvsheet_export_blank_row(w, header_cols);
    widest = header_cols > widest ? header_cols : widest;
  }

  if (warning->warned)
    snprintf(err, errsz, "%s", warning->msg);
  else if (too_wide)
    snprintf(err, errsz, "a row would have more than %zu columns (--max-column-count)", max_cols);
  else if (wstat != zsv_writer_status_ok)
    snprintf(err, errsz, "write failed");
  else if (!read_all)
    snprintf(err, errsz, "unable to read %s", src);
  // decided here, after every row, rather than from col_count, which before the first op counts
  // only the rows loaded so far
  // every row would be blank, or hold only its "Row #" (column 0, which only a save deletes)
  else if (col_op && col_op->kind == zsvsheet_struct_op_delete &&
           src_widest <= 1 + (size_t)(uib->has_row_num && col_op->at))
    snprintf(err, errsz, "the only column cannot be deleted");
  else if (k < e->count || (row_insert_at != SIZE_MAX && row_insert_at > row) ||
           (row_delete_at != SIZE_MAX && row_delete_at >= row)) // an edit or op names a row the file no longer has
    snprintf(err, errsz, "%s has fewer rows than when it was edited", src);
  else {
    rc = 0;
    if (op) {
      op->widest = widest;
      op->src_widest = src_widest;
      op->src_bytes = zsv_cum_scanned_length(parser);
    }
  }

out:
  zsvsheet_data_reader_close(&reader);
  return rc;
}

// Write the cells of uib's screen buffer, which holds the whole of a buffer without a file, to w
static int zsvsheet_export_screen_rows(struct zsvsheet_ui_buffer *uib, zsv_csv_writer w, char *err, size_t errsz) {
  enum zsv_writer_status wstat = zsv_writer_status_ok;
  size_t rows = uib->buff_used_rows, cols = uib->dimensions.col_count;
  for (size_t r = 0; r < rows && wstat == zsv_writer_status_ok; r++)
    for (size_t c = 0; c < cols && wstat == zsv_writer_status_ok; c++) {
      const unsigned char *cell = zsvsheet_screen_buffer_cell_display(uib->buffer, r, c);
      wstat =
        zsv_writer_cell(w, c == 0, cell ? cell : (const unsigned char *)"", cell ? strlen((const char *)cell) : 0, 1);
    }
  if (wstat == zsv_writer_status_ok)
    return 0;
  snprintf(err, errsz, "write failed");
  return -1;
}

// Write uib's contents as CSV to out: its file with pending edits and op (if non-NULL; its
// widest is set) applied, or, for a buffer without a file (which takes no op), its screen
// cells. If ix is non-NULL, index the rows written. Returns 0, or -1 with a message in err
static int zsvsheet_ui_buffer_export(struct zsvsheet_ui_buffer *uib, FILE *out, struct zsv_index *ix,
                                     struct zsvsheet_struct_op *op, char *err, size_t errsz) {
  assert(!op || zsvsheet_ui_buffer_has_file(uib));
  struct zsvsheet_buffer_info_internal info = zsvsheet_buffer_info_internal(uib);
  if (info.write_in_progress && !info.write_done) { // its file is still being written
    snprintf(err, errsz, "still loading; try again when it finishes");
    return -1;
  }
  struct zsvsheet_export_index xi = {.ix = ix};
  zsv_csv_writer w = zsv_writer_new(&(struct zsv_csv_writer_options){
    .stream = out,
    .on_row = ix ? zsvsheet_export_index_row : NULL,
    .on_row_ctx = &xi,
    .on_delete = ix ? zsvsheet_export_index_end : NULL,
    .on_delete_ctx = &xi,
  });
  if (!w) {
    snprintf(err, errsz, "out of memory");
    return -1;
  }
  xi.writer = w;
  int rc = zsvsheet_ui_buffer_has_file(uib) ? zsvsheet_export_file_rows(uib, w, op, err, errsz)
                                            : zsvsheet_export_screen_rows(uib, w, err, errsz);
  if (zsv_writer_delete(w) != zsv_writer_status_ok && !rc) {
    snprintf(err, errsz, "write failed");
    rc = -1;
  }
  if (xi.failed && !rc) {
    snprintf(err, errsz, "out of memory");
    rc = -1;
  }
  return rc;
}

// Options a file that a buffer's export wrote is read with: it is plain CSV, and every row in
// it is a row, a blank first row included; only the limits that decide its rows carry over
static struct zsv_opts zsvsheet_data_file_opts(const struct zsv_opts *src) {
  return (struct zsv_opts){
    .max_columns = src->max_columns,
    .max_row_size = src->max_row_size,
    .keep_empty_header_rows = 1,
  };
}

// Make uib read a file that already holds every edit and the rows ix indexes: take
// ownership of new_data_filename (NULL: keep reading the buffer's own file, which has been
// rewritten) and of ix. The state uib had goes to prior, or if that is NULL is freed
static void zsvsheet_ui_buffer_adopt(struct zsvsheet_ui_buffer *uib, char *new_data_filename, struct zsv_index *ix,
                                     struct zsvsheet_data_state *prior) {
  if (!prior)
    zsvsheet_ui_buffer_stop_worker(uib); // the index it builds is not needed
  struct zsvsheet_data_state st = {
    .data_filename = new_data_filename,
    .index = ix,
    .zsv_opts = zsvsheet_data_file_opts(&uib->zsv_opts),
    .dimensions = uib->dimensions,
    .data_id = ++uib->last_data_id,
  };
  zsvsheet_ui_buffer_swap_state(uib, &st);
  if (prior)
    *prior = st;
  else
    zsvsheet_data_state_clear(&st);
}

// Outcome of zsvsheet_ui_buffer_rewrite()
enum zsvsheet_rewrite_status {
  zsvsheet_rewrite_failed = -1,    // nothing changed; the reason is in err
  zsvsheet_rewrite_ok = 0,         // done (also when there was nothing to write)
  zsvsheet_rewrite_header_unshown, // done, but the header row is not fully shown; the reason is in err
};

// Write uib's pending edits, and op if non-NULL (setting its widest), into a new temp data file
// that uib then reads, so that whatever reads the file sees them, and show the file's header row.
// Unless this fails, the state uib had goes to prior (NULL: it is freed)
static enum zsvsheet_rewrite_status zsvsheet_ui_buffer_rewrite(struct zsvsheet_ui_buffer *uib,
                                                               struct zsvsheet_struct_op *op,
                                                               struct zsvsheet_data_state *prior, char *err,
                                                               size_t errsz) {
  if (!uib->edits.count && !op)
    return zsvsheet_rewrite_ok;
  enum zsvsheet_rewrite_status rc = zsvsheet_rewrite_failed;
  FILE *f = NULL, *header_f = NULL;
  zsv_parser header = NULL;
  struct zsv_index *ix = NULL;
  char *tmp = zsv_get_temp_filename(ZSVSHEET_COMMIT_TEMP_PREFIX);
  if (!tmp || !(ix = zsv_index_new()) || !(f = zsv_fopen(tmp, "wb"))) {
    snprintf(err, errsz, "unable to create a temporary file: %s", strerror(errno));
    goto out;
  }
  int failed = zsvsheet_ui_buffer_export(uib, f, ix, op, err, errsz);
  if (fclose(f) && !failed) {
    snprintf(err, errsz, "write failed: %s", strerror(errno));
    failed = 1;
  }
  if (failed)
    goto out;

  // read the new header before uib adopts the file, so a failure leaves uib as it was
  struct zsv_opts header_opts = zsvsheet_data_file_opts(&uib->zsv_opts);
  if ((header_f = zsv_fopen(tmp, "rb"))) {
    header_opts.stream = header_f;
    header = zsv_new(&header_opts);
  }
  if (!header || zsv_next_row(header) != zsv_status_row) {
    snprintf(err, errsz, "unable to read the temporary file");
    goto out;
  }
  zsvsheet_ui_buffer_adopt(uib, tmp, ix, prior);
  tmp = NULL;
  ix = NULL;
  rc = zsvsheet_rewrite_ok;
  if (zsvsheet_ui_buffer_show_header(uib, header) != zsvsheet_priv_status_ok) { // the data is committed either way
    snprintf(err, errsz, "Out of memory: the header is not fully shown");
    rc = zsvsheet_rewrite_header_unshown;
  }

out:
  zsv_delete(header);
  if (header_f)
    fclose(header_f);
  zsv_index_delete(ix);
  if (tmp) {
    zsv_remove(tmp);
    free(tmp);
  }
  return rc;
}

// Write uib's pending edits into a new temp data file that uib then reads. Returns 0 (also when
// there are none, or the header could not be fully shown, which the status then says), or -1
// with a message in err
static int zsvsheet_ui_buffer_commit_edits(struct zsvsheet_ui_buffer *uib, char *err, size_t errsz) {
  enum zsvsheet_rewrite_status rc = zsvsheet_ui_buffer_rewrite(uib, NULL, NULL, err, errsz);
  if (rc == zsvsheet_rewrite_header_unshown)
    zsvsheet_ui_buffer_set_status(uib, err);
  return rc == zsvsheet_rewrite_failed ? -1 : 0;
}

// Whether a save leaves out uib's "Row #" column: one sheet added, unless keep_rownum
static char zsvsheet_save_drops_rownum(const struct zsvsheet_ui_buffer *uib, char keep_rownum) {
  return uib->rownum_added && !keep_rownum;
}

// Copy the file src names over the file dest names. Returns 0 if all of it was written, else -1
static int zsvsheet_copy_file(const char *src, const char *dest) {
  FILE *in = zsv_fopen(src, "rb");
  FILE *out = in ? zsv_fopen(dest, "wb") : NULL;
  int failed = !out || zsv_copy_file_ptr(in, out) || ferror(in);
  if (out && fclose(out))
    failed = 1;
  if (in)
    fclose(in);
  return failed ? -1 : 0;
}

// Before a save replaces the file at path: an undo step, of uib or of a buffer beneath it, may lead
// back to that file as it is now, so give the step a copy. Drop the steps up to it instead if the
// file it needs is gone (path_is_new: the save just created path), is not plain CSV (a copy under
// another name may not read back as it does), is over the size limit, or cannot be copied.
// Returns whether any were dropped
static char zsvsheet_undo_keep_source(struct zsvsheet_ui_buffer *uib, const char *path, char path_is_new) {
  char dropped = 0;
  for (struct zsvsheet_ui_buffer *b = uib; b; b = b->prior) {
    struct zsvsheet_undo *u = &b->undo;
    size_t i = 0; // the one step that can lead back to b's own file: later ones lead to temp files
    while (i < u->pos && !(u->items[i].state && !u->items[i].state->data_filename))
      i++;
    if (i == u->pos || !b->filename || !zsv_same_file(b->filename, path)) // -1: cannot tell
      continue;
    char *copy = b->filename_plain_csv && !path_is_new ? zsv_get_temp_filename(ZSVSHEET_COMMIT_TEMP_PREFIX) : NULL;
    u->items[i].state->data_filename = copy;
    if (copy && zsvsheet_undo_trim(u)) // before copying; this step is the first the limit drops
      dropped = 1;
    else if (!copy || zsvsheet_copy_file(b->filename, copy)) {
      zsvsheet_undo_drop_oldest(u, i + 1);
      dropped = 1;
    }
  }
  return dropped;
}

// Save uib as CSV to path, the file target names, without a "Row #" column sheet added unless
// keep_rownum. Rows are written to a temp file beside it that then replaces it, so a failure
// leaves it as it was. Returns 0, with err empty or saying what undo lost, or -1 with the reason,
// which names target, in err
static int zsvsheet_ui_buffer_save_to(struct zsvsheet_ui_buffer *uib, const char *target, const char *path,
                                      char keep_rownum, char *err, size_t errsz) {
  // refuse what would not read back as it reads now, under either name (properties and
  // the implied delimiter follow the name, and a link's name can differ from its file's)
  const char *names[] = {target, path};
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) { // messages name what the user typed
    struct zsv_opts name_opts = {0};
    if (zsv_opts_load_properties(&name_opts, uib->custom_prop_handler, names[i]) != zsv_status_ok) {
      if (i)
        snprintf(err, errsz, "unable to load the properties of the file %s links to", target);
      else
        snprintf(err, errsz, "unable to load the properties of %s", target);
      return -1;
    }
    if (!zsvsheet_opts_plain_csv(&name_opts)) {
      if (i)
        snprintf(err, errsz, "the file %s links to would not read back as CSV", target);
      else
        snprintf(err, errsz, "%s would not read back as CSV", target);
      return -1;
    }
  }
  for (struct zsvsheet_ui_buffer *b = uib->prior; b; b = b->prior) {
    int same = b->filename && !b->data_filename ? zsv_same_file(b->filename, path) : 0;
    if (same) { // -1 (cannot tell) is refused too
      snprintf(err, errsz,
               same > 0 ? "%s is open in another view" : "unable to tell whether %s is open in another view", target);
      return -1;
    }
  }
  struct stat path_st;
  if (!stat(path, &path_st) && S_ISDIR(path_st.st_mode)) {
    snprintf(err, errsz, "%s is a directory", target);
    return -1;
  }
  if (zsv_file_exists(path) && access(path, W_OK)) { // replacing it would bypass its permissions
    snprintf(err, errsz, "%s is read-only", target);
    return -1;
  }
  const int saves_source = uib->filename ? zsv_same_file(uib->filename, path) : 0;
  if (saves_source < 0) {
    snprintf(err, errsz, "unable to tell whether %s is the file this view was opened from", target);
    return -1;
  }
  const char drops_rownum = zsvsheet_save_drops_rownum(uib, keep_rownum);
  const char keeps_added_rownum = uib->rownum_added && !drops_rownum; // unlike :w
  if (saves_source && keeps_added_rownum) {
    snprintf(err, errsz, "%s is this view's file; save its Row # to another", target);
    return -1;
  }
  if (saves_source && !uib->filename_plain_csv) { // even after a commit, the file itself is what changes
    snprintf(err, errsz, "rewriting %s as CSV would change it; save to a new .csv file", target);
    return -1;
  }
  // uib reads path, whose index must follow. Predicted before the replace; confirmed after it
  const char in_place = saves_source && !uib->data_filename;

  int rc = -1;
  FILE *f = NULL;
  struct zsv_index *ix = NULL;
  char created_path = 0; // path was created here, empty, and is removed if the save fails
  size_t tmp_len = strlen(path) + sizeof(ZSVSHEET_SAVE_TEMP_SUFFIX);
  char *tmp = malloc(tmp_len);
  if (!tmp) {
    snprintf(err, errsz, "out of memory");
    return -1;
  }
  snprintf(tmp, tmp_len, "%s%s", path, ZSVSHEET_SAVE_TEMP_SUFFIX);
  int fd = zsv_mkstemp(tmp);
  if (fd == -1) {
    snprintf(err, errsz, "%s: %s", target, strerror(errno));
    free(tmp);
    return -1;
  }
  if (!(f = fdopen(fd, "wb"))) {
    snprintf(err, errsz, "%s: %s", target, strerror(errno));
    close(fd);
    goto out;
  }
  if (in_place && !(ix = zsv_index_new())) {
    snprintf(err, errsz, "out of memory");
    goto out;
  }
  // an added "Row #" is column 0 of a view's own temp file, so never a save in place (with ix)
  struct zsvsheet_struct_op drop_rownum = {.kind = zsvsheet_struct_op_delete, .axis = zsvsheet_struct_axis_col};
  if (zsvsheet_ui_buffer_export(uib, f, ix, drops_rownum ? &drop_rownum : NULL, err, errsz))
    goto out;
  int close_failed = fflush(f) || zsv_fsync(fileno(f));
  close_failed = fclose(f) || close_failed;
  f = NULL;
  if (close_failed) {
    snprintf(err, errsz, "%s: %s", target, strerror(errno));
    goto out;
  }
  // a new file gets the permissions the system gives one: create it, then copy its permissions
  if (!zsv_file_exists(path)) {
    int create_err = zsv_create_new_file(path);
    if (create_err) {
      snprintf(err, errsz, "%s: %s", target, strerror(create_err));
      goto out;
    }
    created_path = 1;
  }
  int perm_err = zsv_copy_permissions(path, tmp);
  if (perm_err) {
    snprintf(err, errsz, "unable to set permissions: %s", strerror(perm_err));
    goto out;
  }
  const char undo_dropped = zsvsheet_undo_keep_source(uib, path, created_path);
  if (in_place)
    zsvsheet_ui_buffer_stop_worker(uib); // Windows cannot replace a file the index worker holds open
  int replace_err = zsv_replace_file(tmp, path);
  if (replace_err) {
    if (in_place) // a stopped index worker leaves a partial index
      zsvsheet_ui_buffer_reset_index(uib);
    snprintf(err, errsz, "unable to replace %s: %s", target, strerror(replace_err));
    goto out;
  }
  free(tmp);
  tmp = NULL;
  rc = 0;
  snprintf(err, errsz, "%s", undo_dropped ? "; older undo steps dropped" : "");

  // the replace gave path a new file. A hard link to the opened file is another name for
  // it, so the opened name may still name the old file, unchanged and without the edits
  const char saved_source = saves_source && zsv_same_file(uib->filename, path) == 1;
  if (in_place && saved_source) { // reuse the index built while writing, rather than index the file again
    zsvsheet_ui_buffer_adopt(uib, NULL, ix, NULL);
    ix = NULL;
  } else if (in_place) // the stopped index worker may have left a partial index of the old file
    zsvsheet_ui_buffer_reset_index(uib);
  // a save that kept an added Row # wrote something other than what :w writes there
  if ((saved_source || !uib->filename) && !keeps_added_rownum) {
    uib->undo.saved = uib->undo.pos;
    if (!uib->filename && zsvsheet_ui_buffer_has_file(uib)) // name the buffer after the file it was saved as
      uib->filename = strdup(target); // as typed: each :w resolves it again. On failure the next :w asks again
  }

out:
  if (f)
    fclose(f);
  if (tmp) {
    zsv_remove(tmp);
    free(tmp);
  }
  if (rc && created_path)
    zsv_remove(path);
  zsv_index_delete(ix);
  return rc;
}

// Save uib as CSV to target, or to the file it links to, as zsvsheet_ui_buffer_save_to() does.
// Returns 0, or -1, with err as it sets it
static int zsvsheet_ui_buffer_save(struct zsvsheet_ui_buffer *uib, const char *target, char keep_rownum, char *err,
                                   size_t errsz) {
  char *path = zsv_final_path(target);
  if (!path) {
    if (errno == ENOENT) // the one case in which zsv_final_path() reports ENOENT
      snprintf(err, errsz, "%s links to a file that does not exist", target);
    else
      snprintf(err, errsz, "%s: %s", target, strerror(errno));
    return -1;
  }
  int rc = zsvsheet_ui_buffer_save_to(uib, target, path, keep_rownum, err, errsz);
  free(path);
  return rc;
}

// The cell under the cursor, as buffer and raw input coordinates
struct zsvsheet_cell_pos {
  size_t buff_row;   // row in the screen buffer: 0 is the header
  size_t raw_row;    // row in the input: 0 is the header
  size_t screen_col; // column in the screen buffer
  char row_num_col;  // the cursor is on a row-number column, which is not data
};

// Data column of the cell the cursor is on. Only for a cell that is not a row-number cell:
// those columns are not data, and callers refuse them first
static size_t zsvsheet_cell_data_col(const struct zsvsheet_ui_buffer *uib, const struct zsvsheet_cell_pos *pos) {
  assert(!pos->row_num_col);
  return pos->screen_col - zsvsheet_ui_buffer_data_col_offset(uib);
}

// Find the cell under the cursor. Returns 0 if there is one; every displayed cell counts,
// row-number columns included, but not the blank start screen
static int zsvsheet_cell_at_cursor(struct zsvsheet_ui_buffer *uib, struct zsvsheet_cell_pos *pos) {
  // buffer row 0 is the header (raw row 0); buffer row b >= 1 is raw row input_offset.row + b
  pos->buff_row = uib->cursor_row ? uib->buff_offset.row + uib->cursor_row : 0;
  pos->raw_row = pos->buff_row ? uib->input_offset.row + pos->buff_row : 0;
  pos->screen_col = uib->buff_offset.col + uib->cursor_col;
  // row numbers (sheet's own column, or the "Row #" a derived view's file carries) are not data
  pos->row_num_col = pos->screen_col < zsvsheet_ui_buffer_rownum_cols(uib);
  if (pos->buff_row >= uib->buff_used_rows || pos->screen_col >= zsvsheet_screen_buffer_cols(uib->buffer))
    return -1; // no cell under the cursor, e.g. the blank start screen
  return 0;
}

// Find the cell under the cursor. Returns 0 if it can be edited, else -1 (after saying why
// in the status if the reason is not obvious, e.g. the row-number column)
static int zsvsheet_cell_under_cursor(struct zsvsheet_ui_buffer *uib, struct zsvsheet_cell_pos *pos) {
  if (zsvsheet_cell_at_cursor(uib, pos))
    return -1;
  if (pos->row_num_col) {
    zsvsheet_ui_buffer_set_status(uib, "Row numbers cannot be edited");
    return -1;
  }
  if (zsvsheet_cell_data_col(uib, pos) >= uib->dimensions.col_count)
    return -1;
  return 0;
}

static const char *zsvsheet_cell_value(struct zsvsheet_ui_buffer *uib, const struct zsvsheet_cell_pos *pos) {
  const char *value = (const char *)zsvsheet_screen_buffer_cell_display(uib->buffer, pos->buff_row, pos->screen_col);
  return value ? value : "";
}

// the status can outlast edit mode, where ':' types a colon, so it says where :cell works
#define ZSVSHEET_EDIT_TOO_LONG "Too long to edit here; use :cell \"<value>\" outside edit mode"

// Whether the edit prompt, which edits one screen line, can start from `value`, the shown value
// of the cell at pos; if not, says so
static int zsvsheet_edit_prompt_fits(const struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib,
                                     const struct zsvsheet_cell_pos *pos, const char *value) {
  if (zsvsheet_screen_buffer_cell_is_cut(uib->buffer, pos->buff_row, pos->screen_col)) {
    // the prompt would start from a prefix, and storing it would drop the rest of the value
    zsvsheet_ui_buffer_set_status(uib, ZSVSHEET_EDIT_TOO_LONG);
    return 0;
  }
  if (strpbrk(value, "\r\n")) { // the prompt would show only its first line
    zsvsheet_ui_buffer_set_status(uib, "Multi-line; use :cell \"<value>\" outside edit mode");
    return 0;
  }
  if (strlen(ZSVSHEET_EDIT_PROMPT) + 2 + strlen(value) + 1 < state->display_info.dimensions->columns)
    return 1; // ": " follows the prompt text
  zsvsheet_ui_buffer_set_status(uib, ZSVSHEET_EDIT_TOO_LONG);
  return 0;
}

// What the footer says about a buffer with unsaved changes: set as the status of an edit that
// just landed, and derived by display_buffer_subtable() whenever no message is up, so the two
// always read the same
static const char *zsvsheet_modified_text(int edit_mode) {
  return edit_mode ? "Modified; <ctrl>s to save" : "Modified; :w to save";
}

// Put the text of the current mode on a modified buffer, replacing whatever message was up:
// the key that saves changes with the mode, so leaving or entering edit mode updates what the
// footer says
static void zsvsheet_modified_status(const struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib) {
  if (zsvsheet_ui_buffer_modified(uib))
    zsvsheet_ui_buffer_set_status(uib, zsvsheet_modified_text(state->edit_mode));
}

// Fill in step for an edit that sets the cell at pos to value. Returns 0, or -1 with the reason in err
static int zsvsheet_undo_cell_step(struct zsvsheet_undo_step *step, struct zsvsheet_ui_buffer *uib,
                                   const struct zsvsheet_cell_pos *pos, const char *value, char *err, size_t errsz) {
  memset(step, 0, sizeof(*step));
  step->row = pos->raw_row;
  step->col = zsvsheet_cell_data_col(uib, pos);
  const struct zsvsheet_edits *e = &uib->edits;
  const size_t i = zsvsheet_edits_lower_bound(e, step->row, step->col);
  const char pending = i < e->count && e->items[i].row == step->row && e->items[i].col == step->col;
  step->fresh_data_id = pending ? 0 : uib->data_id;

  struct zsvsheet_data_reader reader = {0};
  struct zsv_cell old = {0};
  int rc = -1;
  if (pending) {
    old.str = e->items[i].value;
    old.len = e->items[i].len;
  } else if (zsvsheet_ui_buffer_has_file(uib) &&
             zsvsheet_screen_buffer_cell_is_cut(uib->buffer, pos->buff_row, pos->screen_col)) {
    // the screen holds only the start of the value
    if (zsvsheet_data_reader_open(&reader, uib, uib->data_filename, &uib->zsv_opts, err, errsz))
      goto out;
    enum zsv_status stat = zsv_status_row;
    for (size_t r = 0; r <= step->row && stat == zsv_status_row; r++)
      stat = zsv_next_row(reader.parser);
    if (stat != zsv_status_row) {
      snprintf(err, errsz, "Unable to read the cell's value");
      goto out;
    }
    old = zsv_get_cell(reader.parser, step->col);
  } else {
    old.str = (unsigned char *)zsvsheet_cell_value(uib, pos);
    old.len = strlen((const char *)old.str);
  }
  step->old_len = old.len;
  step->new_len = strlen(value);
  step->old_value = malloc(old.len + 1);
  step->new_value = (unsigned char *)strdup(value);
  if (!step->old_value || !step->new_value || zsvsheet_undo_reserve(&uib->undo)) {
    snprintf(err, errsz, "Out of memory");
    goto out;
  }
  if (old.len)
    memcpy(step->old_value, old.str, old.len);
  step->old_value[old.len] = '\0';
  rc = 0;

out:
  zsvsheet_data_reader_close(&reader);
  if (rc)
    zsvsheet_undo_step_clear(step);
  return rc;
}

// Set the cell at pos to value, recording it as an edit and an undo step. Returns 0, or -1 (after
// setting the status) if the value could not be kept
static int zsvsheet_set_cell(struct zsvsheet_sheet_context *state, struct zsvsheet_ui_buffer *uib,
                             const struct zsvsheet_cell_pos *pos, const char *value) {
  size_t len = strlen(value);
  // an unchanged value leaves nothing to record or commit; a cut cell shows only a prefix of its value
  if (!zsvsheet_screen_buffer_cell_is_cut(uib->buffer, pos->buff_row, pos->screen_col) &&
      !strcmp(value, zsvsheet_cell_value(uib, pos)))
    return 0;
  char err[256];
  struct zsvsheet_undo_step step;
  if (zsvsheet_undo_cell_step(&step, uib, pos, value, err, sizeof(err))) {
    zsvsheet_ui_buffer_set_status(uib, err);
    return -1;
  }
  if (zsvsheet_ui_buffer_has_file(uib) &&
      zsvsheet_edits_set(&uib->edits, pos->raw_row, zsvsheet_cell_data_col(uib, pos), (const unsigned char *)value,
                         len)) {
    zsvsheet_undo_step_clear(&step);
    zsvsheet_ui_buffer_set_status(uib, "Out of memory");
    return -1;
  }
  enum zsvsheet_priv_status wstat = zsvsheet_screen_buffer_write_cell_w_len(uib->buffer, pos->buff_row, pos->screen_col,
                                                                            (const unsigned char *)value, len);
  if (wstat != zsvsheet_priv_status_ok && !zsvsheet_ui_buffer_has_file(uib)) { // the screen buffer is the only copy
    zsvsheet_undo_step_clear(&step);
    zsvsheet_ui_buffer_set_status(uib, "Out of memory");
    return -1;
  }
  if (wstat != zsvsheet_priv_status_ok && pos->buff_row) // a reload shows the recorded edit (and leaves the header row)
    state->display_info.update_buffer = 1;
  zsvsheet_undo_push(&uib->undo, &step);
  if (wstat != zsvsheet_priv_status_ok && !pos->buff_row)
    zsvsheet_ui_buffer_set_status(uib, "Out of memory: the edit is kept but not shown");
  else
    zsvsheet_modified_status(state, uib); // the edit landed
  if (state->compare.active)
    zsvsheet_apply_compare_attrs(uib, &state->compare);
  return 0;
}

static zsvsheet_status zsvsheet_edit_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *uib = *di->ui_buffers.current;
  struct zsvsheet_cell_pos pos;
  if (zsvsheet_cell_under_cursor(uib, &pos))
    return zsvsheet_status_ok;

  char prompt_buffer[ZSVSHEET_EDIT_PROMPT_SIZE];
  const char *value;
  if (ctx->num_params > 1) {
    zsvsheet_ui_buffer_set_status(uib, "Quote a value that contains spaces, e.g. :cell \"a b\"");
    return zsvsheet_status_ok;
  } else if (ctx->num_params == 1)
    value = ctx->params[0].u.string;
  else if (!ctx->invocation.interactive)
    return zsvsheet_status_error;
  else {
    const char *current = zsvsheet_cell_value(uib, &pos);
    if (!zsvsheet_edit_prompt_fits(state, uib, &pos, current))
      return zsvsheet_status_ok;
    int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
    if (!get_subcommand(ZSVSHEET_EDIT_PROMPT, prompt_buffer, sizeof(prompt_buffer), prompt_footer_row, current, 0))
      return zsvsheet_status_ok; // cancelled
    value = prompt_buffer;
  }
  zsvsheet_set_cell(state, uib, &pos, value); // a failure is in the status
  return zsvsheet_status_ok;
}

static zsvsheet_status zsvsheet_edit_mode_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  state->edit_mode = 1;
  struct zsvsheet_ui_buffer *uib = *state->display_info.ui_buffers.current;
  zsvsheet_modified_status(state, uib);
  if (zsvsheet_suspend_key_set(0)) // <ctrl>z is undo
    zsvsheet_ui_buffer_set_status(uib, "Unable to set up the terminal: <ctrl>z may suspend sheet; <ctrl>o u undoes");
  return zsvsheet_status_ok;
}

// Edit mode's <ctrl>c (copy the cell under the cursor) and <ctrl>v (paste into it)
static zsvsheet_status zsvsheet_edit_mode_clipboard(int ch, struct zsvsheet_sheet_context *state,
                                                    struct zsvsheet_ui_buffer *uib) {
  struct zsvsheet_cell_pos pos;
  if (zsvsheet_cell_under_cursor(uib, &pos))
    return zsvsheet_status_ok;
  if (ch == ZSVSHEET_KEY_PASTE) {
    if (!state->clipboard)
      zsvsheet_ui_buffer_set_status(uib, "Nothing to paste; <ctrl>c copies a cell");
    else
      zsvsheet_set_cell(state, uib, &pos, state->clipboard); // a failure is in the status
    return zsvsheet_status_ok;
  }
  if (zsvsheet_screen_buffer_cell_is_cut(uib->buffer, pos.buff_row, pos.screen_col)) { // only part is on screen
    zsvsheet_ui_buffer_set_status(uib, "Too long to copy");
    return zsvsheet_status_ok;
  }
  char *copy = strdup(zsvsheet_cell_value(uib, &pos));
  if (!copy) {
    zsvsheet_ui_buffer_set_status(uib, "Out of memory");
    return zsvsheet_status_ok;
  }
  free(state->clipboard);
  state->clipboard = copy;
  // the same value goes to the system clipboard, as <ctrl>c does outside edit mode: sheet's own
  // copy is what <ctrl>v pastes, so its failure is what the status reports, and the system copy
  // failing (no tool on this host) says so
  zsvsheet_ui_buffer_set_status(uib, zsvsheet_clipboard_put(copy, strlen(copy)) == zsvsheet_clipboard_ok
                                       ? "Copied; <ctrl>v pastes"
                                       : "Copied in sheet; no system clipboard");
  return zsvsheet_status_ok;
}

// The buffer view's <ctrl>c: copy the cell under the cursor to the system clipboard. A
// row-number cell is copied too: it is a value the grid shows, though it cannot be edited
static zsvsheet_status zsvsheet_copy_cell_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_ui_buffer *uib = *state->display_info.ui_buffers.current;
  struct zsvsheet_cell_pos pos;
  if (zsvsheet_cell_at_cursor(uib, &pos)) {
    zsvsheet_ui_buffer_set_status(uib, "No cell to copy"); // e.g. the blank start screen
    return zsvsheet_status_ok;
  }
  if (zsvsheet_screen_buffer_cell_is_cut(uib->buffer, pos.buff_row, pos.screen_col)) {
    zsvsheet_ui_buffer_set_status(uib, "Too long to copy"); // the buffer holds only a prefix
    return zsvsheet_status_ok;
  }
  const char *value = zsvsheet_cell_value(uib, &pos);
  switch (zsvsheet_clipboard_put(value, strlen(value))) {
  case zsvsheet_clipboard_ok:
    zsvsheet_ui_buffer_set_status(uib, "Copied to clipboard");
    break;
  case zsvsheet_clipboard_no_tool:
    zsvsheet_ui_buffer_set_status(uib, "Copy failed: no clipboard command");
    break;
  default:
    zsvsheet_ui_buffer_set_status(uib, "Copy failed");
    break;
  }
  return zsvsheet_status_ok;
}

// A key pressed in edit mode: printable keys type into the cell under the cursor, as in a
// spreadsheet; other keys move or keep their usual bindings
static zsvsheet_status zsvsheet_edit_mode_key(int ch, struct zsvsheet_sheet_context *state) {
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *uib = *di->ui_buffers.current;
  if (ch == ZSVSHEET_KEY_ESC) {
    if (zsvsheet_selection_was_live(state))
      return zsvsheet_status_ok; // this key ends the selection, and only that
    state->edit_mode = 0;
    zsvsheet_modified_status(state, uib);
    if (zsvsheet_suspend_key_set(1))
      zsvsheet_ui_buffer_set_status(uib, "Unable to restore the terminal: <ctrl>z may not suspend sheet");
    return zsvsheet_status_ok;
  }
  if (ch == ZSVSHEET_CTRL('s'))
    return zsvsheet_proc_invoke_from_keypress(zsvsheet_builtin_proc_write, ch, state);
  if (ch == ZSVSHEET_CTRL('z') || ch == ZSVSHEET_CTRL('y'))
    return zsvsheet_proc_invoke_from_keypress(
      ch == ZSVSHEET_CTRL('z') ? zsvsheet_builtin_proc_undo : zsvsheet_builtin_proc_redo, ch, state);
  if (ch == ZSVSHEET_KEY_COPY || ch == ZSVSHEET_KEY_PASTE)
    return zsvsheet_edit_mode_clipboard(ch, state, uib);
  zsvsheet_proc_id_t move = zsvsheet_edit_nav_proc(ch);
  if (move != ZSVSHEET_PROC_INVALID)
    return zsvsheet_proc_invoke_from_keypress(move, ch, state);

  const int edit_current = ch == ZSVSHEET_KEY_EDIT_CURRENT;
  const int replace = zsvsheet_ch_is_print(ch); // the key starts the new value
  const int clear = ch == KEY_DC || zsvsheet_key_is_backspace(ch);
  if (!edit_current && !replace && !clear)
    return zsvsheet_key_press(ch, state); // e.g. page keys: their usual bindings

  struct zsvsheet_cell_pos pos;
  if (zsvsheet_cell_under_cursor(uib, &pos))
    return zsvsheet_status_ok; // the key is used up either way
  if (clear) {
    zsvsheet_set_cell(state, uib, &pos, ""); // a failure is in the status
    return zsvsheet_status_ok;
  }
  const char *current = zsvsheet_cell_value(uib, &pos);
  if (edit_current && !zsvsheet_edit_prompt_fits(state, uib, &pos, current))
    return zsvsheet_status_ok;
  if (zsvsheet_selection_was_live(state)) { // typing goes into one cell: show that before it starts
    state->selection.keypress = 0;          // and a select key that ends it starts a new selection there
    display_buffer_subtable(state, uib, di->header_span);
  }
  char value[ZSVSHEET_EDIT_PROMPT_SIZE];
  int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
  int end =
    zsvsheet_prompt_edit(ZSVSHEET_EDIT_PROMPT, value, sizeof(value), prompt_footer_row, edit_current ? current : NULL,
                         replace ? ch : ZSVSHEET_NO_KEY, ZSVSHEET_PROMPT_NAV_ENDS, &state->clipboard);
  if (end == ZSVSHEET_KEY_ESC) // cancelled: the cell keeps its value
    return zsvsheet_status_ok;
  if (zsvsheet_set_cell(state, uib, &pos, value)) // stay on the cell the status is about
    return zsvsheet_status_ok;
  return zsvsheet_proc_invoke_from_keypress(zsvsheet_edit_nav_proc(end), end, state);
}

// Whether every cell of uib's header row from screen column `from` on is empty: the parser drops
// blank leading rows, so such rows are skipped when the file is opened again
static int zsvsheet_header_blank(struct zsvsheet_ui_buffer *uib, size_t from) {
  for (size_t c = from; c < zsvsheet_screen_buffer_cols(uib->buffer); c++) {
    const unsigned char *cell = zsvsheet_screen_buffer_cell_display(uib->buffer, 0, c);
    if (cell && *cell)
      return 0;
  }
  return 1;
}

static zsvsheet_status zsvsheet_write_handler(struct zsvsheet_proc_context *ctx) {
  struct zsvsheet_sheet_context *state = (struct zsvsheet_sheet_context *)ctx->subcommand_context;
  struct zsvsheet_display_info *di = &state->display_info;
  struct zsvsheet_ui_buffer *uib = *di->ui_buffers.current;

  char prompt_buffer[256] = {0};
  const char *target;
  if (ctx->num_params > 1) {
    zsvsheet_ui_buffer_set_status(uib, "Quote a file name that contains spaces");
    return zsvsheet_status_ok;
  } else if (ctx->num_params == 1)
    target = ctx->params[0].u.string;
  else if (uib->filename && !zsvsheet_ui_buffer_modified(uib) && ctx->proc_id == zsvsheet_builtin_proc_save) {
    zsvsheet_ui_buffer_set_status(uib, "No changes to save");
    return zsvsheet_status_ok;
  } else if (uib->filename)
    target = uib->filename;
  else if (!ctx->invocation.interactive)
    return zsvsheet_status_error;
  else {
    int prompt_footer_row = (int)(di->dimensions->rows - di->dimensions->footer_span);
    get_subcommand("Save as", prompt_buffer, sizeof(prompt_buffer), prompt_footer_row, NULL, 0);
    if (!*prompt_buffer)
      return zsvsheet_status_ok;
    target = prompt_buffer;
  }

  char err[256];
  const char keep_rownum = ctx->proc_id == zsvsheet_builtin_proc_save_rownum;
  if (zsvsheet_ui_buffer_save(uib, target, keep_rownum, err, sizeof(err)))
    zsvsheet_ui_buffer_set_statusf(uib, "Not saved: %s", err);
  else {
    // the first column written: past an added "Row #" the save left out
    const size_t from = zsvsheet_save_drops_rownum(uib, keep_rownum) ? zsvsheet_ui_buffer_rownum_cols(uib)
                                                                     : zsvsheet_ui_buffer_data_col_offset(uib);
    const char *blank = zsvsheet_ui_buffer_has_file(uib) && zsvsheet_header_blank(uib, from)
                          ? "; reopening it skips its blank leading rows"
                          : "";
    if (zsvsheet_ui_buffer_modified(uib) &&
        uib->filename) // saved elsewhere, e.g. :w other.csv, or to another name (hard link)
      zsvsheet_ui_buffer_set_statusf(uib, "Saved %s%s; %s still has unsaved changes%s", target, blank, uib->filename,
                                     err);
    else
      zsvsheet_ui_buffer_set_statusf(uib, "Saved %s%s%s", target, blank, err);
  }
  return zsvsheet_status_ok;
}
