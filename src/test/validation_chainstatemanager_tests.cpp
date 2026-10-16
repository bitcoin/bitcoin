// Copyright (c) 2019-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
#include <chainparams.h>
#include <coins.h>
#include <consensus/validation.h>
#include <dbwrapper.h>
#include <node/chainstate.h>
#include <node/chainstatemanager_args.h>
#include <node/kernel_notifications.h>
#include <node/mining_types.h>
#include <node/warnings.h>
#include <sync.h>
#include <test/util/common.h>
#include <test/util/logging.h>
#include <test/util/mining.h>
#include <test/util/setup_common.h>
#include <test/util/validation.h>
#include <txdb.h>
#include <uint256.h>
#include <util/byte_units.h>
#include <util/result.h>
#include <util/translation.h>
#include <util/vector.h>
#include <validation.h>

#include <algorithm>
#include <vector>

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(validation_chainstatemanager_tests, TestingSetup)

//! Basic tests for ChainstateManager.
BOOST_FIXTURE_TEST_CASE(chainstatemanager, RegTestingSetup)
{
    auto& manager{*m_node.chainman};
    auto& chainstate{manager.ActiveChainstate()};
    for (int i = 0; i < 2; ++i) MineBlock(m_node, {});
    const auto notified_tip{WITH_LOCK(m_node.notifications->m_tip_block_mutex, return m_node.notifications->TipBlock())};

    LOCK(manager.GetMutex());
    BOOST_CHECK(!chainstate.m_from_snapshot_blockhash);
    BOOST_CHECK_EQUAL(&manager.CurrentChainstate(), &chainstate);
    BOOST_CHECK_EQUAL(&manager.ActiveChain(), &chainstate.m_chain);
    BOOST_CHECK_EQUAL(manager.ActiveHeight(), 2);
    auto* tip{manager.ActiveTip()};
    BOOST_CHECK_EQUAL(tip, chainstate.m_chain.Tip());
    BOOST_CHECK_EQUAL(notified_tip, tip->GetBlockHash());

    chainstate.setBlockIndexCandidates.clear();
    BOOST_REQUIRE(manager.LoadBlockIndex());
    chainstate.PopulateBlockIndexCandidates();
    BOOST_CHECK_EQUAL(chainstate.setBlockIndexCandidates.size(), 1);
    BOOST_CHECK(chainstate.setBlockIndexCandidates.contains(tip));
}

//! Test rebalancing the caches associated with each chainstate.
BOOST_FIXTURE_TEST_CASE(chainstatemanager_rebalance_caches, TestChain100Setup)
{
    ChainstateManager& manager = *m_node.chainman;

    size_t max_cache = 10000;
    manager.m_total_coinsdb_cache = max_cache;
    manager.m_total_coinstip_cache = max_cache;

    // Create a legacy (IBD) chainstate.
    //
    Chainstate& c1 = manager.ActiveChainstate();
    {
        LOCK(::cs_main);
        c1.InitCoinsCache(8_MiB);
        manager.MaybeRebalanceCaches();
    }

    BOOST_CHECK_EQUAL(c1.m_coinstip_cache_size_bytes, max_cache);
    BOOST_CHECK_EQUAL(c1.m_coinsdb_cache_size_bytes, max_cache);

}

