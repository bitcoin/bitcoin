// Copyright (c) 2012-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <coins.h>

#include <consensus/consensus.h>
#include <primitives/block.h>
#include <random.h>
#include <uint256.h>
#include <util/log.h>
#include <util/threadpool.h>
#include <util/trace.h>

#include <algorithm>
#include <iterator>
#include <ranges>
#include <unordered_set>

TRACEPOINT_SEMAPHORE(utxocache, add);
TRACEPOINT_SEMAPHORE(utxocache, spent);
TRACEPOINT_SEMAPHORE(utxocache, uncache);

SaltedCoinsCacheHasher::SaltedCoinsCacheHasher(bool deterministic)
    : m_hasher{
          deterministic ? 0x8e819f2607a18de6 : FastRandomContext().rand64(),
          deterministic ? 0xf4020d2e3983b0eb : FastRandomContext().rand64()}
{
}

CoinsViewEmpty& CoinsViewEmpty::Get()
{
    static CoinsViewEmpty instance;
    return instance;
}

CompactSpentsFilter::CompactSpentsFilter(bool deterministic) :
    m_k0{deterministic ? uint64_t{0x76b0a5e15e2c1bd9} : FastRandomContext().rand64()},
    m_k1{deterministic ? uint64_t{0xd79f38f1bd264268} : FastRandomContext().rand64()}
{
}

std::optional<Coin> CCoinsViewCache::PeekCoin(const COutPoint& outpoint) const
{
    if (auto it{cacheCoins.find(outpoint)}; it != cacheCoins.end()) {
        return it->second.coin.IsSpent() ? std::nullopt : std::optional{it->second.coin};
    }
    if (IsCompactSpent(outpoint)) {
        return std::nullopt;
    }
    return base->PeekCoin(outpoint);
}

CCoinsViewCache::CCoinsViewCache(CCoinsView* in_base, bool deterministic) :
    CCoinsViewBacked(in_base), m_deterministic(deterministic),
    cacheCoins(0, SaltedCoinsCacheHasher{/*deterministic=*/deterministic}, CCoinsMap::key_equal{}, &m_cache_coins_memory_resource),
    m_spents_filter(deterministic)
{
}

size_t CCoinsViewCache::DynamicMemoryUsage() const {
    return memusage::DynamicUsage(cacheCoins) + // pool memory resource
        cachedCoinsUsage +                      // scriptPubKey
        memusage::DynamicUsage(m_compact_spents) +
        m_spents_filter.DynamicMemoryUsage();
}

size_t CCoinsViewCache::UsedMemoryUsage() const
{
    // The node layout is implementation defined; assume a next pointer and no cached hash.
    constexpr size_t node_bytes{sizeof(CoinsCachePair) + sizeof(void*)};
    return cacheCoins.size() * node_bytes +
        memusage::MallocUsage(sizeof(void*) * cacheCoins.bucket_count()) +
        cachedCoinsUsage +
        memusage::DynamicUsage(m_compact_spents) +
        m_spents_filter.DynamicMemoryUsage();
}

std::optional<Coin> CCoinsViewCache::FetchCoinFromBase(const COutPoint& outpoint) const
{
    return base->GetCoin(outpoint);
}

CCoinsMap::iterator CCoinsViewCache::FetchCoin(const COutPoint &outpoint) const {
    const auto [ret, inserted] = cacheCoins.try_emplace(outpoint);
    if (inserted) {
        if (IsCompactSpent(outpoint)) {
            cacheCoins.erase(ret);
            return cacheCoins.end();
        }
        if (auto coin{FetchCoinFromBase(outpoint)}) {
            ret->second.coin = std::move(*coin);
            cachedCoinsUsage += ret->second.coin.DynamicMemoryUsage();
            Assert(!ret->second.coin.IsSpent());
        } else {
            cacheCoins.erase(ret);
            return cacheCoins.end();
        }
    }
    return ret;
}

