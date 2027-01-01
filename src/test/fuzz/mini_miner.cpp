// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/mini_miner.h>

#include <cluster_linearize.h>
#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <kernel/cs_main.h>
#include <kernel/mempool_removal_reason.h>
#include <node/miner.h>
#include <node/mining_types.h>
#include <policy/feerate.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <test/util/cluster_linearize.h>
#include <test/util/random.h>
#include <test/util/script.h>
#include <test/util/setup_common.h>
#include <test/util/time.h>
#include <test/util/txmempool.h>
#include <txgraph.h>
#include <txmempool.h>
#include <uint256.h>
#include <util/bitset.h>
#include <util/check.h>
#include <util/feefrac.h>
#include <util/translation.h>
#include <validation.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace {

const TestingSetup* g_setup;
std::deque<COutPoint> g_available_coins;
void initialize_miner()
{
    static const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();
    g_setup = testing_setup.get();
    for (uint32_t i = 0; i < uint32_t{100}; ++i) {
        g_available_coins.emplace_back(Txid::FromUint256(uint256::ZERO), i);
    }
}

/** Whether chunks, which are all in the same mempool cluster, are an optimal chunking of the
 *  transactions they contain. */
bool IsOptimalCluster(const CTxMemPool& pool, const std::vector<const node::MiniMinerChunk*>& chunks) EXCLUSIVE_LOCKS_REQUIRED(pool.cs)
{
    using SetType = BitSet<MAX_CLUSTER_COUNT_LIMIT>;
    cluster_linearize::DepGraph<SetType> depgraph;
    std::map<Txid, cluster_linearize::DepGraphIndex> indexes;
    std::vector<FeeFrac> chunk_feerates;
    for (const auto* chunk : chunks) {
        chunk_feerates.push_back(chunk->feerate);
        for (const auto& txid : chunk->txids) {
            const CTxMemPoolEntry& entry{*Assert(pool.GetEntry(txid))};
            indexes.emplace(txid, depgraph.AddTransaction(FeeFrac{entry.GetModifiedFee(), entry.GetAdjustedWeight()}));
        }
    }
    for (const auto& [txid, index] : indexes) {
        for (const auto& input : Assert(pool.GetEntry(txid))->GetTx().vin) {
            if (const auto parent{indexes.find(input.prevout.hash)}; parent != indexes.end()) {
                depgraph.AddDependencies(SetType::Singleton(parent->second), index);
            }
        }
    }
    const auto [linearization, optimal, cost]{cluster_linearize::Linearize(
        /*depgraph=*/depgraph,
        /*max_cost=*/cluster_linearize::MaxOptimalLinearizationCost(depgraph.TxCount()) + 1,
        /*rng_seed=*/0,
        /*fallback_order=*/cluster_linearize::IndexTxOrder{},
        /*old_linearization=*/{},
        /*is_topological=*/false)};
    return optimal && CompareChunks(cluster_linearize::ChunkLinearization(depgraph, linearization), chunk_feerates) == 0;
}

/** Whether chunks are an optimal chunking of the mempool transactions they contain. */
bool IsOptimal(const CTxMemPool& pool, const std::vector<node::MiniMinerChunk>& chunks) EXCLUSIVE_LOCKS_REQUIRED(pool.cs)
{
    std::map<const CTxMemPoolEntry*, std::vector<const node::MiniMinerChunk*>> chunks_by_cluster;
    for (const auto& chunk : chunks) {
        chunks_by_cluster[pool.GetCluster(chunk.txids.front()).front()].push_back(&chunk);
    }
    for (const auto& [_, cluster_chunks] : chunks_by_cluster) {
        if (!IsOptimalCluster(pool, cluster_chunks)) return false;
    }
    return true;
}

/** Get the chunks of the mempool in the order BlockAssembler considers them. */
std::vector<node::MiniMinerChunk> GetBlockBuilderChunks(const CTxMemPool& pool) EXCLUSIVE_LOCKS_REQUIRED(pool.cs)
{
    std::vector<node::MiniMinerChunk> chunks;
    pool.StartBlockBuilding();
    while (true) {
        std::vector<CTxMemPoolEntry::CTxMemPoolEntryRef> entries;
        const FeePerWeight chunk_feerate{pool.GetBlockBuilderChunk(entries)};
        if (entries.empty()) break;
        node::MiniMinerChunk& chunk{chunks.emplace_back(node::MiniMinerChunk{.feerate = chunk_feerate, .txids = {}})};
        for (const CTxMemPoolEntry& entry : entries) chunk.txids.push_back(entry.GetTx().GetHash());
        pool.IncludeBuilderChunk();
    }
    pool.StopBlockBuilding();
    return chunks;
}

