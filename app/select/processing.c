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

// zsv_select_overwrites_on(): an overwrite source is set (-1, or opts->overwrite)
static char zsv_select_overwrites_on(const struct zsv_opts *opts) {
#ifdef ZSV_EXTRAS
  struct zsv_opt_overwrite none = {0};
  return opts->overwrite_auto || memcmp(&opts->overwrite, &none, sizeof(none)) != 0;
#else
  (void)opts;
  return 0;
#endif
}

// zsv_select_cleaned_delete(): free data->cleaned (max_columns entries) and each entry's buffer
static void zsv_select_cleaned_delete(struct zsv_select_cleaned *cleaned, unsigned max) {
  if (cleaned)
    for (unsigned i = 0; i < max; i++)
      free(cleaned[i].buf);
  free(cleaned);
}

// zsv_select_strip_nul_ends(): cell without the NUL bytes at its ends, for zsv_select_cell_clean_once().
// zsv_select_output_cell() strips them inline: a call there, out of line, cost 3% more instructions per row
static inline struct zsv_cell zsv_select_strip_nul_ends(struct zsv_cell cell) {
  while (cell.len && *cell.str == '\0')
    cell.str++, cell.len--;
  while (cell.len && cell.str[cell.len - 1] == '\0')
    cell.len--;
  return cell;
}

// zsv_select_search_reads_raw(): whether the search of the current data row reads each cell as zsv_get_cell() returns
// it: the per-cell pass of zsv_select_row_search_hit(), for a row with an overwrite
static char zsv_select_search_reads_raw(struct zsv_select_data *data) {
  return (data->search_strings
#ifdef HAVE_PCRE2_8
          || data->search_regexs
#endif
          ) &&
         zsv_row_overwrite_status(data->parser) == zsv_row_overwrite_this_row;
}

/*
 * zsv_select_cell_clean_entry(): fill cache entry c for the data row numbered row with cell, as the input cell (or
 * overwrite value) zsv_get_cell() returns. The search value is cleaned in place; with pad, the cell's other bytes are
 * then set to NUL, so a search that reads the cell as zsv_get_cell() returns it sees only the cleaned value. The output
 * value of a cell with a NUL byte at an end (possible with -W, which keeps the bytes trimming would remove) differs, so
 * it is cleaned from a copy in the entry's own buffer
 */
static void zsv_select_cell_clean_entry(struct zsv_select_data *data, struct zsv_select_cleaned *c, size_t row,
                                        struct zsv_cell cell, char pad) {
  c->row = row;
  struct zsv_cell out = cell;
  char copied = 0;
  if (cell.len && (!cell.str[0] || !cell.str[cell.len - 1])) {
    if (c->buf_size < cell.len) {
      unsigned char *b = realloc(c->buf, cell.len);
      if (!b) {
        if (!data->out_of_memory)
          zsv_printerr(1, "Out of memory!");
        data->out_of_memory = data->cancelled = 1;
        c->cell = c->out = cell; // uncleaned; select stops with an error
        return;
      }
      c->buf = b;
      c->buf_size = cell.len;
    }
    out.str = memcpy(c->buf, cell.str, cell.len);
    out = zsv_select_strip_nul_ends(out);
    out.str = zsv_select_cell_clean(data, out.str, &out.quoted, &out.len);
    copied = 1;
  }
  unsigned char *raw = cell.str; // NULL for an empty cell
  size_t raw_len = cell.len;
  cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
  if (pad && raw) { // the cleaned value lies within the raw bytes
    size_t before = cell.str - raw;
    memset(raw, 0, before);
    memset(cell.str + cell.len, 0, raw_len - before - cell.len);
  }
  c->cell = cell;
  c->out = copied ? out : cell;
}

/*
 * zsv_select_cell_clean_once(): input cell ix of the current data row, cleaned once however often the row reads it
 * (data->cleaned is set). Returns the value each reader saw before the cache existed:
 * - output (output = 1): NUL bytes stripped from the ends, then cleaned
 * - a search and --merge (output = 0): cleaned as it is, so a search can match a NUL byte at a cell's end
 * Keep in step with zsv_select_cell_clean_once() in select-pull.c, which has no NUL handling: its output reads a cell
 * as its search does, and its search matches each cleaned cell on its own
 */
