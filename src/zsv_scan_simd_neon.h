/*
 * SIMD abstraction for the fast CSV scanner — aarch64 NEON.
 *
 * Provides the platform-specific primitives used by zsv_scan_delim_fast.c:
 *   fast_vec_t            — broadcast vector type
 *   fast_vec_set1()       — broadcast a byte to all lanes
 *   fast_cmpeq_64()       — compare 64 bytes against one value → 64-bit mask
 *   fast_scan_block()     — load 64 bytes once, compare against 4 values
 *   fast_prefix_xor()     — cumulative XOR (quote state propagation)
 *   fast_clear_lowest()   — clear lowest set bit
 */

#ifndef ZSV_SCAN_SIMD_NEON_H
#define ZSV_SCAN_SIMD_NEON_H

#include <arm_neon.h>
#include <stdint.h>

typedef uint8x16_t fast_vec_t;

static inline fast_vec_t fast_vec_set1(unsigned char c) {
  return vdupq_n_u8(c);
}

/* NEON has no native movemask — emulate with weighted horizontal add. */
__attribute__((always_inline)) static inline uint16_t fast_neon_movemask(uint8x16_t input) {
  static const uint8_t weights[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
  const uint8x16_t bit_weights = vld1q_u8(weights);
  uint8x16_t masked = vandq_u8(input, bit_weights);
  return (uint16_t)vaddv_u8(vget_low_u8(masked)) | ((uint16_t)vaddv_u8(vget_high_u8(masked)) << 8);
}

/* Compare 64 bytes against broadcast vector, return 64-bit bitmask. */
__attribute__((always_inline)) static inline uint64_t fast_cmpeq_64(const unsigned char *p, fast_vec_t v) {
  uint64_t mask = 0;
  for (int i = 0; i < 4; i++) {
    uint8x16_t b = vld1q_u8(p + i * 16);
    mask |= (uint64_t)fast_neon_movemask(vceqq_u8(b, v)) << (i * 16);
  }
  return mask;
}

/*
 * Load 64 bytes once, compare against 4 broadcast vectors, produce 4 masks.
 * Avoids redundant loads vs calling fast_cmpeq_64 four times.
 */
__attribute__((always_inline)) static inline void fast_scan_block(const unsigned char *p, fast_vec_t v0, fast_vec_t v1,
                                                                  fast_vec_t v2, fast_vec_t v3, uint64_t *m0,
                                                                  uint64_t *m1, uint64_t *m2, uint64_t *m3) {
  *m0 = 0;
  *m1 = 0;
  *m2 = 0;
  *m3 = 0;
  for (int i = 0; i < 4; i++) {
    uint8x16_t b = vld1q_u8(p + i * 16);
    unsigned shift = i * 16;
    *m0 |= (uint64_t)fast_neon_movemask(vceqq_u8(b, v0)) << shift;
    *m1 |= (uint64_t)fast_neon_movemask(vceqq_u8(b, v1)) << shift;
    *m2 |= (uint64_t)fast_neon_movemask(vceqq_u8(b, v2)) << shift;
    *m3 |= (uint64_t)fast_neon_movemask(vceqq_u8(b, v3)) << shift;
  }
}

/*
 * fast_scan_block() with each 64-bit mask built by one pairwise-add reduction over the four
 * 16-byte compares, in place of four fast_neon_movemask() calls. Same masks, fewer instructions.
 */
#define FAST_HAVE_SCAN_BLOCK_PAIRED 1

__attribute__((always_inline)) static inline uint64_t fast_neon_mask64(uint8x16_t c0, uint8x16_t c1, uint8x16_t c2,
                                                                       uint8x16_t c3, uint8x16_t bit_weights) {
  uint8x16_t s = vpaddq_u8(vpaddq_u8(vandq_u8(c0, bit_weights), vandq_u8(c1, bit_weights)),
                           vpaddq_u8(vandq_u8(c2, bit_weights), vandq_u8(c3, bit_weights)));
  s = vpaddq_u8(s, s);
  return vgetq_lane_u64(vreinterpretq_u64_u8(s), 0);
}

__attribute__((always_inline)) static inline void fast_scan_block_paired(const unsigned char *p, fast_vec_t v0,
                                                                         fast_vec_t v1, fast_vec_t v2, fast_vec_t v3,
                                                                         uint64_t *m0, uint64_t *m1, uint64_t *m2,
                                                                         uint64_t *m3) {
  static const uint8_t weights[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
  const uint8x16_t bw = vld1q_u8(weights);
  uint8x16_t b0 = vld1q_u8(p), b1 = vld1q_u8(p + 16), b2 = vld1q_u8(p + 32), b3 = vld1q_u8(p + 48);
  *m0 = fast_neon_mask64(vceqq_u8(b0, v0), vceqq_u8(b1, v0), vceqq_u8(b2, v0), vceqq_u8(b3, v0), bw);
  *m1 = fast_neon_mask64(vceqq_u8(b0, v1), vceqq_u8(b1, v1), vceqq_u8(b2, v1), vceqq_u8(b3, v1), bw);
  *m2 = fast_neon_mask64(vceqq_u8(b0, v2), vceqq_u8(b1, v2), vceqq_u8(b2, v2), vceqq_u8(b3, v2), bw);
  *m3 = fast_neon_mask64(vceqq_u8(b0, v3), vceqq_u8(b1, v3), vceqq_u8(b2, v3), vceqq_u8(b3, v3), bw);
}

/* Cumulative XOR (prefix XOR) — portable 6-round shift-XOR cascade. */
__attribute__((always_inline)) static inline uint64_t fast_prefix_xor(uint64_t x) {
  x ^= x << 1;
  x ^= x << 2;
  x ^= x << 4;
  x ^= x << 8;
  x ^= x << 16;
  x ^= x << 32;
  return x;
}

/* Clear lowest set bit — portable fallback. */
__attribute__((always_inline)) static inline uint64_t fast_clear_lowest(uint64_t x) {
  return x & (x - 1);
}

#endif /* ZSV_SCAN_SIMD_NEON_H */
