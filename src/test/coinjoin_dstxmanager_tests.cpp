// Copyright (c) 2025 The Dash Core developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/util/masternode.h>
#include <test/util/net.h>
#include <test/util/setup_common.h>
#include <test/util/validation.h>

#include <bls/bls.h>
#include <chain.h>
#include <coinjoin/coinjoin.h>
#include <coinjoin/common.h>
#include <evo/deterministicmns.h>
#include <key.h>
#include <masternode/meta.h>
#include <net.h>
#include <net_processing.h>
#include <protocol.h>
#include <script/script.h>
#include <script/standard.h>
#include <streams.h>
#include <txmempool.h>
#include <uint256.h>
#include <validation.h>
#include <version.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <vector>

#include <boost/test/unit_test.hpp>

BOOST_FIXTURE_TEST_SUITE(coinjoin_dstxmanager_tests, TestingSetup)

static CCoinJoinBroadcastTx MakeDSTX(int vin_vout_count = 3)
{
    CCoinJoinBroadcastTx dstx;
    CMutableTransaction mtx;
    const int count = std::max(vin_vout_count, 1);
    for (int i = 0; i < count; ++i) {
        mtx.vin.emplace_back(COutPoint(uint256S("0a"), i));
        // Use denominated P2PKH outputs
        CScript spk;
        spk << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, i) << OP_EQUALVERIFY << OP_CHECKSIG;
        mtx.vout.emplace_back(CoinJoin::GetSmallestDenomination(), spk);
    }
    dstx.tx = MakeTransactionRef(mtx);
    dstx.m_protxHash = uint256::ONE;
    return dstx;
}

BOOST_AUTO_TEST_CASE(add_get_dstx)
{
    CCoinJoinBroadcastTx dstx = MakeDSTX();
    auto& man = *Assert(m_node.dstxman);
    // Not present initially
    BOOST_CHECK(!man.GetDSTX(dstx.tx->GetHash()));
    // Add
    man.AddDSTX(dstx);
    // Fetch back
    auto got = man.GetDSTX(dstx.tx->GetHash());
    BOOST_CHECK(static_cast<bool>(got));
    BOOST_CHECK_EQUAL(got.tx->GetHash().ToString(), dstx.tx->GetHash().ToString());
}

BOOST_AUTO_TEST_CASE(broadcasttx_expiry_height_logic)
{
    // Build a valid-looking CCoinJoinBroadcastTx with confirmed height
    CCoinJoinBroadcastTx dstx;
    {
        CMutableTransaction mtx;
        const int participants = std::max(3, CoinJoin::GetMinPoolParticipants());
        for (int i = 0; i < participants; ++i) {
            mtx.vin.emplace_back(COutPoint(uint256::TWO, i));
            CScript spk;
            spk << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, i) << OP_EQUALVERIFY << OP_CHECKSIG;
            mtx.vout.emplace_back(CoinJoin::GetSmallestDenomination(), spk);
        }
        dstx.tx = MakeTransactionRef(mtx);
        dstx.m_protxHash = uint256::ONE;
        // mark as confirmed at height 100
        dstx.SetConfirmedHeight(100);
    }

    int expiry_height = 124; // 125 - 100 == 25 > 24 → expired by height

    // Minimal CBlockIndex with required fields
    // Create a minimal block index to satisfy the interface
    CBlockIndex index;
    uint256 blk_hash = uint256S("03");
    index.nHeight = expiry_height;
    index.phashBlock = &blk_hash;

    auto& man = *Assert(m_node.dstxman);
    auto& hash = dstx.tx->GetHash();
    man.AddDSTX(dstx);
    BOOST_CHECK(static_cast<bool>(man.GetDSTX(hash)));

    man.UpdatedBlockTip(&index);
    BOOST_CHECK(static_cast<bool>(man.GetDSTX(hash)));

    index.nHeight = expiry_height + 1;
    man.UpdatedBlockTip(&index);
    BOOST_CHECK(!static_cast<bool>(man.GetDSTX(hash)));
}

