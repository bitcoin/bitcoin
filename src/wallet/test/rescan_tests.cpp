// Copyright (c) 2012-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <blockfilter.h>
#include <chain.h>
#include <index/blockfilterindex.h>
#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <kernel/chain.h>
#include <kernel/types.h>
#include <key.h>
#include <key_io.h>
#include <node/blockstorage.h>
#include <node/context.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <test/util/common.h>
#include <test/util/logging.h>
#include <test/util/setup_common.h>
#include <test/util/validation.h>
#include <tinyformat.h>
#include <util/byte_units.h>
#include <util/check.h>
#include <util/string.h>
#include <validation.h>
#include <wallet/context.h>
#include <wallet/receive.h>
#include <wallet/scan.h>
#include <wallet/test/util.h>
#include <wallet/test/wallet_test_fixture.h>
#include <wallet/wallet.h>
#include <wallet/walletdb.h>

#include <boost/test/unit_test.hpp>

#include <cassert>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using node::MAX_BLOCKFILE_SIZE;

namespace wallet {

//! A key that no block in the tests pays. It is fixed so that checks against
//! block filters are deterministic: a random key could rarely false-positive.
static CKey UnrelatedKey()
{
    CKey key;
    const std::vector<unsigned char> secret(32, 42);
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key;
}

//! The message logged when a fast rescan starts with this number of threads.
//! Short scans use fewer threads than configured, so tests check it to make
//! sure that they exercise the intended path.
static std::string FastRescanMessage(int num_threads)
{
    if (num_threads == 1) return "(fast variant using block filters)";
    return strprintf("(fast variant using block filters (%d threads))", num_threads);
}

BOOST_FIXTURE_TEST_SUITE(rescan_tests, WalletTestingSetup)

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions, TestChain100Setup)
{
    // Cap last block file size, and mine new block in a new block file.
    CBlockIndex* oldTip = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());
    WITH_LOCK(::cs_main, m_node.chainman->m_blockman.GetBlockFileInfo(oldTip->GetBlockPos().nFile)->nSize = MAX_BLOCKFILE_SIZE);
    CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
    CBlockIndex* newTip = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());

    // Verify Scan fails to read an unknown start block.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ScanResult result = wallet.Scanner().Scan(/*start_block=*/{}, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK(result.last_scanned_block.IsNull());
        BOOST_CHECK(!result.last_scanned_height);
        BOOST_CHECK_EQUAL(GetBalance(wallet).m_mine_immature, 0);
    }

    // Verify Scan picks up transactions in both the old
    // and new block files.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(newTip->nHeight, newTip->GetBlockHash());
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        std::chrono::steady_clock::time_point fake_time;
        reserver.setNow([&] { fake_time += 60s; return fake_time; });
        reserver.reserve();

        {
            CBlockLocator locator;
            BOOST_CHECK(WalletBatch{wallet.GetDatabase()}.ReadBestBlock(locator));
            BOOST_REQUIRE(!locator.IsNull());
            BOOST_CHECK(locator.vHave.front() == newTip->GetBlockHash());
        }

        ScanResult result = wallet.Scanner().Scan(/*start_block=*/oldTip->GetBlockHash(), /*start_height=*/oldTip->nHeight, /*max_height=*/{}, reserver, /*save_progress=*/true);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, newTip->GetBlockHash());
        BOOST_CHECK_EQUAL(*result.last_scanned_height, newTip->nHeight);
        BOOST_CHECK_EQUAL(GetBalance(wallet).m_mine_immature, 100 * COIN);

        {
            CBlockLocator locator;
            BOOST_CHECK(WalletBatch{wallet.GetDatabase()}.ReadBestBlock(locator));
            BOOST_REQUIRE(!locator.IsNull());
            BOOST_CHECK(locator.vHave.front() == newTip->GetBlockHash());
        }
    }

    // Prune the older block file.
    int file_number;
    {
        LOCK(cs_main);
        file_number = oldTip->GetBlockPos().nFile;
        Assert(m_node.chainman)->m_blockman.PruneOneBlockFile(file_number);
    }
    m_node.chainman->m_blockman.UnlinkPrunedFiles({file_number});

    // Verify Scan only picks transactions in the new block
    // file.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ScanResult result = wallet.Scanner().Scan(/*start_block=*/oldTip->GetBlockHash(), /*start_height=*/oldTip->nHeight, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
        BOOST_CHECK_EQUAL(result.last_failed_block, oldTip->GetBlockHash());
        BOOST_CHECK_EQUAL(result.last_scanned_block, newTip->GetBlockHash());
        BOOST_CHECK_EQUAL(*result.last_scanned_height, newTip->nHeight);
        BOOST_CHECK_EQUAL(GetBalance(wallet).m_mine_immature, 50 * COIN);
    }

    // Prune the remaining block file.
    {
        LOCK(cs_main);
        file_number = newTip->GetBlockPos().nFile;
        Assert(m_node.chainman)->m_blockman.PruneOneBlockFile(file_number);
    }
    m_node.chainman->m_blockman.UnlinkPrunedFiles({file_number});

    // Verify Scan scans no blocks.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ScanResult result = wallet.Scanner().Scan(/*start_block=*/oldTip->GetBlockHash(), /*start_height=*/oldTip->nHeight, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
        BOOST_CHECK_EQUAL(result.last_failed_block, newTip->GetBlockHash());
        BOOST_CHECK(result.last_scanned_block.IsNull());
        BOOST_CHECK(!result.last_scanned_height);
        BOOST_CHECK_EQUAL(GetBalance(wallet).m_mine_immature, 0);
    }
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_reorged_block, TestChain100Setup)
{
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    // Reorg the tip out of the active chain: invalidate it, then mine a
    // longer replacement branch paying a script unrelated to the wallets
    // below.
    CBlockIndex* stale_block = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());
    const uint256 stale_hash{stale_block->GetBlockHash()};
    const int stale_height{stale_block->nHeight};
    BlockValidationState state;
    BOOST_REQUIRE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, stale_block));
    const CScript replacement_script{GetScriptForRawPubKey(GenerateRandomKey().GetPubKey())};
    // Make the scan range long enough to use all 4 threads.
    constexpr int REPLACEMENT_BLOCKS{7};
    for (int i = 0; i < REPLACEMENT_BLOCKS; ++i) {
        CreateAndProcessBlock({}, replacement_script);
    }
    BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());
    {
        LOCK(Assert(m_node.chainman)->GetMutex());
        BOOST_REQUIRE(!m_node.chainman->ActiveChain().Contains(*stale_block));
        BOOST_REQUIRE_EQUAL(m_node.chainman->ActiveChain().Height(), stale_height + REPLACEMENT_BLOCKS - 1);
    }

    {
        BlockFilter filter;
        BOOST_REQUIRE(filter_index.LookupFilter(stale_block, filter));
    }

    // Run each case with the single and multi-threaded scan.
    for (const int wallet_par : {1, 4}) {
        // Test wallet whose scripts do not match the stale block's filter.
        {
            CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
            wallet.m_wallet_par = wallet_par;
            {
                LOCK(wallet.cs_wallet);
                LOCK(Assert(m_node.chainman)->GetMutex());
                wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
                wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
            }

            AddKey(wallet, UnrelatedKey());
            WalletRescanReserver reserver(wallet);
            reserver.reserve();
            ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
            ScanResult result = wallet.Scanner().Scan(stale_hash, stale_height, /*max_height=*/{}, reserver, /*save_progress=*/false);
            BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
            BOOST_CHECK(result.last_failed_block.IsNull());
            BOOST_CHECK_EQUAL(result.last_scanned_block, stale_hash);
            BOOST_CHECK_EQUAL(*result.last_scanned_height, stale_height);
        }

        // Test wallet whose scripts do match the stale block's filter.
        {
            CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
            wallet.m_wallet_par = wallet_par;
            {
                LOCK(wallet.cs_wallet);
                LOCK(Assert(m_node.chainman)->GetMutex());
                wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
                wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
            }
            AddKey(wallet, coinbaseKey); // the stale block's coinbase pays coinbaseKey
            WalletRescanReserver reserver(wallet);
            reserver.reserve();
            ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
            ScanResult result = wallet.Scanner().Scan(stale_hash, stale_height, /*max_height=*/{}, reserver, /*save_progress=*/false);
            BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
            BOOST_CHECK_EQUAL(result.last_failed_block, stale_hash);
            BOOST_CHECK(result.last_scanned_block.IsNull());
            BOOST_CHECK(!result.last_scanned_height);
            BOOST_CHECK(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.empty()));
        }
    }

    // Prune the stale block's file — the block is now not active AND unreadable.
    int file_number;
    {
        LOCK(cs_main);
        file_number = stale_block->GetBlockPos().nFile;
        Assert(m_node.chainman)->m_blockman.PruneOneBlockFile(file_number);
    }
    m_node.chainman->m_blockman.UnlinkPrunedFiles({file_number});

    for (const int wallet_par : {1, 4}) {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet.m_wallet_par = wallet_par;
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
        ScanResult result = wallet.Scanner().Scan(stale_hash, stale_height, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
        BOOST_CHECK_EQUAL(result.last_failed_block, stale_hash);
        BOOST_CHECK(result.last_scanned_block.IsNull());
        BOOST_CHECK(!result.last_scanned_height);
        BOOST_CHECK(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.empty()));
    }

    StopIndex(filter_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_reorg_during_scan, TestChain100Setup)
{
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();
    BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());

    CBlockIndex* stale_block = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());
    BOOST_REQUIRE_EQUAL(stale_block->nHeight, 100);
    const uint256 stale_hash{stale_block->GetBlockHash()};
    const CBlockIndex* prev_block{stale_block->pprev};
    // Start far enough back to use all 4 threads.
    const CBlockIndex* start_block{stale_block->GetAncestor(stale_block->nHeight - 7)};
    const auto& coinbase{m_coinbase_txns.back()};

    // Run with the single and multi-threaded scan.
    for (const int wallet_par : {1, 4}) {
        auto wallet = std::make_shared<CWallet>(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet->m_wallet_par = wallet_par;
        {
            LOCK(wallet->cs_wallet);
            wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet->SetLastBlockProcessed(stale_block->nHeight, stale_hash);
        }
        AddKey(*wallet, coinbaseKey); // the stale block's coinbase pays coinbaseKey
        WalletRescanReserver reserver(*wallet);
        BOOST_REQUIRE(reserver.reserve());

        // Confirm the coinbase so the disconnect below has a confirmation to undo.
        const ScanResult initial_result = wallet->Scanner().Scan(stale_hash, stale_block->nHeight,
                                                                 /*max_height=*/stale_block->nHeight, reserver, /*save_progress=*/false);
        BOOST_REQUIRE_EQUAL(initial_result.status, ScanResult::SUCCESS);
        BOOST_REQUIRE(WITH_LOCK(wallet->cs_wallet, return wallet->mapWallet.at(coinbase->GetHash()).isConfirmed()));
        auto notifications = wallet->chain().handleNotifications(wallet);

        // Rescanning heights 93-100 reports intermediate progress only at height
        // 100 (ShowProgress fires every 100 blocks), after the block has been
        // looked up and queued but before it is read and its transactions are
        // synced. Disconnect it there and wait for blockDisconnected to be
        // handled: the scan must not confirm the coinbase again afterwards.
        bool disconnected{false};
        auto progress_handler = wallet->ShowProgress.connect([&](const std::string&, int progress) {
            if (progress == 0 || progress == 100 || disconnected) return;
            disconnected = true;
            BlockValidationState state;
            BOOST_CHECK(m_node.chainman->ActiveChainstate().InvalidateBlock(state, stale_block));
            wallet->chain().waitForNotifications();
            LOCK(wallet->cs_wallet);
            BOOST_CHECK_EQUAL(wallet->GetLastBlockHash(), prev_block->GetBlockHash());
            BOOST_CHECK(wallet->mapWallet.at(coinbase->GetHash()).isAbandoned());
        });

        ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
        const ScanResult result = wallet->Scanner().Scan(start_block->GetBlockHash(), start_block->nHeight,
                                                         /*max_height=*/stale_block->nHeight, reserver, /*save_progress=*/false);
        progress_handler.disconnect();
        notifications->disconnect();
        wallet->chain().waitForNotifications();

        BOOST_REQUIRE(disconnected);
        BOOST_CHECK_EQUAL(result.status, ScanResult::FAILURE);
        BOOST_CHECK_EQUAL(result.last_failed_block, stale_hash);
        BOOST_CHECK_EQUAL(result.last_scanned_block, prev_block->GetBlockHash());
        BOOST_REQUIRE(result.last_scanned_height);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, prev_block->nHeight);
        {
            LOCK(wallet->cs_wallet);
            BOOST_CHECK(!wallet->mapWallet.at(coinbase->GetHash()).isConfirmed());
            BOOST_CHECK(wallet->mapWallet.at(coinbase->GetHash()).isAbandoned());
        }

        // Reconnect the stale block for the next iteration.
        {
            LOCK(cs_main);
            m_node.chainman->ActiveChainstate().ResetBlockFailureFlags(stale_block);
            m_node.chainman->RecalculateBestHeader();
        }
        BlockValidationState state;
        BOOST_REQUIRE(m_node.chainman->ActiveChainstate().ActivateBestChain(state));
        BOOST_REQUIRE(WITH_LOCK(cs_main, return m_node.chainman->ActiveChain().Tip()) == stale_block);
        BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());
    }

    StopIndex(filter_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_abort, TestChain100Setup)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
    uint256 genesis_hash;
    {
        LOCK(wallet.cs_wallet);
        LOCK(Assert(m_node.chainman)->GetMutex());
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
    }

    // An abort requested while no rescan is held is stale and must
    // not cancel a later scan.
    wallet.Scanner().Abort();
    WalletRescanReserver reserver(wallet);
    BOOST_CHECK(reserver.reserve());
    BOOST_CHECK(!wallet.Scanner().IsAborting());

    // An abort requested after the reservation but before the scan starts
    // (e.g. while importdescriptors is still deriving keys) must cancel the
    // scan.
    wallet.Scanner().Abort();
    ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
    BOOST_CHECK_EQUAL(result.status, ScanResult::USER_ABORT);
    BOOST_CHECK(result.last_scanned_block.IsNull());
    BOOST_CHECK(!result.last_scanned_height);
    BOOST_CHECK(result.last_failed_block.IsNull());
}

