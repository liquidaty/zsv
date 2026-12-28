#include <unistd.h> // unlink()
#include <pthread.h>
#include <zsv/utils/os.h> // zsv_now_ms()
#include "../utils/index.h"
#include "index.h"
#include "edits.h"
#include "hidden-columns.h"
#include "undo.h"

struct uib_parse_errs {
  size_t count;
  size_t max;
  char **errors;
};

static void uib_parse_errs_init(struct uib_parse_errs *p, size_t max) {
  memset(p, 0, sizeof(*p));
  p->max = max;
}

static void uib_parse_errs_clear(struct uib_parse_errs *parse_errs) {
  for (size_t i = 0; i < parse_errs->count; i++)
    free(parse_errs->errors[i]);
  free(parse_errs->errors);

  // reset so it can be used again
  size_t max = parse_errs->max;
  uib_parse_errs_init(parse_errs, max);
}

// Who set the buffer's status. A worker that shows state ("(building index) ", "(working) ")
// ends its own note when the work ends, but only while the status is still its own: whoever
// replaces (and frees) the status takes ownership with it, so the worker compares the owner
// tag rather than the freed string's address
enum zsvsheet_status_owner {
  zsvsheet_status_owner_none = 0,       // no status, or a message that expires on its own clock
  zsvsheet_status_owner_index,          // the index worker's "(building index) " placeholder
  zsvsheet_status_owner_transformation, // a transformation worker's "(working) " note
};

struct zsvsheet_ui_buffer {
  char *filename;
  char *data_filename;              // if this dataset was filtered from another, the filtered data is stored here
  struct zsv_opts zsv_opts;         // options to use when opening this file
  struct zsvsheet_ui_buffer *prior; // previous buffer in this stack. If null, this is the first buffer in the stack
  struct zsvsheet_screen_buffer_opts *buff_opts;
  zsvsheet_screen_buffer_t buffer;
  size_t cursor_row;
  size_t cursor_col;
  struct zsvsheet_input_dimensions dimensions;
  struct zsv_index *index;
  struct zsvsheet_index_opts *ixopts;
  pthread_mutex_t mutex;
  pthread_t worker_thread;

  // input_offset: location within the input from which the buffer is read
  // i.e. if row = 5, col = 3, the buffer data starts from cell D6
  struct zsvsheet_rowcol input_offset;

  // buff_offset: location within the buffer from which the data is
  // displayed on the screen
  struct zsvsheet_rowcol buff_offset;
  size_t buff_used_rows;
  char *status;
  // when status was set, for a message that expires (status-message.h); 0 when there is no
  // status, and for a status that reports state, which does not expire
  unsigned long long status_set_ms;
  // who set status (written under mutex, like status itself)
  enum zsvsheet_status_owner status_owner;

  void *ext_ctx; // extension context via zsvsheet_ext_set_ctx() zsvsheet_ext_get_ctx()

  // cleanup callback set by zsvsheet_ext_get_ctx()
  // if non-null, called when buffer is closed
  zsvsheet_status (*on_newline)(zsvsheet_proc_context_t);
  void (*ext_on_close)(void *);

  enum zsv_ext_status (*get_cell_attrs)(void *, zsvsheet_cell_attr_t *, size_t, size_t, size_t);

  struct uib_parse_errs parse_errs;

  struct zsv_prop_handler *custom_prop_handler; // what read_data() parses this buffer's files with
  struct zsvsheet_edits edits;                  // cell edits not yet in the data file
  struct zsvsheet_undo undo;
  size_t data_id;                          // see struct zsvsheet_data_state
  size_t last_data_id;                     // the latest one given out
  struct zsvsheet_hidden_cols hidden_cols; // view state: screen columns the display skips

  // main-thread state; not bit-fields, which would share a memory location with the
  // flags below that workers write under the mutex
  char filename_plain_csv; // filename, as parsed, is plain CSV: a save can rewrite it in place
  char rownum_added;       // its "Row #" column is one a filter, sort, :where or drill-down added: :w leaves it out
  char worker_active;      // worker_thread is running or not yet joined

  unsigned char index_ready : 1;
  unsigned char rownum_col_offset : 1;
  unsigned char index_started : 1;
  unsigned char has_row_num : 1;
  unsigned char mutex_inited : 1;
  unsigned char write_in_progress : 1;
  unsigned char write_done : 1;
  unsigned char worker_cancelled : 1;
  // informational view (help, errors): <esc> may close it even when it is the
  // only buffer above the blank base, unlike a buffer the user opened
  unsigned char transient : 1;
  unsigned char _ : 7;
};