BOOST_AUTO_TEST_CASE(update_heights_block_connect_disconnect)
{
    CCoinJoinBroadcastTx dstx = MakeDSTX();
    auto& man = *Assert(m_node.dstxman);
    man.AddDSTX(dstx);

    // Create a fake block containing the tx
    auto block = std::make_shared<CBlock>();
    block->vtx.push_back(dstx.tx);
    CBlockIndex index;
    index.nHeight = 100;
    uint256 bh = uint256S("0b");
    index.phashBlock = &bh;

    // Height should set to 100 on connect
    man.BlockConnected(block, &index);
    {
        auto got = man.GetDSTX(dstx.tx->GetHash());
        BOOST_CHECK(static_cast<bool>(got));
        BOOST_CHECK(got.GetConfirmedHeight().has_value());
        BOOST_CHECK_EQUAL(*got.GetConfirmedHeight(), 100);
    }

    // Height should clear on disconnect
    man.BlockDisconnected(block, nullptr);
    {
        auto got = man.GetDSTX(dstx.tx->GetHash());
        BOOST_CHECK(static_cast<bool>(got));
        BOOST_CHECK(!got.GetConfirmedHeight().has_value());
    }
}

BOOST_AUTO_TEST_CASE(mempool_reentry_clears_confirmed_height)
{
    // After a block connect sets the confirmed height, the same tx being
    // (re)added to the mempool, e.g. via a reorg, should clear it. This
    // drives DSTX expiry logic that watches GetConfirmedHeight().
    CCoinJoinBroadcastTx dstx = MakeDSTX();
    auto& man = *Assert(m_node.dstxman);
    man.AddDSTX(dstx);

    auto block = std::make_shared<CBlock>();
    block->vtx.push_back(dstx.tx);
    CBlockIndex index;
    index.nHeight = 200;
    uint256 bh = uint256S("0c");
    index.phashBlock = &bh;

    man.BlockConnected(block, &index);
    {
        auto got = man.GetDSTX(dstx.tx->GetHash());
        BOOST_REQUIRE(static_cast<bool>(got));
        BOOST_REQUIRE(got.GetConfirmedHeight().has_value());
        BOOST_CHECK_EQUAL(*got.GetConfirmedHeight(), 200);
    }

    // Re-entry to the mempool clears the confirmed height (without removing the entry).
    man.TransactionAddedToMempool(dstx.tx);
    {
        auto got = man.GetDSTX(dstx.tx->GetHash());
        BOOST_REQUIRE(static_cast<bool>(got));
        BOOST_CHECK(!got.GetConfirmedHeight().has_value());
    }
}

BOOST_AUTO_TEST_CASE(mempool_event_unrelated_tx_does_not_mutate_dstx)
{
    // TransactionAddedToMempool for a transaction that is not a tracked DSTX
    // must be a no-op for any stored DSTX state.
    CCoinJoinBroadcastTx dstx = MakeDSTX();
    auto& man = *Assert(m_node.dstxman);
    man.AddDSTX(dstx);

    // Establish a confirmed height to detect any unwanted mutation.
    auto block = std::make_shared<CBlock>();
    block->vtx.push_back(dstx.tx);
    CBlockIndex index;
    index.nHeight = 321;
    uint256 bh = uint256S("0d");
    index.phashBlock = &bh;
    man.BlockConnected(block, &index);

    // Build an unrelated transaction by mutating one input of the tracked tx so it hashes differently.
    CMutableTransaction other_mtx(*dstx.tx);
    other_mtx.vin[0].prevout = COutPoint(uint256S("ee"), 7);
    auto other_tx = MakeTransactionRef(other_mtx);
    BOOST_REQUIRE(other_tx->GetHash() != dstx.tx->GetHash());

    man.TransactionAddedToMempool(other_tx);

    // Stored DSTX still has its confirmed height.
    auto got = man.GetDSTX(dstx.tx->GetHash());
    BOOST_REQUIRE(static_cast<bool>(got));
    BOOST_REQUIRE(got.GetConfirmedHeight().has_value());
    BOOST_CHECK_EQUAL(*got.GetConfirmedHeight(), 321);
    // Unrelated tx was not inserted as a DSTX.
    BOOST_CHECK(!static_cast<bool>(man.GetDSTX(other_tx->GetHash())));
}