BOOST_FIXTURE_TEST_CASE(wallet_rescan_reserver, TestingSetup)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());

    // No scan in progress: accessors report idle state.
    BOOST_CHECK(!wallet.Scanner().IsScanning());
    BOOST_CHECK(wallet.Scanner().ScanningDuration() == SteadyClock::duration{});
    BOOST_CHECK_EQUAL(wallet.Scanner().ScanningProgress(), 0.0);

    {
        WalletRescanReserver first_reserver(wallet);
        BOOST_CHECK(first_reserver.reserve());
        BOOST_CHECK(first_reserver.isReserved());
        BOOST_CHECK(wallet.Scanner().IsScanning());
        BOOST_CHECK(!wallet.Scanner().IsScanningWithPassphrase());
        BOOST_CHECK_EQUAL(wallet.Scanner().ScanningProgress(), 0.0);

        // Only one reservation can be held at a time.
        WalletRescanReserver second_reserver(wallet);
        BOOST_CHECK(!second_reserver.reserve());
        BOOST_CHECK(!second_reserver.isReserved());
    }
    // Destroying the reserver (RAII) clears the scanning state.
    BOOST_CHECK(!wallet.Scanner().IsScanning());

    {
        WalletRescanReserver passphrase_reserver(wallet);
        BOOST_CHECK(passphrase_reserver.reserve(/*with_passphrase=*/true));
        BOOST_CHECK(wallet.Scanner().IsScanningWithPassphrase());
    }
    BOOST_CHECK(!wallet.Scanner().IsScanningWithPassphrase());
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_bounded, TestChain100Setup)
{
    uint256 genesis_hash, max_hash, tip_hash;
    int max_height, tip_height;
    {
        LOCK(Assert(m_node.chainman)->GetMutex());
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
        tip_height = m_node.chainman->ActiveChain().Height();
        tip_hash = m_node.chainman->ActiveChain().Tip()->GetBlockHash();
        max_height = tip_height - 2;
        max_hash = m_node.chainman->ActiveChain()[max_height]->GetBlockHash();
    }

    // A scan with max_height set stops exactly at max_height and does not
    // sync any blocks beyond it.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(tip_height, tip_hash);
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, max_height, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, max_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, max_height);
        // One coinbase per block from height 1 through max_height.
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), static_cast<size_t>(max_height));
    }

    // A single-block range (start == max_height == tip) scans exactly that
    // block.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(tip_height, tip_hash);
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ScanResult result = wallet.Scanner().Scan(tip_hash, tip_height, tip_height, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, tip_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, tip_height);
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), 1U);
    }
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_tip_extension, TestChain100Setup)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
    uint256 genesis_hash;
    int start_tip_height{0};
    {
        LOCK(wallet.cs_wallet);
        LOCK(Assert(m_node.chainman)->GetMutex());
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        start_tip_height = m_node.chainman->ActiveChain().Height();
        wallet.SetLastBlockProcessed(start_tip_height, m_node.chainman->ActiveChain().Tip()->GetBlockHash());
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
    }
    AddKey(wallet, coinbaseKey);

    // Connect a block while the scan is running (the handler fires on the
    // scanning thread as the scan starts) and advance the wallet's tip, as
    // the blockConnected notification would. The scan must pick up the new
    // tip instead of stopping at the height it started with.
    uint256 new_tip_hash;
    bool extended{false};
    auto handler = wallet.ShowProgress.connect([&](const std::string&, int) {
        if (extended) return;
        extended = true;
        CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
        LOCK(wallet.cs_wallet);
        LOCK(Assert(m_node.chainman)->GetMutex());
        const CBlockIndex* new_tip = m_node.chainman->ActiveChain().Tip();
        new_tip_hash = new_tip->GetBlockHash();
        wallet.SetLastBlockProcessed(new_tip->nHeight, new_tip_hash);
    });

    WalletRescanReserver reserver(wallet);
    reserver.reserve();
    ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
    handler.disconnect();
    BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
    BOOST_CHECK_EQUAL(result.last_scanned_block, new_tip_hash);
    BOOST_CHECK_EQUAL(*result.last_scanned_height, start_tip_height + 1);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_resume_after_tip, TestChain100Setup)
{
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    // Run with the single and multi-threaded scan.
    for (const int wallet_par : {1, 4}) {
        CExtKey master_key;
        master_key.SetSeed(MakeByteSpan(GenerateRandomKey()));
        const std::string desc_str{"wpkh(" + EncodeExtKey(master_key) + "/*)"};
        FlatSigningProvider provider;
        std::string error;
        const auto descs{Parse(desc_str, provider, error, /*require_checksum=*/false)};
        BOOST_REQUIRE_EQUAL(descs.size(), 1U);
        const auto script_at{[&](int pos) {
            std::vector<CScript> scripts;
            FlatSigningProvider out;
            BOOST_REQUIRE(descs.at(0)->Expand(pos, provider, scripts, out));
            return scripts.at(0);
        }};

        // ShowProgress fires at heights that are multiples of 100: the scan
        // range ends at such a height, in a block paying the descriptor's
        // first script.
        while (WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Height()) % 100 != 99) {
            CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
        }
        const CBlock last_block{CreateAndProcessBlock({}, script_at(0))};
        BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());

        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet.m_wallet_par = wallet_par;
        // Keep a single unused script, so the second script is only derived
        // once the scan finds the first one used.
        wallet.m_keypool_size = 1;
        uint256 start_hash;
        int start_height, tip_height;
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            const CBlockIndex* tip{m_node.chainman->ActiveChain().Tip()};
            tip_height = tip->nHeight;
            wallet.SetLastBlockProcessed(tip_height, tip->GetBlockHash());
            // Start far enough back to use all 4 threads.
            start_height = tip_height - 7;
            start_hash = tip->GetAncestor(start_height)->GetBlockHash();
        }
        const DescriptorScriptPubKeyMan* spkm{CreateDescriptor(wallet, desc_str, /*success=*/true)};
        BOOST_REQUIRE_EQUAL(WITH_LOCK(spkm->cs_desc_man, return spkm->GetEndRange()), 1);

        // While the scan processes the last block, after looking up its
        // successor, connect a block paying the second script and notify the
        // wallet, which does not have that script yet. The scan derives it
        // from the last block and must then scan the new block.
        uint256 new_tip_hash;
        Txid new_coinbase_hash;
        bool extended{false};
        auto handler = wallet.ShowProgress.connect([&](const std::string&, int progress) {
            if (extended || progress == 0 || progress == 100) return;
            extended = true;
            const CBlock block{CreateAndProcessBlock({}, script_at(1))};
            BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());
            const CBlockIndex* index{WITH_LOCK(::cs_main, return m_node.chainman->m_blockman.LookupBlockIndex(block.GetHash()))};
            wallet.blockConnected(kernel::ChainstateRole{}, kernel::MakeBlockInfo(index, &block));
            new_tip_hash = block.GetHash();
            new_coinbase_hash = block.vtx[0]->GetHash();
            BOOST_REQUIRE(!WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.contains(new_coinbase_hash)));
        });

        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
        ScanResult result = wallet.Scanner().Scan(start_hash, start_height, /*max_height=*/{}, reserver, /*save_progress=*/false);
        handler.disconnect();
        BOOST_REQUIRE(extended);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK_EQUAL(result.last_scanned_block, new_tip_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, tip_height + 1);
        LOCK(wallet.cs_wallet);
        BOOST_CHECK(wallet.mapWallet.contains(last_block.vtx[0]->GetHash()));
        BOOST_CHECK(wallet.mapWallet.contains(new_coinbase_hash));
    }

    StopIndex(filter_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_no_progress_saved, TestChain100Setup)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
    uint256 genesis_hash, tip_hash;
    int max_height;
    {
        LOCK(wallet.cs_wallet);
        LOCK(Assert(m_node.chainman)->GetMutex());
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        tip_hash = m_node.chainman->ActiveChain().Tip()->GetBlockHash();
        wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), tip_hash);
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
        max_height = m_node.chainman->ActiveChain().Height() - 2;
    }
    AddKey(wallet, coinbaseKey);

    WalletRescanReserver reserver(wallet);
    // Advance the clock on every call so that every scanned block would be
    // eligible for a progress write if save_progress were set.
    std::chrono::steady_clock::time_point fake_time;
    reserver.setNow([&] { fake_time += 60s; return fake_time; });
    reserver.reserve();

    ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, max_height, reserver, /*save_progress=*/false);
    BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);

    // With save_progress=false the scan must not touch the wallet's best
    // block record: it still points at the tip written when the descriptor
    // was added, not at any block the scan visited.
    CBlockLocator locator;
    BOOST_CHECK(WalletBatch{wallet.GetDatabase()}.ReadBestBlock(locator));
    BOOST_CHECK(!locator.IsNull());
    BOOST_CHECK_EQUAL(locator.vHave.front(), tip_hash);
}