BOOST_FIXTURE_TEST_CASE(chainstatemanager_ibd_exit_after_loading_blocks, ChainTestingSetup)
{
    CBlockIndex tip;
    ChainstateManager& chainman{*Assert(m_node.chainman)};
    auto apply{[&](bool cached_is_ibd, bool loading_blocks, bool tip_exists, bool enough_work, bool tip_recent) {
        LOCK(::cs_main);
        chainman.ResetChainstates();
        chainman.InitializeChainstate(m_node.mempool.get());

        const auto recent_time{Now<NodeSeconds>() - chainman.m_options.max_tip_age};

        chainman.m_cached_is_ibd.store(cached_is_ibd, std::memory_order_relaxed);
        chainman.m_blockman.m_importing = loading_blocks;
        if (tip_exists) {
            tip.nChainWork = chainman.MinimumChainWork() - (enough_work ? 0 : 1);
            tip.nTime = (recent_time - (tip_recent ? 0h : 100h)).time_since_epoch().count();
            chainman.ActiveChain().SetTip(tip);
        } else {
            assert(!chainman.ActiveChain().Tip());
        }
        chainman.UpdateIBDStatus();
    }};

    for (const bool cached_is_ibd : {false, true}) {
        for (const bool loading_blocks : {false, true}) {
            for (const bool tip_exists : {false, true}) {
                for (const bool enough_work : {false, true}) {
                    for (const bool tip_recent : {false, true}) {
                        apply(cached_is_ibd, loading_blocks, tip_exists, enough_work, tip_recent);
                        const bool expected_ibd = cached_is_ibd && (loading_blocks || !tip_exists || !enough_work || !tip_recent);
                        BOOST_CHECK_EQUAL(chainman.IsInitialBlockDownload(), expected_ibd);
                    }
                }
            }
        }
    }
}

BOOST_FIXTURE_TEST_CASE(loadblockindex_unfinished_snapshot, RegTestingSetup)
{
    for (int i = 0; i < 2; ++i) MineBlock(m_node, {});

    const auto& chainman{*m_node.chainman};
    LOCK(::cs_main);
    const auto& chain{chainman.ActiveChain()};
    const auto* genesis{chain.Genesis()};
    const DBParams coins_db_params{.path = chainman.ActiveChainstate().StoragePath(), .cache_bytes = 0};
    {
        CCoinsViewDB db{coins_db_params, {}};
        CCoinsViewCache cache{&db};
        cache.SetBestBlock(genesis->GetBlockHash());
        cache.Flush();
    }

    const auto load_index{[&](const std::vector<const CBlockIndex*>& records, bool wipe_chainstate_db) EXCLUSIVE_LOCKS_REQUIRED(::cs_main) {
        ChainstateManager reload{chainman.m_interrupt, chainman.m_options, {
            .chainparams = chainman.GetParams(),
            .blocks_dir = m_args.GetBlocksDirPath(),
            .notifications = *m_node.notifications,
            .block_tree_db_params = {.path = {}, .cache_bytes = 0, .memory_only = true},
        }};
        reload.m_blockman.m_block_tree_db->WriteBatchSync({}, /*nLastFile=*/0, records);
        node::ChainstateLoadOptions options;
        options.wipe_chainstate_db = wipe_chainstate_db;
        return node::LoadChainstate(reload, m_kernel_cache_sizes, options);
    }};

    // Genesis need not be chain-valid for its first child to be fully validated.
    BOOST_CHECK(std::get<0>(load_index({genesis, chain[1]}, /*wipe_chainstate_db=*/false)) == node::ChainstateLoadStatus::SUCCESS);

    const auto check_reindex_required{[&](const std::vector<const CBlockIndex*>& records) EXCLUSIVE_LOCKS_REQUIRED(::cs_main) {
        for (bool wipe_chainstate_db : {false, true}) {
            const auto [status, error]{load_index(records, wipe_chainstate_db)};
            BOOST_CHECK(status == node::ChainstateLoadStatus::FAILURE_INCOMPATIBLE_DB);
            BOOST_CHECK_EQUAL(error.original, "Block index contains unfinished AssumeUTXO validation. Please restart with -reindex to rebuild the block index.");
        }
    }};

    // v27 kept the transaction count on a header without the block data.
    CDiskBlockIndex base{chain[1]};
    base.nStatus = BLOCK_VALID_TREE;
    BOOST_REQUIRE(base.nTx > 0);
    check_reindex_required({genesis, &base});
    base.nTx = 0; // Later imports could connect a child while its parent was still only a header.
    check_reindex_required({genesis, &base, chain[2]});
    // Even -reindex-chainstate must reject this index before wiping the coins database.
    BOOST_CHECK_EQUAL((CCoinsViewDB{coins_db_params, {}}).GetBestBlock(), genesis->GetBlockHash());
}

