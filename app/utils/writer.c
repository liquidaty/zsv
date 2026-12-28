/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#include <zsv/utils/writer.h>
#include <zsv/utils/compiler.h>
#include <zsv/utils/os.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

// clang-format off

// return 0 on eof, +1 on error, > 0 if valid utf8 first byte read
static inline char UTF8_charLenC_noerr(int c) {
  char len;
  if (c == EOF) len = 0;
  else if (!(c & 128)) len = 1;
  else if ((c & 224) == 192) len = 2; // 110xxxxx
  else if ((c & 240) == 224) len = 3; // 1110xxxx
  else if ((c & 248) == 240) len = 4; // 11110xxx
  else if ((c & 252) == 248) len = 5; // 111110xx
  else if ((c & 254) == 252) len = 6; // 1111110x
  else len = 1; // error, but we are going to ignore and just call it a 1-byte char
  return len;
}

// clang-format on

static struct zsv_csv_writer_options zsv_csv_writer_default_opts = {0};
static char zsv_writer_default_opts_initd = 0;
void zsv_writer_set_default_opts(struct zsv_csv_writer_options opts) {
  zsv_writer_default_opts_initd = 1;
  zsv_csv_writer_default_opts = opts;
}

struct zsv_csv_writer_options zsv_writer_get_default_opts(void) {
  if (!zsv_writer_default_opts_initd) {
    zsv_writer_default_opts_initd = 1;
    zsv_csv_writer_default_opts.write = (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite;
    zsv_csv_writer_default_opts.stream = stdout;
  }
  return zsv_csv_writer_default_opts;
}

// zsv_csv_quote_len() returns:
// - NULL if no quoting needed
// - buff if buff size was large enough to hold result
// - newly-allocated char * if buff not large enough, and was able to get from heap
// in last case, caller must free
// *quoted_len is set to the length of the quoted value, which may contain NUL, when the result is not NULL
static unsigned char *zsv_csv_quote_len(const unsigned char *utf8_value, size_t len, unsigned char *buff,
                                        size_t buffsize, size_t *quoted_len) {
  char need = 0;
  unsigned quotes = 0;
  for (unsigned int i = 0; i < len; i++) {
    switch (utf8_value[i]) {
    case ',':
    case '\n':
    case '\r':
      need = 1;
      break;
    case '"':
      need = 1;
      quotes++;
      break;
    }
  }
  if (!need)
    return NULL;

  unsigned char *target;
  unsigned mem_length = len + quotes + 3; // str + 2 quotes + terminating null
  if (mem_length < buffsize)
    target = buff;
  else
    target = malloc(mem_length * sizeof(*target));

  if (target) {
    *target = '"';
    if (!quotes)
      memcpy(target + 1, utf8_value, len);
    else {
      for (unsigned int i = 0, j = 1; i < len; i++) {
        if ((target[j++] = utf8_value[i]) == '"')
          target[j++] = '"';
      }
    }
    target[mem_length - 2] = '"';
    target[mem_length - 1] = '\0';
    *quoted_len = mem_length - 1;
  }
  return target;
}

unsigned char *zsv_csv_quote(const unsigned char *utf8_value, size_t len, unsigned char *buff, size_t buffsize) {
  size_t quoted_len;
  return zsv_csv_quote_len(utf8_value, len, buff, buffsize, &quoted_len);
}

// to do: test #define ZSV_OUTPUT_BUFF_SIZE 65536 * 4 * 8
#define ZSV_OUTPUT_BUFF_SIZE 65536 * 4

struct zsv_output_buff {
  char *buff; // will be ZSV_OUTPUT_BUFF_SIZE. to do: option to modify buff size
  size_t (*write)(const void *restrict, size_t size, size_t nitems, void *restrict stream);
  void *stream;
  size_t used;
  uint64_t written;
  unsigned char close_on_delete : 1;
  unsigned char err : 1;   // sticky: a write reported short. See zsv_output_buff_write()
  unsigned char stdio : 1; // `write` is fwrite and `stream` is a FILE*, so ferror() applies
  unsigned char _ : 5;
};

struct zsv_writer_data {
  size_t buffsize;     // corresponds to buf
  unsigned char *buff; // option

  struct zsv_output_buff out;

