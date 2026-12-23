// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <coinsspents.h>

#include <memusage.h>
#include <random.h>
#include <util/check.h>

#include <algorithm>
#include <cassert>
#include <iterator>
#include <utility>

CompactSpentsFilter::CompactSpentsFilter(bool deterministic) :
    m_k0{deterministic ? uint64_t{0x76b0a5e15e2c1bd9} : FastRandomContext().rand64()},
    m_k1{deterministic ? uint64_t{0xd79f38f1bd264268} : FastRandomContext().rand64()}
{
}

std::optional<Coin> CoinsViewSpents::GetCoin(const COutPoint& outpoint) const
{
    if (Contains(outpoint)) return std::nullopt;
    return base->GetCoin(outpoint);
}

std::optional<Coin> CoinsViewSpents::PeekCoin(const COutPoint& outpoint) const
{
    if (Contains(outpoint)) return std::nullopt;
    return base->PeekCoin(outpoint);
}

bool CoinsViewSpents::HaveCoin(const COutPoint& outpoint) const
{
    return !Contains(outpoint) && base->HaveCoin(outpoint);
}

void CoinsViewSpents::BatchWrite(CoinsViewCacheCursor& cursor, const uint256& block_hash)
{
    cursor.PrependSpents(m_spents);
    base->BatchWrite(cursor, block_hash);
    Clear();
}

bool CoinsViewSpents::Contains(const COutPoint& outpoint) const
{
    if (!m_filter.MayContain(outpoint)) {
        if constexpr (G_ABORT_ON_FAILED_ASSUME) {
            // (Debug build only) Should be no false negatives.
            Assume(!std::binary_search(m_spents.begin(), m_spents.end(), outpoint));
        }
        return false;
    }
    return std::binary_search(m_spents.begin(), m_spents.end(), outpoint);
}

// The new outpoints are sorted and merged with the old ones into a new, exactly
// sized vector, so memory briefly peaks at about twice the vector's size. All
// allocation happens before any member changes, so a failure leaves this view
// unchanged.
void CoinsViewSpents::AddSpents(std::vector<COutPoint> outpoints)
{
    if (outpoints.empty()) return;
    std::sort(outpoints.begin(), outpoints.end());
    std::vector<COutPoint> all_spents;
    all_spents.reserve(m_spents.size() + outpoints.size());
    // set_union keeps one copy of an outpoint that's in both (spent again after
    // being re-created with possible_overwrite).
    std::set_union(m_spents.begin(), m_spents.end(), outpoints.begin(), outpoints.end(), std::back_inserter(all_spents));

    // The vector only grows between flushes, so the filter already holds the
    // old entries unless it must be resized.
    if (m_filter.Fits(all_spents.size())) {
        for (const COutPoint& outpoint : outpoints) m_filter.Insert(outpoint);
    } else {
        m_filter = m_filter.Rebuilt(all_spents);
    }
    m_spents = std::move(all_spents);
}

void CoinsViewSpents::Clear() noexcept
{
    std::vector<COutPoint>{}.swap(m_spents);
    m_filter.Clear();
}

size_t CoinsViewSpents::DynamicMemoryUsage() const
{
    return memusage::DynamicUsage(m_spents) + m_filter.DynamicMemoryUsage();
}

void CoinsViewSpents::SanityCheck() const
{
    for (size_t i{1}; i < m_spents.size(); ++i) {
        assert(m_spents[i - 1] < m_spents[i]);
    }
    for (const COutPoint& outpoint : m_spents) {
        assert(m_filter.MayContain(outpoint));
    }
    assert(m_spents.empty() == m_filter.Empty());
}
