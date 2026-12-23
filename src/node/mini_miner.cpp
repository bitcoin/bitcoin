// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/mini_miner.h>

#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <policy/feerate.h>
#include <primitives/transaction.h>
#include <sync.h>
#include <txgraph.h>
#include <txmempool.h>
#include <util/check.h>
#include <util/feefrac.h>

#include <algorithm>
#include <compare>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace node {

MiniMiner::MiniMiner(CTxMemPool& mempool, const std::vector<COutPoint>& outpoints)
{
    LOCK(mempool.cs);
    // txids of to-be-replaced transactions
    std::set<Txid> to_be_replaced;
    // Find which outpoints to calculate bump fees for.
    // Anything that's spent by the mempool is to-be-replaced
    // Anything otherwise unavailable just has a bump fee of 0
    for (const auto& outpoint : outpoints) {
        if (const auto ptx{mempool.GetConflictTx(outpoint)}) {
            // This outpoint is already being spent by another transaction in the mempool. We
            // assume that the caller wants to replace this transaction and its descendants. It
            // would be unusual for the transaction to have descendants as the wallet won’t normally
            // attempt to replace transactions with descendants. If the outpoint is from a mempool
            // transaction, we still need to calculate its bump fee (added to
            // m_requested_outpoints_by_txid below), but after removing the to-be-replaced entries.
            //
            // Note that the descendants of a transaction include the transaction itself. Also note,
            // that this is only calculating bump fees. RBF fee rules should be handled separately.
            CTxMemPool::setEntries descendants;
            mempool.CalculateDescendants(mempool.GetIter(ptx->GetHash()).value(), descendants);
            for (const auto& desc_txiter : descendants) {
                to_be_replaced.insert(desc_txiter->GetTx().GetHash());
            }
        }

        if (!mempool.exists(outpoint.hash)) {
            // This UTXO is either confirmed or not yet submitted to mempool.
            // If it's confirmed, no bump fee is required.
            // If it's not yet submitted, we have no information, so return 0.
            m_zero_bump_fee_outpoints.push_back(outpoint);
            continue;
        }

        // UXTO is created by transaction in mempool, add to map.
        // Note: This will either create a missing entry or add the outpoint to an existing entry
        m_requested_outpoints_by_txid[outpoint.hash].push_back(outpoint);
    }

    // No unconfirmed UTXOs, so nothing mempool-related needs to be calculated.
    if (m_requested_outpoints_by_txid.empty()) return;

    // Calculate the cluster and construct the entry map.
    auto txids_needed{m_requested_outpoints_by_txid | std::views::keys};
    const auto cluster = mempool.GatherClusters({txids_needed.begin(), txids_needed.end()});
    if (cluster.empty()) {
        // An empty cluster means that at least one of the transactions is missing from the mempool
        // (should not be possible given processing above) or DoS limit was hit.
        m_valid = false;
        return;
    }

    // Outputs of to-be-replaced transactions have a bump fee of 0; spending them is impossible as
    // they will no longer exist after the replacement.
    for (auto it{m_requested_outpoints_by_txid.begin()}; it != m_requested_outpoints_by_txid.end();) {
        if (to_be_replaced.contains(it->first)) {
            m_zero_bump_fee_outpoints.insert(m_zero_bump_fee_outpoints.end(), it->second.begin(), it->second.end());
            it = m_requested_outpoints_by_txid.erase(it);
        } else {
            ++it;
        }
    }

    // Stage the removal of the to-be-replaced transactions, so that the chunks are those of the
    // mempool after the replacement.
    std::unique_ptr<CTxMemPool::ChangeSet> changeset;
    if (!to_be_replaced.empty()) {
        changeset = mempool.GetChangeSet();
        for (const auto& txiter : cluster) {
            if (to_be_replaced.contains(txiter->GetTx().GetHash())) changeset->StageRemoval(txiter);
        }
    }

    struct ClusterChunk {
        MiniMinerChunk chunk;
        // Total size of this chunk and the chunks before it in its cluster with the same feerate.
        int64_t equal_feerate_prefix_size;
        Txid max_txid;
    };
    std::vector<ClusterChunk> cluster_chunks;
    for (const auto& txiter : cluster) {
        const auto& txid{txiter->GetTx().GetHash()};
        // Skip to-be-replaced transactions, and transactions whose cluster has already been added.
        if (to_be_replaced.contains(txid) || m_entries_by_txid.contains(txid)) continue;

        std::vector<CTxMemPool::Chunk> chunks;
        if (changeset) {
            chunks = changeset->GetClusterChunks(*txiter);
        } else {
            chunks = mempool.GetClusterChunks(*txiter);
        }
        for (size_t i{0}; i < chunks.size(); ++i) {
            const auto& [chunk_entries, chunk_feerate]{chunks[i]};
            ClusterChunk cluster_chunk{.chunk = {.feerate = chunk_feerate, .txids = {}},
                                       .equal_feerate_prefix_size = chunk_feerate.size,
                                       .max_txid = {}};
            if (i > 0 && ByRatio{chunk_feerate} == ByRatio{cluster_chunks.back().chunk.feerate}) {
                cluster_chunk.equal_feerate_prefix_size += cluster_chunks.back().equal_feerate_prefix_size;
            }
            for (const CTxMemPoolEntry* entry : chunk_entries) {
                const Txid& entry_txid{entry->GetTx().GetHash()};
                cluster_chunk.chunk.txids.push_back(entry_txid);
                cluster_chunk.max_txid = std::max(cluster_chunk.max_txid, entry_txid);
                m_entries_by_txid.emplace(entry_txid,
                    Entry{.tx = entry->GetSharedTx(),
                          .vsize = entry->GetTxSize(),
                          .fee = entry->GetModifiedFee()});
            }
            cluster_chunks.push_back(std::move(cluster_chunk));
        }
    }

    // Order the chunks of all clusters as TxGraph does: by feerate, then by equal-feerate prefix
    // size, then by highest txid.
    std::ranges::sort(cluster_chunks, [](const ClusterChunk& a, const ClusterChunk& b) {
        const auto feerate_cmp{ByRatio{a.chunk.feerate} <=> ByRatio{b.chunk.feerate}};
        if (feerate_cmp != 0) return feerate_cmp > 0;
        if (a.equal_feerate_prefix_size != b.equal_feerate_prefix_size) {
            return a.equal_feerate_prefix_size < b.equal_feerate_prefix_size;
        }
        return a.max_txid < b.max_txid;
    });
    m_chunks.reserve(cluster_chunks.size());
    for (size_t i{0}; i < cluster_chunks.size(); ++i) {
        for (const auto& txid : cluster_chunks[i].chunk.txids) {
            m_entries_by_txid.at(txid).chunk_index = i;
        }
        m_chunks.push_back(std::move(cluster_chunks[i].chunk));
    }

    Assume(m_requested_outpoints_by_txid.size() <= outpoints.size());
}