/** Get the txids of the transactions in chunks. */
std::multiset<Txid> GetChunkTxids(const std::vector<node::MiniMinerChunk>& chunks)
{
    std::multiset<Txid> txids;
    for (const auto& chunk : chunks) txids.insert(chunk.txids.begin(), chunk.txids.end());
    return txids;
}

// Test that the MiniMiner can run with various outpoints and feerates.
FUZZ_TARGET(mini_miner, .init = initialize_miner)
{
    SeedRandomStateForTest(SeedRand::ZEROS);
    FuzzedDataProvider fuzzed_data_provider{buffer.data(), buffer.size()};
    FakeNodeClock clock{ConsumeTime(fuzzed_data_provider)};
    bilingual_str error;
    CTxMemPool pool{CTxMemPool::Options{}, error};
    Assert(error.empty());
    std::vector<COutPoint> outpoints;
    std::deque<COutPoint> available_coins = g_available_coins;
    LOCK2(::cs_main, pool.cs);
    // Cluster size cannot exceed 500
    LIMITED_WHILE (!available_coins.empty(), 100) {
        CMutableTransaction mtx = CMutableTransaction();
        const size_t num_inputs = fuzzed_data_provider.ConsumeIntegralInRange<size_t>(1, available_coins.size());
        const size_t num_outputs = fuzzed_data_provider.ConsumeIntegralInRange<size_t>(1, 50);
        for (size_t n{0}; n < num_inputs; ++n) {
            auto prevout = available_coins.front();
            mtx.vin.emplace_back(prevout, CScript());
            // Witness data makes the weight not a multiple of WITNESS_SCALE_FACTOR.
            const size_t witness_size{fuzzed_data_provider.ConsumeIntegralInRange<size_t>(0, 100)};
            mtx.vin.back().scriptWitness = CScriptWitness{{std::vector<unsigned char>(witness_size)}};
            available_coins.pop_front();
        }
        for (uint32_t n{0}; n < num_outputs; ++n) {
            mtx.vout.emplace_back(100, P2WSH_OP_TRUE);
        }
        CTransactionRef tx = MakeTransactionRef(mtx);
        TestMemPoolEntryHelper entry;
        const CAmount fee{ConsumeMoney(fuzzed_data_provider, /*max=*/MAX_MONEY/100000)};
        assert(MoneyRange(fee));
        TryAddToMempool(pool, entry.Fee(fee).FromTx(tx));

        // All outputs are available to spend
        for (uint32_t n{0}; n < num_outputs; ++n) {
            if (fuzzed_data_provider.ConsumeBool()) {
                available_coins.emplace_back(tx->GetHash(), n);
            }
        }

        if (fuzzed_data_provider.ConsumeBool() && !tx->vout.empty()) {
            // Add outpoint from this tx (may or not be spent by a later tx)
            outpoints.emplace_back(tx->GetHash(),
                                          (uint32_t)fuzzed_data_provider.ConsumeIntegralInRange<size_t>(0, tx->vout.size()));
        } else {
            // Add some random outpoint (will be interpreted as confirmed or not yet submitted
            // to mempool).
            auto outpoint = ConsumeDeserializable<COutPoint>(fuzzed_data_provider);
            if (outpoint.has_value() && std::find(outpoints.begin(), outpoints.end(), *outpoint) == outpoints.end()) {
                outpoints.push_back(*outpoint);
            }
        }
    }

    const CFeeRate target_feerate{CFeeRate{ConsumeMoney(fuzzed_data_provider, /*max=*/MAX_MONEY/1000)}};
    node::MiniMiner mini_miner{pool, outpoints};
    assert(mini_miner.IsValid());
    const auto bump_fees = mini_miner.CalculateBumpFees(target_feerate);
    CAmount sum_fees = 0;
    for (const auto& outpoint : outpoints) {
        auto it = bump_fees.find(outpoint);
        assert(it != bump_fees.end());
        assert(it->second >= 0);
        sum_fees += it->second;
    }
    const auto total_bumpfee = mini_miner.CalculateTotalBumpFees(target_feerate);
    assert(total_bumpfee.has_value());
    // Overlapping ancestry across multiple outpoints can only reduce the total bump fee, and a
    // higher target feerate can only increase the bump fees. This relies on the chunks being
    // optimal, as otherwise ancestors that do not make it into the block may have a higher feerate
    // than the target feerate.
    const CFeeRate higher_target_feerate{target_feerate.GetFeePerK() + ConsumeMoney(fuzzed_data_provider, /*max=*/MAX_MONEY/1000)};
    const auto higher_bump_fees{mini_miner.CalculateBumpFees(higher_target_feerate)};
    const bool higher_bump_fees_increase{std::ranges::all_of(bump_fees, [&](const auto& bump_fee) {
        return higher_bump_fees.at(bump_fee.first) >= bump_fee.second;
    })};
    const auto higher_total_bumpfee{mini_miner.CalculateTotalBumpFees(higher_target_feerate)};
    assert(higher_total_bumpfee.has_value());
    if (sum_fees < *total_bumpfee || !higher_bump_fees_increase || *higher_total_bumpfee < *total_bumpfee) {
        assert(!IsOptimal(pool, mini_miner.GetChunks()));
    }
}