BOOST_FIXTURE_TEST_CASE(rescan_from_time, TestChain100Setup)
{
    // Cap last block file size, and mine new block in a new block file.
    CBlockIndex* old_tip = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());
    WITH_LOCK(::cs_main, m_node.chainman->m_blockman.GetBlockFileInfo(old_tip->GetBlockPos().nFile)->nSize = MAX_BLOCKFILE_SIZE);
    CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
    CBlockIndex* new_tip = WITH_LOCK(Assert(m_node.chainman)->GetMutex(), return m_node.chainman->ActiveChain().Tip());

    // Prune the older block file.
    int file_number;
    {
        LOCK(cs_main);
        file_number = old_tip->GetBlockPos().nFile;
        Assert(m_node.chainman)->m_blockman.PruneOneBlockFile(file_number);
    }
    m_node.chainman->m_blockman.UnlinkPrunedFiles({file_number});

    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
    {
        LOCK(wallet.cs_wallet);
        LOCK(Assert(m_node.chainman)->GetMutex());
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetLastBlockProcessed(m_node.chainman->ActiveChain().Height(), m_node.chainman->ActiveChain().Tip()->GetBlockHash());
    }
    AddKey(wallet, coinbaseKey);
    WalletRescanReserver reserver(wallet);
    reserver.reserve();

    // Blocks before the prune point cannot be read: the returned timestamp
    // is moved past the last unreadable block, telling the caller from when
    // the rescan is actually complete.
    const int64_t genesis_time{WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Genesis()->GetBlockTime())};
    BOOST_CHECK_EQUAL(wallet.Scanner().ScanFromTime(genesis_time, reserver),
                      WITH_LOCK(::cs_main, return old_tip->GetBlockTimeMax()) + TIMESTAMP_WINDOW + 1);

    bool scan_logged{false};
    DebugLogHelper scan_check{"Rescan started from block", [&](const std::string* s) {
        if (s) scan_logged = true;
        return false;
    }};
    // A timestamp past the tip requires no scanning and is returned unchanged.
    const int64_t future_time{WITH_LOCK(::cs_main, return new_tip->GetBlockTimeMax()) + TIMESTAMP_WINDOW + 1};
    BOOST_CHECK(!scan_logged);
    BOOST_CHECK_EQUAL(wallet.Scanner().ScanFromTime(future_time, reserver), future_time);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_missing_filter, TestChain100Setup)
{
    // Enable the block filter index but do not sync it: no filters are
    // available, so the scan must inspect every block rather than treat
    // the missing filters as misses and skip blocks.
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());

    // Run with the single and multi-threaded scan.
    for (const int wallet_par : {1, 4}) {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet.m_wallet_par = wallet_par;
        uint256 genesis_hash, tip_hash;
        int tip_height;
        {
            LOCK(wallet.cs_wallet);
            LOCK(Assert(m_node.chainman)->GetMutex());
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
            tip_height = m_node.chainman->ActiveChain().Height();
            auto tip{m_node.chainman->ActiveChain().Tip()};
            tip_hash = tip->GetBlockHash();
            wallet.SetLastBlockProcessed(tip_height, tip_hash);
            BlockFilter filter;
            BOOST_REQUIRE(!filter_index.LookupFilter(tip, filter));
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
        ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, tip_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, tip_height);
        // One coinbase per block from height 1 through the tip.
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), static_cast<size_t>(tip_height));
    }

    StopIndex(filter_index, m_node);
}