namespace {
//! A chain with one registered masternode whose operator key is known, plus a pool of confirmed
//! smallest-denomination outputs, so DSTXes can be signed for real and accepted to the mempool.
struct DSTXRelaySetup : public TestChainSetup {
    static constexpr int MIXING_INPUTS{3};
    static constexpr int DENOM_OUTPUTS{MIXING_INPUTS * 8};

    CBLSSecretKey operator_key;
    uint256 protx_hash;
    SimpleUTXOMap utxos;
    std::vector<COutPoint> denoms;
    std::unique_ptr<CNode> peer;

    DSTXRelaySetup() :
        TestChainSetup(/*num_blocks=*/107, CBaseChainParams::REGTEST, {"-dip3params=109:500"})
    {
        utxos = BuildSimpleUtxoMap(m_coinbase_txns);
        MineBlock({});

        CKey owner_key;
        const auto protx{
            CreateProRegTx(*m_node.chainman, utxos, /*port=*/1, payout_script(), coinbaseKey, owner_key, operator_key)};
        protx_hash = protx.GetHash();
        CMutableTransaction funding;
        const auto spent{FundTransaction(*m_node.chainman, funding, utxos, payout_script(),
                                         DENOM_OUTPUTS * CoinJoin::GetSmallestDenomination())};
        funding.vout[0].nValue = CoinJoin::GetSmallestDenomination();
        funding.vout.insert(funding.vout.begin() + 1, DENOM_OUTPUTS - 1, funding.vout[0]);
        SignTransaction(funding, spent, coinbaseKey);
        MineBlock({protx, funding});
        BOOST_REQUIRE(m_node.dmnman->GetListAtChainTip().GetMN(protx_hash));
        for (int i = 0; i < DENOM_OUTPUTS; ++i) {
            denoms.emplace_back(funding.GetHash(), i);
        }

        BOOST_REQUIRE(m_node.mn_metaman->LoadCache(/*load_cache=*/false));
        auto& chainstate{static_cast<TestChainState&>(m_node.chainman->ActiveChainstate())};
        if (chainstate.IsInitialBlockDownload()) chainstate.JumpOutOfIbd();

        peer = std::make_unique<CNode>(/*id=*/0, /*sock=*/nullptr, CAddress{CService{}, NODE_NETWORK},
                                       /*nKeyedNetGroupIn=*/0, /*nLocalHostNonceIn=*/0, CAddress{},
                                       /*addrNameIn=*/"", ConnectionType::INBOUND, /*inbound_onion=*/false);
        m_node.peerman->InitializeNode(*peer, NODE_NETWORK);
        peer->nVersion = PROTOCOL_VERSION;
        peer->SetCommonVersion(PROTOCOL_VERSION);
        peer->fSuccessfullyConnected = true;
    }

    ~DSTXRelaySetup() { m_node.peerman->FinalizeNode(*peer); }

    CScript payout_script() const { return GetScriptForDestination(PKHash(coinbaseKey.GetPubKey())); }

    void MineBlock(const std::vector<CMutableTransaction>& txns)
    {
        const auto block{std::make_shared<const CBlock>(CreateAndProcessBlock(txns, payout_script()))};
        const CBlockIndex* tip{WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Tip())};
        BOOST_REQUIRE_EQUAL(tip->GetBlockHash(), block->GetHash());
        m_node.dmnman->UpdatedBlockTip(tip);
        // CDSNotificationInterface is not registered in unit tests, so feed dstxman the events it
        // relies on to set confirmed heights and expire mined DSTXes.
        m_node.dstxman->BlockConnected(block, tip);
        m_node.dstxman->UpdatedBlockTip(tip);
        SetMockTime(GetTime() + 1);
    }

