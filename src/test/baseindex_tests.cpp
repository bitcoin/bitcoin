// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <blockfilter.h>
#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <common/args.h>
#include <consensus/validation.h>
#include <flatfile.h>
#include <index/base.h>
#include <index/blockfilterindex.h>
#include <index/coinstatsindex.h>
#include <index/txindex.h>
#include <index/txospenderindex.h>
#include <interfaces/chain.h>
#include <kernel/types.h>
#include <key.h>
#include <node/blockstorage.h>
#include <node/context.h>
#include <primitives/block.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/mining.h>
#include <test/util/setup_common.h>
#include <test/util/time.h>
#include <test/util/validation.h>
#include <tinyformat.h>
#include <util/byte_units.h>
#include <util/check.h>
#include <util/fs.h>
#include <validation.h>
#include <validationinterface.h>

#include <boost/test/unit_test.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using kernel::ChainstateRole;

using IndexFactory = std::function<std::unique_ptr<BaseIndex>(node::NodeContext&)>;

static const std::vector<std::pair<std::string, IndexFactory>> INDEX_FACTORIES{
    {"coinstatsindex", [](node::NodeContext& node) -> std::unique_ptr<BaseIndex> {
        return std::make_unique<CoinStatsIndex>(interfaces::MakeChain(node), /*n_cache_size=*/1_MiB); }},
    {"txindex", [](node::NodeContext& node) -> std::unique_ptr<BaseIndex> {
        return std::make_unique<TxIndex>(interfaces::MakeChain(node), /*n_cache_size=*/1_MiB); }},
    {"txospenderindex", [](node::NodeContext& node) -> std::unique_ptr<BaseIndex> {
        return std::make_unique<TxoSpenderIndex>(interfaces::MakeChain(node), /*n_cache_size=*/1_MiB); }},
    {"blockfilterindex", [](node::NodeContext& node) -> std::unique_ptr<BaseIndex> {
        return std::make_unique<BlockFilterIndex>(interfaces::MakeChain(node), BlockFilterType::BASIC, /*n_cache_size=*/1_MiB); }},
};

// Tests of generic BaseIndex functionality that is independent of which
// concrete index is being used.
BOOST_AUTO_TEST_SUITE(baseindex_tests)

// Test that the index does not commit ahead of the chainstate's last
// flushed block. If it did, a subsequent unclean shutdown would corrupt
// the index, because during reverting it would require blocks that were
// never flushed to disk.
BOOST_FIXTURE_TEST_CASE(baseindex_no_commit_ahead_of_flush, TestChain100Setup)
{
    Chainstate& chainstate = Assert(m_node.chainman)->ActiveChainstate();
    for (const auto& [index_name, make_index] : INDEX_FACTORIES) {
        BOOST_TEST_INFO_SCOPE(index_name);
        const int tip_height{WITH_LOCK(cs_main, return m_node.chainman->ActiveChain().Tip()->nHeight)};
        auto sync_index = [&](bool do_flush, int expected_sync_height, int expected_commit_height) {
            auto index{make_index(m_node)};
            BOOST_REQUIRE(index->Init());
            index->Sync();
            if (do_flush) {
                chainstate.ForceFlushStateToDisk();
                m_node.chain->context()->validation_signals->SyncWithValidationInterfaceQueue();
            }
            BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, expected_sync_height);
            index->Stop();
            // Reload index to see which block data was actually committed.
            BOOST_REQUIRE(index->Init());
            BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, expected_commit_height);

            StopIndex(*index, m_node);
        };

        // Part 1: Sync, then "crash" (stop without flushing). Models a node that
        // started up, had its index catch up, but never flushed before going down.
        // The end-of-sync Commit() runs at the chain tip but m_last_flushed_block
        // is null, so it is skipped.
        sync_index(false, tip_height, 0);

        // Part 2: Restart cleanly. Sync, force a chainstate flush, and drain the
        // validation queue so the index's ChainStateFlushed callback runs.
        // Now m_last_flushed_block == tip and the index can commit.
        sync_index(true, tip_height, tip_height);

        // Part 3: Connect a new block on the chain without flushing
        // (m_last_flushed_block stays at tip_height). For a real node this would
        // happen in parallel with Sync(). Here we do it before Sync() to make the
        // race state deterministic.
        CreateAndProcessBlock({}, CScript() << OP_TRUE);
        sync_index(false, tip_height + 1, tip_height);
    }
}