std::optional<Coin> CCoinsViewCache::GetCoin(const COutPoint& outpoint) const
{
    if (auto it{FetchCoin(outpoint)}; it != cacheCoins.end() && !it->second.coin.IsSpent()) return it->second.coin;
    return std::nullopt;
}

void CCoinsViewCache::AddCoin(const COutPoint &outpoint, Coin&& coin, bool possible_overwrite) {
    assert(!coin.IsSpent());
    if (coin.out.scriptPubKey.IsUnspendable()) return;
    CCoinsMap::iterator it;
    bool inserted;
    std::tie(it, inserted) = cacheCoins.emplace(std::piecewise_construct, std::forward_as_tuple(outpoint), std::tuple<>());
    bool fresh = false;
    if (!possible_overwrite) {
        if (!it->second.coin.IsSpent()) {
            throw std::logic_error("Attempted to overwrite an unspent coin (when possible_overwrite is false)");
        }
        // If the coin exists in this cache as a spent coin and is DIRTY, then
        // its spentness hasn't been flushed to the parent cache. We're
        // re-adding the coin to this cache now but we can't mark it as FRESH.
        // If we mark it FRESH and then spend it before the cache is flushed
        // we would remove it from this cache and would never flush spentness
        // to the parent cache.
        //
        // Re-adding a spent coin can happen in the case of a re-org (the coin
        // is 'spent' when the block adding it is disconnected and then
        // re-added when it is also added in a newly connected block).
        //
        // If the coin doesn't exist in the current cache, or is spent but not
        // DIRTY, then it can be marked FRESH. However, a compacted spent is
        // equivalent to a DIRTY spent coin in the map, so if there's a
        // compacted spent, FRESH must not be set for the same reason.
        fresh = !it->second.IsDirty() && !IsCompactSpent(outpoint);
    }
    if (!inserted) {
        Assume(TrySub(m_dirty_count, it->second.IsDirty()));
        Assume(TrySub(cachedCoinsUsage, it->second.coin.DynamicMemoryUsage()));
        Assume(TrySub(m_spent_count, it->second.coin.IsSpent() && it->second.IsDirty()));
    }
    it->second.coin = std::move(coin);
    // If an existing coin is being overwritten, it may be changing from spent
    // to unspent. So call SetClean() to unlink it from whichever list it's on
    // (if any), but this also clears FRESH, so save and re-apply it.
    const bool was_fresh{it->second.IsFresh()};
    it->second.SetClean();
    CCoinsCacheEntry::SetDirty(*it, m_sentinel.unspent);
    ++m_dirty_count;
    if (fresh || was_fresh) CCoinsCacheEntry::SetFresh(*it, m_sentinel.unspent);
    cachedCoinsUsage += it->second.coin.DynamicMemoryUsage();
    TRACEPOINT(utxocache, add,
           outpoint.hash.data(),
           (uint32_t)outpoint.n,
           (uint32_t)it->second.coin.nHeight,
           (int64_t)it->second.coin.out.nValue,
           (bool)it->second.coin.IsCoinBase());
}

void CCoinsViewCache::EmplaceCoinInternalDANGER(const COutPoint& outpoint, Coin&& coin) {
    Assume(!coin.IsSpent());
    const auto mem_usage{coin.DynamicMemoryUsage()};
    auto [it, inserted] = cacheCoins.try_emplace(outpoint, std::move(coin));
    if (inserted) {
        CCoinsCacheEntry::SetDirty(*it, m_sentinel.unspent);
        ++m_dirty_count;
        cachedCoinsUsage += mem_usage;
    }
}

void AddCoins(CCoinsViewCache& cache, const CTransaction &tx, int nHeight, bool check_for_overwrite) {
    bool fCoinbase = tx.IsCoinBase();
    const Txid& txid = tx.GetHash();
    for (size_t i = 0; i < tx.vout.size(); ++i) {
        bool overwrite = check_for_overwrite ? cache.HaveCoin(COutPoint(txid, i)) : fCoinbase;
        // Coinbase transactions can always be overwritten, in order to correctly
        // deal with the pre-BIP30 occurrences of duplicate coinbase transactions.
        cache.AddCoin(COutPoint(txid, i), Coin(tx.vout[i], nHeight, fCoinbase), overwrite);
    }
}