BOOST_FIXTURE_TEST_CASE(loadblockindex_invalid_descendants, TestChain100Setup)
{
    LOCK(Assert(m_node.chainman)->GetMutex());
    // consider the chain of blocks grand_parent <- parent <- child
    // intentionally mark:
    //   - grand_parent: BLOCK_FAILED_VALID
    //   - parent: BLOCK_FAILED_CHILD
    //   - child: not invalid
    // Test that when the block index is loaded, all blocks are marked as BLOCK_FAILED_VALID
    auto* child{m_node.chainman->ActiveChain().Tip()};
    auto* parent{child->pprev};
    auto* grand_parent{parent->pprev};
    grand_parent->nStatus = (grand_parent->nStatus | BLOCK_FAILED_VALID);
    parent->nStatus = (parent->nStatus & ~BLOCK_FAILED_VALID) | BLOCK_FAILED_CHILD;
    child->nStatus = (child->nStatus & ~BLOCK_FAILED_VALID);

    // Reload block index to recompute block status validity flags.
    m_node.chainman->LoadBlockIndex();

    // check grand_parent, parent, child is marked as BLOCK_FAILED_VALID after reloading the block index
    BOOST_CHECK(grand_parent->nStatus & BLOCK_FAILED_VALID);
    BOOST_CHECK(parent->nStatus & BLOCK_FAILED_VALID);
    BOOST_CHECK(child->nStatus & BLOCK_FAILED_VALID);
}