// A chainstate flush during ConnectTip() is notified before the BlockConnected
// notification for the same block, so the index receives a ChainStateFlushed
// locator that is ahead of its best block.
BOOST_FIXTURE_TEST_CASE(baseindex_commit_when_flush_ahead_of_index, TestChain100Setup)
{
    Chainstate& chainstate = Assert(m_node.chainman)->ActiveChainstate();
    ValidationSignals& signals{*Assert(m_node.validation_signals)};
    for (const auto& [index_name, make_index] : INDEX_FACTORIES) {
        BOOST_TEST_INFO_SCOPE(index_name);
        chainstate.ForceFlushStateToDisk();
        signals.SyncWithValidationInterfaceQueue();
        const int tip_height{WITH_LOCK(cs_main, return chainstate.m_chain.Height())};

        // The index syncs to the flushed tip and commits it.
        auto index{make_index(m_node)};
        BOOST_REQUIRE(index->Init());
        index->Sync();

        // The index connects the next block, which isn't flushed yet.
        CreateAndProcessBlock({}, CScript() << OP_TRUE);
        BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, tip_height + 1);

        // Connect and flush another block, and notify the index of the flush
        // before it has connected that block.
        signals.UnregisterValidationInterface(index.get());
        CreateAndProcessBlock({}, CScript() << OP_TRUE);
        signals.RegisterValidationInterface(index.get());
        chainstate.ForceFlushStateToDisk();
        signals.SyncWithValidationInterfaceQueue();
        BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, tip_height + 1);

        // Reload the index to see which block was committed. The index commits
        // its best block, which the chainstate has flushed past.
        index->Stop();
        BOOST_REQUIRE(index->Init());
        BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, tip_height + 1);
        StopIndex(*index, m_node);
    }
}

struct PrunedTestChain100Setup : TestChain100Setup {
    Chainstate& m_chainstate{m_node.chainman->ActiveChainstate()};
    node::BlockManager& m_blockman{m_chainstate.m_blockman};

    PrunedTestChain100Setup() : TestChain100Setup{ChainType::REGTEST, {.extra_args = {"-prune=550", "-fastprune"}}}
    {
        SetFirstBlockFileSize(0x10000); // Mark the first file as full at the -fastprune limit
    }

    CoinStatsIndex MakeCoinStatsIndex()
    {
        return CoinStatsIndex{interfaces::MakeChain(m_node), /*n_cache_size=*/1_MiB};
    }

    kernel::CBlockFileInfo& BlockFile(int file_number) EXCLUSIVE_LOCKS_REQUIRED(cs_main)
    {
        return *m_blockman.GetBlockFileInfo(file_number);
    }

    unsigned MaxUnlockedPruneHeight() const EXCLUSIVE_LOCKS_REQUIRED(cs_main)
    {
        auto [_, max_height]{m_chainstate.GetPruneRange(m_chainstate.m_chain.Height())};
        return unsigned(max_height);
    }

    void SetFirstBlockFileSize(uint64_t size)
    {
        WITH_LOCK(cs_main, BlockFile(0).nSize = size);
    }

    void PruneManuallyAndDrain(int height)
    {
        PruneBlockFilesManual(m_chainstate, height);
        m_node.validation_signals->SyncWithValidationInterfaceQueue();
    }

    static void SyncAndStopIndex(CoinStatsIndex& index)
    {
        index.Sync();
        index.Stop();
    }

    int ReopenIndexAfterPruneLockReset(CoinStatsIndex& index)
    {
        // Simulate a block manager restart by clearing the in-memory prune lock
        BOOST_REQUIRE(WITH_LOCK(cs_main, return m_blockman.DeletePruneLock(index.GetName())));
        BOOST_REQUIRE(index.Init());
        return index.GetSummary().best_block_height;
    }
};