bool CCoinsViewCache::SpendCoin(const COutPoint &outpoint, Coin* moveout) {
    CCoinsMap::iterator it = FetchCoin(outpoint);
    if (it == cacheCoins.end()) return false;
    Assume(TrySub(m_dirty_count, it->second.IsDirty()));
    Assume(TrySub(cachedCoinsUsage, it->second.coin.DynamicMemoryUsage()));
    Assume(TrySub(m_spent_count, it->second.coin.IsSpent() && it->second.IsDirty()));
    TRACEPOINT(utxocache, spent,
           outpoint.hash.data(),
           (uint32_t)outpoint.n,
           (uint32_t)it->second.coin.nHeight,
           (int64_t)it->second.coin.out.nValue,
           (bool)it->second.coin.IsCoinBase());
    if (moveout) {
        *moveout = std::move(it->second.coin);
    }
    if (it->second.IsFresh()) {
        cacheCoins.erase(it);
    } else {
        it->second.coin.Clear();
        SetSpent(*it);
        MaybeCompactSpents();
    }
    return true;
}

static const Coin coinEmpty;

const Coin& CCoinsViewCache::AccessCoin(const COutPoint &outpoint) const {
    CCoinsMap::const_iterator it = FetchCoin(outpoint);
    if (it == cacheCoins.end()) {
        return coinEmpty;
    } else {
        return it->second.coin;
    }
}

bool CCoinsViewCache::HaveCoin(const COutPoint& outpoint) const
{
    CCoinsMap::const_iterator it = FetchCoin(outpoint);
    return (it != cacheCoins.end() && !it->second.coin.IsSpent());
}

bool CCoinsViewCache::HaveCoinInCache(const COutPoint &outpoint) const {
    CCoinsMap::const_iterator it = cacheCoins.find(outpoint);
    return (it != cacheCoins.end() && !it->second.coin.IsSpent());
}

uint256 CCoinsViewCache::GetBestBlock() const {
    if (m_block_hash.IsNull())
        m_block_hash = base->GetBestBlock();
    return m_block_hash;
}

void CCoinsViewCache::SetBestBlock(const uint256& in_block_hash)
{
    m_block_hash = in_block_hash;
}

// Move all entries from the source list to the front of the destination list,
// leaving the source list empty. Used by the CoinsViewCacheCursor constructor
// to combine the spent and unspent lists, which keeps NextAndMaybeErase()
// simple. The spent/unspent distinction doesn't matter to BatchWrite
// implementations.
void CCoinsCacheEntry::Merge(CoinsCachePair& source, CoinsCachePair& dest) noexcept
{
    if (source.second.m_next != &source) {
        const auto source_first = source.second.m_next;
        const auto source_last = source.second.m_prev;
        const auto dest_first = dest.second.m_next;

        // set the destination's first element to be the source's first element
        dest.second.m_next = source_first;
        source_first->second.m_prev = &dest;

        // set the source's last element to be the destination's original first element
        source_last->second.m_next = dest_first;
        dest_first->second.m_prev = source_last;

        // make the source list empty
        source.second.m_next = &source;
        source.second.m_prev = &source;
    }
}