  void (*table_init)(void *);
  void *table_init_ctx;

  const char *cell_prepend;

  void (*on_row)(void *);
  void *on_row_ctx;

  void (*on_delete)(void *);
  void *on_delete_ctx;

  unsigned char with_bom : 1;
  unsigned char started : 1;
  unsigned char _ : 6;
};

#include <unistd.h> // write

/* `write` has fwrite() semantics: it returns the number of items written, so a
 * short write returns < 1 for our single-item calls. Latch that in `err` --
 * without it an ENOSPC/EPIPE/EBADF is invisible and every command built on this
 * writer exits 0 having emitted nothing. `err` is sticky and reported by
 * zsv_writer_flush()/zsv_writer_delete(), whose signatures already carry a
 * status. `written` counts bytes handed to `write`, so it is left alone. */
static inline void zsv_output_buff_flush(struct zsv_output_buff *b) {
  if (b->used) {
    if (b->write(b->buff, b->used, 1, b->stream) != 1)
      b->err = 1;
    b->written += b->used;
    b->used = 0;
  }
  // an fwrite smaller than stdio's own buffer succeeds now and fails later, so
  // a short write is not on its own sufficient to detect a broken sink
  if (b->stdio && b->stream && ferror((FILE *)b->stream))
    b->err = 1;
}

static inline void zsv_output_buff_write(struct zsv_output_buff *b, const unsigned char *s, size_t n) {
  if (n) {
    if (n + b->used > ZSV_OUTPUT_BUFF_SIZE) {
      zsv_output_buff_flush(b);
      if (n > ZSV_OUTPUT_BUFF_SIZE) { // n too big, so write directly
        if (b->write(s, n, 1, b->stream) != 1)
          b->err = 1;
        b->written += n;
        return;
      }
    }
    // n + used < buff size
    memcpy(b->buff + b->used, s, n);
    b->used += n;
  }
}

void zsv_writer_set_temp_buff(zsv_csv_writer w, unsigned char *buff, size_t buffsize) {
  w->buff = buff;
  w->buffsize = buffsize;
}

static int writer_opts_ok(struct zsv_csv_writer_options *opts) {
  if (opts) {
    if (opts->output_path) {
      if ((opts->write && opts->write != (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite) ||
          (opts->stream && opts->stream != stdout)) {
        fprintf(stderr, "Invalid zsv writer options: non-NULL 'output_path' with invalid 'write' and/or 'stream'\n");
        errno = EINVAL;
        return 0;
      }
    }
  }
  return 1;
}

zsv_csv_writer zsv_writer_new(struct zsv_csv_writer_options *opts) {
  if (!(writer_opts_ok(opts)))
    return NULL;
  struct zsv_writer_data *w = calloc(1, sizeof(*w));
  if (w) {
    if (!(w->out.buff = malloc(ZSV_OUTPUT_BUFF_SIZE)))
      goto zsv_writer_new_err;

    if (!opts) {
      w->out.write = (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite;
      w->out.stream = stdout;
      w->out.stdio = 1;
    } else {
      if (opts->output_path) {
        if (!(w->out.stream = zsv_fopen(opts->output_path, "wb"))) {
          perror(opts->output_path);
          goto zsv_writer_new_err;
        }
        w->out.close_on_delete = 1;
        w->out.write = (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite;
        w->out.stdio = 1;
      } else if (opts->write) {
        w->out.write = opts->write;
        w->out.stream = opts->stream;
        // zsv_writer_get_default_opts() pre-fills write with fwrite, so most
        // commands land here even when the sink is plain stdio (e.g. select's
        // `-o file` sets opts->stream = fopen(...)); without this the
        // ferror()/fflush() checks in flush/delete never run for them
        if (opts->write == (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite)
          w->out.stdio = 1;
      } else {
        w->out.write = (size_t(*)(const void *restrict, size_t, size_t, void *restrict))fwrite;
        w->out.stream = opts->stream ? opts->stream : stdout;
        w->out.stdio = 1;
      }

      w->with_bom = opts->with_bom;
      w->table_init = opts->table_init;
      w->table_init_ctx = opts->table_init_ctx;
      w->on_row = opts->on_row;
      w->on_row_ctx = opts->on_row_ctx;
      w->on_delete = opts->on_delete;
      w->on_delete_ctx = opts->on_delete_ctx;
    }
  }
  return w;

  int e;
zsv_writer_new_err:
  e = errno;
  zsv_writer_delete(w);
  errno = e;
  return NULL;
}

enum zsv_writer_status zsv_writer_flush(zsv_csv_writer w) {
  if (!w)
    return zsv_writer_status_missing_handle;

  zsv_output_buff_flush(&w->out);
  return w->out.err ? zsv_writer_status_error : zsv_writer_status_ok;
}

enum zsv_writer_status zsv_writer_delete(zsv_csv_writer w) {
  if (!w)
    return zsv_writer_status_missing_handle;

  if (w->started)
    zsv_output_buff_write(&w->out, (const unsigned char *)"\n", 1);

  if (w->out.stream && w->out.write && w->out.buff)
    zsv_output_buff_flush(&w->out);

  // for a stream we do not own (typically stdout) nothing else will report a
  // failed write; a stream we do own is covered by fclose() below
  if (w->out.stdio && w->out.stream && !w->out.close_on_delete) {
    if (fflush((FILE *)w->out.stream) || ferror((FILE *)w->out.stream))
      w->out.err = 1;
  }

  if (w->on_delete)
    w->on_delete(w->on_delete_ctx);

  if (w->out.buff)
    free(w->out.buff);

  // fclose reports failures that only surface on the final write of an
  // fwrite-backed stream we own
  int err = w->out.err;
  if (w->out.close_on_delete && w->out.stream) {
    if (fclose(w->out.stream))
      err = 1;
  }

  free(w);
  return err ? zsv_writer_status_error : zsv_writer_status_ok;
}

static inline enum zsv_writer_status zsv_writer_cell_aux(zsv_csv_writer w, const unsigned char *s, size_t len,
                                                         char check_if_needs_quoting) {
  if (len) {
    if (check_if_needs_quoting) {
      size_t quoted_len;
      unsigned char *quoted_s = zsv_csv_quote_len(s, len, w->buff, w->buffsize, &quoted_len);
      if (!quoted_s)
        zsv_output_buff_write(&w->out, s, len);
      else {
        zsv_output_buff_write(&w->out, quoted_s, quoted_len);
        if (!(w->buff && quoted_s == w->buff))
          free(quoted_s);
      }
    } else
      zsv_output_buff_write(&w->out, s, len);
  }
  return zsv_writer_status_ok;
}

uint64_t zsv_writer_cum_bytes_written(zsv_csv_writer w) {
  return (uint64_t)(w->out.used + w->out.written);
}

enum zsv_writer_status zsv_writer_cell(zsv_csv_writer w, char new_row, const unsigned char *s, size_t len,
                                       char check_if_needs_quoting) {
  if (!w)
    return zsv_writer_status_missing_handle;
  if (!w->started) {
    if (w->table_init)
      w->table_init(w->table_init_ctx);
    if (w->with_bom)
      zsv_output_buff_write(&w->out, (const unsigned char *)"\xef\xbb\xbf", 3);
    w->started = 1;
  } else if (new_row) {
    if (VERY_UNLIKELY(w->on_row != NULL))
      w->on_row(w->on_row_ctx);
    zsv_output_buff_write(&w->out, (const unsigned char *)"\n", 1);
  } else
    zsv_output_buff_write(&w->out, (const unsigned char *)",", 1);

  if (VERY_UNLIKELY(w->cell_prepend && *w->cell_prepend)) {
    char *tmp = NULL;
    asprintf(&tmp, "%s%.*s", w->cell_prepend, (int)len, s ? s : (const unsigned char *)"");
    if (!tmp) {
      perror(NULL);
      return zsv_writer_status_error;
    }
    s = (const unsigned char *)tmp;
    len = len + strlen(w->cell_prepend);
    enum zsv_writer_status stat = zsv_writer_cell_aux(w, s, len, 1);
    free(tmp);
    return stat;
  }
  return zsv_writer_cell_aux(w, s, len, check_if_needs_quoting);
}

/*
 * Write an entire row of raw (pre-formatted) cells in a tight loop.
 * Skips per-cell quoting scans, NULL checks, and cell_prepend handling.
 * Cells are written as-is with comma delimiters and a trailing newline.
 * Only valid when cells don't need quoting checks (e.g., raw passthrough
 * from the fast parser where cell.quoted == 0).
 */
enum zsv_writer_status zsv_writer_row_raw(zsv_csv_writer w, const struct zsv_cell *cells, unsigned int count) {
  struct zsv_output_buff *b = &w->out;
  if (!w->started) {
    if (w->table_init)
      w->table_init(w->table_init_ctx);
    if (w->with_bom)
      zsv_output_buff_write(b, (const unsigned char *)"\xef\xbb\xbf", 3);
    w->started = 1;
  } else {
    if (VERY_UNLIKELY(w->on_row != NULL))
      w->on_row(w->on_row_ctx);
    /* Write newline to end the previous row */
    if (LIKELY(1 + b->used <= ZSV_OUTPUT_BUFF_SIZE)) {
      b->buff[b->used++] = '\n';
    } else {
      zsv_output_buff_write(b, (const unsigned char *)"\n", 1);
    }
  }

  for (unsigned int i = 0; i < count; i++) {
    size_t len = cells[i].len;
    size_t need = len + (i > 0 ? 1 : 0); /* +1 for comma delimiter */
    if (LIKELY(need + b->used <= ZSV_OUTPUT_BUFF_SIZE)) {
      /* Fast inline: write comma + cell directly into buffer */
      char *dst = b->buff + b->used;
      if (i > 0)
        *dst++ = ',';
      memcpy(dst, cells[i].str, len);
      b->used += need;
    } else {
      /* Slow path: flush and retry */
      if (i > 0)
        zsv_output_buff_write(b, (const unsigned char *)",", 1);
      zsv_output_buff_write(b, cells[i].str, len);
    }
  }
  return zsv_writer_status_ok;
}

void zsv_writer_cell_prepend(zsv_csv_writer w, const unsigned char *s) {
  w->cell_prepend = (const char *)s;
}

enum zsv_writer_status zsv_writer_cell_Lf(zsv_csv_writer w, char new_row, const char *fmt_spec, long double ldbl) {
  char s[128];
  char fmt[64];
  int n = snprintf(fmt, sizeof(fmt), "%%%sLf", fmt_spec ? fmt_spec : "");
  if (!(n > 0 && n < (int)sizeof(fmt)))
    fprintf(stderr, "Invalid format specifier, should be X for format %%XLf e.g. '.2'\n");
  else {
    n = snprintf(s, sizeof(s), fmt, ldbl);
    if (!(n > 0 && n < (int)sizeof(fmt)))
      fprintf(stderr, "Unable to format value with fmt %s: %Lf\n", fmt, ldbl);
    else
      return zsv_writer_cell(w, new_row, (unsigned char *)s, n, 0);
  }
  zsv_writer_cell(w, new_row, NULL, 0, 0);
  return zsv_writer_status_error;
}

enum zsv_writer_status zsv_writer_cell_blank(zsv_csv_writer w, char new_row) {
  return zsv_writer_cell(w, new_row, (const unsigned char *)"", 0, 0);
}

enum zsv_writer_status zsv_writer_cell_zu(zsv_csv_writer w, char new_row, size_t zu) {
  char s[64];
  int n = snprintf(s, sizeof(s), "%zu", zu);
  if (n < 1 || n >= (int)sizeof(s))
    n = 0; // unexpected overflow
  return zsv_writer_cell(w, new_row, (unsigned char *)s, n, 0);
}

enum zsv_writer_status zsv_writer_cell_s(zsv_csv_writer w, char new_row, const unsigned char *s,
                                         char check_if_needs_quoting) {
  return zsv_writer_cell(w, new_row, s, s ? strlen((const char *)s) : 0, check_if_needs_quoting);
}

/*
 * returns: newly allocated value (caller must free) or NULL
 */
unsigned char *zsv_writer_str_to_csv(const unsigned char *s, size_t len) {
  if (len) {
    unsigned char *csv_s = zsv_csv_quote(s, len, NULL, 0);
    if (csv_s)
      return csv_s;
    csv_s = malloc(len + 1);
    memcpy(csv_s, s, len);
    csv_s[len] = '\0';
    return csv_s;
  }
  return NULL;
}