ZSV_NOINLINE ZSV_COLD static struct zsv_cell zsv_select_cell_clean_once(struct zsv_select_data *data, unsigned ix,
                                                                        struct zsv_cell cell, const char output) {
  struct zsv_select_cleaned *c = ix < data->opts->max_columns ? data->cleaned + ix : NULL;
  if (!c) { // past the cache: clean on each read, as without it
    if (output)
      cell = zsv_select_strip_nul_ends(cell);
    cell.str = zsv_select_cell_clean(data, cell.str, &cell.quoted, &cell.len);
    return cell;
  }
  if (c->row != data->data_row_count)
    zsv_select_cell_clean_entry(data, c, data->data_row_count, cell, zsv_select_search_reads_raw(data));
  return output ? c->out : c->cell;
}

/*
 * zsv_select_row_clean_overwrites(): before a data row handler with data->cleaned processes the row: if its search
 * reads each cell raw (zsv_select_search_reads_raw()), clean the row's overwritten cells into the cache. The first
 * pass of zsv_select_row_search_hit() skips them, and its per-cell pass reads them raw. An overwrite value is the
 * parser's copy for this row, so cleaning it in place is safe
 */
ZSV_NOINLINE ZSV_COLD static void zsv_select_row_clean_overwrites(struct zsv_select_data *data) {
  if (!zsv_select_search_reads_raw(data))
    return;
  unsigned j = zsv_cell_count(data->parser);
  for (unsigned i = 0; i < j && i < data->opts->max_columns; i++) {
    struct zsv_cell cell = zsv_get_cell(data->parser, i);
    if (cell.overwritten) // the row handler counts the row next
      zsv_select_cell_clean_entry(data, data->cleaned + i, data->data_row_count + 1, cell, 1);
  }
}

// zsv_select_row_search_hit(): whether the current data row matches a -s or --regex-search (1 without either).
// clean_once (data->cleaned is set) is a constant: each caller is instantiated once per value. Plain static inline:
// GCC inlines it into each row handler anyway, and always_inline changed those handlers' code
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
      cell = zsv_select_cell_clean_once(data, i, cell, 0);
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
// fast_engine (data->fast_engine) and clean_once (data->cleaned is set) are constants: each caller is instantiated
// once per value, so always_inline
__attribute__((always_inline)) static inline struct zsv_cell zsv_select_output_cell(struct zsv_select_data *data,
                                                                                    unsigned int i,
                                                                                    const char fast_engine,
                                                                                    const char clean_once) {
  struct zsv_cell cell = zsv_get_cell(data->parser, data->out2in[i].ix);
  if (clean_once)
    cell = zsv_select_cell_clean_once(data, data->out2in[i].ix, cell, 1);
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
          cell = zsv_select_cell_clean_once(data, ix->value, cell, 0);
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
// handlers so they cannot enumerate different row sets. clean_once and inlining: as for zsv_select_row_search_hit().
// The count pass of --sample-size passes 0 and the output pass passes data->cleaned != NULL: both search the same
// cleaned bytes
static inline char zsv_select_row_in_population(struct zsv_select_data *data, const char clean_once) {
  data->data_row_count++;
  if (UNLIKELY(data->skip_data_rows)) {
    data->skip_data_rows--;
    return 0;
  }
  return zsv_select_row_search_hit(data, clean_once);
}

// zsv_select_row_limit(): apply -H after each data row, whether or not it was output. always_inline: an out-of-line
// copy in __text moved the row handlers after it and cost cycles with no change in instructions
__attribute__((always_inline)) static inline void zsv_select_row_limit(struct zsv_select_data *data) {
  if (UNLIKELY(data->data_rows_limit > 0) && data->data_row_count + 1 >= data->data_rows_limit)
    data->cancelled = 1;
  if (UNLIKELY(data->verbose) && data->data_row_count % 25000 == 0)
    fprintf(stderr, "Processed %zu rows\n", data->data_row_count);
}