void CCoinsViewCache::BatchWrite(CoinsViewCacheCursor& cursor, const CompactSpentsList& spents, const uint256& in_block_hash)
{
    // Apply the child's compacted spents (empty in production, where only the
    // main cache compacts). No outpoint in this vector also has a cursor entry,
    // so the order of the two loops doesn't matter.
    for (const COutPoint& outpoint : spents) {
        auto [itUs, inserted]{cacheCoins.try_emplace(outpoint)};
        if (inserted) {
            // The default constructor makes a spent coin, so no need to call
            // itUs->second.coin.Clear(), but we do need to add it to the list.
            SetSpent(*itUs);
        } else {
            // The coin exists locally as spent or unspent. Make it spent.
            Assume(TrySub(cachedCoinsUsage, itUs->second.coin.DynamicMemoryUsage()));
            Assume(TrySub(m_dirty_count, itUs->second.IsDirty()));
            Assume(TrySub(m_spent_count, itUs->second.coin.IsSpent() && itUs->second.IsDirty()));
            if (itUs->second.IsFresh()) {
                // The grandparent's (our parent's) cache does not have an entry,
                // so we can spend the coin in the local cache by just deleting it.
                cacheCoins.erase(itUs);
            } else {
                itUs->second.coin.Clear();
                SetSpent(*itUs);
            }
        }
        MaybeCompactSpents();
    }

    for (auto it{cursor.Begin()}; it != cursor.End(); it = cursor.NextAndMaybeErase(*it)) {
        // The caller ensures no outpoint is in both (see RemoveShadowedSpents()).
        if constexpr (G_ABORT_ON_FAILED_ASSUME) {
            Assume(!std::binary_search(spents.begin(), spents.end(), it->first));
        }
        if (!it->second.IsDirty()) { // TODO a cursor can only contain dirty entries
            continue;
        }
        auto [itUs, inserted]{cacheCoins.try_emplace(it->first)};
        if (inserted) {
            if (it->second.IsFresh() && it->second.coin.IsSpent()) {
                cacheCoins.erase(itUs); // TODO fresh coins should have been removed at spend
            } else {
                // The parent cache does not have an entry, while the child cache does.
                // Move the data up and mark it as dirty.
                CCoinsCacheEntry& entry{itUs->second};
                if (cursor.WillErase(*it)) {
                    // Since this entry will be erased,
                    // we can move the coin into us instead of copying it
                    entry.coin = std::move(it->second.coin);
                } else {
                    entry.coin = it->second.coin;
                }
                if (entry.coin.IsSpent()) {
                    SetSpent(*itUs);
                } else {
                    ++m_dirty_count;
                    CCoinsCacheEntry::SetDirty(*itUs, m_sentinel.unspent);
                    cachedCoinsUsage += entry.coin.DynamicMemoryUsage();
                }
                // We can mark it FRESH in the parent if it was FRESH in the child
                // Otherwise it might have just been flushed from the parent's cache
                // and already exist in the grandparent. However, a compacted spent
                // is equivalent to a DIRTY spent coin in the map, so if there's a
                // compacted spent, FRESH must not be set for the same reason.
                if (it->second.IsFresh() && !IsCompactSpent(it->first)) {
                    Assume(!itUs->second.coin.IsSpent()); // spent coins are never FRESH
                    CCoinsCacheEntry::SetFresh(*itUs, m_sentinel.unspent);
                }
            }
        } else {
            // Found the entry in the parent cache
            if (it->second.IsFresh() && !itUs->second.coin.IsSpent()) {
                // The coin was marked FRESH in the child cache, but the coin
                // exists in the parent cache. If this ever happens, it means
                // the FRESH flag was misapplied and there is a logic error in
                // the calling code.
                throw std::logic_error("FRESH flag misapplied to coin that exists in parent cache");
            }

            if (itUs->second.IsFresh() && it->second.coin.IsSpent()) {
                // The grandparent cache does not have an entry, and the coin
                // has been spent. We can just delete it from the parent cache.
                Assume(TrySub(m_dirty_count, itUs->second.IsDirty()));
                Assume(TrySub(cachedCoinsUsage, itUs->second.coin.DynamicMemoryUsage()));
                Assume(TrySub(m_spent_count, itUs->second.coin.IsSpent() && itUs->second.IsDirty()));
                cacheCoins.erase(itUs);
            } else {
                // A normal modification: fully account for the old coin's
                // removal, then separately for the new coin, since the entry
                // may move between the spent and unspent lists.
                Assume(TrySub(cachedCoinsUsage, itUs->second.coin.DynamicMemoryUsage()));
                Assume(TrySub(m_dirty_count, itUs->second.IsDirty()));
                Assume(TrySub(m_spent_count, itUs->second.coin.IsSpent() && itUs->second.IsDirty()));
                if (cursor.WillErase(*it)) {
                    // Since this entry will be erased,
                    // we can move the coin into us instead of copying it
                    itUs->second.coin = std::move(it->second.coin);
                } else {
                    itUs->second.coin = it->second.coin;
                }
                // The entry may move between the spent and unspent lists, so
                // unlink via SetClean() and relink below. SetClean() clears the
                // FRESH flag, which must be preserved, so remember it first.
                const bool was_fresh{itUs->second.IsFresh()};
                itUs->second.SetClean();
                if (itUs->second.coin.IsSpent()) {
                    Assume(!was_fresh);
                    SetSpent(*itUs);
                } else {
                    CCoinsCacheEntry::SetDirty(*itUs, m_sentinel.unspent);
                    if (was_fresh) CCoinsCacheEntry::SetFresh(*itUs, m_sentinel.unspent);
                    cachedCoinsUsage += itUs->second.coin.DynamicMemoryUsage();
                    ++m_dirty_count;
                }
                // NOTE: It isn't safe to mark the coin as FRESH in the parent
                // cache. If it already existed and was spent in the parent
                // cache then marking it FRESH would prevent that spentness
                // from being flushed to the grandparent.
            }
        }
        MaybeCompactSpents();
    }
    SetBestBlock(in_block_hash);
}