BOOST_FIXTURE_TEST_CASE(index_prune_lock_committed, PrunedTestChain100Setup)
{
    mineBlocks(200);
    const int saved_height{m_node.chain->getHeight().value()};
    m_chainstate.ForceFlushStateToDisk();
    m_node.validation_signals->SyncWithValidationInterfaceQueue();
    auto index{MakeCoinStatsIndex()};
    BOOST_REQUIRE(index.Init());
    SyncAndStopIndex(index);

    mineBlocks(400);
    const int stale_height{m_node.chain->getHeight().value()};
    // A successful commit lets pruning remove older files even before the index restarts
    PruneManuallyAndDrain(stale_height);
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(1));

    BOOST_CHECK_EQUAL(ReopenIndexAfterPruneLockReset(index), saved_height);
    PruneManuallyAndDrain(stale_height);
    BOOST_REQUIRE(m_node.chain->haveBlockOnDisk(saved_height + 1));

    SyncAndStopIndex(index);
    const int fork_height{stale_height - 200};
    BlockValidationState state;
    BOOST_REQUIRE(m_chainstate.InvalidateBlock(state, WITH_LOCK(cs_main, return m_chainstate.m_chain[fork_height + 1])));
    mineBlocks(400);
    BOOST_CHECK_EQUAL(ReopenIndexAfterPruneLockReset(index), stale_height);
    {
        LOCK(cs_main);
        const auto fork_pos{m_chainstate.m_chain[fork_height]->GetBlockPos()};
        BOOST_REQUIRE(!fork_pos.IsNull());
        BOOST_REQUIRE_LE(BlockFile(fork_pos.nFile).nHeightLast, MaxUnlockedPruneHeight());
    }
    PruneBlockFilesManual(m_chainstate, m_node.chain->getHeight().value());
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(saved_height + 1));
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(fork_height)); // TODO: Do not prune past the saved locator's active-chain fork
    StopIndex(index, m_node);
}

struct PruneFlushCounter final : CValidationInterface {
    int m_flushes{0};
    void ChainStateFlushed(const ChainstateRole&, const CBlockLocator&) override { ++m_flushes; }
};

struct PruneFlushSetup : PrunedTestChain100Setup {
    std::shared_ptr<PruneFlushCounter> m_flush_counter{std::make_shared<PruneFlushCounter>()};

    void StartCountingFlushes()
    {
        m_node.validation_signals->RegisterSharedValidationInterface(m_flush_counter);
    }

    int CountAndResetFlushes()
    {
        m_node.validation_signals->SyncWithValidationInterfaceQueue();
        return std::exchange(m_flush_counter->m_flushes, 0);
    }

    /// Run automatic pruning and return the number of chainstate flushes it caused
    int PruneAndCountFlushes()
    {
        m_chainstate.PruneAndFlush();
        return CountAndResetFlushes();
    }

    int RunScheduledPruneAndCountFlushes()
    {
        BlockValidationState state;
        BOOST_REQUIRE(m_chainstate.FlushStateToDisk(state, FlushStateMode::NONE));
        return CountAndResetFlushes();
    }
};

BOOST_FIXTURE_TEST_CASE(index_prune_lock_automatic, PruneFlushSetup)
{
    mineBlocks(MIN_BLOCKS_TO_KEEP);
    StartCountingFlushes();

    // Only file 0 is old enough to prune
    const auto [original_size, original_last_height]{WITH_LOCK(cs_main, {
        const unsigned max_height{MaxUnlockedPruneHeight()};
        auto& file{BlockFile(0)};
        BOOST_REQUIRE_LE(file.nHeightLast, max_height);
        BOOST_REQUIRE_GT(BlockFile(1).nHeightLast, max_height);
        m_blockman.UpdatePruneLock("stuck", {.height_first = 0});
        return std::make_pair(file.nSize, file.nHeightLast);
    })};
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 0);

    // If the file falls inside the mandatory retention window, dropping the lock cannot help
    {
        LOCK(cs_main);
        auto& file{BlockFile(0)};
        file.nSize = 600_MiB; // Simulate more disk usage without writing hundreds of MiB
        file.nHeightLast = m_chainstate.m_chain.Height();
    }
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 0);
    WITH_LOCK(cs_main, BlockFile(0).nHeightLast = original_last_height);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 0);
    BOOST_CHECK(m_node.chain->haveBlockOnDisk(1));

    WITH_LOCK(cs_main, m_blockman.UpdatePruneLock("stuck", {.height_first = 20}));
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 0);

    SetFirstBlockFileSize(original_size);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 0);
    SetFirstBlockFileSize(600_MiB);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);

    BOOST_REQUIRE(WITH_LOCK(cs_main, return m_blockman.DeletePruneLock("stuck")));
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(1));
}

