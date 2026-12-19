// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(ENABLE_SSE41) && defined(ENABLE_X86_SHANI)

#include <script/pqsb_prefilter.h>

#include <attributes.h>
#include <compat/byteswap.h>

#include <cstddef>
#include <cstdint>

#include <immintrin.h>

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
ALWAYS_INLINE __m128i Load(const uint32_t* words) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(words)); }

ALWAYS_INLINE __m128i Set(uint32_t e3, uint32_t e2, uint32_t e1, uint32_t e0)
{
    return _mm_set_epi32(static_cast<int>(e3), static_cast<int>(e2), static_cast<int>(e1), static_cast<int>(e0));
}

/**
 * One compression on N hash states at once, their rounds in turn: a round waits for the round before it, so a
 * single state leaves the unit of the SHA instructions idle most of the time. s0 holds the working variables
 * a, b, e and f and s1 holds c, d, g and h, as the instructions take them, and m holds the 16 words of every block.
 */
template <int N>
ALWAYS_INLINE void Compress(__m128i* s0, __m128i* s1, __m128i (*m)[4])
{
    __m128i a[N], c[N];
    for (int l{0}; l < N; ++l) {
        a[l] = s0[l];
        c[l] = s1[l];
    }
    PQSB_UNROLL
    for (int g{0}; g < 16; ++g) {
        const __m128i k{Load(&ROUND_CONSTANTS[4 * g])};
        PQSB_UNROLL
        for (int l{0}; l < N; ++l) {
            if (g >= 4) {
                __m128i x{_mm_sha256msg1_epu32(m[l][g & 3], m[l][(g + 1) & 3])};
                x = _mm_add_epi32(x, _mm_alignr_epi8(m[l][(g + 3) & 3], m[l][(g + 2) & 3], 4));
                m[l][g & 3] = _mm_sha256msg2_epu32(x, m[l][(g + 3) & 3]);
            }
            __m128i w{_mm_add_epi32(m[l][g & 3], k)};
            s1[l] = _mm_sha256rnds2_epu32(s1[l], s0[l], w);
            w = _mm_shuffle_epi32(w, 0x0e);
            s0[l] = _mm_sha256rnds2_epu32(s0[l], s1[l], w);
        }
    }
    for (int l{0}; l < N; ++l) {
        s0[l] = _mm_add_epi32(s0[l], a[l]);
        s1[l] = _mm_add_epi32(s1[l], c[l]);
    }
}

//! The same for a block that all states share, from its message schedule with the round constants added.
template <int N>
ALWAYS_INLINE void CompressShared(__m128i* s0, __m128i* s1, const uint32_t* schedule)
{
    __m128i a[N], c[N];
    for (int l{0}; l < N; ++l) {
        a[l] = s0[l];
        c[l] = s1[l];
    }
    PQSB_UNROLL
    for (int g{0}; g < 16; ++g) {
        const __m128i w{Load(&schedule[4 * g])};
        const __m128i w_high{_mm_shuffle_epi32(w, 0x0e)};
        PQSB_UNROLL
        for (int l{0}; l < N; ++l) {
            s1[l] = _mm_sha256rnds2_epu32(s1[l], s0[l], w);
            s0[l] = _mm_sha256rnds2_epu32(s0[l], s1[l], w_high);
        }
    }
    for (int l{0}; l < N; ++l) {
        s0[l] = _mm_add_epi32(s0[l], a[l]);
        s1[l] = _mm_add_epi32(s1[l], c[l]);
    }
}

//! Words 4 * quad to 4 * quad + 3 of the blocks of a tail with a nonce written in.
ALWAYS_INLINE __m128i TailWords(const Tail& tail, int quad, __m128i high, __m128i low)
{
    __m128i words{Load(&tail.words[4 * quad])};
    if (tail.patched >> quad & 1) {
        words = _mm_or_si128(words, _mm_or_si128(_mm_and_si128(high, Load(&tail.high[4 * quad])), _mm_and_si128(low, Load(&tail.low[4 * quad]))));
    }
    return words;
}