void CCoinsViewCache::ResetCompactSpents()
{
    m_spent_count = 0;
    m_compact_spents.clear();
    m_compact_spents.shrink_to_fit();
    m_spents_filter.Reset(0);
    m_spents_limit = m_compact_spents_threshold;
}

void CCoinsViewCache::SetCompactSpentsThreshold(size_t threshold)
{
    m_compact_spents_threshold = threshold;
    // After the first compaction of a flush cycle, CompactSpents() sets the limit.
    if (m_compact_spents.empty()) {
        m_spents_limit = threshold;
    }
    // If the vector is empty, a lowered threshold may already be exceeded (e.g.
    // after ResizeCoinsCaches()).
    MaybeCompactSpents();
}

void CCoinsViewCache::RemoveShadowedSpents()
{
    std::erase_if(m_compact_spents, [this](const COutPoint& outpoint) {
        return cacheCoins.contains(outpoint);
    });
    // No need to update the spents filter; it will return true for outpoints
    // we removed here, okay since false positives are allowed.
}

void CCoinsViewCache::Flush(bool reallocate_cache)
{
    RemoveShadowedSpents();
    auto cursor{CoinsViewCacheCursor(m_dirty_count, m_sentinel, cacheCoins, /*will_erase=*/true)};
    base->BatchWrite(cursor, m_compact_spents, m_block_hash);
    Assume(m_dirty_count == 0);
    cacheCoins.clear();
    ResetCompactSpents();
    if (reallocate_cache) {
        ReallocateCache();
    }
    cachedCoinsUsage = 0;
}

void CCoinsViewCache::Sync()
{
    RemoveShadowedSpents();
    auto cursor{CoinsViewCacheCursor(m_dirty_count, m_sentinel, cacheCoins, /*will_erase=*/false)};
    base->BatchWrite(cursor, m_compact_spents, m_block_hash);
    Assume(m_dirty_count == 0);
    if (m_sentinel.unspent.second.Next() != &m_sentinel.unspent ||
        m_sentinel.spent.second.Next() != &m_sentinel.spent) {
        /* BatchWrite must clear flags of all entries */
        throw std::logic_error("Not all flagged entries were cleared");
    }
    ResetCompactSpents();
}