BOOST_FIXTURE_TEST_CASE(index_prune_lock_target_met, PruneFlushSetup)
{
    mineBlocks(600);
    StartCountingFlushes();

    // Represent a file that received a higher block out of order.
    // The lock prevents pruning file 0, but pruning file 1 is enough to meet the target.
    const int prunable_height{WITH_LOCK(cs_main, {
        auto& blocked{BlockFile(0)};
        auto& prunable{BlockFile(1)};
        blocked.nSize = prunable.nSize = 300_MiB;
        blocked.nHeightLast = prunable.nHeightLast + 20;
        BOOST_REQUIRE_LE(blocked.nHeightLast, MaxUnlockedPruneHeight());
        m_blockman.UpdatePruneLock("stuck", {.height_first = int(blocked.nHeightLast)});
        return int(prunable.nHeightFirst);
    })};
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(prunable_height));

    // The same lock matters once usage exceeds the target again
    SetFirstBlockFileSize(600_MiB);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK(m_node.chain->haveBlockOnDisk(1));
}

BOOST_FIXTURE_TEST_CASE(index_prune_lock_uncommitted, PruneFlushSetup)
{
    mineBlocks(MIN_BLOCKS_TO_KEEP);
    const int tip_height{m_node.chain->getHeight().value()};
    auto index{MakeCoinStatsIndex()};
    BOOST_REQUIRE(index.Init());
    // Clear the pending prune check while disk usage is still below the target
    StartCountingFlushes();
    BOOST_REQUIRE_EQUAL(PruneAndCountFlushes(), 0);
    SyncAndStopIndex(index);
    BOOST_CHECK_EQUAL(index.GetSummary().best_block_height, tip_height);

    // Catching up without a pending lock-triggered flush should leave pruning unscheduled
    SetFirstBlockFileSize(600_MiB);
    BOOST_CHECK_EQUAL(RunScheduledPruneAndCountFlushes(), 0);

    PruneManuallyAndDrain(tip_height);

    BOOST_REQUIRE(index.Init());
    BOOST_CHECK_EQUAL(index.GetSummary().best_block_height, 0);
    BOOST_CHECK(m_node.chain->haveBlockOnDisk(1));
    StopIndex(index, m_node);
}

BOOST_FIXTURE_TEST_CASE(index_prune_lock_after_catchup, PruneFlushSetup)
{
    mineBlocks(MIN_BLOCKS_TO_KEEP);
    auto index{MakeCoinStatsIndex()};
    BOOST_REQUIRE( index.Init());
    BOOST_REQUIRE(!index.GetSummary().synced);
    StartCountingFlushes();
    SetFirstBlockFileSize(600_MiB);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);

    // The index ignores the first flush. Add an unflushed block before it catches up.
    mineBlocks(1);
    BOOST_REQUIRE(WITH_LOCK(cs_main, return m_chainstate.GetLastFlushedBlock() != m_chainstate.m_chain.Tip()));
    index.Sync();
    BOOST_REQUIRE(index.GetSummary().synced);

    // Catch-up schedules a new check without an intervening block-file allocation
    BOOST_CHECK_EQUAL(RunScheduledPruneAndCountFlushes(), 1);
    BOOST_CHECK_EQUAL(PruneAndCountFlushes(), 1);
    BOOST_CHECK(!m_node.chain->haveBlockOnDisk(1));
    StopIndex(index, m_node);
}

// Test shutdown between BlockConnected and ChainStateFlushed notifications,
// make sure index is not corrupted and reloads at the last committed height.
BOOST_FIXTURE_TEST_CASE(index_unclean_shutdown, TestChain100Setup)
{
    Chainstate& chainstate = Assert(m_node.chainman)->ActiveChainstate();
    const CChainParams& params = Params();
    const int tip_height{WITH_LOCK(cs_main, return chainstate.m_chain.Height())};
    chainstate.ForceFlushStateToDisk();
    // Drain the notification before registering any index.
    m_node.chain->context()->validation_signals->SyncWithValidationInterfaceQueue();
    for (const auto& [index_name, make_index] : INDEX_FACTORIES) {
        BOOST_TEST_INFO_SCOPE(index_name);
        {
            auto index{make_index(m_node)};
            BOOST_REQUIRE(index->Init());
            index->Sync();
            std::shared_ptr<const CBlock> new_block;
            CBlockIndex* new_block_index = nullptr;
            {
                const CScript script_pub_key{CScript() << ToByteVector(coinbaseKey.GetPubKey()) << OP_CHECKSIG};
                const CBlock block = this->CreateBlock({}, script_pub_key);

                new_block = std::make_shared<CBlock>(block);

                LOCK(cs_main);
                BlockValidationState state;
                BOOST_CHECK(CheckBlock(block, state, params.GetConsensus()));
                BOOST_CHECK(m_node.chainman->AcceptBlock(new_block, state, &new_block_index, true, nullptr, nullptr, true));
                CCoinsViewCache view(&chainstate.CoinsTip());
                BOOST_CHECK(chainstate.ConnectBlock(block, state, new_block_index, view));
            }
            // Send block connected notification, then stop the index without
            // sending a chainstate flushed notification. Prior to #24138, this
            // would cause the index to be corrupted and fail to reload.
            ValidationInterfaceTest::BlockConnected(ChainstateRole{}, *index, new_block, new_block_index);
            index->Stop();
        }

        {
            auto index{make_index(m_node)};
            BOOST_REQUIRE(index->Init());
            // Make sure the index reloads from the pre-crash commit.
            BOOST_CHECK_EQUAL(index->GetSummary().best_block_height, tip_height);
            BOOST_REQUIRE(index->StartBackgroundSync());
            index->Stop();
        }
    }
}

