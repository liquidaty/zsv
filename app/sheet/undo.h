#ifndef ZSVSHEET_UNDO_H
#define ZSVSHEET_UNDO_H

#include <stddef.h>
#include <stdint.h>

#include <zsv.h>
#include "../utils/index.h"
#include "edits.h"
#include "sheet_internal.h"
#include "struct-ops.h"

// Most bytes of temp files a buffer's undo steps hold. The environment variable of the same name
// overrides it, for tests
#define ZSVSHEET_UNDO_MAX_BYTES ((uint64_t)1 << 30)

// What a buffer reads: a file, its index, and the edits not yet in the file
struct zsvsheet_data_state {
  char *data_filename;     // a temp file this state owns; NULL: the buffer's own filename
  struct zsv_index *index; // of the whole file; NULL: not indexed, so read_data() builds one if needed
  struct zsv_opts zsv_opts;
  struct zsvsheet_edits edits;
  struct zsvsheet_input_dimensions dimensions;
  size_t data_id; // identifies the file's content among the states of a buffer; never 0
};

// One change. A row or column insert or delete holds the state on its other side: the one before
// it while it is done, the one after it while it is undone
struct zsvsheet_undo_step {
  struct zsvsheet_data_state *state; // NULL: a cell edit
  struct zsvsheet_struct_op op;      // insert or delete, with `at` its position and `after` 0
  uint64_t data_bytes;               // size of the file the insert or delete read

  // cell edit
  size_t row, col; // raw row, data column
  unsigned char *old_value, *new_value;
  size_t old_len, new_len;
  size_t fresh_data_id; // the data_id of the file that itself holds old_value; 0 if a pending edit did
};

#define ZSVSHEET_UNDO_NONE SIZE_MAX

struct zsvsheet_undo {
  struct zsvsheet_undo_step *items; // oldest first: [0, pos) are done, [pos, count) undone
  size_t count;
  size_t allocated;
  size_t pos;
  size_t saved; // pos at the last save; ZSVSHEET_UNDO_NONE if no undo or redo leads back to it
};

// Make room for one more step, so that zsvsheet_undo_push() cannot fail. Returns 0 or ENOMEM
int zsvsheet_undo_reserve(struct zsvsheet_undo *u);

// Add a step just done, after zsvsheet_undo_reserve(), taking ownership of what it points to. Undone
// steps are dropped, as are the oldest steps if temp files exceed the limit
void zsvsheet_undo_push(struct zsvsheet_undo *u, const struct zsvsheet_undo_step *step);

// Drop the oldest n steps, n <= pos
void zsvsheet_undo_drop_oldest(struct zsvsheet_undo *u, size_t n);

// Drop the oldest steps while temp files exceed the limit, but never the latest insert or delete.
// Returns how many steps were dropped
size_t zsvsheet_undo_trim(struct zsvsheet_undo *u);

void zsvsheet_undo_step_clear(struct zsvsheet_undo_step *step);
void zsvsheet_undo_clear(struct zsvsheet_undo *u);

// Free what st owns, and remove its temp file
void zsvsheet_data_state_clear(struct zsvsheet_data_state *st);

#endif