void CCoinsViewCache::Reset() noexcept
{
    cacheCoins.clear();
    cachedCoinsUsage = 0;
    m_dirty_count = 0;
    ResetCompactSpents();
    SetBestBlock(uint256::ZERO);
}

void CCoinsViewCache::Uncache(const COutPoint& hash)
{
    CCoinsMap::iterator it = cacheCoins.find(hash);
    if (it != cacheCoins.end() && !it->second.IsDirty()) {
        // Spent map entries are always DIRTY, so only unspent coins can be
        // uncached (compacted spents couldn't be removed from the vector anyway).
        Assume(!it->second.coin.IsSpent());
        Assume(TrySub(cachedCoinsUsage, it->second.coin.DynamicMemoryUsage()));
        TRACEPOINT(utxocache, uncache,
               hash.hash.data(),
               (uint32_t)hash.n,
               (uint32_t)it->second.coin.nHeight,
               (int64_t)it->second.coin.out.nValue,
               (bool)it->second.coin.IsCoinBase());
        cacheCoins.erase(it);
    }
}

unsigned int CCoinsViewCache::GetCacheSize() const {
    return cacheCoins.size() + m_compact_spents.size();
}

bool CCoinsViewCache::HaveInputs(const CTransaction& tx) const
{
    if (!tx.IsCoinBase()) {
        for (unsigned int i = 0; i < tx.vin.size(); i++) {
            if (!HaveCoin(tx.vin[i].prevout)) {
                return false;
            }
        }
    }
    return true;
}

void CCoinsViewCache::ReallocateCache()
{
    // Cache should be empty when we're calling this.
    assert(cacheCoins.size() == 0);
    cacheCoins.~CCoinsMap();
    m_cache_coins_memory_resource.~CCoinsMapMemoryResource();
    ::new (&m_cache_coins_memory_resource) CCoinsMapMemoryResource{};
    ::new (&cacheCoins) CCoinsMap{0, SaltedCoinsCacheHasher{/*deterministic=*/m_deterministic}, CCoinsMap::key_equal{}, &m_cache_coins_memory_resource};
}

// Move all spent map entries into the sorted m_compact_spents vector. A spent
// map entry takes a ~128-byte pool node, a vector element is 36 bytes. The new
// entries are sorted and merged with the old vector into a new exactly sized
// one, so memory briefly peaks at about twice the vector's size, outside the
// cache's memory accounting.
void CCoinsViewCache::CompactSpents()
{
    assert(m_compact_spents_threshold > 0);
    assert(m_spent_count > 0);
    // Lowering the threshold can leave the count above the limit.
    Assume(m_spent_count >= m_spents_limit);
    // Freed map nodes go back to the pool's freelist, not the OS, so reported
    // cache usage stays flat until new coins reuse them.
    constexpr size_t approx_node_size{sizeof(memusage::unordered_node<CoinsCachePair>)};
    LogDebug(BCLog::COINDB, "CompactSpents compacting: %d existing: %d freed: %dMiB\n",
             m_spent_count, m_compact_spents.size(),
             m_spent_count * (approx_node_size - sizeof(COutPoint)) / (1 << 20));
    CompactSpentsList new_spents;
    new_spents.reserve(m_spent_count);
    CompactSpentsList spents;
    spents.reserve(m_compact_spents.size() + m_spent_count);
    // Every spent-list entry is DIRTY.
    Assume(TrySub(m_dirty_count, m_spent_count));
    CoinsCachePair* next_spent;
    for (CoinsCachePair* pair = m_sentinel.spent.second.Next(); pair != &m_sentinel.spent; pair = next_spent) {
        next_spent = pair->second.Next();
        new_spents.push_back(pair->first);
        cacheCoins.erase(pair->first);
    }
    Assume(new_spents.size() == m_spent_count);
    m_spent_count = 0;
    std::sort(new_spents.begin(), new_spents.end());
    std::merge(m_compact_spents.begin(), m_compact_spents.end(),
               new_spents.begin(), new_spents.end(),
               std::back_inserter(spents));
    m_compact_spents = std::move(spents);

    // The vector only grows within a flush cycle, so the filter already holds
    // the old entries unless it must be resized.
    if (m_spents_filter.Fits(m_compact_spents.size())) {
        for (const COutPoint& outpoint : new_spents) m_spents_filter.Insert(outpoint);
    } else {
        m_spents_filter.Reset(m_compact_spents.size());
        for (const COutPoint& outpoint : m_compact_spents) m_spents_filter.Insert(outpoint);
    }
    Assume(m_compact_spents.empty() == m_spents_filter.Empty());
    // The batch grows with the vector (20%) to limit re-merge work, capped at
    // the threshold, which bounds the memory used by spent map entries.
    m_spents_limit = std::min(m_compact_spents.size() * 20 / 100, m_compact_spents_threshold);
    // Tests can enable compaction with a threshold as small as 1; always make progress.
    if (m_spents_limit == 0) m_spents_limit = 1;
}

