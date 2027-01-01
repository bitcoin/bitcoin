// Copyright (c) 2012-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <bench/bench.h>
#include <consensus/amount.h>
#include <interfaces/chain.h>
#include <interfaces/handler.h>
#include <kernel/chainparams.h>
#include <key_io.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <test/util/mining.h>
#include <test/util/setup_common.h>
#include <test/util/time.h>
#include <util/check.h>
#include <validation.h>
#include <wallet/receive.h>
#include <wallet/sqlite.h>
#include <wallet/test/util.h>
#include <wallet/transaction.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wallet {
static void WalletBalance(benchmark::Bench& bench, const bool set_dirty)
{
    const auto test_setup = MakeNoLogFileContext<const TestingSetup>();

    // Set clock to genesis block, so the descriptors/keys creation time don't interfere with the blocks scanning process.
    // The reason is 'generatetoaddress', which creates a chain with deterministic timestamps in the past.
    FakeNodeClock clock{test_setup->m_node.chainman->GetParams().GenesisBlock().Time()};
    CWallet wallet{test_setup->m_node.chain.get(), "", MakeInMemoryWalletDatabase()};
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetupDescriptorScriptPubKeyMans();
    }
    auto handler = wallet.chain().handleNotifications({&wallet, [](CWallet*) {}});

    const auto address{getnewaddress(wallet)};
    for (int i = 0; i < 100; ++i) {
        generatetoaddress(test_setup->m_node, address);
        generatetoaddress(test_setup->m_node, ADDRESS_BCRT1_UNSPENDABLE);
    }
    wallet.chain().waitForNotifications();

    // Confirmed transactions skip the cached IsFromMe check in CachedTxIsTrusted
    constexpr uint32_t NUM_PAYMENTS{100};
    const CWalletTx* payment{nullptr};
    const auto script{GetScriptForDestination(DecodeDestination(address))};
    for (uint32_t i = 0; i < NUM_PAYMENTS; ++i) {
        CMutableTransaction tx;
        tx.vin.emplace_back(Txid{}, i);
        tx.vout.emplace_back(COIN, script);
        payment = Assert(wallet.AddToWallet(MakeTransactionRef(std::move(tx)), TxStateInMempool{}));
    }

    auto bal = GetBalance(wallet); // Prime the cache
    assert(bal.m_mine_untrusted_pending == NUM_PAYMENTS * COIN);

    bench.setup([&] {
            if (set_dirty) wallet.MarkDirty();
            assert(payment->m_cached_from_me.has_value() != set_dirty);
        })
        .run([&] {
            bal = GetBalance(wallet);
            ankerl::nanobench::doNotOptimizeAway(bal);
            assert(bal.m_mine_trusted > 0);
        });
}

static void WalletBalanceDirty(benchmark::Bench& bench) { WalletBalance(bench, /*set_dirty=*/true); }
static void WalletBalanceClean(benchmark::Bench& bench) { WalletBalance(bench, /*set_dirty=*/false); }

BENCHMARK(WalletBalanceDirty);
BENCHMARK(WalletBalanceClean);
} // namespace wallet