namespace {
struct TxidRef : public TxGraph::Ref {
    Txid txid;
};

std::strong_ordering CompareTxids(const TxGraph::Ref& a, const TxGraph::Ref& b) noexcept
{
    return static_cast<const TxidRef&>(a).txid <=> static_cast<const TxidRef&>(b).txid;
}
} // namespace

std::optional<std::vector<MiniMinerChunk>> GetChunks(const std::vector<MiniMinerMempoolEntry>& entries, const kernel::MemPoolLimits& limits)
{
    // Add the entries and their dependencies to a TxGraph to linearize them.
    std::map<Txid, TxidRef> refs;
    const auto graph{MakeTxGraph(
        /*max_cluster_count=*/limits.cluster_count,
        /*max_cluster_size=*/limits.cluster_size_vbytes * WITNESS_SCALE_FACTOR,
        /*acceptable_cost=*/ACCEPTABLE_COST,
        /*fallback_order=*/CompareTxids)};
    for (const auto& entry : entries) {
        // Weights must be positive.
        if (!Assume(entry.feerate.size > 0)) return std::nullopt;
        TxidRef& ref{refs[entry.tx->GetHash()]};
        ref.txid = entry.tx->GetHash();
        graph->AddTransaction(ref, entry.feerate);
    }
    for (const auto& entry : entries) {
        const TxidRef& child{refs.at(entry.tx->GetHash())};
        for (const auto& input : entry.tx->vin) {
            if (auto parent{refs.find(input.prevout.hash)}; parent != refs.end()) {
                graph->AddDependency(/*parent=*/parent->second, /*child=*/child);
            }
        }
    }
    if (graph->IsOversized(TxGraph::Level::MAIN)) {
        return std::nullopt;
    }
    // Draw the chunks in the order a block would include them.
    std::vector<MiniMinerChunk> chunks;
    const auto builder{graph->GetBlockBuilder()};
    while (const auto chunk{builder->GetCurrentChunk()}) {
        const auto& [chunk_refs, chunk_feerate]{*chunk};
        MiniMinerChunk& mini_miner_chunk{chunks.emplace_back(MiniMinerChunk{.feerate = chunk_feerate, .txids = {}})};
        for (const auto* ref : chunk_refs) mini_miner_chunk.txids.push_back(static_cast<const TxidRef*>(ref)->txid);
        builder->Include();
    }
    return chunks;
}

