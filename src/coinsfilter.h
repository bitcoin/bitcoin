// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_COINSFILTER_H
#define BITCOIN_COINSFILTER_H

#include <crypto/common.h>
#include <memusage.h>
#include <primitives/transaction.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

/**
 * A blocked bloom filter over the compacted spents (see CoinsViewSpents).
 *
 * Each entry sets HASHES bits within a single 64-byte block; ~16 bits per entry
 * of total filter space keeps the false positive rate at about 0.1%. Sizing to
 * 2-4 bytes per entry is small compared to the vector's 36 bytes per entry.
 */
class CompactSpentsFilter
{
    //! 64 bytes, i.e. one cache line, per block.
    static constexpr size_t WORDS_PER_BLOCK{8};
    //! Bits set/tested per entry; 7 positions of POS_BITS use 63 of a hash word's 64 bits.
    static constexpr int HASHES{7};
    //! Bits per position, enough to address a block's 512 bits.
    static constexpr int POS_BITS{9};
    //! Target filter bits per entry, before rounding the block count up to a
    //! power of two.
    static constexpr size_t BITS_PER_ENTRY{16};

    static_assert(WORDS_PER_BLOCK * 64 == 1 << POS_BITS, "a position must address exactly one block's bits");
    static_assert(HASHES * POS_BITS <= 64, "positions are drawn POS_BITS at a time from a single 64-bit hash");
    static_assert(BITS_PER_ENTRY > 0);

    //! Salts, random unless deterministic (see SaltedCoinsCacheHasher). The txid
    //! part of an outpoint is already uniformly distributed, but is chosen by
    //! peers; the salt keeps an attacker from grinding txids that concentrate
    //! in one block. Even a successful grinding attack only raises the false
    //! positive rate, degrading to the pre-filter behavior (binary search).
    uint64_t m_k0, m_k1;

    //! The actual bloom filter.
    std::vector<uint64_t> m_words;

    uint64_t m_block_mask{0};

    static uint64_t Mix(uint64_t x) noexcept
    {
        // splitmix64 finalizer (deliberate uint64 wraparound; Mix and Hash are
        // suppressed in test/sanitizer_suppressions/ubsan, like CBloomFilter)
        x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27; x *= 0x94d049bb133111ebULL;
        x ^= x >> 31;
        return x;
    }

    //! Two independent 64-bit hashes: one selects the block, the other
    //! generates the bit positions within it.
    std::pair<uint64_t, uint64_t> Hash(const COutPoint& outpoint) const noexcept
    {
        const uint64_t h1{Mix((ReadLE64(outpoint.hash.data()) + outpoint.n) ^ m_k0)};
        const uint64_t h2{Mix((ReadLE64(outpoint.hash.data() + 8) - outpoint.n) ^ m_k1)};
        return {h1, h2};
    }

    //! Number of blocks for count entries: a power of two, so a mask selects the block.
    static size_t BlockCount(size_t count) noexcept
    {
        const size_t min_blocks{(count * BITS_PER_ENTRY + 511) / 512};
        size_t blocks{1};
        while (blocks < min_blocks) blocks <<= 1;
        return blocks;
    }

    CompactSpentsFilter(uint64_t k0, uint64_t k1) noexcept : m_k0{k0}, m_k1{k1} {}

public:
    explicit CompactSpentsFilter(bool deterministic);

    //! A new filter with the same salts, sized for and holding the given entries.
    template <typename Range>
    CompactSpentsFilter Rebuilt(const Range& entries) const
    {
        CompactSpentsFilter filter{m_k0, m_k1};
        filter.Reset(std::size(entries));
        for (const COutPoint& outpoint : entries) filter.Insert(outpoint);
        return filter;
    }

    //! Clear the filter and size it for the given number of entries (0 frees all
    //! memory). Insert() may then be called for each entry.
    void Reset(size_t count)
    {
        m_words.clear();
        m_words.shrink_to_fit();
        m_block_mask = 0;
        if (count == 0) return;
        const size_t blocks{BlockCount(count)};
        m_words.assign(blocks * WORDS_PER_BLOCK, 0);
        m_block_mask = blocks - 1;
    }

    //! Free all memory (the empty set).
    void Clear() noexcept
    {
        std::vector<uint64_t>{}.swap(m_words);
        m_block_mask = 0;
    }

    void Insert(const COutPoint& outpoint) noexcept
    {
        const auto [h1, h2] = Hash(outpoint);
        uint64_t* block{&m_words[(h1 & m_block_mask) * WORDS_PER_BLOCK]};
        uint64_t bits{h2};
        // The compiler can unroll this loop.
        for (int i{0}; i < HASHES; ++i) {
            const unsigned pos(bits & ((1 << POS_BITS) - 1));
            block[pos >> 6] |= uint64_t{1} << (pos & 63);
            bits >>= POS_BITS;
        }
    }

    //! False means definitely not inserted; true means probably inserted.
    //! An empty filter (empty set) returns false for everything.
    bool MayContain(const COutPoint& outpoint) const noexcept
    {
        if (m_words.empty()) return false;
        const auto [h1, h2] = Hash(outpoint);
        const uint64_t* block{&m_words[(h1 & m_block_mask) * WORDS_PER_BLOCK]};
        uint64_t bits{h2};
        // The compiler can unroll this loop.
        for (int i{0}; i < HASHES; ++i) {
            const unsigned pos(bits & ((1 << POS_BITS) - 1));
            if ((block[pos >> 6] & (uint64_t{1} << (pos & 63))) == 0) return false;
            bits >>= POS_BITS;
        }
        return true;
    }

    //! Whether Reset(count) would keep the current size, so that inserting
    //! only new entries gives the same filter as a rebuild.
    bool Fits(size_t count) const noexcept
    {
        return !m_words.empty() && BlockCount(count) == m_block_mask + 1;
    }

    //! True when the filter describes the empty set.
    bool Empty() const noexcept { return m_words.empty(); }

    size_t DynamicMemoryUsage() const { return memusage::DynamicUsage(m_words); }
};

#endif // BITCOIN_COINSFILTER_H
