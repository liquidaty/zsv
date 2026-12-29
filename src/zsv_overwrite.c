/*
 * Copyright (C) 2021 Tai Chi Minh Ralph Eastwood (self), Matt Wong (Guarnerix Inc dba Liquidaty)
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

/*
 * A parser's overwrite row buffer: zsv_overwrite_load() reads one row's entries from the overwrite source, so that
 * zsv_get_cell_with_overwrite() (zsv_internal.c) can return them in any read order. Included by zsv_internal.c, after
 * struct zsv_scanner, when ZSV_EXTRAS is defined
 */

#define ZSV_OVERWRITE_NO_ROW SIZE_MAX

// an overwrite for a column 64 or above
struct zsv_overwrite_entry {
  size_t col_ix;
  size_t offset; // of the value in zsv_overwrite.row_buf.values
  size_t len;
  char quoted;
};

// zsv_overwrite_load()'s growth path: room for len more value bytes and, if entry, one more entry. Returns 0 if out
// of memory
ZSV_NOINLINE ZSV_COLD static int zsv_overwrite_grow(struct zsv_overwrite *ow, size_t len, char entry, uint64_t mask) {
  if (entry && ow->row_buf.count == ow->row_buf.allocated) {
    size_t n = ow->row_buf.allocated ? ow->row_buf.allocated * 2 : 8;
    struct zsv_overwrite_entry *e = n > SIZE_MAX / sizeof(*e) ? NULL : realloc(ow->row_buf.entries, n * sizeof(*e));
    if (!e)
      return 0;
    ow->row_buf.entries = e;
    ow->row_buf.allocated = n;
  }
  if (!ow->row_buf.values || len >= ow->row_buf.values_allocated - ow->row_buf.values_len) {
    if (len > SIZE_MAX / 2 - 32 - ow->row_buf.values_len)
      return 0;
    size_t n = (ow->row_buf.values_len + len) * 2 + 32;
    unsigned char *v = malloc(n);
    if (!v)
      return 0;
    if (ow->row_buf.values) {
      memcpy(v, ow->row_buf.values, ow->row_buf.values_len);
      for (unsigned c = 0; c < 64; c++) // the loaded slots point into the old buffer
        if ((mask >> c) & 1)
          ow->row_buf.slot[c].str = v + (ow->row_buf.slot[c].str - ow->row_buf.values);
      free(ow->row_buf.values);
    }
    ow->row_buf.values = v;
    ow->row_buf.values_allocated = n;
  }
  return 1;
}

// copy n bytes without a library call for short values (no read past src + n)
static inline void zsv_overwrite_copy(unsigned char *dst, const unsigned char *src, size_t n) {
  if (n >= 8 && n <= 16) {
    memcpy(dst, src, 8);
    memcpy(dst + n - 8, src + n - 8, 8);
  } else if (n >= 4 && n < 8) {
    memcpy(dst, src, 4);
    memcpy(dst + n - 4, src + n - 4, 4);
  } else if (n < 4) {
    if (n) {
      dst[0] = src[0];
      dst[n / 2] = src[n / 2];
      dst[n - 1] = src[n - 1];
    }
  } else
    memcpy(dst, src, n);
}

static int zsv_overwrite_entry_cmp(const void *a, const void *b) {
  const struct zsv_overwrite_entry *x = a, *y = b;
  return x->col_ix != y->col_ix ? (x->col_ix > y->col_ix ? 1 : -1) : (x->offset > y->offset) - (x->offset < y->offset);
}

// zsv_overwrite_load()'s path for entries that did not arrive in column order: sort them, and keep the first to arrive
// for each column
ZSV_NOINLINE ZSV_COLD static void zsv_overwrite_sort(struct zsv_overwrite *ow) {
  struct zsv_overwrite_entry *e = ow->row_buf.entries;
  size_t count = 1;
  qsort(e, ow->row_buf.count, sizeof(*e), zsv_overwrite_entry_cmp);
  for (size_t i = 1; i < ow->row_buf.count; i++)
    if (e[i].col_ix != e[count - 1].col_ix)
      e[count++] = e[i];
  ow->row_buf.count = count;
}

// zsv_overwrite_load()'s path for a source that failed, and printed the cause: abort the parse (see
// zsv_cancelled_status())
ZSV_NOINLINE static void zsv_overwrite_source_failed(zsv_parser parser) {
  if (!parser->overwrite.source_failed) {
    parser->overwrite.source_failed = 1;
    zsv_abort(parser);
  }
}

/*
 * Load row row_ix's overwrites: skip the source's entries for earlier rows, then copy each of this row's values into
 * row_buf.values. Columns 0-63 go to their slot and set their mask bit; higher columns go to the entries, which are
 * sorted at the end if they did not arrive in order. A later entry for a loaded column is dropped. Out of memory prints
 * a message once and aborts the parse (see zsv_cancelled_status()), as does a source that cannot supply an entry; the
 * entries loaded so far stay. Sets next_row, and installs zsv_get_cell_1() when no overwrites are left.
 *
 * A source that fails clears have as well as returning an error (see struct zsv_opt_overwrite), so the status is
 * examined only where have is 0, on the branch that ends the loop either way: no instruction per entry
 */