// Test that MiniMiner and BlockAssembler build the same block given the same transactions and constraints.
FUZZ_TARGET(mini_miner_selection, .init = initialize_miner)
{
    SeedRandomStateForTest(SeedRand::ZEROS);
    FuzzedDataProvider fuzzed_data_provider{buffer.data(), buffer.size()};
    FakeNodeClock clock{ConsumeTime(fuzzed_data_provider)};
    bilingual_str error;
    CTxMemPool pool{CTxMemPool::Options{}, error};
    Assert(error.empty());
    // Make a copy to preserve determinism.
    std::deque<COutPoint> available_coins = g_available_coins;
    std::vector<CTransactionRef> transactions;

    LOCK2(::cs_main, pool.cs);
    LIMITED_WHILE (fuzzed_data_provider.ConsumeBool() && !available_coins.empty(), 100) {
        CMutableTransaction mtx = CMutableTransaction();
        assert(!available_coins.empty());
        const size_t num_inputs = std::min(size_t{2}, available_coins.size());
        const size_t num_outputs = fuzzed_data_provider.ConsumeIntegralInRange<size_t>(2, 5);
        for (size_t n{0}; n < num_inputs; ++n) {
            auto prevout = available_coins.at(0);
            mtx.vin.emplace_back(prevout, CScript());
            // Witness data makes the weight not a multiple of WITNESS_SCALE_FACTOR.
            const size_t witness_size{fuzzed_data_provider.ConsumeIntegralInRange<size_t>(0, 100)};
            mtx.vin.back().scriptWitness = CScriptWitness{{std::vector<unsigned char>(witness_size)}};
            available_coins.pop_front();
        }
        for (uint32_t n{0}; n < num_outputs; ++n) {
            mtx.vout.emplace_back(100, P2WSH_OP_TRUE);
        }
        CTransactionRef tx = MakeTransactionRef(mtx);

        TestMemPoolEntryHelper entry;
        const CAmount fee{ConsumeMoney(fuzzed_data_provider, /*max=*/MAX_MONEY / 100000)};
        assert(MoneyRange(fee));
        // Sigops make the weight used for selection differ from the transaction weight. The sigops
        // of all transactions fit in a block.
        const unsigned int sigop_cost{fuzzed_data_provider.ConsumeIntegralInRange<unsigned int>(0, 400)};
        TryAddToMempool(pool, entry.Fee(fee).SigOpsCost(sigop_cost).FromTx(tx));
        // The transaction is not added if its cluster would exceed the cluster limits.
        if (!pool.exists(tx->GetHash())) continue;
        transactions.push_back(tx);
        if (fuzzed_data_provider.ConsumeBool()) {
            // The modified fee may be negative.
            pool.PrioritiseTransaction(tx->GetHash(), fuzzed_data_provider.ConsumeIntegralInRange<CAmount>(-MAX_MONEY / 100000, MAX_MONEY / 100000));
        }

        // All but the last output may be spent by later transactions, so every transaction has an
        // unspent output.
        for (uint32_t n{0}; n < num_outputs - 1; ++n) {
            if (fuzzed_data_provider.ConsumeBool()) {
                available_coins.emplace_front(tx->GetHash(), n);
            } else {
                available_coins.emplace_back(tx->GetHash(), n);
            }
        }
    }
    // MiniMiner ignores block limits, so the whole mempool must fit in one block.
    assert(pool.GetTotalTxSize() * WITNESS_SCALE_FACTOR < MAX_BLOCK_WEIGHT - DEFAULT_BLOCK_RESERVED_WEIGHT);
    // MiniMiner interprets spent outpoints as to-be-replaced, together with their spenders and
    // descendants.
    std::vector<COutPoint> outpoints;
    std::vector<COutPoint> spent_outpoints;
    for (const auto& coin : g_available_coins) {
        if (!pool.GetConflictTx(coin)) {
            outpoints.push_back(coin);
        } else if (fuzzed_data_provider.ConsumeBool()) {
            outpoints.push_back(coin);
            spent_outpoints.push_back(coin);
        }
    }
    for (const auto& tx : transactions) {
        assert(pool.exists(tx->GetHash()));
        for (uint32_t n{0}; n < tx->vout.size(); ++n) {
            COutPoint coin{tx->GetHash(), n};
            if (!pool.GetConflictTx(coin)) {
                outpoints.push_back(coin);
            } else if (fuzzed_data_provider.ConsumeBool()) {
                outpoints.push_back(coin);
                spent_outpoints.push_back(coin);
            }
        }
    }
    CFeeRate target_feerate;
    if (fuzzed_data_provider.ConsumeBool()) {
        target_feerate = CFeeRate{ConsumeMoney(fuzzed_data_provider, /*max=*/MAX_MONEY / 100000)};
    }

    node::BlockCreateOptions miner_options{
        .block_min_fee_rate = target_feerate,
        .block_max_weight = MAX_BLOCK_WEIGHT,
        .coinbase_output_script = CScript() << OP_0,
        .test_block_validity = false,
    };

    node::BlockAssembler miner{g_setup->m_node.chainman->ActiveChainstate(), &pool, miner_options};
    const auto pool_size{pool.size()};
    node::MiniMiner mini_miner{pool, outpoints};
    assert(mini_miner.IsValid());
    // MiniMiner does not modify the mempool.
    assert(pool.size() == pool_size);

    // Replace the to-be-replaced transactions, so that BlockAssembler sees the mempool MiniMiner
    // assumes.
    for (const auto& outpoint : spent_outpoints) {
        if (const auto spender{pool.GetConflictTx(outpoint)}) pool.removeRecursive(*spender, MemPoolRemovalReason::REPLACED);
    }

    // Without to-be-replaced transactions, MiniMiner reads the linearizations BlockAssembler uses,
    // so their chunks are the same. With to-be-replaced transactions, MiniMiner linearizes the
    // clusters with their removal staged, which, if not optimal, may differ from how the mempool
    // linearizes them after the removal.
    const auto block_builder_chunks{GetBlockBuilderChunks(pool)};
    const bool same_chunks{std::ranges::equal(mini_miner.GetChunks(), block_builder_chunks,
                                              [](const node::MiniMinerChunk& a, const node::MiniMinerChunk& b) { return a.feerate == b.feerate && a.txids == b.txids; })};
    if (spent_outpoints.empty()) assert(same_chunks);
    // Either way, the chunks contain the same transactions.
    assert(GetChunkTxids(mini_miner.GetChunks()) == GetChunkTxids(block_builder_chunks));
    if (!same_chunks) return;

    // Use BlockAssembler as oracle. BlockAssembler and MiniMiner should select the same
    // transactions, stopping once chunks do not meet target_feerate.
    const auto blocktemplate{miner.CreateNewBlock()};
    // MiniMiner doesn't add a coinbase tx.
    std::set<Txid> block_txids;
    for (const auto& tx : std::span{blocktemplate->block.vtx}.subspan(1)) {
        block_txids.insert(tx->GetHash());
    }
    // BlockAssembler rounds chunk weights up to whole vbytes, so it may stop at an earlier chunk
    // that only meets target_feerate when not rounded.
    const auto mini_miner_block_txids{mini_miner.GetBlockTxids(target_feerate)};
    assert(std::ranges::includes(mini_miner_block_txids, block_txids));
    for (const auto& chunk : mini_miner.GetChunks()) {
        if (block_txids.contains(chunk.txids.front())) continue;
        if (mini_miner_block_txids.contains(chunk.txids.front())) {
            assert(ByRatio{ToFeePerVSize(chunk.feerate)} < ByRatio{target_feerate.GetFeePerVSize()});
        }
        break;
    }
}
} // namespace