    //! A balanced 1:1 mixing transaction spending the next unused denominations, signed by the
    //! masternode's operator key.
    CCoinJoinBroadcastTx MakeSignedDSTX()
    {
        BOOST_REQUIRE_GE(denoms.size(), size_t{MIXING_INPUTS});
        CMutableTransaction mtx;
        SimpleUTXOMap coins;
        for (int i = 0; i < MIXING_INPUTS; ++i) {
            const COutPoint outpoint{denoms.back()};
            denoms.pop_back();
            mtx.vin.emplace_back(outpoint);
            coins.emplace(outpoint, Coin{CTxOut{CoinJoin::GetSmallestDenomination(), payout_script()}, 0, false});
            mtx.vout.emplace_back(CoinJoin::GetSmallestDenomination(), GenerateRandomAddress());
        }
        SignTransaction(mtx, coins, coinbaseKey);
        CCoinJoinBroadcastTx dstx{MakeTransactionRef(mtx), COutPoint{}, protx_hash, NodeClock::now()};
        dstx.vchSig = operator_key.Sign(dstx.GetSignatureHash(), /*specificLegacyScheme=*/false)
                          .ToByteVector(/*specificLegacyScheme=*/false);
        return dstx;
    }

    void SendDSTX(const CCoinJoinBroadcastTx& dstx) EXCLUSIVE_LOCKS_REQUIRED(NetEventsInterface::g_msgproc_mutex)
    {
        CDataStream stream{SER_NETWORK, PROTOCOL_VERSION};
        stream << dstx;
        std::atomic<bool> interrupt_dummy{false};
        m_node.peerman->ProcessMessage(*peer, NetMsgType::DSTX, stream, GetTime<std::chrono::microseconds>(),
                                       interrupt_dummy);
    }

    bool InMempool(const CCoinJoinBroadcastTx& dstx) const { return m_node.mempool->exists(dstx.tx->GetHash()); }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(replayed_mined_dstx_does_not_use_masternode_mixing_allowance, DSTXRelaySetup)
{
    LOCK(NetEventsInterface::g_msgproc_mutex);

    const auto mined{MakeSignedDSTX()};
    SendDSTX(mined);
    BOOST_REQUIRE(InMempool(mined));
    MineBlock({CMutableTransaction{*mined.tx}});
    // A DSTX for the block that just mined it is not held against the peer.
    SendDSTX(mined);
    BOOST_CHECK_EQUAL(MisbehaviorScore(*m_node.peerman, *peer), 0);
    for (int i = 0; i < 25; ++i) {
        MineBlock({});
    }
    // The masternode announces its next session, which resets its mixing transaction count.
    m_node.mn_metaman->AllowMixing(protx_hash);

    // Anyone can resend a mined DSTX. While its signature time is recent we still know it was
    // mined, so the replay is punished instead of counted.
    for (int i = 0; i < 6; ++i) {
        SendDSTX(mined);
    }
    BOOST_CHECK_EQUAL(MisbehaviorScore(*m_node.peerman, *peer), 60);

    // Once we forget it, its signature time is too old for a replay to be processed at all.
    SetMockTime(GetTime() + 2 * COINJOIN_DSTX_TIMEOUT);
    MineBlock({});
    BOOST_REQUIRE(!m_node.dstxman->GetDSTX(mined.tx->GetHash()));
    for (int i = 0; i < 6; ++i) {
        SendDSTX(mined);
    }
    BOOST_CHECK_EQUAL(MisbehaviorScore(*m_node.peerman, *peer), 60);

    // None of the replays used up the masternode's allowance of new mixing transactions, and the
    // limit still applies after that.
    for (int i = 0; i < 6; ++i) {
        const auto dstx{MakeSignedDSTX()};
        SendDSTX(dstx);
        BOOST_CHECK(InMempool(dstx));
    }
    const auto over_limit{MakeSignedDSTX()};
    SendDSTX(over_limit);
    BOOST_CHECK(!InMempool(over_limit));
}

BOOST_AUTO_TEST_SUITE_END()