int zsvsheet_ui_buffer_create_worker(struct zsvsheet_ui_buffer *ub, void *(*start_func)(void *), void *arg) {
  assert(!ub->worker_active);
  assert(ub->mutex_inited);

#ifdef ZSV_NO_THREADS
  // run the work now; with worker_active unset there is nothing to join or cancel
  (void)ub; // unused once NDEBUG removes the asserts
  start_func(arg);
  return 0;
#else
  int rc = pthread_create(&ub->worker_thread, NULL, start_func, arg);
  if (rc == 0) // on failure, worker_thread is indeterminate and must never be joined
    ub->worker_active = 1;
  return rc;
#endif
}

// Free the buffer's status and reset the owner that says whose string it was. The caller holds
// the mutex, so the applier can retire an expired message in the same critical section that
// decides to, and a worker's placeholder restore cannot interleave with either
void zsvsheet_ui_buffer_status_clear_locked(struct zsvsheet_ui_buffer *ub) {
  free(ub->status); // may be a worker's state note; the reset owner tells it
  ub->status = NULL;
  ub->status_owner = zsvsheet_status_owner_none;
  ub->status_set_ms = 0;
}

void zsvsheet_ui_buffer_set_status(struct zsvsheet_ui_buffer *ub, const char *status) {
  if (!ub) // e.g. pivot/sqlfilter report "not available" on a NULL buffer
    return;
  assert(ub->mutex_inited);
  pthread_mutex_lock(&ub->mutex);
  zsvsheet_ui_buffer_status_clear_locked(ub);
  ub->status = status ? strdup(status) : NULL;
  ub->status_set_ms = ub->status ? zsv_now_ms() : 0; // the message's clock starts now
  pthread_mutex_unlock(&ub->mutex);
}

// Free the buffer's status and take text in its place, with set_ms as its clock (0: none)
// and owner as its owner tag
static void zsvsheet_ui_buffer_take_status_at(struct zsvsheet_ui_buffer *ub, char *text, unsigned long long set_ms,
                                              enum zsvsheet_status_owner owner) {
  assert(ub->mutex_inited);
  pthread_mutex_lock(&ub->mutex);
  zsvsheet_ui_buffer_status_clear_locked(ub);
  ub->status = text;
  ub->status_set_ms = text ? set_ms : 0;
  ub->status_owner = text ? owner : zsvsheet_status_owner_none;
  pthread_mutex_unlock(&ub->mutex);
}

// Take text and make it the buffer's status: a message, which starts its clock now, for a
// caller that has built the string itself
void zsvsheet_ui_buffer_take_status(struct zsvsheet_ui_buffer *ub, char *text) {
  zsvsheet_ui_buffer_take_status_at(ub, text, zsv_now_ms(), zsvsheet_status_owner_none);
}

// Take text and make it the buffer's status: state, such as a worker's "(working) " note, which
// has no clock and stays until owner ends it or a newer status replaces it
void zsvsheet_ui_buffer_take_state_status(struct zsvsheet_ui_buffer *ub, char *text, enum zsvsheet_status_owner owner) {
  zsvsheet_ui_buffer_take_status_at(ub, text, 0, owner);
}

// Take text and make it the buffer's "(building index) " placeholder: a status the index worker
// restores the displaced one after. It reports state, so it carries no clock, and the displaced
// status stays the caller's to hand to zsvsheet_ui_buffer_index_done()
void zsvsheet_ui_buffer_take_index_placeholder(struct zsvsheet_ui_buffer *ub, char *text) {
  assert(ub->mutex_inited);
  pthread_mutex_lock(&ub->mutex);
  ub->status = text;
  ub->status_owner = zsvsheet_status_owner_index;
  ub->status_set_ms = 0; // state, not a message: no clock, so it never times out
  pthread_mutex_unlock(&ub->mutex);
}

// The index worker is done, or never started: put back the status its placeholder displaced
// (ownership taken), or free that status when something replaced the placeholder meanwhile.
// The restored status is a message again, and it starts its clock over: what it says is news,
// not history the placeholder had already shown
void zsvsheet_ui_buffer_index_done(struct zsvsheet_ui_buffer *ub, char *displaced_status) {
  pthread_mutex_lock(&ub->mutex);
  if (ub->status_owner == zsvsheet_status_owner_index) {
    free(ub->status);
    ub->status = displaced_status; // a message again, and it starts over: what it says is news
    ub->status_owner = zsvsheet_status_owner_none;
    ub->status_set_ms = displaced_status ? zsv_now_ms() : 0;
  } else
    free(displaced_status); // set_status() replaced the placeholder and freed it
  pthread_mutex_unlock(&ub->mutex);
}

