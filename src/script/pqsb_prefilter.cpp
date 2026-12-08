// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb_prefilter.h>

#include <compat/cpuid.h> // IWYU pragma: keep
#include <crypto/common.h>
#include <util/check.h>

#include <algorithm>

// A build without the optimized SHA-256 code of crypto/ has no hashers either.
#if defined(DISABLE_OPTIMIZED_SHA256)
#undef ENABLE_SSE41
#undef ENABLE_X86_SHANI
#undef ENABLE_AVX2
#undef ENABLE_ARM_SHANI
#endif

#if defined(__linux__) && defined(ENABLE_ARM_SHANI)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif

#if defined(__APPLE__) && defined(ENABLE_ARM_SHANI)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

namespace pqsb::prefilter {

const uint32_t INITIAL_STATE[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

alignas(64) const uint32_t ROUND_CONSTANTS[64]{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#if defined(ENABLE_SSE41) && defined(ENABLE_X86_SHANI)
void HashX86Shani(const Tail& tail, const uint32_t* nonces, uint64_t* digests);
void TransformX86Shani(uint32_t* state, const unsigned char* blocks, size_t count);
#endif
#ifdef ENABLE_AVX2
void HashAvx2(const Tail& tail, const uint32_t* nonces, uint64_t* digests);
#endif
#ifdef ENABLE_ARM_SHANI
void HashArmShani(const Tail& tail, const uint32_t* nonces, uint64_t* digests);
void TransformArmShani(uint32_t* state, const unsigned char* blocks, size_t count);
#endif

namespace {
uint32_t Rotr(uint32_t x, int n) { return x >> n | x << (32 - n); }

//! Words 16 to 63 of the message schedule of a block from its 16 words.
void Schedule(uint32_t* w)
{
    for (int i{16}; i < 64; ++i) {
        w[i] = w[i - 16] + (Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] + (Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
    }
}

#if defined(ENABLE_SSE41) && defined(ENABLE_X86_SHANI)
constexpr Hasher X86_SHANI{"x86_shani(2way)", 2, HashX86Shani, TransformX86Shani};
#endif
#ifdef ENABLE_AVX2
constexpr Hasher AVX2{"avx2(8way)", 8, HashAvx2, nullptr};
#endif
#ifdef ENABLE_ARM_SHANI
constexpr Hasher ARM_SHANI{"arm_shani(4way)", 4, HashArmShani, TransformArmShani};
#endif

#if defined(HAVE_GETCPUID) && defined(ENABLE_AVX2)
//! Whether the operating system saves the registers of AVX.
bool AVXEnabled()
{
    uint32_t a, d;
    __asm__("xgetbv" : "=a"(a), "=d"(d) : "c"(0));
    return (a & 6) == 6;
}
#endif
} // namespace

void Transform(uint32_t* state, const unsigned char* blocks, size_t count)
{
    for (; count > 0; --count, blocks += 64) {
        uint32_t w[64];
        for (int i{0}; i < 16; ++i) w[i] = ReadBE32(blocks + 4 * i);
        Schedule(w);
        uint32_t a{state[0]}, b{state[1]}, c{state[2]}, d{state[3]}, e{state[4]}, f{state[5]}, g{state[6]}, h{state[7]};
        for (int i{0}; i < 64; ++i) {
            const uint32_t t1{h + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + (g ^ (e & (f ^ g))) + ROUND_CONSTANTS[i] + w[i]};
            const uint32_t t2{(Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & b) | (c & (a | b)))};
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }
}

Tail MakeTail(std::span<const unsigned char> prefix, std::span<const unsigned char> suffix, const Hasher* hasher)
{
    // The nonce and what follows it fit in the block of the first byte of the nonce and the next one.
    Assert(suffix.size() <= 48);
    Tail tail{};
    const size_t offset{prefix.size() % 64}, full{prefix.size() - offset};
    std::copy_n(INITIAL_STATE, 8, tail.midstate);
    (hasher && hasher->transform ? hasher->transform : Transform)(tail.midstate, prefix.data(), full / 64);

    unsigned char blocks[128]{};
    std::copy(prefix.begin() + full, prefix.end(), blocks);
    std::ranges::copy(suffix, blocks + offset + 4);
    const size_t end{offset + 4 + suffix.size()};
    // The padding of SHA-256: a one bit, zeros, and the length of the message in bits at the end of a block.
    blocks[end] = 0x80;
    tail.count = end + 9 > 64 ? 2 : 1;
    WriteBE64(blocks + 64 * tail.count - 8, (prefix.size() + 4 + suffix.size()) * 8);
    for (size_t i{0}; i < 16 * tail.count; ++i) tail.words[i] = ReadBE32(blocks + 4 * i);

    // A nonce that does not start at a word takes the end of that word and the start of the next one.
    const size_t word{offset / 4};
    tail.shift = 8 * (offset % 4);
    tail.high[word] = ~uint32_t{0};
    tail.patched = 1U << (word / 4);
    if (tail.shift) {
        tail.low[word + 1] = ~uint32_t{0};
        tail.patched |= 1U << ((word + 1) / 4);
    }
    tail.shared_second = tail.count == 2 && !(tail.patched & 0xf0);
    if (tail.shared_second) {
        uint32_t w[64];
        std::copy_n(tail.words + 16, 16, w);
        Schedule(w);
        for (int i{0}; i < 64; ++i) tail.schedule[i] = w[i] + ROUND_CONSTANTS[i];
    }
    return tail;
}

std::vector<const Hasher*> Hashers()
{
    std::vector<const Hasher*> hashers;
#if defined(HAVE_GETCPUID)
    uint32_t eax, ebx, ecx, edx;
    GetCPUID(1, 0, eax, ebx, ecx, edx);
    const bool have_sse41{(ecx >> 19 & 1) != 0};
    [[maybe_unused]] const bool have_xsave{(ecx >> 27 & 1) != 0}, have_avx{(ecx >> 28 & 1) != 0};
    if (have_sse41) {
        GetCPUID(7, 0, eax, ebx, ecx, edx);
#if defined(ENABLE_SSE41) && defined(ENABLE_X86_SHANI)
        // With the SHA extensions two nonces at once were faster than eight with AVX2 on every CPU measured.
        if (ebx >> 29 & 1) hashers.push_back(&X86_SHANI);
#endif
#ifdef ENABLE_AVX2
        if ((ebx >> 5 & 1) && have_xsave && have_avx && AVXEnabled()) hashers.push_back(&AVX2);
#endif
    }
#endif // HAVE_GETCPUID

#ifdef ENABLE_ARM_SHANI
    bool have_arm_shani{false};
#if defined(__linux__)
#if defined(__arm__) // 32-bit
    have_arm_shani = getauxval(AT_HWCAP2) & HWCAP2_SHA2;
#endif
#if defined(__aarch64__) // 64-bit
    have_arm_shani = getauxval(AT_HWCAP) & HWCAP_SHA2;
#endif
#endif
#if defined(__APPLE__)
    int val{0};
    size_t len{sizeof(val)};
    if (sysctlbyname("hw.optional.arm.FEAT_SHA256", &val, &len, nullptr, 0) == 0) have_arm_shani = val != 0;
#endif
    if (have_arm_shani) hashers.push_back(&ARM_SHANI);
#endif // ENABLE_ARM_SHANI
    return hashers;
}

const Hasher* BestHasher()
{
    static const Hasher* const best{[] {
        const auto hashers{Hashers()};
        return hashers.empty() ? nullptr : hashers.front();
    }()};
    return best;
}

} // namespace pqsb::prefilter
