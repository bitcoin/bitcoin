// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifdef ENABLE_ARM_SHANI

#include <script/pqsb_prefilter.h>

#include <attributes.h>
#include <compat/byteswap.h>

#include <cstddef>
#include <cstdint>

#include <arm_neon.h>

// The rounds of all states have to end up in one straight run of instructions, with the states in registers.
#if defined(__clang__)
#define PQSB_UNROLL _Pragma("clang loop unroll(full)")
#elif defined(__GNUC__)
#define PQSB_UNROLL _Pragma("GCC unroll 64")
#else
#define PQSB_UNROLL
#endif

namespace pqsb::prefilter {
namespace {
/**
 * One compression on N hash states at once, their rounds in turn: a round waits for the round before it, so a
 * single state leaves the unit of the SHA instructions idle most of the time. s0 holds the working variables
 * a to d and s1 holds e to h, and m holds the 16 words of every block.
 */
template <int N>
ALWAYS_INLINE void Compress(uint32x4_t* s0, uint32x4_t* s1, uint32x4_t (*m)[4])
{
    uint32x4_t a[N], e[N];
    for (int l{0}; l < N; ++l) {
        a[l] = s0[l];
        e[l] = s1[l];
    }
    PQSB_UNROLL
    for (int g{0}; g < 16; ++g) {
        const uint32x4_t k{vld1q_u32(&ROUND_CONSTANTS[4 * g])};
        PQSB_UNROLL
        for (int l{0}; l < N; ++l) {
            if (g >= 4) m[l][g & 3] = vsha256su1q_u32(vsha256su0q_u32(m[l][g & 3], m[l][(g + 1) & 3]), m[l][(g + 2) & 3], m[l][(g + 3) & 3]);
            const uint32x4_t w{vaddq_u32(m[l][g & 3], k)};
            const uint32x4_t before{s0[l]};
            s0[l] = vsha256hq_u32(s0[l], s1[l], w);
            s1[l] = vsha256h2q_u32(s1[l], before, w);
        }
    }
    for (int l{0}; l < N; ++l) {
        s0[l] = vaddq_u32(s0[l], a[l]);
        s1[l] = vaddq_u32(s1[l], e[l]);
    }
}

//! The same for a block that all states share, from its message schedule with the round constants added.
template <int N>
ALWAYS_INLINE void CompressShared(uint32x4_t* s0, uint32x4_t* s1, const uint32_t* schedule)
{
    uint32x4_t a[N], e[N];
    for (int l{0}; l < N; ++l) {
        a[l] = s0[l];
        e[l] = s1[l];
    }
    PQSB_UNROLL
    for (int g{0}; g < 16; ++g) {
        const uint32x4_t w{vld1q_u32(&schedule[4 * g])};
        PQSB_UNROLL
        for (int l{0}; l < N; ++l) {
            const uint32x4_t before{s0[l]};
            s0[l] = vsha256hq_u32(s0[l], s1[l], w);
            s1[l] = vsha256h2q_u32(s1[l], before, w);
        }
    }
    for (int l{0}; l < N; ++l) {
        s0[l] = vaddq_u32(s0[l], a[l]);
        s1[l] = vaddq_u32(s1[l], e[l]);
    }
}

//! Words 4 * quad to 4 * quad + 3 of the blocks of a tail with a nonce written in.
ALWAYS_INLINE uint32x4_t TailWords(const Tail& tail, int quad, uint32x4_t high, uint32x4_t low)
{
    uint32x4_t words{vld1q_u32(&tail.words[4 * quad])};
    if (tail.patched >> quad & 1) {
        words = vorrq_u32(words, vorrq_u32(vandq_u32(high, vld1q_u32(&tail.high[4 * quad])), vandq_u32(low, vld1q_u32(&tail.low[4 * quad]))));
    }
    return words;
}

template <int N>
ALWAYS_INLINE void Hash(const Tail& tail, const uint32_t* nonces, uint64_t* digests)
{
    static const uint32_t PADDING[8]{0x80000000, 0, 0, 0, 0, 0, 0, 256};
    uint32x4_t s0[N], s1[N], m[N][4], high[N], low[N];
    for (int l{0}; l < N; ++l) {
        // The message has the nonce least significant byte first, and SHA-256 reads words most significant byte first.
        const uint32_t x{internal_bswap_32(nonces[l])};
        high[l] = vdupq_n_u32(x >> tail.shift);
        low[l] = vdupq_n_u32(tail.shift ? x << (32 - tail.shift) : 0);
        s0[l] = vld1q_u32(&tail.midstate[0]);
        s1[l] = vld1q_u32(&tail.midstate[4]);
        for (int q{0}; q < 4; ++q) m[l][q] = TailWords(tail, q, high[l], low[l]);
    }
    Compress<N>(s0, s1, m);
    if (tail.count == 2) {
        if (tail.shared_second) {
            CompressShared<N>(s0, s1, tail.schedule);
        } else {
            for (int l{0}; l < N; ++l) {
                for (int q{0}; q < 4; ++q) m[l][q] = TailWords(tail, 4 + q, high[l], low[l]);
            }
            Compress<N>(s0, s1, m);
        }
    }
    // The second hash: its message is the first hash, a to h, and the padding of a message of 32 bytes.
    for (int l{0}; l < N; ++l) {
        m[l][0] = s0[l];
        m[l][1] = s1[l];
        m[l][2] = vld1q_u32(&PADDING[0]);
        m[l][3] = vld1q_u32(&PADDING[4]);
        s0[l] = vld1q_u32(&INITIAL_STATE[0]);
        s1[l] = vld1q_u32(&INITIAL_STATE[4]);
    }
    Compress<N>(s0, s1, m);
    // Read as a number, the digest starts with a: a and b make its most significant limb, g and h its least significant one.
    for (int l{0}; l < N; ++l) {
        digests[4 * l + 3] = uint64_t{vgetq_lane_u32(s0[l], 0)} << 32 | vgetq_lane_u32(s0[l], 1);
        digests[4 * l + 2] = uint64_t{vgetq_lane_u32(s0[l], 2)} << 32 | vgetq_lane_u32(s0[l], 3);
        digests[4 * l + 1] = uint64_t{vgetq_lane_u32(s1[l], 0)} << 32 | vgetq_lane_u32(s1[l], 1);
        digests[4 * l] = uint64_t{vgetq_lane_u32(s1[l], 2)} << 32 | vgetq_lane_u32(s1[l], 3);
    }
}
} // namespace

// Four states were faster than two and than three on the CPUs measured, Neoverse N1 and V2.
void HashArmShani(const Tail& tail, const uint32_t* nonces, uint64_t* digests) { Hash<4>(tail, nonces, digests); }

void TransformArmShani(uint32_t* state, const unsigned char* blocks, size_t count)
{
    uint32x4_t s0{vld1q_u32(&state[0])}, s1{vld1q_u32(&state[4])};
    for (; count > 0; --count, blocks += 64) {
        uint32x4_t m[1][4];
        for (int q{0}; q < 4; ++q) m[0][q] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(blocks + 16 * q)));
        Compress<1>(&s0, &s1, m);
    }
    vst1q_u32(&state[0], s0);
    vst1q_u32(&state[4], s1);
}
} // namespace pqsb::prefilter

#endif // ENABLE_ARM_SHANI
