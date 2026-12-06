/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ZSV_CELL_UNQUOTE_H
#define ZSV_CELL_UNQUOTE_H

#include <zsv.h>

/*
 * Helpers for cells the fast engine stores raw (quotes kept, quoted == 0), for callers that need a
 * cell's value, such as a header name
 */

/*
 * zsv_cell_is_raw_quoted(): whether the fast engine stored the cell raw. Compat and fixed mode set
 * quoted on any cell with a quote; an overwritten cell holds a value and may point to const memory
 */
static inline int zsv_cell_is_raw_quoted(const struct zsv_cell *c) {
  return c->len >= 2 && !c->quoted && !c->overwritten && c->str[0] == '"';
}

/*
 * zsv_cell_unquote_raw(): unquote a raw quoted cell in place: drop the enclosing quotes and
 * collapse each "" between them, as the compat engine does. Text after the closing quote is kept
 * as is, "" included, where compat collapses "" (the fast engine hands a cell with a quote there to
 * compat). Sets quoted to ZSV_PARSER_QUOTE_CLOSED
 */
static inline void zsv_cell_unquote_raw(struct zsv_cell *c) {
  size_t out = 0;
  char in_quotes = 1;
  for (size_t i = 1; i < c->len; i++) {
    if (in_quotes && c->str[i] == '"') {
      if (i + 1 < c->len && c->str[i + 1] == '"')
        i++;
      else {
        in_quotes = 0;
        continue;
      }
    }
    c->str[out++] = c->str[i];
  }
  c->len = out;
  c->quoted = ZSV_PARSER_QUOTE_CLOSED;
}

#endif