ZSV_NOINLINE static void zsv_overwrite_load(zsv_parser parser, size_t row_ix) {
  struct zsv_overwrite *ow = &parser->overwrite;
  struct zsv_overwrite_data *od = &ow->odata;
  ow->row_buf.row_ix = row_ix;
  enum zsv_status stat;
  while (od->have && od->row_ix < row_ix) {
    stat = ow->next(ow->ctx, od);
    if (VERY_UNLIKELY(!od->have)) {
      if (VERY_UNLIKELY(stat != zsv_status_ok))
        zsv_overwrite_source_failed(parser);
      break;
    }
  }
  size_t used = 0;
  uint64_t mask = 0;
  char unsorted = 0; // an entry's column is below that of the entry before it
  ow->row_buf.count = 0;
  unsigned char *values = ow->row_buf.values;
  size_t vroom = values ? ow->row_buf.values_allocated : 0;
  while (od->have && od->row_ix == row_ix) {
    size_t col = od->col_ix, len = od->val.len;
    struct zsv_overwrite_entry *e;
    if (VERY_LIKELY(col < 64)) {
      uint64_t bit = (uint64_t)1 << col;
      if (mask & bit)
        goto next_entry; // a later entry for a loaded column
      if (UNLIKELY(len >= vroom - used)) {
        ow->row_buf.values_len = used;
        if (!zsv_overwrite_grow(ow, len, 0, mask))
          goto out_of_memory;
        values = ow->row_buf.values, vroom = ow->row_buf.values_allocated;
      }
      mask |= bit;
      struct zsv_cell *c = &ow->row_buf.slot[col];
      c->str = values + used;
      c->len = len;
      c->quoted = (char)(od->val.quoted | ZSV_PARSER_QUOTE_NEEDED);
      c->overwritten = 1;
      zsv_overwrite_copy(values + used, od->val.str, len);
      used += len;
      goto next_entry;
    } else {
      size_t i = ow->row_buf.count;
      if (i > 0 && ow->row_buf.entries[i - 1].col_ix >= col) {
        if (ow->row_buf.entries[i - 1].col_ix == col)
          goto next_entry;
        unsorted = 1;
      }
      if (UNLIKELY(ow->row_buf.count == ow->row_buf.allocated || len >= vroom - used)) {
        ow->row_buf.values_len = used;
        if (!zsv_overwrite_grow(ow, len, 1, mask))
          goto out_of_memory;
        values = ow->row_buf.values, vroom = ow->row_buf.values_allocated;
      }
      ow->row_buf.count++;
      e = &ow->row_buf.entries[i];
    }
    e->col_ix = col;
    e->offset = used;
    e->len = len;
    e->quoted = (char)(od->val.quoted | ZSV_PARSER_QUOTE_NEEDED);
    zsv_overwrite_copy(values + used, od->val.str, len);
    used += len + 1; // + 1: each entry has its own offset, by which zsv_overwrite_sort() knows their order of arrival
    goto next_entry;
  out_of_memory:
    if (!ow->out_of_memory) {
      parser->errprintf(parser->errf, "Out of memory!\n");
      ow->out_of_memory = 1;
      zsv_abort(parser);
    }
  next_entry:
    stat = ow->next(ow->ctx, od);
    if (VERY_UNLIKELY(!od->have)) {
      if (VERY_UNLIKELY(stat != zsv_status_ok))
        zsv_overwrite_source_failed(parser);
      break;
    }
  }
  if (UNLIKELY(unsorted))
    zsv_overwrite_sort(ow);
  ow->row_buf.values_len = used;
  ow->row_buf.mask = mask;
  ow->next_row = mask || ow->row_buf.count ? row_ix : od->have ? od->row_ix : ZSV_OVERWRITE_NO_ROW;
  if (ow->next_row == ZSV_OVERWRITE_NO_ROW)
    parser->get_cell = zsv_get_cell_1;
}

// the loaded row's entry for col_ix (64 or above), or NULL. The entries hold distinct columns >= 64 in order, so
// entry i has a column >= i + 64: col_ix can only be at an index <= col_ix - 64, and is there when every column from
// 64 up to col_ix has an entry
static inline const struct zsv_overwrite_entry *zsv_overwrite_find(const struct zsv_overwrite *ow, size_t col_ix) {
  const struct zsv_overwrite_entry *e = ow->row_buf.entries;
  size_t lo = 0, hi = ow->row_buf.count, top = col_ix - 64;
  if (top < hi) {
    if (e[top].col_ix == col_ix)
      return e + top;
    hi = top;
  }
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (e[mid].col_ix < col_ix)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < ow->row_buf.count && e[lo].col_ix == col_ix ? e + lo : NULL;
}

// zsv_get_cell_with_overwrite() at a row's first read that may have overwrites: load the row, then read the cell.
// Out of line so that the reader stays a leaf function
ZSV_NOINLINE static struct zsv_cell zsv_get_cell_overwrite_load(zsv_parser parser, size_t col_ix) {
  zsv_overwrite_load(parser, parser->data_row_count);
  return parser->get_cell(parser, col_ix);
}