void CCoinsViewCache::SanityCheck() const
{
    size_t recomputed_usage = 0;
    size_t count_dirty = 0;
    size_t count_spent = 0;
    for (const auto& [_, entry] : cacheCoins) {
        if (entry.coin.IsSpent()) {
            assert(entry.IsDirty() && !entry.IsFresh()); // A spent coin must be dirty and cannot be fresh
            assert(entry.coin.DynamicMemoryUsage() == 0);
            ++count_spent;
        } else {
            assert(entry.IsDirty() || !entry.IsFresh()); // An unspent coin must not be fresh if not dirty
        }

        // Recompute cachedCoinsUsage.
        recomputed_usage += entry.coin.DynamicMemoryUsage();

        // Count the number of entries we expect in the linked list.
        if (entry.IsDirty()) ++count_dirty;
    }
    // Iterate over the linked list of flagged entries.
    size_t count_linked = 0;
    for (auto it = m_sentinel.unspent.second.Next(); it != &m_sentinel.unspent; it = it->second.Next()) {
        assert(!it->second.coin.IsSpent());
        // Verify linked list integrity.
        assert(it->second.Next()->second.Prev() == it);
        assert(it->second.Prev()->second.Next() == it);
        // Verify they are actually flagged.
        assert(it->second.IsDirty());
        // Count the number of entries actually in the list.
        ++count_linked;
    }
    size_t count_linked_spent = 0;
    for (auto it = m_sentinel.spent.second.Next(); it != &m_sentinel.spent; it = it->second.Next()) {
        assert(it->second.coin.IsSpent());
        // Verify linked list integrity.
        assert(it->second.Next()->second.Prev() == it);
        assert(it->second.Prev()->second.Next() == it);
        // Verify they are actually flagged; also, spent coins cannot be fresh.
        assert(it->second.IsDirty());
        assert(!it->second.IsFresh());
        // Count the number of entries actually in the list.
        ++count_linked;
        ++count_linked_spent;
    }
    assert(count_dirty == count_linked);
    assert(count_dirty == m_dirty_count);
    assert(count_spent == count_linked_spent);
    assert(count_spent == m_spent_count);
    assert(recomputed_usage == cachedCoinsUsage);
    // The vector of compacted spent coins must be sorted.
    for (size_t i{1}; i < m_compact_spents.size(); ++i) {
        assert(!(m_compact_spents[i] < m_compact_spents[i - 1]));
    }
    // the bloom filter must have no false negatives for the vector's contents
    for (const COutPoint& outpoint : m_compact_spents) {
        assert(m_spents_filter.MayContain(outpoint));
    }
}

