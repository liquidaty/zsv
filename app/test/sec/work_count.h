/*
 * Counts the bytes that the parser passes to memory functions, so that a harness can compare work
 * with input size without a clock. Force-include it when compiling src/zsv.c (cc -include work_count.h)
 * and define zsv_work in the harness.
 */
#ifndef ZSV_TEST_WORK_COUNT_H
#define ZSV_TEST_WORK_COUNT_H

#include <stdlib.h>
#include <string.h>

extern unsigned long long zsv_work;

/* the parentheses call the function where libc also defines a macro */
static inline void *work_memmove(void *d, const void *s, size_t n) {
  zsv_work += n;
  return (memmove)(d, s, n);
}
static inline void *work_memcpy(void *d, const void *s, size_t n) {
  zsv_work += n;
  return (memcpy)(d, s, n);
}
static inline void *work_memset(void *d, int c, size_t n) {
  zsv_work += n;
  return (memset)(d, c, n);
}
static inline void *work_memchr(const void *s, int c, size_t n) {
  void *found = (memchr)(s, c, n);
  zsv_work += found ? (size_t)((const char *)found - (const char *)s) + 1 : n;
  return found;
}
static inline size_t work_strlen(const char *s) {
  size_t n = (strlen)(s);
  zsv_work += n;
  return n;
}
static inline void *work_realloc(void *p, size_t n) {
  zsv_work += n;
  return (realloc)(p, n);
}

#undef memmove
#undef memcpy
#undef memset
#undef memchr
#undef strlen
#undef realloc
#define memmove work_memmove
#define memcpy work_memcpy
#define memset work_memset
#define memchr work_memchr
#define strlen work_strlen
#define realloc work_realloc

#endif