// Report a status for the buffer; formatted, and truncated to what the status line shows
static void zsvsheet_ui_buffer_set_statusf(struct zsvsheet_ui_buffer *uib, const char *fmt, ...) {
  char msg[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  zsvsheet_ui_buffer_set_status(uib, msg);
}

int zsvsheet_ui_buffer_index_ready(struct zsvsheet_ui_buffer *ub, char skip_lock) {
  if (!skip_lock)
    pthread_mutex_lock(&ub->mutex);
  int rc = !!ub->index_ready;
  if (!skip_lock)
    pthread_mutex_unlock(&ub->mutex);
  return rc;
}

void zsvsheet_ui_buffer_join_worker(struct zsvsheet_ui_buffer *ub) {
  assert(ub->worker_active);
  assert(ub->mutex_inited);

  pthread_join(ub->worker_thread, NULL);
  ub->worker_active = 0;
}

// Cancel and join the buffer's worker, if any, leaving the buffer ready for another
static void zsvsheet_ui_buffer_stop_worker(struct zsvsheet_ui_buffer *ub) {
  if (ub->worker_active) {
    pthread_mutex_lock(&ub->mutex);
    ub->worker_cancelled = 1;
    pthread_mutex_unlock(&ub->mutex);

    zsvsheet_ui_buffer_join_worker(ub);

    pthread_mutex_lock(&ub->mutex);
    ub->worker_cancelled = 0;
    pthread_mutex_unlock(&ub->mutex);
  }
}

// Drop the buffer's index so the next read_data() builds a new one. Call with no worker running
static void zsvsheet_ui_buffer_reset_index(struct zsvsheet_ui_buffer *ub) {
  pthread_mutex_lock(&ub->mutex);
  struct zsv_index *ix = ub->index;
  ub->index = NULL;
  ub->index_ready = 0;
  ub->index_started = 0;
  pthread_mutex_unlock(&ub->mutex);
  zsv_index_delete(ix);
}

// Exchange what ub reads with *st. An index worker finishes first, so that the index is whole
static void zsvsheet_ui_buffer_swap_state(struct zsvsheet_ui_buffer *ub, struct zsvsheet_data_state *st) {
  if (ub->worker_active)
    zsvsheet_ui_buffer_join_worker(ub);
  const struct zsvsheet_data_state old = {
    .data_filename = ub->data_filename,
    .index = ub->index,
    .zsv_opts = ub->zsv_opts,
    .edits = ub->edits,
    .dimensions = ub->dimensions,
    .data_id = ub->data_id,
  };
  pthread_mutex_lock(&ub->mutex);
  ub->index = st->index;
  ub->index_started = ub->index_ready = st->index != NULL;
  pthread_mutex_unlock(&ub->mutex);
  ub->data_filename = st->data_filename;
  ub->zsv_opts = st->zsv_opts;
  ub->edits = st->edits;
  ub->dimensions = st->dimensions;
  ub->data_id = st->data_id;
  *st = old;
}

// Whether ub was changed since it was last saved to filename (or since its creation)
static char zsvsheet_ui_buffer_modified(const struct zsvsheet_ui_buffer *ub) {
  return ub->undo.pos != ub->undo.saved;
}

void zsvsheet_ui_buffer_delete(struct zsvsheet_ui_buffer *ub) {
  if (ub) {
    zsvsheet_ui_buffer_stop_worker(ub);
    if (ub->ext_on_close)
      ub->ext_on_close(ub->ext_ctx);
    zsvsheet_screen_buffer_delete(ub->buffer);
    if (ub->mutex_inited)
      pthread_mutex_destroy(&ub->mutex);
    if (ub->ixopts)
      ub->ixopts->uib = NULL;
    zsv_index_delete(ub->index);
    free(ub->status);
    if (ub->data_filename)
      unlink(ub->data_filename);
    uib_parse_errs_clear(&ub->parse_errs);
    zsvsheet_edits_clear(&ub->edits);
    zsvsheet_undo_clear(&ub->undo);
    zsvsheet_hidden_cols_clear(&ub->hidden_cols);
    free(ub->data_filename);
    free(ub->filename);
    free(ub);
  }
}

struct zsvsheet_ui_buffer_opts {
  struct zsvsheet_screen_buffer_opts *buff_opts;
  const char *filename;
  const char *data_filename;
  struct zsv_opts zsv_opts; // options to use when opening this file
  char no_rownum_col_offset;
  char write_after_open;
  char transient;
};

struct zsvsheet_ui_buffer *zsvsheet_ui_buffer_new(zsvsheet_screen_buffer_t buffer,
                                                  struct zsvsheet_ui_buffer_opts *uibopts) {
  struct zsvsheet_ui_buffer *uib = calloc(1, sizeof(*uib));
  pthread_mutex_t init = PTHREAD_MUTEX_INITIALIZER;
  if (uib) {
    uib->buffer = buffer;
    uib->mutex_inited = 1;
    uib->data_id = uib->last_data_id = 1;
    memcpy(&uib->mutex, &init, sizeof(init));
    if (!(uibopts && uibopts->no_rownum_col_offset))
      uib->rownum_col_offset = 1;
    if (uibopts) {
      if (uibopts->filename && !(uib->filename = strdup(uibopts->filename))) {
        zsvsheet_ui_buffer_delete(uib);
        return NULL;
      }
      if (uibopts->data_filename && !(uib->data_filename = strdup(uibopts->data_filename))) {
        zsvsheet_ui_buffer_delete(uib);
        return NULL;
      }
      uib->zsv_opts = uibopts->zsv_opts;
      uib->zsv_opts.scan_engine = ZSV_SCAN_ENGINE_COMPAT; // its parsers read cell values (e.g. edit.c)
      uib->write_in_progress = uibopts->write_after_open;
      uib->transient = uibopts->transient;
    }
  }
  return uib;
}

int zsvsheet_ui_buffer_update_cell_attr(struct zsvsheet_ui_buffer *uib) {
  if (uib && uib->buffer && uib->buffer->opts.rows && uib->buffer->cols) {
    size_t row_sz = uib->buffer->cols * sizeof(*uib->buffer->cell_attrs);
    if (uib->get_cell_attrs) {
      if (!uib->buffer->cell_attrs) {
        uib->buffer->cell_attrs = calloc(uib->buffer->opts.rows, row_sz);
        if (!uib->buffer->cell_attrs)
          return ENOMEM;
      }
      memset(uib->buffer->cell_attrs, 0, uib->buffer->opts.rows * row_sz);
      uib->get_cell_attrs(uib->ext_ctx, uib->buffer->cell_attrs, uib->input_offset.row, uib->buff_used_rows,
                          uib->buffer->cols);
    }
  }
  return 0;
}

static int uib_parse_errs_printf(void *uib_parse_errs_ptr, const char *fmt, ...) {
  struct uib_parse_errs *parse_errs = uib_parse_errs_ptr;
  char *err_msg = NULL;
  int n = 0;
  if (parse_errs->count < parse_errs->max) {
    va_list argv;
    va_start(argv, fmt);
    n = vasprintf(&err_msg, fmt, argv);
    va_end(argv);
    if (!(n <= 0 || !err_msg || !*err_msg)) {
      if (!parse_errs->errors)
        parse_errs->errors = (char **)calloc(parse_errs->max + 1, sizeof(*parse_errs->errors));
      if (parse_errs->errors) {
        parse_errs->errors[parse_errs->count++] = err_msg;
        return n;
      }
    }
  } else if (parse_errs->count > 0 && parse_errs->count == parse_errs->max && parse_errs->errors) {
    err_msg = strdup("Additional errors ignored");
    if (err_msg) {
      parse_errs->errors[parse_errs->count++] = err_msg;
      return strlen(err_msg);
    }
  }
  free(err_msg);
  return n;
}

enum zsvsheet_priv_status zsvsheet_ui_buffer_new_blank(struct zsvsheet_ui_buffer **uibp) {
  enum zsvsheet_priv_status status;
  zsvsheet_screen_buffer_t buffer = zsvsheet_screen_buffer_new(1, NULL, &status);
  if (buffer) {
    *uibp = zsvsheet_ui_buffer_new(buffer, NULL);
    return zsvsheet_priv_status_ok;
  }
  return zsvsheet_priv_status_error;
}

void zsvsheet_ui_buffers_delete(struct zsvsheet_ui_buffer *ub) {
  for (struct zsvsheet_ui_buffer *prior; ub; ub = prior) {
    prior = ub->prior;
    zsvsheet_ui_buffer_delete(ub);
  }
}

void zsvsheet_ui_buffer_push(struct zsvsheet_ui_buffer **base, struct zsvsheet_ui_buffer **current,
                             struct zsvsheet_ui_buffer *element) {
  if (*base == NULL)
    *base = *current = element;
  else {
    element->prior = *current;
    *current = element;
  }
}

/*
 * zsvsheet_ui_buffer_pop: pop the top off the stack
 * return 1 if popped, 0 if nothing popped
 * if @popped is non-NULL, set it to the popped element
 * otherwise delete the popped element
 */
int zsvsheet_ui_buffer_pop(struct zsvsheet_ui_buffer **base, struct zsvsheet_ui_buffer **current,
                           struct zsvsheet_ui_buffer **popped) {
  if (*current) {
    struct zsvsheet_ui_buffer *old_current = *current;
    if (old_current->prior)
      *current = old_current->prior;
    else
      *base = NULL;
    if (popped)
      *popped = old_current;
    else
      zsvsheet_ui_buffer_delete(old_current);
    return 1;
  }
  return 0;
}

// Whether the buffer's rows come from a file (else the screen buffer holds them all, e.g. help)
static int zsvsheet_ui_buffer_has_file(const struct zsvsheet_ui_buffer *uib) {
  return uib->data_filename || uib->filename;
}

// Screen columns that precede data column 0: 1 when sheet shows its own row-number column
static size_t zsvsheet_ui_buffer_data_col_offset(const struct zsvsheet_ui_buffer *uib) {
  return !uib->buffer->opts.no_rownum_column;
}

// Screen columns, from column 0, that hold row numbers rather than data: sheet's own, or the
// "Row #" a file carries (a filter, sort or pivot result's, or one a data file starts with)
static size_t zsvsheet_ui_buffer_rownum_cols(const struct zsvsheet_ui_buffer *uib) {
  return zsvsheet_ui_buffer_data_col_offset(uib) + uib->has_row_num;
}

static const char *zsvsheet_ui_buffer_get_header(struct zsvsheet_ui_buffer *uib, size_t col) {
  struct zsvsheet_screen_buffer *sb = uib->buffer;

  return (char *)zsvsheet_screen_buffer_cell_display(sb, 0, col);
}

/* Hidden columns: a view setting of this buffer (see hidden-columns.h). The screen buffer
 * keeps every column, so the display, the cursor and the column searches consult these to
 * stay on the columns a reader can still see */

static int zsvsheet_ui_buffer_col_hidden(const struct zsvsheet_ui_buffer *uib, size_t col) {
  return zsvsheet_hidden_cols_has(&uib->hidden_cols, col);
}

static size_t zsvsheet_ui_buffer_hidden_count(const struct zsvsheet_ui_buffer *uib) {
  return uib->hidden_cols.count;
}

static int zsvsheet_ui_buffer_hide_col(struct zsvsheet_ui_buffer *uib, size_t col) {
  return zsvsheet_hidden_cols_add(&uib->hidden_cols, col);
}

static void zsvsheet_ui_buffer_unhide_col(struct zsvsheet_ui_buffer *uib, size_t col) {
  zsvsheet_hidden_cols_remove(&uib->hidden_cols, col);
}

static void zsvsheet_ui_buffer_unhide_all(struct zsvsheet_ui_buffer *uib) {
  zsvsheet_hidden_cols_clear(&uib->hidden_cols);
}

// The i-th hidden column, by ascending index; (size_t)-1 past the last
static size_t zsvsheet_ui_buffer_hidden_col(const struct zsvsheet_ui_buffer *uib, size_t i) {
  return i < uib->hidden_cols.count ? uib->hidden_cols.cols[i] : (size_t)-1;
}

// First column in [col, end) that is not hidden, else end
static size_t zsvsheet_ui_buffer_visible_col(const struct zsvsheet_ui_buffer *uib, size_t col, size_t end) {
  return zsvsheet_hidden_cols_visible(&uib->hidden_cols, col, end);
}

// Last column before col that is not hidden, else (size_t)-1
static size_t zsvsheet_ui_buffer_visible_col_before(const struct zsvsheet_ui_buffer *uib, size_t col) {
  return zsvsheet_hidden_cols_visible_before(&uib->hidden_cols, col);
}

// How many columns in [from, to) are not hidden
static size_t zsvsheet_ui_buffer_visible_col_count(const struct zsvsheet_ui_buffer *uib, size_t from, size_t to) {
  return zsvsheet_hidden_cols_visible_count(&uib->hidden_cols, from, to);
}
