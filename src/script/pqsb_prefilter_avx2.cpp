// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifdef ENABLE_AVX2

#include <attributes.h>
#include <immintrin.h>
#include <script/pqsb_prefilter.h>

#include <cstdint>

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
//! One word of each of eight hashes.
using Words = __m256i;

ALWAYS_INLINE Words Set(uint32_t x) { return _mm256_set1_epi32(static_cast<int>(x)); }
ALWAYS_INLINE Words Add(Words a, Words b) { return _mm256_add_epi32(a, b); }
ALWAYS_INLINE Words Xor(Words a, Words b) { return _mm256_xor_si256(a, b); }
ALWAYS_INLINE Words Or(Words a, Words b) { return _mm256_or_si256(a, b); }
ALWAYS_INLINE Words And(Words a, Words b) { return _mm256_and_si256(a, b); }
ALWAYS_INLINE Words Shr(Words x, int n) { return _mm256_srli_epi32(x, n); }
ALWAYS_INLINE Words Rotr(Words x, int n) { return Or(_mm256_srli_epi32(x, n), _mm256_slli_epi32(x, 32 - n)); }

/**
 * One compression on eight hash states. s holds the eight words of the states. w holds the 16 words of their
 * blocks, or schedule holds the message schedule of the one block that they share, with the round constants added.
 */
template <bool SHARED>
ALWAYS_INLINE void Compress(Words* s, Words* w, const uint32_t* schedule)
{
    Words a{s[0]}, b{s[1]}, c{s[2]}, d{s[3]}, e{s[4]}, f{s[5]}, g{s[6]}, h{s[7]};
    PQSB_UNROLL
    for (int i{0}; i < 64; ++i) {
        Words t1;
        if (SHARED) {
            t1 = Add(h, Set(schedule[i]));
        } else {
            if (i >= 16) {
                const Words w15{w[(i + 1) & 15]}, w2{w[(i + 14) & 15]};
                const Words s0{Xor(Xor(Rotr(w15, 7), Rotr(w15, 18)), Shr(w15, 3))};
                const Words s1{Xor(Xor(Rotr(w2, 17), Rotr(w2, 19)), Shr(w2, 10))};
                w[i & 15] = Add(Add(w[i & 15], s0), Add(w[(i + 9) & 15], s1));
            }
            t1 = Add(h, Add(w[i & 15], Set(ROUND_CONSTANTS[i])));
        }
        t1 = Add(t1, Add(Xor(Xor(Rotr(e, 6), Rotr(e, 11)), Rotr(e, 25)), Xor(g, And(e, Xor(f, g)))));
        const Words t2{Add(Xor(Xor(Rotr(a, 2), Rotr(a, 13)), Rotr(a, 22)), Or(And(a, b), And(c, Or(a, b))))};
        h = g;
        g = f;
        f = e;
        e = Add(d, t1);
        d = c;
        c = b;
        b = a;
        a = Add(t1, t2);
    }
    s[0] = Add(s[0], a);
    s[1] = Add(s[1], b);
    s[2] = Add(s[2], c);
    s[3] = Add(s[3], d);
    s[4] = Add(s[4], e);
    s[5] = Add(s[5], f);
    s[6] = Add(s[6], g);
    s[7] = Add(s[7], h);
}

//! Word `index` of the blocks of a tail with the nonces written in.
ALWAYS_INLINE Words TailWord(const Tail& tail, int index, Words high, Words low)
{
    Words word{Set(tail.words[index])};
    if (tail.high[index] | tail.low[index]) word = Or(word, Or(And(high, Set(tail.high[index])), And(low, Set(tail.low[index]))));
    return word;
}
} // namespace

void HashAvx2(const Tail& tail, const uint32_t* nonces, uint64_t* digests)
{
    // The message has a nonce least significant byte first, and SHA-256 reads words most significant byte first.
    const Words swap{_mm256_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL, 0x0c0d0e0f08090a0bLL, 0x0405060700010203LL)};
    const Words x{_mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(nonces)), swap)};
    const Words high{_mm256_srl_epi32(x, _mm_cvtsi32_si128(static_cast<int>(tail.shift)))};
    const Words low{tail.shift ? _mm256_sll_epi32(x, _mm_cvtsi32_si128(static_cast<int>(32 - tail.shift))) : _mm256_setzero_si256()};

    Words s[8], w[16];
    for (int i{0}; i < 8; ++i) s[i] = Set(tail.midstate[i]);
    for (int i{0}; i < 16; ++i) w[i] = TailWord(tail, i, high, low);
    Compress<false>(s, w, nullptr);
    if (tail.count == 2) {
        if (tail.shared_second) {
            Compress<true>(s, nullptr, tail.schedule);
        } else {
            for (int i{0}; i < 16; ++i) w[i] = TailWord(tail, 16 + i, high, low);
            Compress<false>(s, w, nullptr);
        }
    }
    // The second hash: its message is the first hash and the padding of a message of 32 bytes.
    for (int i{0}; i < 8; ++i) {
        w[i] = s[i];
        s[i] = Set(INITIAL_STATE[i]);
    }
    w[8] = Set(0x80000000);
    for (int i{9}; i < 15; ++i) w[i] = _mm256_setzero_si256();
    w[15] = Set(256);
    Compress<false>(s, w, nullptr);

    // Read as a number, the digest starts with a: a and b make its most significant limb, g and h its least significant one.
    alignas(32) uint32_t words[8][8];
    for (int i{0}; i < 8; ++i) _mm256_store_si256(reinterpret_cast<__m256i*>(words[i]), s[i]);
    for (int l{0}; l < 8; ++l) {
        for (int i{0}; i < 4; ++i) digests[4 * l + i] = uint64_t{words[6 - 2 * i][l]} << 32 | words[7 - 2 * i][l];
    }
}
} // namespace pqsb::prefilter

#endif // ENABLE_AVX2