//! Test the rescan that loading a wallet performs when the wallet is behind
//! the chain tip: it scans from the wallet's recorded best block - a
//! mid-chain start - with cs_wallet held.
//! With a synced block filter index and multiple threads configured, the
//! rescan runs the parallel fast-rescan path.
BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_attach_chain, TestChain100Setup)
{
    // Do not wait for sqlite to flush data to disk to improve performance
    m_args.ForceSetArg("-unsafesqlitesync", "1");
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    // Create a wallet owning the coinbases, and unload it at the current tip.
    WalletContext context;
    context.args = &m_args;
    context.chain = m_node.chain.get();
    auto wallet = TestCreateWallet(context);
    AddKey(*wallet, coinbaseKey);
    TestUnloadWallet(std::move(wallet));

    // Enough blocks for the rescan to use all 4 threads.
    constexpr int NEW_BLOCKS{7};
    // The first load rescan starts mid-chain, at the recorded best block
    // inclusive, so it finds that block's coinbase in addition to the
    // extension's. Later loads start at an already-known block.
    size_t expected_txs{1};
    // Exercise both the serial and the parallel fast-rescan paths on load.
    for (const int wallet_par : {1, 4}) {
        m_args.ForceSetArg("-walletpar", util::ToString(wallet_par));

        // Extend the chain while the wallet is not loaded.
        for (int i = 0; i < NEW_BLOCKS; ++i) {
            CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
        }
        BOOST_REQUIRE(filter_index.BlockUntilSyncedToCurrentChain());
        expected_txs += NEW_BLOCKS;

        int attach_tip_height;
        uint256 attach_tip_hash;
        {
            LOCK(Assert(m_node.chainman)->GetMutex());
            attach_tip_height = m_node.chainman->ActiveChain().Height();
            attach_tip_hash = m_node.chainman->ActiveChain().Tip()->GetBlockHash();
        }

        // Loading the wallet must rescan the extension from the recorded best
        // block and find its coinbases, on the expected scan path.
        ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
        wallet = TestLoadWallet(context);
        {
            LOCK(wallet->cs_wallet);
            BOOST_CHECK_EQUAL(wallet->GetLastBlockHeight(), attach_tip_height);
            BOOST_CHECK_EQUAL(wallet->GetLastBlockHash(), attach_tip_hash);
            BOOST_CHECK_EQUAL(wallet->mapWallet.size(), expected_txs);
        }
        TestUnloadWallet(std::move(wallet));
    }

    StopIndex(filter_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_parallel, TestChain100Setup)
{
    // Sync a block filter index so the fast rescan path is used with
    // multiple filter threads.
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    uint256 genesis_hash, tip_hash;
    int tip_height;
    {
        LOCK(Assert(m_node.chainman)->GetMutex());
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
        tip_height = m_node.chainman->ActiveChain().Height();
        tip_hash = m_node.chainman->ActiveChain().Tip()->GetBlockHash();
    }

    // Wallet that owns every coinbase: every block matches the filter.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet.m_wallet_par = 4;
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(tip_height, tip_hash);
        }
        AddKey(wallet, coinbaseKey);
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ASSERT_DEBUG_LOG(FastRescanMessage(4));
        ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, tip_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, tip_height);
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), static_cast<size_t>(tip_height));
    }

    // Wallet with an unrelated key: every block is skipped via the filter.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
        wallet.m_wallet_par = 4;
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            wallet.SetLastBlockProcessed(tip_height, tip_hash);
        }
        AddKey(wallet, UnrelatedKey());
        WalletRescanReserver reserver(wallet);
        reserver.reserve();
        ASSERT_DEBUG_LOG(FastRescanMessage(4));
        ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_CHECK_EQUAL(result.last_scanned_block, tip_hash);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, tip_height);
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), 0U);

        // Short scans use at most one thread per two blocks, whether the range
        // ends at max_height or at the wallet's tip.
        const auto check_scan{[&](int start_height, std::optional<int> max_height, int num_threads) {
            const uint256 start_hash{WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain()[start_height]->GetBlockHash())};
            ASSERT_DEBUG_LOG(FastRescanMessage(num_threads));
            const ScanResult result{wallet.Scanner().Scan(start_hash, start_height, max_height, reserver, /*save_progress=*/false)};
            BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
            BOOST_REQUIRE(result.last_scanned_height);
            BOOST_CHECK_EQUAL(*result.last_scanned_height, max_height.value_or(tip_height));
        }};
        check_scan(/*start_height=*/0, /*max_height=*/1, /*num_threads=*/1);
        check_scan(/*start_height=*/0, /*max_height=*/2, /*num_threads=*/2);
        check_scan(tip_height - 1, /*max_height=*/{}, /*num_threads=*/1);
        check_scan(tip_height - 2, /*max_height=*/{}, /*num_threads=*/2);
    }

    StopIndex(filter_index, m_node);
}

BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_parallel_abort, TestChain100Setup)
{
    // Extend the chain past height 100, where the scan first reports
    // intermediate progress, so that later blocks are still queued then.
    for (int i = 0; i < 100; ++i) {
        CreateAndProcessBlock({}, GetScriptForRawPubKey(coinbaseKey.GetPubKey()));
    }
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    uint256 genesis_hash, tip_hash;
    int tip_height;
    {
        LOCK(Assert(m_node.chainman)->GetMutex());
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
        tip_height = m_node.chainman->ActiveChain().Height();
        tip_hash = m_node.chainman->ActiveChain().Tip()->GetBlockHash();
    }
    BOOST_REQUIRE_EQUAL(tip_height, 200);

    // Wallet that owns every coinbase: every block matches the filter.
    CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
    wallet.m_wallet_par = 4;
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetLastBlockProcessed(tip_height, tip_hash);
    }
    AddKey(wallet, coinbaseKey);

    // Abort at height 100. That block is still scanned, but none after it.
    {
        auto handler = wallet.ShowProgress.connect([&](const std::string&, int progress) {
            if (progress != 0 && progress != 100) wallet.Scanner().Abort();
        });
        WalletRescanReserver reserver(wallet);
        BOOST_REQUIRE(reserver.reserve());
        ASSERT_DEBUG_LOG(FastRescanMessage(4));
        const ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        handler.disconnect();
        BOOST_CHECK_EQUAL(result.status, ScanResult::USER_ABORT);
        BOOST_CHECK(result.last_failed_block.IsNull());
        BOOST_REQUIRE(result.last_scanned_height);
        BOOST_CHECK_EQUAL(*result.last_scanned_height, 100);
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), 100U);
    }

    // A new scan completes after the aborted one.
    {
        WalletRescanReserver reserver(wallet);
        BOOST_REQUIRE(reserver.reserve());
        ASSERT_DEBUG_LOG(FastRescanMessage(4));
        const ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
        BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
        BOOST_CHECK_EQUAL(result.last_scanned_block, tip_hash);
        BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()), static_cast<size_t>(tip_height));
    }

    StopIndex(filter_index, m_node);
}

