// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/mini_miner.h>

#include <cluster_linearize.h>
#include <consensus/amount.h>
#include <kernel/cs_main.h>
#include <policy/feerate.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <test/util/cluster_linearize.h>
#include <test/util/script.h>
#include <test/util/random.h>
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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace {

std::deque<COutPoint> g_available_coins;
void initialize_miner()
{
    static const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();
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
} // namespace
