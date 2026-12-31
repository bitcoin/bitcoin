// Copyright (c) 2011-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <consensus/amount.h>
#include <kernel/cs_main.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/setup_common.h>
#include <test/util/txmempool.h>
#include <txmempool.h>
#include <util/check.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>


static void AddTx(const CTransactionRef& tx, const CAmount& nFee, CTxMemPool& pool) EXCLUSIVE_LOCKS_REQUIRED(cs_main, pool.cs)
{
    int64_t nTime = 0;
    unsigned int nHeight = 1;
    uint64_t sequence = 0;
    bool spendsCoinbase = false;
    unsigned int sigOpCost = 4;
    LockPoints lp;
    TryAddToMempool(pool, CTxMemPoolEntry(
        tx, nFee, nTime, nHeight, sequence,
        spendsCoinbase, sigOpCost, lp));
}

// Right now this is only testing eviction performance in an extremely small
// mempool. Code needs to be written to generate a much wider variety of
// unique transactions for a more meaningful performance measurement.
static void MempoolEviction(benchmark::Bench& bench)
{
    const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();

    // Create transaction references outside the "hot loop"
    const CTransactionRef tx1_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{}, CScript{} << OP_1, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{1}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_1 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx2_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{}, CScript{} << OP_2, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{2}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_2 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx3_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{tx2_r->GetHash(), 0}, CScript{} << OP_2, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{3}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_3 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx4_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{}, CScript{} << OP_4, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{4}}}},
            CTxIn{COutPoint{}, CScript{} << OP_4, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{4}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_4 << OP_EQUAL},
            CTxOut{10 * COIN, CScript{} << OP_4 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx5_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{tx4_r->GetHash(), 0}, CScript{} << OP_4, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{4}}}},
            CTxIn{COutPoint{}, CScript{} << OP_5, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{5}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_5 << OP_EQUAL},
            CTxOut{10 * COIN, CScript{} << OP_5 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx6_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{tx4_r->GetHash(), 1}, CScript{} << OP_4, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{4}}}},
            CTxIn{COutPoint{}, CScript{} << OP_6, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{6}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_6 << OP_EQUAL},
            CTxOut{10 * COIN, CScript{} << OP_6 << OP_EQUAL},
        },
    })};

    const CTransactionRef tx7_r{MakeTransactionRef(CTransaction{
        /*inputs=*/{
            CTxIn{COutPoint{tx5_r->GetHash(), 0}, CScript{} << OP_5, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{5}}}},
            CTxIn{COutPoint{tx6_r->GetHash(), 0}, CScript{} << OP_6, CTxIn::SEQUENCE_FINAL, CScriptWitness{{{6}}}},
        },
        /*outputs=*/{
            CTxOut{10 * COIN, CScript{} << OP_7 << OP_EQUAL},
            CTxOut{10 * COIN, CScript{} << OP_7 << OP_EQUAL},
        },
    })};

    CTxMemPool& pool = *Assert(testing_setup->m_node.mempool);
    LOCK2(cs_main, pool.cs);

    bench.run([&]() NO_THREAD_SAFETY_ANALYSIS {
        AddTx(tx1_r, 10000LL, pool);
        AddTx(tx2_r, 5000LL, pool);
        AddTx(tx3_r, 20000LL, pool);
        AddTx(tx4_r, 7000LL, pool);
        AddTx(tx5_r, 1000LL, pool);
        AddTx(tx6_r, 1100LL, pool);
        AddTx(tx7_r, 9000LL, pool);
        pool.TrimToSize(pool.DynamicMemoryUsage() * 3 / 4);
        pool.TrimToSize(GetVirtualTransactionSize(*tx1_r));
    });
}

BENCHMARK(MempoolEviction);

static void MempoolTrimWithOutpoints(benchmark::Bench& bench)
{
    const auto setup = MakeNoLogFileContext<const ChainTestingSetup>(ChainType::REGTEST, {.setup_validation_interface = false});
    CTxMemPool& pool = *Assert(setup->m_node.mempool);
    LOCK2(cs_main, pool.cs);

    // Each higher-fee child pays for its parent, so the pair forms one eviction chunk.
    // Increase the child fee with each pair to evict the oldest pairs first.
    uint32_t index{0};
    const auto add_pairs = [&](size_t count) EXCLUSIVE_LOCKS_REQUIRED(cs_main, pool.cs) {
        for (size_t i{0}; i < count; ++i) {
            CMutableTransaction tx;
            tx.vin.emplace_back(COutPoint{Txid{}, index++});
            tx.vin.back().scriptWitness = CScriptWitness{{std::vector<unsigned char>(72), std::vector<unsigned char>(33)}};
            tx.vout.emplace_back(COIN, CScript{} << OP_1);
            const auto parent{MakeTransactionRef(tx)};
            AddTx(parent, /*nFee=*/1000, pool);

            const CAmount child_fee{10'000 + index};
            tx.vin.front().prevout = COutPoint{parent->GetHash(), 0};
            tx.vout.front().nValue -= child_fee;
            AddTx(MakeTransactionRef(std::move(tx)), child_fee, pool);
        }
    };

    // -asymptote sets the number of pairs kept in the pool between epochs.
    constexpr size_t BATCH{512};
    const double n{bench.complexityN()};
    assert(n < COIN - 10'000 - BATCH * bench.epochs());
    const size_t pairs{n >= 1 ? static_cast<size_t>(n) : 8192};
    add_pairs(pairs);
    bench.batch(BATCH).unit("pair").setup([&]() NO_THREAD_SAFETY_ANALYSIS {
        add_pairs(BATCH);
        assert(pool.size() == 2 * (pairs + BATCH));
    }).run([&]() NO_THREAD_SAFETY_ANALYSIS {
        // NANOBENCH_ENDLESS repeats the timed operation without repeating setup.
        if (pool.size() == 2 * pairs) add_pairs(BATCH);
        for (size_t i{0}; i < BATCH; ++i) {
            std::vector<COutPoint> outpoints;
            // Set the limit just below current usage to evict a single chunk.
            pool.TrimToSize(pool.DynamicMemoryUsage() - 1, &outpoints);
            assert(outpoints.size() == 2);
        }
        assert(pool.size() == 2 * pairs);
    });
}

BENCHMARK(MempoolTrimWithOutpoints);