template <int N>
ALWAYS_INLINE void Hash(const Tail& tail, const uint32_t* nonces, uint64_t* digests)
{
    __m128i s0[N], s1[N], m[N][4], high[N], low[N];
    const __m128i abef{Set(tail.midstate[0], tail.midstate[1], tail.midstate[4], tail.midstate[5])};
    const __m128i cdgh{Set(tail.midstate[2], tail.midstate[3], tail.midstate[6], tail.midstate[7])};
    for (int l{0}; l < N; ++l) {
        // The message has the nonce least significant byte first, and SHA-256 reads words most significant byte first.
        const uint32_t x{internal_bswap_32(nonces[l])};
        high[l] = _mm_set1_epi32(static_cast<int>(x >> tail.shift));
        low[l] = _mm_set1_epi32(static_cast<int>(tail.shift ? x << (32 - tail.shift) : 0));
        s0[l] = abef;
        s1[l] = cdgh;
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
        m[l][0] = _mm_shuffle_epi32(_mm_unpackhi_epi64(s0[l], s1[l]), 0xb1);
        m[l][1] = _mm_shuffle_epi32(_mm_unpacklo_epi64(s0[l], s1[l]), 0xb1);
        m[l][2] = Set(0, 0, 0, 0x80000000);
        m[l][3] = Set(256, 0, 0, 0);
        s0[l] = Set(INITIAL_STATE[0], INITIAL_STATE[1], INITIAL_STATE[4], INITIAL_STATE[5]);
        s1[l] = Set(INITIAL_STATE[2], INITIAL_STATE[3], INITIAL_STATE[6], INITIAL_STATE[7]);
    }
    Compress<N>(s0, s1, m);
    // Read as a number, the digest starts with a: a and b make its most significant limb, g and h its least significant one.
    for (int l{0}; l < N; ++l) {
        digests[4 * l + 3] = static_cast<uint64_t>(_mm_extract_epi64(s0[l], 1));
        digests[4 * l + 2] = static_cast<uint64_t>(_mm_extract_epi64(s1[l], 1));
        digests[4 * l + 1] = static_cast<uint64_t>(_mm_cvtsi128_si64(s0[l]));
        digests[4 * l] = static_cast<uint64_t>(_mm_cvtsi128_si64(s1[l]));
    }
}
} // namespace

// Two states take all that the unit of the SHA instructions gives on the CPUs measured, of AMD and of Intel.
void HashX86Shani(const Tail& tail, const uint32_t* nonces, uint64_t* digests) { Hash<2>(tail, nonces, digests); }

void TransformX86Shani(uint32_t* state, const unsigned char* blocks, size_t count)
{
    const __m128i swap{_mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL)};
    __m128i s0{Set(state[0], state[1], state[4], state[5])}, s1{Set(state[2], state[3], state[6], state[7])};
    for (; count > 0; --count, blocks += 64) {
        __m128i m[1][4];
        for (int q{0}; q < 4; ++q) m[0][q] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(blocks + 16 * q)), swap);
        Compress<1>(&s0, &s1, m);
    }
    const uint64_t ab{static_cast<uint64_t>(_mm_extract_epi64(s0, 1))}, ef{static_cast<uint64_t>(_mm_cvtsi128_si64(s0))};
    const uint64_t cd{static_cast<uint64_t>(_mm_extract_epi64(s1, 1))}, gh{static_cast<uint64_t>(_mm_cvtsi128_si64(s1))};
    state[0] = static_cast<uint32_t>(ab >> 32);
    state[1] = static_cast<uint32_t>(ab);
    state[2] = static_cast<uint32_t>(cd >> 32);
    state[3] = static_cast<uint32_t>(cd);
    state[4] = static_cast<uint32_t>(ef >> 32);
    state[5] = static_cast<uint32_t>(ef);
    state[6] = static_cast<uint32_t>(gh >> 32);
    state[7] = static_cast<uint32_t>(gh);
}
} // namespace pqsb::prefilter

#endif // ENABLE_SSE41 && ENABLE_X86_SHANI
