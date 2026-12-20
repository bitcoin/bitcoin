// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <coins.h>
#include <crypto/muhash.h>
#include <hash.h>
#include <index/coinstatsindex.h>
#include <interfaces/chain.h>
#include <kernel/coinstats.h>
#include <key.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/setup_common.h>
#include <test/util/validation.h>
#include <txdb.h>
#include <util/byte_units.h>
#include <util/check.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <memory>
#include <optional>
#include <span>
#include <vector>

BOOST_AUTO_TEST_SUITE(coinstatsindex_tests)

BOOST_FIXTURE_TEST_CASE(coinstatsindex_initial_sync, TestChain100Setup)
{
    CoinStatsIndex coin_stats_index{interfaces::MakeChain(m_node), 1_MiB, true};
    BOOST_REQUIRE(coin_stats_index.Init());

    const CBlockIndex* block_index;
    {
        LOCK(cs_main);
        block_index = m_node.chainman->ActiveChain().Tip();
    }

    // CoinStatsIndex should not be found before it is started.
    BOOST_CHECK(!coin_stats_index.LookUpStats(*block_index));

    // BlockUntilSyncedToCurrentChain should return false before CoinStatsIndex
    // is started.
    BOOST_CHECK(!coin_stats_index.BlockUntilSyncedToCurrentChain());

    coin_stats_index.Sync();

    // Check that CoinStatsIndex works for genesis block.
    const CBlockIndex* genesis_block_index;
    {
        LOCK(cs_main);
        genesis_block_index = m_node.chainman->ActiveChain().Genesis();
    }
    BOOST_CHECK(coin_stats_index.LookUpStats(*genesis_block_index));

    // Check that CoinStatsIndex updates with new blocks.
    BOOST_CHECK(coin_stats_index.LookUpStats(*block_index));

    const CScript script_pub_key{CScript() << ToByteVector(coinbaseKey.GetPubKey()) << OP_CHECKSIG};
    std::vector<CMutableTransaction> noTxns;
    CreateAndProcessBlock(noTxns, script_pub_key);

    // Let the CoinStatsIndex to catch up again.
    BOOST_CHECK(coin_stats_index.BlockUntilSyncedToCurrentChain());

    const CBlockIndex* new_block_index;
    {
        LOCK(cs_main);
        new_block_index = m_node.chainman->ActiveChain().Tip();
    }
    BOOST_CHECK(coin_stats_index.LookUpStats(*new_block_index));

    BOOST_CHECK(block_index != new_block_index);

    StopIndex(coin_stats_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(coinstats_output_order, TestingSetup)
{
    auto& chainman{*m_node.chainman};
    CCoinsViewDB db{{.path = {}, .cache_bytes = 1_MiB, .memory_only = true, .obfuscate = true}, {}};
    CCoinsViewCache cache{&db};
    cache.SetBestBlock(WITH_LOCK(cs_main, return chainman.ActiveTip()->GetBlockHash()));

    HashWriter serialized;
    MuHash3072 muhash;
    CAmount total{0};
    // VARINT(16512) sorts before VARINT(16511) in LevelDB. The serialized
    // hash must use numeric output order within each transaction.
    for (const auto& id : {uint256::ZERO, uint256::ONE}) {
        for (const uint32_t n : {0U, 127U, 128U, 16511U, 16512U}) {
            const COutPoint outpoint{Txid::FromUint256(id), n};
            Coin coin{CTxOut{n + 1, CScript{} << OP_TRUE}, /*nHeightIn=*/1, /*fCoinBaseIn=*/false};
            total += coin.out.nValue;
            serialized << outpoint << uint32_t{2} << coin.out;
            kernel::ApplyCoinHash(muhash, outpoint, coin);
            cache.AddCoin(outpoint, std::move(coin), /*possible_overwrite=*/false);
        }
    }
    cache.Flush();

    uint256 expected_muhash;
    muhash.Finalize(expected_muhash);
    using kernel::CoinStatsHashType;
    for (auto type : {CoinStatsHashType::NONE, CoinStatsHashType::HASH_SERIALIZED, CoinStatsHashType::MUHASH}) {
        const auto stats{kernel::ComputeUTXOStats(type, db, chainman.m_blockman)};
        BOOST_REQUIRE(stats);
        BOOST_CHECK_EQUAL(stats->nTransactions, 2U);
        BOOST_CHECK_EQUAL(stats->nTransactionOutputs, 10U);
        BOOST_CHECK_EQUAL(stats->coins_count, 10U);
        BOOST_CHECK(stats->total_amount == total);
        if (type == CoinStatsHashType::HASH_SERIALIZED) BOOST_CHECK(stats->hashSerialized == serialized.GetHash());
        if (type == CoinStatsHashType::MUHASH) BOOST_CHECK(stats->hashSerialized == expected_muhash);
    }
}

BOOST_AUTO_TEST_SUITE_END()
