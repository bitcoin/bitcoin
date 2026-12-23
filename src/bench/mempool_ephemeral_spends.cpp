// Copyright (c) 2011-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <consensus/amount.h>
#include <consensus/validation.h>
#include <kernel/cs_main.h>
#include <policy/ephemeral_policy.h>
#include <policy/feerate.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/setup_common.h>
#include <test/util/txmempool.h>
#include <txmempool.h>
#include <util/check.h>

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>


static void AddTx(const CTransactionRef& tx, CTxMemPool& pool) EXCLUSIVE_LOCKS_REQUIRED(cs_main, pool.cs)
{
    int64_t nTime{0};
    unsigned int nHeight{1};
    uint64_t sequence{0};
    bool spendsCoinbase{false};
    unsigned int sigOpCost{4};
    uint64_t fee{0};
    LockPoints lp;
    TryAddToMempool(pool, CTxMemPoolEntry(
        tx, fee, nTime, nHeight, sequence,
        spendsCoinbase, sigOpCost, lp));
}

static void MempoolCheckEphemeralSpends(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();

    int number_outputs{1000};
    if (bench.complexityN() > 1) {
        number_outputs = static_cast<int>(bench.complexityN());
    }

    // Tx with many outputs
    std::vector<CTxOut> outputs;
    outputs.reserve(number_outputs);
    for (int i{0}; i < number_outputs; ++i) {
        // Each output progressively larger
        outputs.emplace_back(CAmount(i) * CENT, CScript{});
    }
    // Create transaction references outside the "hot loop"
    const CTransactionRef tx1_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{},
        },
        /*outputs=*/std::move(outputs),
    })};

    const auto& parent_txid = tx1_r->GetHash();

    // Spends all outputs of tx1, other details don't matter
    std::vector<CTxIn> inputs;
    inputs.reserve(tx1_r->vout.size());
    for (uint32_t i{0}; i < tx1_r->vout.size(); ++i) {
        inputs.emplace_back(COutPoint{parent_txid, i});
    }
    const CTransactionRef tx2_r{MakeTransactionRef(CTransaction{
        /*inputs=*/std::move(inputs),
        /*outputs=*/{
            CTxOut{},
        },
    })};

    CTxMemPool& pool = *Assert(testing_setup->m_node.mempool);
    LOCK2(cs_main, pool.cs);

    AddTx(tx1_r, pool);
    assert(tx2_r->vin.back().prevout == COutPoint(parent_txid, tx1_r->vout.size() - 1));

    uint32_t iteration{0};

    TxValidationState dummy_state;
    Wtxid dummy_wtxid;

    bench.run([&]() NO_THREAD_SAFETY_ANALYSIS {

        CheckEphemeralSpends({tx2_r}, /*dust_relay_rate=*/CFeeRate(iteration * COIN / 10), pool, dummy_state, dummy_wtxid);
        iteration++;
    });
}

BENCHMARK(MempoolCheckEphemeralSpends);