//! Verify that ReconsiderBlock clears failure flags for the target block, its ancestors, and descendants,
//! but not for sibling forks that diverge from a shared ancestor.
BOOST_FIXTURE_TEST_CASE(invalidate_block_and_reconsider_fork, TestChain100Setup)
{
    ChainstateManager& chainman = *Assert(m_node.chainman);
    Chainstate& chainstate = chainman.ActiveChainstate();

    // we have a chain of 100 blocks: genesis(0) <- ... <- block98 <- block99 <- block100
    CBlockIndex* block98;
    CBlockIndex* block99;
    CBlockIndex* block100;
    {
        LOCK(chainman.GetMutex());
        block98 = chainman.ActiveChain()[98];
        block99 = chainman.ActiveChain()[99];
        block100 = chainman.ActiveChain()[100];
    }

    // create the following block constellation:
    // genesis(0) <- ... <- block98 <- block99  <- block100
    //                              <- block99' <- block100'
    // by temporarily invalidating block99. the chain tip now falls to block98,
    // mine 2 new blocks on top of block 98 (block99' and block100') and then restore block99 and block 100.
    BlockValidationState state;
    BOOST_REQUIRE(chainstate.InvalidateBlock(state, block99));
    BOOST_REQUIRE(WITH_LOCK(cs_main, return chainman.ActiveChain().Tip()) == block98);
    CScript coinbase_script = CScript() << ToByteVector(coinbaseKey.GetPubKey()) << OP_CHECKSIG;
    for (int i = 0; i < 2; ++i) {
        CreateAndProcessBlock({}, coinbase_script);
    }
    const CBlockIndex* fork_block99;
    const CBlockIndex* fork_block100;
    {
        LOCK(chainman.GetMutex());
        fork_block99 = chainman.ActiveChain()[99];
        BOOST_REQUIRE(fork_block99->pprev == block98);
        fork_block100 = chainman.ActiveChain()[100];
        BOOST_REQUIRE(fork_block100->pprev == fork_block99);
    }
    // Restore original block99 and block100
    {
        LOCK(chainman.GetMutex());
        chainstate.ResetBlockFailureFlags(block99);
        chainman.RecalculateBestHeader();
    }
    chainstate.ActivateBestChain(state);
    BOOST_REQUIRE(WITH_LOCK(cs_main, return chainman.ActiveChain().Tip()) == block100);

    {
        LOCK(chainman.GetMutex());
        BOOST_CHECK(!(block100->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(!(block99->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(!(fork_block100->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(!(fork_block99->nStatus & BLOCK_FAILED_VALID));
    }

    // Invalidate block98
    BOOST_REQUIRE(chainstate.InvalidateBlock(state, block98));

    {
        LOCK(chainman.GetMutex());
        // block98 and all descendants of block98 are marked BLOCK_FAILED_VALID
        BOOST_CHECK(block98->nStatus & BLOCK_FAILED_VALID);
        BOOST_CHECK(block99->nStatus & BLOCK_FAILED_VALID);
        BOOST_CHECK(block100->nStatus & BLOCK_FAILED_VALID);
        BOOST_CHECK(fork_block99->nStatus & BLOCK_FAILED_VALID);
        BOOST_CHECK(fork_block100->nStatus & BLOCK_FAILED_VALID);
    }

    // Reconsider block99. ResetBlockFailureFlags clears BLOCK_FAILED_VALID from
    // block99 and its ancestors (block98) and descendants (block100)
    // but NOT from block99' and block100' (not a direct ancestor/descendant)
    {
        LOCK(chainman.GetMutex());
        chainstate.ResetBlockFailureFlags(block99);
        chainman.RecalculateBestHeader();
    }
    chainstate.ActivateBestChain(state);
    {
        LOCK(chainman.GetMutex());
        BOOST_CHECK(!(block98->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(!(block99->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(!(block100->nStatus & BLOCK_FAILED_VALID));
        BOOST_CHECK(fork_block99->nStatus & BLOCK_FAILED_VALID);
        BOOST_CHECK(fork_block100->nStatus & BLOCK_FAILED_VALID);
    }
}

struct AssumeutxoMismatchSetup : TestChain100Setup {
    AssumeutxoMismatchSetup() : TestChain100Setup{ChainType::REGTEST, [] {
        auto data{SNAPSHOT_DATA};
        data.hash_serialized = AssumeutxoHash{uint256{}};
        return TestOpts{.snapshot_commitment = data};
    }()} {}
};

BOOST_FIXTURE_TEST_CASE(chainstatemanager_assumeutxo_mismatch, AssumeutxoMismatchSetup)
{
    {
        ASSERT_DEBUG_LOG("UTXO commitment mismatch at height 110");
        mineBlocks(11);
    }
    BOOST_CHECK(!m_interrupt);
    BOOST_CHECK_EQUAL(m_node.exit_status.load(), EXIT_SUCCESS);
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()), 111);
    BOOST_CHECK_EQUAL(std::ranges::count(m_node.warnings->GetMessages(), "Failed to verify the AssumeUTXO commitment at height 110. Please report this problem.", &bilingual_str::original), 1);
}

BOOST_FIXTURE_TEST_CASE(chainstatemanager_assumeutxo_other_chain, TestChain100Setup)
{
    DebugLogHelper no_check{"computing UTXO stats", [](const std::string* line) { BOOST_CHECK(!line); return false; }};
    CreateAndProcessBlock({}, CScript{});
    mineBlocks(10);
}

/** Helper function to parse args into args_man and return the result of applying them to opts */
template <typename Options>
util::Result<Options> SetOptsFromArgs(ArgsManager& args_man, Options opts,
                                      const std::vector<const char*>& args)
{
    const auto argv{Cat({"ignore"}, args)};
    std::string error{};
    if (!args_man.ParseParameters(argv.size(), argv.data(), error)) {
        return util::Error{Untranslated("ParseParameters failed with error: " + error)};
    }
    const auto result{node::ApplyArgsManOptions(args_man, opts)};
    if (!result) return util::Error{util::ErrorString(result)};
    return opts;
}

BOOST_FIXTURE_TEST_CASE(chainstatemanager_args, BasicTestingSetup)
{
    //! Try to apply the provided args to a ChainstateManager::Options
    auto get_opts = [&](const std::vector<const char*>& args) {
        static kernel::Notifications notifications{};
        static const ChainstateManager::Options options{
            .chainparams = ::Params(),
            .datadir = {},
            .notifications = notifications};
        return SetOptsFromArgs(*this->m_node.args, options, args);
    };
    //! Like get_opts, but requires the provided args to be valid and unwraps the result
    auto get_valid_opts = [&](const std::vector<const char*>& args) {
        const auto result{get_opts(args)};
        BOOST_REQUIRE_MESSAGE(result, util::ErrorString(result).original);
        return *result;
    };

    // test -assumevalid
    BOOST_CHECK(!get_valid_opts({}).assumed_valid_block);
    BOOST_CHECK_EQUAL(get_valid_opts({"-assumevalid="}).assumed_valid_block, uint256::ZERO);
    BOOST_CHECK_EQUAL(get_valid_opts({"-assumevalid=0"}).assumed_valid_block, uint256::ZERO);
    BOOST_CHECK_EQUAL(get_valid_opts({"-noassumevalid"}).assumed_valid_block, uint256::ZERO);
    BOOST_CHECK_EQUAL(get_valid_opts({"-assumevalid=0x12"}).assumed_valid_block, uint256{0x12});

    std::string assume_valid{"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
    BOOST_CHECK_EQUAL(get_valid_opts({("-assumevalid=" + assume_valid).c_str()}).assumed_valid_block, uint256::FromHex(assume_valid));

    BOOST_CHECK(!get_opts({"-assumevalid=xyz"}));                                                               // invalid hex characters
    BOOST_CHECK(!get_opts({"-assumevalid=01234567890123456789012345678901234567890123456789012345678901234"})); // > 64 hex chars

    // test -minimumchainwork
    BOOST_CHECK(!get_valid_opts({}).minimum_chain_work);
    BOOST_CHECK_EQUAL(get_valid_opts({"-minimumchainwork=0"}).minimum_chain_work, arith_uint256());
    BOOST_CHECK_EQUAL(get_valid_opts({"-nominimumchainwork"}).minimum_chain_work, arith_uint256());
    BOOST_CHECK_EQUAL(get_valid_opts({"-minimumchainwork=0x1234"}).minimum_chain_work, arith_uint256{0x1234});

    std::string minimum_chainwork{"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"};
    BOOST_CHECK_EQUAL(get_valid_opts({("-minimumchainwork=" + minimum_chainwork).c_str()}).minimum_chain_work, UintToArith256(uint256::FromHex(minimum_chainwork).value()));

    BOOST_CHECK(!get_opts({"-minimumchainwork=xyz"}));                                                               // invalid hex characters
    BOOST_CHECK(!get_opts({"-minimumchainwork=01234567890123456789012345678901234567890123456789012345678901234"})); // > 64 hex chars

    BOOST_CHECK_EQUAL(get_valid_opts({}).prevoutfetch_threads_num, DEFAULT_PREVOUTFETCH_THREADS);
    BOOST_CHECK_EQUAL(get_valid_opts({"-prevoutfetchthreads=0"}).prevoutfetch_threads_num, 0);
    BOOST_CHECK_EQUAL(get_valid_opts({"-prevoutfetchthreads=3"}).prevoutfetch_threads_num, 3);
    BOOST_CHECK_EQUAL(get_valid_opts({"-prevoutfetchthreads=100"}).prevoutfetch_threads_num, MAX_PREVOUTFETCH_THREADS);
    BOOST_CHECK(!get_opts({"-prevoutfetchthreads=-1"}));
}

BOOST_AUTO_TEST_SUITE_END()
