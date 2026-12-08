#ifndef NDEBUG
__attribute__((always_inline)) static inline
#endif
  unsigned char *
  zsv_select_cell_clean(struct zsv_select_data *data, unsigned char *utf8_value, char *quoted, size_t *lenp) {

  size_t len = *lenp;
  // to do: option to replace or warn non-printable chars 0 - 31:
  // vectorized scan
  // replace or warn if found
  if (UNLIKELY(data->unescape)) {
    size_t new_len = zsv_strunescape_backslash(utf8_value, len);
    if (new_len != len) {
      *quoted = 1;
      len = new_len;
    }
  }

  if (UNLIKELY(!data->no_trim_whitespace))
    utf8_value = (unsigned char *)zsv_strtrim(utf8_value, &len);

  if (UNLIKELY(data->clean_white))
    len = zsv_strwhite(utf8_value, len, data->whitespace_clean_flags); // to do: zsv_clean

  if (UNLIKELY(data->embedded_lineend && *quoted)) {
    unsigned char *tmp;
    const char *to_replace[] = {"\r\n", "\r", "\n"};
    for (int i = 0; i < 3; i++) {
      while ((tmp = memmem(utf8_value, len, to_replace[i], strlen(to_replace[i])))) {
        if (strlen(to_replace[i]) == 1)
          *tmp = data->embedded_lineend;
        else {
          size_t right_len = utf8_value + len - tmp;
          memmove(tmp + 1, tmp + 2, right_len - 2);
          *tmp = data->embedded_lineend;
          len--;
        }
      }
    }
    if (!data->no_trim_whitespace)
      utf8_value = (unsigned char *)zsv_strtrim(utf8_value, &len);
  }
  *lenp = len;
  return utf8_value;
}

// zsv_select_cell_clean_once(): input cell ix of the current data row, NUL ends stripped and cleaned, from or into
// data->cleaned
ZSV_NOINLINE ZSV_COLD static struct zsv_cell zsv_select_cell_clean_once(struct zsv_select_data *data, unsigned ix,
                                                                        struct zsv_cell cell) {
  struct zsv_select_cleaned *c = ix < data->opts->max_columns ? data->cleaned + ix : NULL;
  if (c && c->row == data->data_row_count)
    return c->cell;
  while (cell.len && *cell.str == '\0')
    cell.str++, cell.len--;
  while (cell.len && cell.str[cell.len - 1] == '\0')
    cell.len--;
  cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
  if (c) {
    c->row = data->data_row_count;
    c->cell = cell;
  }
  return cell;
}

// zsv_select_row_search_hit(): clean_once: data->cleaned is set, a constant where the caller is instantiated for each
static inline char zsv_select_row_search_hit(struct zsv_select_data *data, const char clean_once) {
  if (!data->search_strings
#ifdef HAVE_PCRE2_8
      && !data->search_regexs
#endif
  )
    return 1;

  char have_overwrite = 0;
  unsigned int j = zsv_cell_count(data->parser);
  // Convert all bytes between cells to NUL so we can accurately search the entire row in one goe
  unsigned char *start = NULL;
  unsigned char *end = NULL;
  for (unsigned int i = 0; i < j; i++) {
    struct zsv_cell cell = zsv_get_cell(data->parser, i);
    if (UNLIKELY(cell.overwritten)) { // outside the parse buffer: the per-cell pass below matches it
      have_overwrite = 1;
      continue;
    }
    if (i == 0)
      start = cell.str;
    if (clean_once)
      cell = zsv_select_cell_clean_once(data, i, cell);
    else if (UNLIKELY(data->any_clean != 0))
      cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
    if (end) {
      while (end < cell.str) {
        *end = '\0';
        end++;
      }
    }
    end = cell.str + cell.len;
  }

  if (have_overwrite) {
    for (unsigned int i = 0; i < j; i++) {
      struct zsv_cell cell = zsv_get_cell(data->parser, i);
      if (cell.len) {
        start = cell.str;
        end = cell.str + cell.len;
        for (struct zsv_select_search_str *ss = data->search_strings; ss; ss = ss->next)
          if (ss->value && *ss->value && end > start && memmem(start, end - start, ss->value, ss->len))
            return 1;
#ifdef HAVE_PCRE2_8
        for (struct zsv_select_regex *rs = data->search_regexs; rs; rs = rs->next)
          if (rs->regex && zsv_pcre2_8_match(rs->regex, start, end - start))
            return 1;
#endif
      }
    }
  } else {
    if (end > start) {
      for (struct zsv_select_search_str *ss = data->search_strings; ss; ss = ss->next)
        if (ss->value && *ss->value && end > start && memmem(start, end - start, ss->value, ss->len))
          return 1;

#ifdef HAVE_PCRE2_8
      for (struct zsv_select_regex *rs = data->search_regexs; rs; rs = rs->next)
        if (rs->regex && zsv_pcre2_8_match(rs->regex, start, end - start))
          return 1;
#endif
    }
  }
  return 0;
}

// zsv_select_raw_cell_buff()'s growth path
ZSV_NOINLINE ZSV_COLD static unsigned char *zsv_select_raw_cell_grow(struct zsv_select_data *data, size_t n) {
  unsigned char *b = realloc(data->raw_cell, n);
  if (!b) {
    if (!data->out_of_memory)
      zsv_printerr(1, "Out of memory!");
    data->out_of_memory = data->cancelled = 1;
    return NULL;
  }
  data->raw_cell = b;
  data->raw_cell_size = n;
  return b;
}

/*
 * zsv_select_raw_cell_buff(): data->raw_cell, grown to hold at least n bytes, or NULL (out of memory: select stops
 * with an error)
 */