size_t MiniMiner::CountChunksInBlock(const CFeeRate& target_feerate) const
{
    // Chunks make it into the block in order, until one is below the target feerate. Unlike
    // BlockAssembler, chunk weights are not rounded up to whole vbytes, so that chunks are compared
    // in the order they are sorted, and a chunk makes it into the block iff it meets the target
    // feerate.
    const FeePerVSize target{target_feerate.GetFeePerVSize()};
    const FeePerWeight target_per_weight{target.fee, target.size * WITNESS_SCALE_FACTOR};
    const auto it{std::ranges::find_if(m_chunks, [&](const MiniMinerChunk& chunk) {
        return ByRatio{chunk.feerate} < ByRatio{target_per_weight};
    })};
    return it - m_chunks.begin();
}

std::set<Txid> MiniMiner::GetBlockTxids(const CFeeRate& target_feerate) const
{
    std::set<Txid> txids;
    for (const auto& chunk : std::span{m_chunks}.first(CountChunksInBlock(target_feerate))) {
        txids.insert(chunk.txids.begin(), chunk.txids.end());
    }
    return txids;
}

CAmount MiniMiner::CalculatePackageBumpFee(std::vector<const Entry*> entries, size_t chunks_in_block, const CFeeRate& target_feerate) const
{
    // A transaction will only be picked into a block when its chunk meets the target feerate.
    // Ancestors may form a chunk without the transaction, in which case they are picked into the
    // block, while the transaction has to be bumped on its own. So here is an example:
    //
    //               ┌─────────────────┐
    //               │                 │
    //               │   Grandparent   │
    //               │    1700 vB      │
    //               │    1700 sats    │                    Target feerate: 10    s/vB
    //               │       1 s/vB    │                      GP, P1, P2 chunk: 10.33 s/vB
    //               │                 │                               C chunk:  9    s/vB
    //               └──────▲───▲──────┘
    //                      │   │
    // ┌───────────────┐    │   │    ┌──────────────┐
    // │               ├────┘   └────┤              │
    // │   Parent 1    │             │   Parent 2   │
    // │    200 vB     │             │    200 vB    │
    // │  17000 sats   │             │   3000 sats  │
    // │     85 s/vB   │             │     15 s/vB  │
    // │               │             │              │
    // └───────────▲───┘             └───▲──────────┘
    //             │                     │
    //             │    ┌───────────┐    │
    //             └────┤           ├────┘
    //                  │   Child   │
    //                  │  100 vB   │
    //                  │  900 sats │
    //                  │    9 s/vB │
    //                  │           │
    //                  └───────────┘
    //
    // The chunk of the grandparent and parents is picked into the block, the chunk of the child
    // is not. We therefore calculate the bump fee that is necessary to elevate the transaction and
    // its ancestors that are not in the block, i.e. that are in chunks below the target feerate,
    // to the target feerate:
    //         target_feerate × package_size - package_fees
    // For the child, that is 10 s/vB × 100 vB - 900 sats = 100 sats.
    std::set<const Entry*> to_bump;
    CAmount fee{0};
    int64_t vsize{0};
    while (!entries.empty()) {
        const Entry* entry{entries.back()};
        entries.pop_back();
        // Transactions in the block don't need to be bumped.
        if (entry->chunk_index < chunks_in_block || !to_bump.insert(entry).second) continue;
        fee += entry->fee;
        vsize += entry->vsize;
        for (const auto& input : entry->tx->vin) {
            if (const auto it{m_entries_by_txid.find(input.prevout.hash)}; it != m_entries_by_txid.end()) {
                entries.push_back(&it->second);
            }
        }
    }
    // Summing the sizes of individual transactions may round up compared to the weight of their
    // chunk, which can only overestimate the bump fee. The deficit can only be negative if the
    // linearization is not optimal.
    return std::max<CAmount>(0, target_feerate.GetFee(vsize) - fee);
}

std::map<COutPoint, CAmount> MiniMiner::CalculateBumpFees(const CFeeRate& target_feerate) const
{
    if (!m_valid) return {};
    std::map<COutPoint, CAmount> bump_fees;
    for (const auto& outpoint : m_zero_bump_fee_outpoints) bump_fees.emplace(outpoint, 0);
    const size_t chunks_in_block{CountChunksInBlock(target_feerate)};
    for (const auto& [txid, outpoints] : m_requested_outpoints_by_txid) {
        const CAmount bump_fee{CalculatePackageBumpFee({&m_entries_by_txid.at(txid)}, chunks_in_block, target_feerate)};
        for (const auto& outpoint : outpoints) bump_fees.emplace(outpoint, bump_fee);
    }
    return bump_fees;
}

std::optional<CAmount> MiniMiner::CalculateTotalBumpFees(const CFeeRate& target_feerate) const
{
    if (!m_valid) return std::nullopt;
    std::vector<const Entry*> entries;
    entries.reserve(m_requested_outpoints_by_txid.size());
    for (const auto& [txid, _] : m_requested_outpoints_by_txid) {
        entries.push_back(&m_entries_by_txid.at(txid));
    }
    return CalculatePackageBumpFee(std::move(entries), CountChunksInBlock(target_feerate), target_feerate);
}
} // namespace node
