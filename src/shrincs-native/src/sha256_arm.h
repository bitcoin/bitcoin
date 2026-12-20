#ifndef SHRINCS_SHA256_ARM_H
#define SHRINCS_SHA256_ARM_H

#include <arm_neon.h>

static inline void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
    uint32x4_t abcd = vld1q_u32(state);
    uint32x4_t efgh = vld1q_u32(state + 4);
    uint32x4_t w[4];
    for (int i = 0; i < 4; ++i) {
        w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 16 * i)));
    }

    /* Four rounds per step. Both halves need the original ABCD. */
#ifdef __clang__
#pragma clang loop unroll(full)
#else
#pragma GCC unroll 16
#endif
    for (int i = 0; i < 16; ++i) {
        int j = i % 4;
        uint32x4_t wk = vaddq_u32(w[j], vld1q_u32(SHA256_K + 4 * i));
        uint32x4_t old_abcd = abcd;
        abcd = vsha256hq_u32(abcd, efgh, wk);
        efgh = vsha256h2q_u32(efgh, old_abcd, wk);
        if (i < 12) {
            uint32x4_t partial = vsha256su0q_u32(w[j], w[(j + 1) % 4]);
            w[j] = vsha256su1q_u32(partial, w[(j + 2) % 4], w[(j + 3) % 4]);
        }
    }
    vst1q_u32(state, vaddq_u32(abcd, vld1q_u32(state)));
    vst1q_u32(state + 4, vaddq_u32(efgh, vld1q_u32(state + 4)));
}

#endif
