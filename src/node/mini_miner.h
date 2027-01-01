// Copyright (c) 2022-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_MINI_MINER_H
#define BITCOIN_NODE_MINI_MINER_H

#include <attributes.h>
#include <consensus/amount.h>
#include <primitives/transaction.h>
#include <util/feefrac.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <vector>

class CFeeRate;
class CTxMemPool;

namespace kernel {
struct MemPoolLimits;
} // namespace kernel

namespace node {

/** A transaction with the fee and weight used for selecting it into a block. */
struct MiniMinerMempoolEntry {
    CTransactionRef tx;
    FeePerWeight feerate;
};

/** A chunk of transactions with its feerate. Transactions are in linearization order. */
struct MiniMinerChunk {
    FeePerWeight feerate;
    std::vector<Txid> txids;
};

/** A minimal version of BlockAssembler, selecting transactions by chunk feerate. Allows us to
 * run this algorithm on a limited set of transactions (e.g. subset of mempool) instead of the
 * entire mempool, ignoring consensus rules.
 * Callers may use this to:
 * - Calculate the "bump fee" needed to spend an unconfirmed UTXO at a given feerate
 * - Get the chunks of the relevant mempool transactions in the order they would be selected for
 *   inclusion in a block
 */
class MiniMiner
{
    // False if we failed to retrieve mempool entries (i.e. cluster size too large).
    bool m_valid{true};

    // If multiple argument outpoints correspond to the same transaction, cache them together in
    // a single entry indexed by txid. Then we can just work with txids since all outpoints from
    // the same tx will have the same bumpfee. Excludes non-mempool transactions.
    std::map<Txid, std::vector<COutPoint>> m_requested_outpoints_by_txid;

    // Outpoints with a bump fee of 0: confirmed, not in the mempool, or created by a
    // to-be-replaced transaction.
    std::vector<COutPoint> m_zero_bump_fee_outpoints;

    struct Entry {
        CTransactionRef tx;
        int64_t vsize;
        CAmount fee;
        /** Index into m_chunks of the chunk this entry is in. */
        size_t chunk_index{0};
    };

    /** Main data structure holding the entries, can be indexed by txid */
    std::map<Txid, Entry> m_entries_by_txid;

    /** Chunks in the order they would be selected for inclusion in a block. */
    std::vector<MiniMinerChunk> m_chunks;

    /** Returns the number of leading chunks in m_chunks that make it into a block at target_feerate. */
    size_t CountChunksInBlock(const CFeeRate& target_feerate) const;

    /** Returns the fee needed to bring the given entries, and the entries they spend
     * that are not in the block, to the target feerate. */
    CAmount CalculatePackageBumpFee(std::vector<const Entry*> entries, size_t chunks_in_block, const CFeeRate& target_feerate) const;

public:
    /** Constructor that takes a list of outpoints that may or may not belong to transactions in the
     * mempool. Copies out information about the relevant transactions in the mempool. If any
     * outpoint is spent in the mempool, the mempool must not have an active ChangeSet.
    */
    MiniMiner(CTxMemPool& mempool, const std::vector<COutPoint>& outpoints);

    /** Returns false if the results cannot be calculated. */
    bool IsValid() const { return m_valid; }

    /** Returns the chunks in the order they would be selected for inclusion in a block. */
    const std::vector<MiniMinerChunk>& GetChunks() const LIFETIMEBOUND { return m_chunks; }

    /** Returns the txids of the transactions that make it into a block at target_feerate. */
    std::set<Txid> GetBlockTxids(const CFeeRate& target_feerate) const;

    /** For each outpoint corresponding to a transaction that does not make it into a block at
     * target_feerate, calculate the cost of bumping that transaction (and the transactions it
     * spends that do not make it into the block) to target_feerate. Returns a map from outpoint
     * to bump fee, or an empty map if they cannot be calculated. */
    std::map<COutPoint, CAmount> CalculateBumpFees(const CFeeRate& target_feerate) const;

    /** Calculate the cost of bumping all transactions that do not make it into a block at
     * target_feerate to target_feerate. Returns the total bump fee, or std::nullopt if it cannot
     * be calculated. */
    std::optional<CAmount> CalculateTotalBumpFees(const CFeeRate& target_feerate) const;
};

/** Linearize manually constructed entries and return their chunks in the order they would be
 * selected for inclusion in a block. Entries must have unique txids, positive weights and correct
 * values. Clusters are limited by the cluster limits in limits, as in the mempool. Returns
 * std::nullopt if a cluster exceeds the limits.
 */
std::optional<std::vector<MiniMinerChunk>> GetChunks(const std::vector<MiniMinerMempoolEntry>& entries, const kernel::MemPoolLimits& limits);
} // namespace node

#endif // BITCOIN_NODE_MINI_MINER_H
