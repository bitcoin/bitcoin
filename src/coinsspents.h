// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_COINSSPENTS_H
#define BITCOIN_COINSSPENTS_H

#include <coins.h>
#include <coinsfilter.h>
#include <primitives/transaction.h>

#include <cstddef>
#include <optional>
#include <vector>

/**
 * A coins view layer that records spent coins compactly, as a sorted vector
 * of outpoints with a bloom filter in front of it.
 *
 * It sits between the main coins cache and the database. The cache moves its
 * spent (DIRTY, not FRESH) entries here with AddSpents(), which frees their
 * much larger map entries. Until the next flush or sync, this view reports
 * those coins as nonexistent, even though the base view may still have them
 * as unspent. At BatchWrite(), the outpoints are passed down along with the
 * child's entries, so the base erases them, except that if a coin has been
 * re-created in the child (in a reorg), only the child's entry is passed down.
 *
 * Lookups are read-only, so they may run concurrently (e.g. from the prevout
 * fetchers); AddSpents(), BatchWrite() and Clear() must not.
 */
class CoinsViewSpents final : public CompactSpentsView
{
    //! Sorted outpoints of spent coins that the base view may still have.
    std::vector<COutPoint> m_spents;
    //! Contains every m_spents entry, to avoid most binary searches.
    CompactSpentsFilter m_filter;

public:
    explicit CoinsViewSpents(CCoinsView* in_base, bool deterministic = false) : CompactSpentsView(in_base), m_filter(deterministic) {}

    std::optional<Coin> GetCoin(const COutPoint& outpoint) const override;
    std::optional<Coin> PeekCoin(const COutPoint& outpoint) const override;
    bool HaveCoin(const COutPoint& outpoint) const override;
    void BatchWrite(CoinsViewCacheCursor& cursor, const uint256& block_hash) override;

    //! Record the given outpoints (which must be unique) as spent.
    void AddSpents(std::vector<COutPoint> outpoints) override;

    //! Whether the outpoint has been recorded as spent.
    bool Contains(const COutPoint& outpoint) const;

    //! Forget all recorded spents.
    void Clear() noexcept override;

    size_t Size() const override { return m_spents.size(); }
    size_t DynamicMemoryUsage() const override;

    //! Check the internal invariants (sorted, unique, all in the filter).
    void SanityCheck() const override;
};

#endif // BITCOIN_COINSSPENTS_H