//! The node's tip can be ahead of the wallet's last processed block. The scan
//! must stop at the wallet's tip, even if later blocks were read ahead.
BOOST_FIXTURE_TEST_CASE(scan_for_wallet_transactions_stop_at_wallet_tip, TestChain100Setup)
{
    BlockFilterIndex& filter_index{*m_node.block_filter_indexes.emplace_back(
        node::MakeIndex<BlockFilterIndex>(interfaces::MakeChain(m_node), BlockFilterType::BASIC, 1_MiB, /*f_memory=*/true))};
    BOOST_REQUIRE(filter_index.Init());
    filter_index.Sync();

    constexpr int WALLET_TIP_HEIGHT{50};
    uint256 genesis_hash, wallet_tip_hash;
    {
        LOCK(Assert(m_node.chainman)->GetMutex());
        BOOST_REQUIRE_GT(m_node.chainman->ActiveChain().Height(), WALLET_TIP_HEIGHT);
        genesis_hash = m_node.chainman->ActiveChain().Genesis()->GetBlockHash();
        wallet_tip_hash = m_node.chainman->ActiveChain()[WALLET_TIP_HEIGHT]->GetBlockHash();
    }

    // Run with the single and multi-threaded scan, with a wallet that matches
    // every block and with one that skips every block.
    for (const int wallet_par : {1, 4}) {
        for (const bool owns_coinbases : {true, false}) {
            CWallet wallet(m_node.chain.get(), "", CreateMockableWalletDatabase());
            wallet.m_wallet_par = wallet_par;
            {
                LOCK(wallet.cs_wallet);
                wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
                wallet.SetLastBlockProcessed(WALLET_TIP_HEIGHT, wallet_tip_hash);
            }
            AddKey(wallet, owns_coinbases ? coinbaseKey : UnrelatedKey());
            WalletRescanReserver reserver(wallet);
            BOOST_REQUIRE(reserver.reserve());
            ASSERT_DEBUG_LOG(FastRescanMessage(wallet_par));
            const ScanResult result = wallet.Scanner().Scan(genesis_hash, /*start_height=*/0, /*max_height=*/{}, reserver, /*save_progress=*/false);
            BOOST_CHECK_EQUAL(result.status, ScanResult::SUCCESS);
            BOOST_CHECK(result.last_failed_block.IsNull());
            BOOST_CHECK_EQUAL(result.last_scanned_block, wallet_tip_hash);
            BOOST_REQUIRE(result.last_scanned_height);
            BOOST_CHECK_EQUAL(*result.last_scanned_height, WALLET_TIP_HEIGHT);
            BOOST_CHECK_EQUAL(WITH_LOCK(wallet.cs_wallet, return wallet.mapWallet.size()),
                              owns_coinbases ? static_cast<size_t>(WALLET_TIP_HEIGHT) : 0U);
        }
    }

    StopIndex(filter_index, m_node);
}

BOOST_AUTO_TEST_SUITE_END()

} // namespace wallet
