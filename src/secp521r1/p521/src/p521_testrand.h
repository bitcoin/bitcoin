/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_TESTRAND_H
#define P521_TESTRAND_H

#include <stdint.h>
#include <string.h>

/* Deterministic SplitMix64 / XorShift128+ PRNG for reproducible tests. */
static uint64_t p521_test_rng_s[2] = { 0x243f6a8885a308d3ULL, 0x13198a2e03707344ULL };

static void p521_testrand_seed(const unsigned char *seed16) {
    uint64_t a = 0, b = 0;
    int i;
    for (i = 0; i < 8; i++) {
        a = (a << 8) | seed16[i];
        b = (b << 8) | seed16[8 + i];
    }
    if (a == 0 && b == 0) a = 1;
    p521_test_rng_s[0] = a;
    p521_test_rng_s[1] = b;
}

static uint64_t p521_testrand64(void) {
    uint64_t s1 = p521_test_rng_s[0];
    const uint64_t s0 = p521_test_rng_s[1];
    p521_test_rng_s[0] = s0;
    s1 ^= s1 << 23;
    p521_test_rng_s[1] = s1 ^ s0 ^ (s1 >> 18) ^ (s0 >> 5);
    return p521_test_rng_s[1] + s0;
}

static uint32_t p521_testrand32(void) {
    return (uint32_t)p521_testrand64();
}

static uint32_t p521_testrand_bits(int bits) {
    if (bits == 0) return 0;
    if (bits >= 32) return p521_testrand32();
    return p521_testrand32() & ((1U << bits) - 1U);
}

static uint32_t p521_testrand_int(uint32_t range) {
    return p521_testrand32() % range;
}

static void p521_testrand_bytes(unsigned char *out, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint64_t v = p521_testrand64();
        int k;
        for (k = 0; k < 8 && i < len; k++, i++) {
            out[i] = (unsigned char)((v >> (8 * k)) & 0xffU);
        }
    }
}

/* Random 66-byte big-endian value with sparse/edge bit patterns mixed with uniform bytes. */
static void p521_testrand_b66_test(unsigned char *out) {
    uint32_t mode = p521_testrand32() & 7U;
    if (mode == 0) {
        /* Uniform 521-bit value (byte 0 in {0x00, 0x01}) */
        p521_testrand_bytes(out, 66);
        out[0] &= 0x01;
    } else if (mode == 1) {
        /* All 0xff or 0x00 with sparse flips */
        memset(out, (p521_testrand32() & 1U) ? 0xff : 0x00, 66);
        out[0] &= 0x01;
        out[p521_testrand_int(66)] ^= (unsigned char)(1U << p521_testrand_bits(3));
        out[0] &= 0x01;
    } else if (mode == 2) {
        /* Small value (1..255 bits) */
        int bits = 1 + (int)p521_testrand_int(260);
        int byte_pos = 65 - (bits >> 3);
        memset(out, 0, 66);
        p521_testrand_bytes(out + byte_pos, (size_t)(66 - byte_pos));
        out[byte_pos] &= (unsigned char)((1U << (bits & 7)) - 1U);
    } else {
        /* Full 528-bit random value */
        p521_testrand_bytes(out, 66);
    }
}

#endif /* P521_TESTRAND_H */