static inline unsigned char *zsv_select_raw_cell_buff(struct zsv_select_data *data, size_t n) {
  return LIKELY(n <= data->raw_cell_size) ? data->raw_cell : zsv_select_raw_cell_grow(data, n);
}

/*
 * zsv_select_raw_quoted_value(): trim a raw quoted cell from the fast engine (under the fast engine, trimming is
 * select's only cleaning). Returns 0 if the cell is not raw. Otherwise:
 * - a cell that is one quoted value keeps its raw form, which the writer writes as is; returns 1
 * - a cell with text after its closing quote, or no closing quote (unclosed at the end of input), is unquoted as compat
 *   unquotes it; returns 0, for the caller to clean it as a compat cell
 * Changed bytes go to data->raw_cell, so the parser's buffer is unchanged and a repeated output column reads the
 * same cell again. Out of memory: returns 1 with the cell as is (select stops with an error)
 */
static char zsv_select_raw_quoted_value(struct zsv_select_data *data, struct zsv_cell *c) {
  if (!zsv_cell_is_raw_quoted(c))
    return 0;
  size_t len = c->len;
  if (c->str[len - 1] != '"') {
    unsigned char *b = zsv_select_raw_cell_buff(data, len);
    if (!b)
      return 1;
    memcpy(b, c->str, len);
    c->str = b;
    zsv_cell_unquote_raw(c);
    return 0;
  }
  const unsigned char *inner = c->str + 1;
  size_t n = len - 2;
  // zsv_strtrim() trims only ASCII white (<= ' ') and non-ASCII white; any other byte at both ends needs no trim
  if (n == 0 || ((inner[0] - 0x21u) < 0x5Fu && (inner[n - 1] - 0x21u) < 0x5Fu))
    return 1;
  // as compat's cleaning does (zsv_select_output_cell()), NUL bytes at the ends go before white
  while (n && *inner == '\0')
    inner++, n--;
  while (n && inner[n - 1] == '\0')
    n--;
  inner = zsv_strtrim(inner, &n);
  if (n != len - 2) {
    unsigned char *b = zsv_select_raw_cell_buff(data, n + 2);
    if (!b)
      return 1;
    b[0] = '"';
    memcpy(b + 1, inner, n);
    b[n + 1] = '"';
    c->str = b;
    c->len = n + 2;
  }
  return 1;
}

// zsv_select_output_cell(): the i-th output cell after cleaning and --merge fallback.
// The returned bytes live in the parser's row buffer or in data->raw_cell and stay valid
// only until the next cell is cleaned, so callers that retain them must copy before advancing.
// fast_engine: data->fast_engine, and clean_once: data->cleaned is set, constants where the caller is instantiated
// for each
__attribute__((always_inline)) static inline struct zsv_cell zsv_select_output_cell(struct zsv_select_data *data,
                                                                                    unsigned int i,
                                                                                    const char fast_engine,
                                                                                    const char clean_once) {
  struct zsv_cell cell = zsv_get_cell(data->parser, data->out2in[i].ix);
  if (clean_once)
    cell = zsv_select_cell_clean_once(data, data->out2in[i].ix, cell);
  else if (UNLIKELY(data->any_clean != 0)) {
    // fast engine: trimming is the only cleaning (select falls back to compat for the others), and a cell whose
    // first and last bytes are ASCII non-white (0x21..0x7F) and that is not raw quoted needs none
    if (fast_engine && cell.len &&
        (*cell.str == '"' ? zsv_select_raw_quoted_value(data, &cell)
                          : ((cell.str[0] - 0x21u) < 0x5Fu && (cell.str[cell.len - 1] - 0x21u) < 0x5Fu)))
      ; // trimmed, in its raw form, or needs no trim
    else {
      // leading/trailing white may have been converted to NULL for regex search
      while (cell.len && *cell.str == '\0')
        cell.str++, cell.len--;
      while (cell.len && cell.str[cell.len - 1] == '\0')
        cell.len--;
      cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
    }
  }
  if (VERY_UNLIKELY(data->distinct == ZSV_SELECT_DISTINCT_MERGE) && UNLIKELY(cell.len == 0)) {
    for (struct zsv_select_uint_list *ix = data->out2in[i].merge.indexes; ix; ix = ix->next) {
      cell = zsv_get_cell(data->parser, ix->value);
      if (cell.len) {
        if (clean_once)
          cell = zsv_select_cell_clean_once(data, ix->value, cell);
        else if (UNLIKELY(data->any_clean != 0))
          cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
        if (cell.len)
          break;
      }
    }
  }
  return cell;
}

// zsv_select_row_in_population(): advance per-row state (row count, -D countdown) and
// report whether this data row is in the population select operates on, i.e. it survived
// -D and matched -s/--regex-search. Shared by the plain, sampling and counting row
// handlers so they cannot enumerate different row sets
static inline char zsv_select_row_in_population(struct zsv_select_data *data, const char clean_once) {
  data->data_row_count++;
  if (UNLIKELY(data->skip_data_rows)) {
    data->skip_data_rows--;
    return 0;
  }
  return zsv_select_row_search_hit(data, clean_once);
}

// zsv_select_row_limit(): apply -H after each data row, whether or not it was output
__attribute__((always_inline)) static inline void zsv_select_row_limit(struct zsv_select_data *data) {
  if (UNLIKELY(data->data_rows_limit > 0) && data->data_row_count + 1 >= data->data_rows_limit)
    data->cancelled = 1;
  if (UNLIKELY(data->verbose) && data->data_row_count % 25000 == 0)
    fprintf(stderr, "Processed %zu rows\n", data->data_row_count);
}
