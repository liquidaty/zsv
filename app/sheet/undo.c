#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "undo.h"

void zsvsheet_data_state_clear(struct zsvsheet_data_state *st) {
  zsv_index_delete(st->index);
  if (st->data_filename)
    unlink(st->data_filename);
  free(st->data_filename);
  zsvsheet_edits_clear(&st->edits);
  memset(st, 0, sizeof(*st));
}

void zsvsheet_undo_step_clear(struct zsvsheet_undo_step *step) {
  if (step->state)
    zsvsheet_data_state_clear(step->state);
  free(step->state);
  free(step->old_value);
  free(step->new_value);
  memset(step, 0, sizeof(*step));
}

int zsvsheet_undo_reserve(struct zsvsheet_undo *u) {
  if (u->count < u->allocated)
    return 0;
  size_t n = u->allocated ? u->allocated * 2 : 16;
  if (n < u->allocated || n > SIZE_MAX / sizeof(*u->items))
    return ENOMEM;
  struct zsvsheet_undo_step *items = realloc(u->items, n * sizeof(*items));
  if (!items)
    return ENOMEM;
  u->items = items;
  u->allocated = n;
  return 0;
}

void zsvsheet_undo_drop_oldest(struct zsvsheet_undo *u, size_t n) {
  if (!n)
    return;
  for (size_t i = 0; i < n; i++)
    zsvsheet_undo_step_clear(&u->items[i]);
  memmove(u->items, u->items + n, (u->count - n) * sizeof(*u->items));
  u->count -= n;
  u->pos -= n;
  if (u->saved != ZSVSHEET_UNDO_NONE)
    u->saved = u->saved < n ? ZSVSHEET_UNDO_NONE : u->saved - n;
}

static uint64_t zsvsheet_undo_max_bytes(void) {
  const char *env = getenv("ZSVSHEET_UNDO_MAX_BYTES");
  if (env && *env) {
    char *end;
    errno = 0;
    unsigned long long n = strtoull(env, &end, 10);
    if (!errno && !*end)
      return n;
  }
  return ZSVSHEET_UNDO_MAX_BYTES;
}

size_t zsvsheet_undo_trim(struct zsvsheet_undo *u) {
  const uint64_t max_bytes = zsvsheet_undo_max_bytes();
  uint64_t bytes = 0;
  size_t latest = 0; // the latest insert or delete that is done
  for (size_t i = 0; i < u->count; i++)
    if (u->items[i].state) {
      if (u->items[i].state->data_filename)
        bytes += u->items[i].data_bytes;
      if (i < u->pos)
        latest = i;
    }
  size_t drop = 0;
  for (size_t i = 0; i < latest && bytes > max_bytes; i++)
    if (u->items[i].state && u->items[i].state->data_filename) {
      bytes -= u->items[i].data_bytes;
      drop = i + 1;
    }
  zsvsheet_undo_drop_oldest(u, drop);
  return drop;
}

void zsvsheet_undo_push(struct zsvsheet_undo *u, const struct zsvsheet_undo_step *step) {
  while (u->count > u->pos)
    zsvsheet_undo_step_clear(&u->items[--u->count]);
  if (u->saved != ZSVSHEET_UNDO_NONE && u->saved > u->pos)
    u->saved = ZSVSHEET_UNDO_NONE;
  u->items[u->count++] = *step;
  u->pos = u->count;
  if (step->state)
    zsvsheet_undo_trim(u);
}

void zsvsheet_undo_clear(struct zsvsheet_undo *u) {
  for (size_t i = 0; i < u->count; i++)
    zsvsheet_undo_step_clear(&u->items[i]);
  free(u->items);
  memset(u, 0, sizeof(*u));
}