CCoinsViewCache::ResetGuard CoinsViewOverlay::StartFetching(const CBlock& block LIFETIMEBOUND) noexcept
{
    Assert(m_futures.empty());
    Assert(m_inputs.empty());
    Assert(m_input_head.load(std::memory_order_relaxed) == 0);
    Assert(m_input_tail == 0);
    if (const auto workers_count{m_thread_pool->WorkersCount()}; workers_count > 0 && block.vtx.size() > 1) {
        // Loop through the block inputs and set their prevouts in the queue.
        // Filter inputs that spend outputs created earlier in the same block. These outputs will be created
        // directly in the cache from the tx that creates them, so they will not be requested from a base view.
        std::unordered_set<Txid, SaltedCoinsCacheHasher> earlier_txids;
        earlier_txids.reserve(block.vtx.size());
        earlier_txids.emplace(block.vtx[0]->GetHash());
        for (const auto& tx : block.vtx | std::views::drop(1)) {
            for (const auto& input : tx->vin) {
                if (!earlier_txids.contains(input.prevout.hash)) m_inputs.emplace_back(input.prevout);
            }
            earlier_txids.emplace(tx->GetHash());
        }
        // Only submit tasks if we have something to fetch.
        if (m_inputs.size()) {
            std::vector<std::function<void()>> tasks(workers_count, [this] {
                while (ProcessInput()) {}
            });
            if (auto futures{m_thread_pool->Submit(std::move(tasks))}) {
                m_futures = std::move(*futures);
            } else {
                // Submit can fail if a shared owner of the thread pool outside of this class calls Stop() or
                // Interrupt() on a different thread after we call WorkersCount() above. In that case parallel
                // fetching will not make progress, so we clear the inputs to fall back to single threaded fetching.
                LogWarning("Failed to submit prevout fetch tasks (%s); falling back to single-threaded fetching for this block.", SubmitErrorString(futures.error()));
                m_inputs.clear();
                StopFetching(); // Assert nothing changed if we failed to start tasks.
            }
        }
    }
    return CreateResetGuard();
}

static const uint64_t MIN_TRANSACTION_OUTPUT_WEIGHT{WITNESS_SCALE_FACTOR * ::GetSerializeSize(CTxOut())};
static const uint64_t MAX_OUTPUTS_PER_BLOCK{MAX_BLOCK_WEIGHT / MIN_TRANSACTION_OUTPUT_WEIGHT};

const Coin& AccessByTxid(const CCoinsViewCache& view, const Txid& txid)
{
    COutPoint iter(txid, 0);
    while (iter.n < MAX_OUTPUTS_PER_BLOCK) {
        const Coin& alternate = view.AccessCoin(iter);
        if (!alternate.IsSpent()) return alternate;
        ++iter.n;
    }
    return coinEmpty;
}

template <typename ReturnType, typename Func>
static ReturnType ExecuteBackedWrapper(Func func, const std::vector<std::function<void()>>& err_callbacks)
{
    try {
        return func();
    } catch(const std::runtime_error& e) {
        for (const auto& f : err_callbacks) {
            f();
        }
        LogError("Error reading from database: %s\n", e.what());
        // Starting the shutdown sequence and returning false to the caller would be
        // interpreted as 'entry not found' (as opposed to unable to read data), and
        // could lead to invalid interpretation. Just exit immediately, as we can't
        // continue anyway, and all writes should be atomic.
        std::abort();
    }
}

std::optional<Coin> CCoinsViewErrorCatcher::GetCoin(const COutPoint& outpoint) const
{
    return ExecuteBackedWrapper<std::optional<Coin>>([&]() { return CCoinsViewBacked::GetCoin(outpoint); }, m_err_callbacks);
}

bool CCoinsViewErrorCatcher::HaveCoin(const COutPoint& outpoint) const
{
    return ExecuteBackedWrapper<bool>([&]() { return CCoinsViewBacked::HaveCoin(outpoint); }, m_err_callbacks);
}

std::optional<Coin> CCoinsViewErrorCatcher::PeekCoin(const COutPoint& outpoint) const
{
    return ExecuteBackedWrapper<std::optional<Coin>>([&]() { return CCoinsViewBacked::PeekCoin(outpoint); }, m_err_callbacks);
}