class IndexReorgCrash : public BaseIndex
{
private:
    FakeNodeClock& m_clock;
    std::unique_ptr<BaseIndex::DB> m_db;
    std::shared_future<void> m_blocker;
    int m_blocking_height;

public:
    explicit IndexReorgCrash(std::unique_ptr<interfaces::Chain> chain, std::shared_future<void> blocker, int blocking_height, FakeNodeClock& clock)
        : BaseIndex(std::move(chain), "test index", "testidx"), m_clock(clock), m_blocker(blocker), m_blocking_height(blocking_height)
    {
        const fs::path path = gArgs.GetDataDirNet() / "index";
        fs::create_directories(path);
        m_db = std::make_unique<BaseIndex::DB>(path / "db", /*n_cache_size=*/0, /*f_memory=*/true, /*f_wipe=*/false);
    }

    bool AllowPrune() const override { return false; }
    BaseIndex::DB& GetDB() const override { return *m_db; }

    bool CustomAppend(const interfaces::BlockInfo& block) override
    {
        // Simulate a delay so new blocks can get connected during the initial sync
        if (block.height == m_blocking_height) m_blocker.wait();

        // Move mock time forward so the best index gets updated only when we are not at the blocking height
        if (block.height == m_blocking_height - 1 || block.height > m_blocking_height) {
            m_clock += 31s;
        }

        return true;
    }
};

BOOST_FIXTURE_TEST_CASE(index_reorg_crash, TestChain100Setup)
{
    std::promise<void> promise;
    std::shared_future<void> blocker(promise.get_future());
    int blocking_height = WITH_LOCK(cs_main, return m_node.chainman->ActiveChain().Tip()->nHeight);

    IndexReorgCrash index{interfaces::MakeChain(m_node), blocker, blocking_height, m_clock};
    BOOST_REQUIRE(index.Init());
    BOOST_REQUIRE(index.StartBackgroundSync());

    auto func_wait_until = [&](int height, std::chrono::milliseconds timeout) {
        auto deadline = std::chrono::steady_clock::now() + timeout;
        while (index.GetSummary().best_block_height < height) {
            BOOST_REQUIRE_MESSAGE(
                std::chrono::steady_clock::now() < deadline,
                strprintf("Timeout waiting for index height %d (current: %d)", height, index.GetSummary().best_block_height)
            );
            std::this_thread::sleep_for(100ms);
        }
    };

    // Wait until the index is one block before the fork point
    func_wait_until(blocking_height - 1, /*timeout=*/5s);

    // Create a fork to trigger the reorg
    std::vector<std::shared_ptr<CBlock>> fork;
    const CBlockIndex* prev_tip = WITH_LOCK(cs_main, return m_node.chainman->ActiveChain().Tip()->pprev);
    BOOST_REQUIRE(BuildChain(m_node, prev_tip, GetScriptForDestination(PKHash(GenerateRandomKey().GetPubKey())), 3, fork));

    for (const auto& block : fork) {
        BOOST_REQUIRE(m_node.chainman->ProcessNewBlock(block, /*force_processing=*/true, /*min_pow_checked=*/true, nullptr));
    }

    // The index thread is blocked and not done
    BOOST_CHECK(!index.GetSummary().synced);

    // Unblock the index thread so it can process the reorg
    promise.set_value();
    // Wait for the index to reach the new tip
    func_wait_until(blocking_height + 2, 5s);

    StopIndex(index, m_node);
}

BOOST_AUTO_TEST_SUITE_END()
