/*
 * libFuzzer entry point for zsv_parse_bytes().
 *
 * Compiled and driven by libFuzzer / OSS-Fuzz. The harness parses each test
 * input three times:
 *   - Fast engine, in fixed 17-byte chunks, to exercise the buffer-refill
 *     path (the historical bug class lives there).
 *   - Each engine, with the whole input as one chunk. When src/zsv.c is
 *     compiled with -include work_count.h, a run aborts if the parser
 *     passes more than MAX_BYTE_WORK bytes to memory functions per input
 *     byte: a sign that its cost grows faster than the input. The chunked
 *     run is exempt, because each chunk may move the partial row before it.
 *
 * In the row callback, the harness dereferences every byte the parser
 * claims is part of each cell, so an out-of-bounds read or read of an
 * uninitialized byte will be reported by AddressSanitizer or
 * MemorySanitizer respectively.
 *
 * Seed corpus lives in app/test/sec/poc/.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zsv.h"

#define CHUNK_SIZE 17
#define MIN_MAX_ROW_SIZE 4096 /* the limit for chunked runs and for small inputs */
#define MAX_BYTE_WORK 64
#define MIN_WORK_CHECK_SIZE 64 /* fixed costs dominate a smaller input */

unsigned long long zsv_work; /* see work_count.h */

static volatile unsigned int g_sink;

static void row_handler(void *ctx) {
  zsv_parser p = (zsv_parser)ctx;
  size_t n = zsv_cell_count(p);
  for (size_t i = 0; i < n; i++) {
    struct zsv_cell c = zsv_get_cell(p, i);
    /* Touch every byte so OOB / uninit reads are flagged by sanitizers. */
    for (size_t j = 0; j < c.len; j++)
      g_sink += c.str[j];
  }
}

/* parse the input in chunks of chunk_size bytes, or whole if chunk_size is 0 */
static void parse(const uint8_t *data, size_t size, unsigned char scan_engine, size_t chunk_size) {
  struct zsv_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.scan_engine = scan_engine;
  opts.max_columns = 256;
  opts.max_row_size = chunk_size || size < MIN_MAX_ROW_SIZE ? MIN_MAX_ROW_SIZE : (unsigned)size;

  zsv_parser parser = zsv_new(&opts);
  if (!parser)
    return;
  zsv_set_row_handler(parser, row_handler);
  zsv_set_context(parser, parser);

  zsv_work = 0;
  size_t off = 0;
  while (off < size) {
    size_t chunk = size - off;
    if (chunk_size && chunk > chunk_size)
      chunk = chunk_size;
    zsv_parse_bytes(parser, (unsigned char *)data + off, chunk);
    off += chunk;
  }
  zsv_finish(parser);
  if (!chunk_size && size >= MIN_WORK_CHECK_SIZE && zsv_work / size > MAX_BYTE_WORK) {
    fprintf(stderr, "scan engine %u: %llu bytes of work for %zu bytes of input\n", scan_engine, zsv_work, size);
    abort();
  }
  zsv_delete(parser);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  /* Cap input size to keep per-iteration cost bounded. */
  if (size > (1u << 20))
    return 0;

  parse(data, size, ZSV_SCAN_ENGINE_FAST, CHUNK_SIZE);
  parse(data, size, ZSV_SCAN_ENGINE_FAST, 0);
  parse(data, size, ZSV_SCAN_ENGINE_COMPAT, 0);
  return 0;
}
