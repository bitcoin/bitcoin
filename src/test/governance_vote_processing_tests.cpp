// Copyright (c) 2026 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bls/bls.h>
#include <chainparams.h>
#include <consensus/amount.h>
#include <evo/chainhelper.h>
#include <evo/deterministicmns.h>
#include <evo/dmnstate.h>
#include <evo/netinfo.h>
#include <evo/providertx.h>
#include <evo/specialtx.h>
#include <governance/governance.h>
#include <governance/object.h>
#include <governance/superblock.h>
#include <governance/vote.h>
#include <index/txindex.h>
#include <interfaces/chain.h>
#include <key.h>
#include <key_io.h>
#include <masternode/meta.h>
#include <masternode/sync.h>
#include <messagesigner.h>
#include <netfulfilledman.h>
#include <primitives/transaction.h>
#include <script/standard.h>
#include <streams.h>
#include <timedata.h>
#include <uint256.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <validation.h>
#include <validationinterface.h>
#include <version.h>

#include <test/util/index.h>
#include <test/util/masternode.h>
#include <test/util/setup_common.h>

#include <boost/test/unit_test.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

using namespace std::chrono_literals;

namespace {
// TestChainSetup only accepts checkpointed chain lengths, so 107 blocks plus
// -dip3params=109:500 is the shortest chain a ProRegTx can be mined on. Same setup as
// TestChainDIP3Setup in evo_deterministicmns_tests.cpp.
constexpr int DIP3_ACTIVATION_HEIGHT{109};

void SignWithVotingKey(CGovernanceVote& vote, const CKey& key)
{
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(CMessageSigner::SignMessage(vote.GetSignatureString(), sig, key));
    vote.SetSignature(sig);
}

void SignWithOperatorKey(CGovernanceVote& vote, const CBLSSecretKey& key)
{
    // Vote signatures are always basic-scheme, regardless of the currently active BLS scheme:
    // CGovernanceVote::CheckSignature() deserializes and verifies with legacy=false.
    vote.SetSignature(
        key.Sign(vote.GetSignatureHash(), /*specificLegacyScheme=*/false).ToByteVector(/*specificLegacyScheme=*/false));
}

//! A trigger that is signed by the fixture masternode and passes IsValidLocally, but whose payload
//! is not a superblock, so SuperblockManager::AddTrigger rejects it after it was inserted.
CGovernanceObject MakeFailedTrigger(const COutPoint& mn_collateral, const CBLSSecretKey& operator_key,
                                    int64_t creation_time, int salt)
{
    const std::string data{strprintf(R"({"type":2,"salt":%d})", salt)};
    CGovernanceObject govobj{uint256{}, /*revision=*/1, creation_time, uint256{}, HexStr(data)};
    BOOST_REQUIRE(govobj.GetObjectType() == GovernanceObject::TRIGGER);
    govobj.SetMasternodeOutpoint(mn_collateral);
    govobj.SetSignature(operator_key.Sign(govobj.GetSignatureHash(), /*specificLegacyScheme=*/false)
                            .ToByteVector(/*specificLegacyScheme=*/false));
    return govobj;
}

// A chain with one registered masternode whose voting (ECDSA) and operator (BLS) keys are known
// to the test, so votes can be signed for real and CGovernanceVote::CheckSignature is actually
// reached. Without a populated masternode list every CGovernanceVote::IsValid() call would
// short-circuit at GetMNByCollateral and no signature would ever be verified.
struct GovernanceVoteSetup : public TestChainSetup {
    CKey mn_voting_key;
    CBLSSecretKey mn_operator_key;
    COutPoint mn_collateral;
    SimpleUTXOMap utxos;
    //! Fixed so a proposal can be rebuilt bit-for-bit (and keep its hash) once its fee tx is known.
    int64_t proposal_time{0};
    std::string proposal_payment_address;

    explicit GovernanceVoteSetup(const std::vector<const char*>& extra_args = {"-dip3params=109:500"}) :
        TestChainSetup(DIP3_ACTIVATION_HEIGHT - 2, CBaseChainParams::REGTEST, extra_args)
    {
        // A failed BOOST_REQUIRE below throws, and a throwing constructor means no destructor runs.
        // Tear the globals down by hand so one broken invariant here doesn't leave a live tx index
        // (and a dangling m_node reference in it) for every later test in the binary.
        try {
            SetUp();
        } catch (...) {
            TearDown();
            throw;
        }
    }

    ~GovernanceVoteSetup() { TearDown(); }

    void SetUp()
    {
        // CGovernanceObject::IsCollateralValid() reads the proposal fee tx out of the tx index;
        // without it no proposal can ever be accepted, orphan votes included.
        g_txindex = std::make_unique<TxIndex>(interfaces::MakeChain(m_node), /*n_cache_size=*/1 << 20,
                                              /*f_memory=*/true);
        BOOST_REQUIRE(g_txindex->Start());
        IndexWaitSynced(*g_txindex);

        utxos = BuildSimpleUtxoMap(m_coinbase_txns);

        // Activate DIP3, then register the masternode that votes in these tests.
        MineBlocks(1);
        auto protx = CreateProRegTx(*m_node.chainman, utxos, /*port=*/1, payout_script(), coinbaseKey, mn_voting_key,
                                    mn_operator_key);
        mn_collateral = COutPoint(protx.GetHash(), 0);
        MineBlock({protx});
        BOOST_REQUIRE(tip_mn_list().GetMNByCollateral(mn_collateral) != nullptr);

        BOOST_REQUIRE(m_node.mn_metaman->LoadCache(/*load_cache=*/false));
        BOOST_REQUIRE(m_node.netfulfilledman->LoadCache(/*load_cache=*/false));
        // Governance relay and CheckAndRemove() are no-ops until the node considers itself synced.
        // Two SwitchToNextAsset() calls get there from BLOCKCHAIN; the bound is just a loop guard.
        for (int i = 0; i < 5 && !m_node.mn_sync->IsSynced(); ++i) {
            m_node.mn_sync->SwitchToNextAsset();
        }
        BOOST_REQUIRE(m_node.mn_sync->IsSynced());

        m_node.govman = std::make_unique<CGovernanceManager>(*m_node.mn_metaman, *m_node.chainman,
                                                             *m_node.chain_helper->superblocks, *m_node.dmnman,
                                                             *m_node.mn_sync);
        BOOST_REQUIRE(m_node.govman->LoadCache(/*load_cache=*/false));

        proposal_time = TicksSinceEpoch<std::chrono::seconds>(GetAdjustedTime());
        CKey payment_key;
        payment_key.MakeNewKey(true);
        proposal_payment_address = EncodeDestination(PKHash(payment_key.GetPubKey()));
    }

    void TearDown()
    {
        // govman holds a reference into chain_helper, so it must go first (matches PrepareShutdown
        // ordering in init.cpp).
        m_node.govman.reset();
        if (g_txindex) {
            SyncWithValidationInterfaceQueue();
            g_txindex->Stop();
            g_txindex.reset();
        }
    }

    CScript coinbase_script() const { return GetScriptForRawPubKey(coinbaseKey.GetPubKey()); }

    //! Masternode payouts and the proposal fee change must go to a P2PKH script (bad-protx-payee
    //! rejects the raw-pubkey coinbase script, IsCollateralValid() rejects anything else).
    CScript payout_script() const { return GetScriptForDestination(PKHash(coinbaseKey.GetPubKey())); }

    CDeterministicMNList tip_mn_list() const { return m_node.dmnman->GetListAtChainTip(); }

    void MineBlock(const std::vector<CMutableTransaction>& txns)
    {
        const CBlock block = CreateAndProcessBlock(txns, coinbase_script());
        const CBlockIndex* tip{WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Tip())};
        BOOST_REQUIRE_EQUAL(tip->GetBlockHash(), block.GetHash());
        m_node.dmnman->UpdatedBlockTip(tip);
        SetMockTime(GetTime() + 1);
        IndexWaitSynced(*g_txindex);
    }

    void MineBlocks(int num_blocks)
    {
        for (int i = 0; i < num_blocks; ++i) {
            MineBlock({});
        }
    }

    //! The proposal both the orphan vote and the fee tx below commit to. The object hash
    //! deliberately excludes the collateral hash, so the same proposal can be built first with an
    //! empty collateral (to learn its hash) and again once the fee tx paying to that hash exists.
    CGovernanceObject MakeProposal(const uint256& collateral_hash) const
    {
        const std::string data{
            strprintf("{\"type\":1,\"name\":\"test-proposal\",\"start_epoch\":%d,\"end_epoch\":%d,\"payment_amount\":1.0,\"payment_address\":\"%s\",\"url\":\"https://dash.org\"}",
                      proposal_time, proposal_time + 100000, proposal_payment_address)};
        return CGovernanceObject{uint256{}, /*revision=*/1, proposal_time, collateral_hash, HexStr(data)};
    }

    //! Burns the proposal fee to an OP_RETURN committing to the object hash, the way
    //! `gobject prepare` does, and buries it under the confirmations the collateral check needs.
    uint256 ConfirmProposalCollateral(const uint256& govobj_hash)
    {
        CMutableTransaction tx;
        // IsCollateralValid() rejects the fee tx unless every output is P2PKH or unspendable, so
        // the change cannot go back to the burn script.
        const auto spent = FundTransaction(*m_node.chainman, tx, utxos,
                                           CScript() << OP_RETURN << ToByteVector(govobj_hash),
                                           GOVERNANCE_PROPOSAL_FEE_TX, /*script_change=*/payout_script());
        SignTransaction(tx, spent, coinbaseKey);

        MineBlock({tx});
        MineBlocks(GOVERNANCE_FEE_CONFIRMATIONS - 1);
        return tx.GetHash();
    }

    //! A vote's hash covers everything but its signature, so votes that should be distinguishable
    //! (e.g. a re-signed vote) need distinct timestamps.
    CGovernanceVote MakeVote(const uint256& parent_hash, vote_signal_enum_t signal, vote_outcome_enum_t outcome,
                             std::chrono::seconds time_offset = 0s) const
    {
        CGovernanceVote vote{mn_collateral, parent_hash, signal, outcome};
        vote.SetTime(GetAdjustedTime() + time_offset);
        return vote;
    }
};

struct TestGovernanceStore : GovernanceStore {
    using GovernanceStore::last_object_rec;

    size_t ObjectCount() const
    {
        LOCK(cs_store);
        return mapObjects.size();
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE(governance_vote_processing_tests, GovernanceVoteSetup)

struct GovernanceReorgSetup : GovernanceVoteSetup {
    GovernanceReorgSetup() :
        GovernanceVoteSetup({"-dip3params=109:109"})
    {
    }
};

BOOST_FIXTURE_TEST_CASE(votes_follow_masternode_identity_across_reorg, GovernanceReorgSetup)
{
    auto& chainman = *m_node.chainman;
    auto& govman = *m_node.govman;
    CKey owner_key, other_owner_key, voting_key;
    CBLSSecretKey operator_key, other_operator_key;
    voting_key.MakeNewKey(true);
    const auto registration = CreateProRegTx(chainman, utxos, 2, payout_script(), coinbaseKey, owner_key, operator_key);
    const auto other_registration = CreateProRegTx(chainman, utxos, 3, payout_script(), coinbaseKey, other_owner_key,
                                                   other_operator_key);
    MineBlock({registration});
    CBlockIndex* fork_block{WITH_LOCK(::cs_main, return chainman.ActiveChain().Tip())};
    const auto old_id = tip_mn_list().GetMN(registration.GetHash())->GetInternalId();

    CProUpRegTx update;
    update.nVersion = ProTxVersion::GetMax(!bls::bls_legacy_scheme, /*is_extended_addr=*/false);
    update.proTxHash = registration.GetHash();
    update.pubKeyOperator.Set(operator_key.GetPublicKey(), /*specificLegacyScheme=*/bls::bls_legacy_scheme);
    update.keyIDVoting = voting_key.GetPubKey().GetID();
    update.scriptPayout = payout_script();
    CMutableTransaction tx;
    tx.nVersion = 3;
    tx.nType = TRANSACTION_PROVIDER_UPDATE_REGISTRAR;
    const auto spent = FundTransaction(chainman, tx, utxos, payout_script(), COIN);
    update.inputsHash = CalcTxInputsHash(CTransaction(tx));
    BOOST_REQUIRE(CHashSigner::SignHash(::SerializeHash(update), owner_key, update.vchSig));
    SetTxPayload(tx, update);
    SignTransaction(tx, spent, coinbaseKey);
    MineBlock({tx});
    govman.UpdatedBlockTip(WITH_LOCK(::cs_main, return chainman.ActiveChain().Tip()));

    const auto proposal = MakeProposal(uint256::ONE);
    const auto parent_hash = proposal.GetHash();
    govman.AddGovernanceObjectForTesting(proposal);
    auto unchanged_vote = MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES);
    SignWithVotingKey(unchanged_vote, mn_voting_key);
    CGovernanceVote changed_vote{COutPoint{registration.GetHash(), 0}, parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES};
    SignWithVotingKey(changed_vote, voting_key);
    CGovernanceException exception;
    uint256 hash_to_request;
    BOOST_REQUIRE(govman.ProcessVote(unchanged_vote, exception, hash_to_request));
    BOOST_REQUIRE(govman.ProcessVote(changed_vote, exception, hash_to_request));
    BOOST_REQUIRE(govman.HaveVoteForHash(changed_vote.GetHash()));

    BlockValidationState state;
    BOOST_REQUIRE(chainman.ActiveChainstate().InvalidateBlock(state, fork_block));
    MineBlock({other_registration});
    MineBlock({registration});
    BOOST_REQUIRE(old_id != tip_mn_list().GetMN(registration.GetHash())->GetInternalId());
    govman.UpdatedBlockTip(WITH_LOCK(::cs_main, return chainman.ActiveChain().Tip()));

    BOOST_CHECK(!govman.HaveVoteForHash(changed_vote.GetHash()));
    BOOST_CHECK(govman.GetCurrentVotes(parent_hash, changed_vote.GetMasternodeOutpoint()).empty());
    BOOST_CHECK(govman.HaveVoteForHash(unchanged_vote.GetHash()));
    BOOST_CHECK_EQUAL(govman.GetCurrentVotes(parent_hash, mn_collateral).size(), 1U);
    const auto stored = govman.FindConstGovernanceObject(parent_hash);
    BOOST_REQUIRE(stored != nullptr);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);
}

// A vote that arrives before its parent object must be kept and replayed once the object shows up,
// otherwise every vote that races ahead of its proposal is lost for good.
BOOST_AUTO_TEST_CASE(orphan_vote_is_cached_and_applied_when_parent_arrives)
{
    auto& govman = *m_node.govman;

    // Build the proposal but keep it out of the manager: the vote arrives first.
    const uint256 parent_hash{MakeProposal(uint256{}).GetHash()};
    BOOST_REQUIRE(!govman.HaveObjectForHash(parent_hash));

    CGovernanceVote vote{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES)};
    SignWithVotingKey(vote, mn_voting_key);
    // Guard: the orphan gate rejects a vote it cannot verify against the masternode list, so if
    // the masternode or its signature were not recognized every check below would fail at once.
    // Requiring validity up front turns that diffuse failure into one pointed at the setup.
    BOOST_REQUIRE(vote.IsValid(tip_mn_list(), /*useVotingKey=*/true));

    CGovernanceException exception;
    uint256 hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(vote, exception, hash_to_request));
    BOOST_CHECK_EQUAL(exception.GetType(), GOVERNANCE_EXCEPTION_WARNING);
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 0);
    // The caller uses this to ask the sending peer for the missing object.
    BOOST_CHECK_EQUAL(hash_to_request, parent_hash);
    BOOST_CHECK(govman.GetOrphanVoteObjectHashes() == std::vector<uint256>{parent_hash});

    // Every orphan vote for the object is kept, not only the first one.
    CGovernanceVote second_vote{MakeVote(parent_hash, VOTE_SIGNAL_VALID, VOTE_OUTCOME_YES)};
    SignWithOperatorKey(second_vote, mn_operator_key);
    CGovernanceException second_exception;
    uint256 second_hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(second_vote, second_exception, second_hash_to_request));
    BOOST_CHECK_EQUAL(second_hash_to_request, parent_hash);

    const uint256 collateral_hash{ConfirmProposalCollateral(parent_hash)};
    CGovernanceObject proposal{MakeProposal(collateral_hash)};
    BOOST_REQUIRE_EQUAL(proposal.GetHash(), parent_hash);
    govman.AddGovernanceObject(proposal, /*peer_str=*/"");
    BOOST_REQUIRE(govman.HaveObjectForHash(parent_hash));

    // The orphan vote is now applied to the object it was waiting for and is no longer pending.
    auto stored = govman.FindConstGovernanceObject(parent_hash);
    BOOST_REQUIRE(stored != nullptr);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);
    BOOST_CHECK_EQUAL(govman.GetCurrentVotes(parent_hash, mn_collateral).size(), 2U);
    BOOST_CHECK(govman.GetOrphanVoteObjectHashes().empty());
    BOOST_CHECK(govman.HaveVoteForHash(vote.GetHash()));
    BOOST_CHECK(govman.HaveVoteForHash(second_vote.GetHash()));
    CDataStream serialized_vote{SER_NETWORK, PROTOCOL_VERSION};
    BOOST_CHECK(govman.SerializeVoteForHash(vote.GetHash(), serialized_vote));
    if (!serialized_vote.empty()) {
        CGovernanceVote served_vote;
        serialized_vote >> served_vote;
        BOOST_CHECK_EQUAL(served_vote.GetHash(), vote.GetHash());
        BOOST_CHECK(served_vote.IsValid(tip_mn_list(), /*useVotingKey=*/true));
        BOOST_CHECK(serialized_vote.empty());
    }

    // A peer re-sending the same vote must not be punished for it.
    CGovernanceException replay_exception;
    uint256 replay_hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(vote, replay_exception, replay_hash_to_request));
    BOOST_CHECK_EQUAL(replay_exception.GetNodePenalty(), 0);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);
}

// Orphan votes are applied with rate checks off, so a masternode's older votes for the object are dropped
// rather than applied and relayed one after another.
BOOST_AUTO_TEST_CASE(only_newest_orphan_vote_of_a_masternode_is_relayed)
{
    auto& govman = *m_node.govman;
    const uint256 parent_hash{MakeProposal(uint256{}).GetHash()};

    std::vector<CGovernanceVote> votes;
    for (int i = 0; i < 3; ++i) {
        CGovernanceVote vote{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, i % 2 ? VOTE_OUTCOME_NO : VOTE_OUTCOME_YES,
                                      std::chrono::seconds{i})};
        SignWithVotingKey(vote, mn_voting_key);
        CGovernanceException exception;
        uint256 hash_to_request;
        BOOST_CHECK(!govman.ProcessVote(vote, exception, hash_to_request));
        votes.push_back(vote);
    }

    const uint256 collateral_hash{ConfirmProposalCollateral(parent_hash)};
    CGovernanceObject proposal{MakeProposal(collateral_hash)};
    BOOST_REQUIRE_EQUAL(proposal.GetHash(), parent_hash);
    govman.FetchRelayInventory();
    govman.AddGovernanceObject(proposal, /*peer_str=*/"");

    std::vector<uint256> relayed_votes;
    for (const auto& inv : govman.FetchRelayInventory()) {
        if (inv.type == MSG_GOVERNANCE_OBJECT_VOTE) relayed_votes.push_back(inv.hash);
    }
    BOOST_CHECK(relayed_votes == std::vector<uint256>{votes.back().GetHash()});
    BOOST_CHECK(govman.HaveVoteForHash(votes.back().GetHash()));
    BOOST_CHECK(!govman.HaveVoteForHash(votes.front().GetHash()));
}

// Votes are only counted if they carry a signature from a registered masternode.
BOOST_AUTO_TEST_CASE(unsigned_and_unknown_masternode_votes_are_rejected)
{
    auto& govman = *m_node.govman;

    const CGovernanceObject proposal{MakeProposal(uint256::ONE)};
    const uint256 parent_hash{proposal.GetHash()};
    govman.AddGovernanceObjectForTesting(proposal);
    BOOST_REQUIRE(govman.HaveObjectForHash(parent_hash));

    // Forged signature: right masternode, wrong key.
    CKey attacker_key;
    attacker_key.MakeNewKey(true);
    CGovernanceVote forged{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES)};
    SignWithVotingKey(forged, attacker_key);

    CGovernanceException exception;
    uint256 hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(forged, exception, hash_to_request));
    BOOST_CHECK_EQUAL(exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 20);
    BOOST_CHECK(!govman.HaveVoteForHash(forged.GetHash()));

    // Re-sending the same invalid vote is still rejected and punished.
    CGovernanceException repeat_exception;
    BOOST_CHECK(!govman.ProcessVote(forged, repeat_exception, hash_to_request));
    BOOST_CHECK_EQUAL(repeat_exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(repeat_exception.GetNodePenalty(), 20);

    // Forged operator signature: right masternode, wrong BLS key. A non-funding signal, so the
    // operator-key (BLS) verification path is the one that must reject it.
    CBLSSecretKey attacker_operator_key;
    attacker_operator_key.MakeNewKey();
    CGovernanceVote forged_bls{MakeVote(parent_hash, VOTE_SIGNAL_VALID, VOTE_OUTCOME_YES)};
    SignWithOperatorKey(forged_bls, attacker_operator_key);

    CGovernanceException forged_bls_exception;
    BOOST_CHECK(!govman.ProcessVote(forged_bls, forged_bls_exception, hash_to_request));
    BOOST_CHECK_EQUAL(forged_bls_exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(forged_bls_exception.GetNodePenalty(), 20);
    BOOST_CHECK(!govman.HaveVoteForHash(forged_bls.GetHash()));

    // Correctly signed, but the outpoint belongs to no masternode.
    CKey stranger_key;
    stranger_key.MakeNewKey(true);
    CGovernanceVote stranger{COutPoint{uint256S("42"), 0}, parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES};
    stranger.SetTime(GetAdjustedTime());
    SignWithVotingKey(stranger, stranger_key);

    CGovernanceException stranger_exception;
    BOOST_CHECK(!govman.ProcessVote(stranger, stranger_exception, hash_to_request));
    BOOST_CHECK_EQUAL(stranger_exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(stranger_exception.GetNodePenalty(), 20);

    // A vote dated too far in the future is rejected even with a valid signature.
    CGovernanceVote from_the_future{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES, 2h)};
    SignWithVotingKey(from_the_future, mn_voting_key);

    CGovernanceException future_exception;
    BOOST_CHECK(!govman.ProcessVote(from_the_future, future_exception, hash_to_request));
    BOOST_CHECK_EQUAL(future_exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(future_exception.GetNodePenalty(), 20);

    auto stored = govman.FindConstGovernanceObject(parent_hash);
    BOOST_REQUIRE(stored != nullptr);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 0);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_VALID), 0);
}

BOOST_AUTO_TEST_CASE(netinfo_entries_cannot_vote_as_collateral)
{
    // A Tor or I2P entry serializes to the same 36 bytes as a collateral outpoint, so each one
    // used to answer GetMNByCollateral() for a made-up outpoint and cast one more vote.
    CKey voting_key;
    voting_key.MakeNewKey(true);
    CBLSSecretKey operator_key;
    operator_key.MakeNewKey();

    auto state = std::make_shared<CDeterministicMNState>();
    state->nVersion = ProTxVersion::ExtAddr;
    state->netInfo = NetInfoInterface::MakeNetInfo(state->nVersion);
    for (const auto& entry : {"1.1.1.1:9999", "pg6mmjiyjmcrsslvykfwnntlaru7p5svn6y2ymmju6nubxndf4pscryd.onion:9999",
                              "udhdrtrcetjm5sxzskjyr5ztpeszydbh4dpl3pl4utgqqw2v4jna.b32.i2p:0"}) {
        BOOST_REQUIRE_EQUAL(state->netInfo->AddEntry(NetInfoPurpose::CORE_P2P, entry), NetInfoStatus::Success);
    }
    state->keyIDOwner = voting_key.GetPubKey().GetID();
    state->keyIDVoting = voting_key.GetPubKey().GetID();
    state->pubKeyOperator.Set(operator_key.GetPublicKey(), /*specificLegacyScheme=*/false);

    auto dmn = std::make_shared<CDeterministicMN>(/*_internalId=*/0, MnType::Regular);
    dmn->proTxHash = uint256S("aa");
    dmn->collateralOutpoint = COutPoint{uint256S("bb"), 0};
    dmn->pdmnState = state;
    CDeterministicMNList mn_list{uint256::ONE, /*_height=*/1, /*_totalRegisteredCount=*/1};
    mn_list.AddMN(dmn);

    std::vector<COutPoint> aliases;
    for (const auto& entry : state->netInfo->GetEntries()) {
        const auto service{entry.GetAddrPort()};
        if (!service || service->IsAddrV1Compatible()) continue;
        CDataStream ss{SER_NETWORK, PROTOCOL_VERSION | ADDRV2_FORMAT};
        ss << *service;
        BOOST_REQUIRE_EQUAL(ss.size(), 36U);
        COutPoint alias;
        ss >> alias;
        BOOST_REQUIRE(alias != dmn->collateralOutpoint);
        BOOST_REQUIRE(mn_list.GetMNReplacedByCollateral(alias) == dmn);
        aliases.push_back(alias);
    }
    BOOST_REQUIRE_EQUAL(aliases.size(), 2U);

    CGovernanceObject proposal{MakeProposal(uint256::ONE)};
    CGovernanceException exception;
    auto vote_from = [&](const COutPoint& outpoint) {
        CGovernanceVote vote{outpoint, proposal.GetHash(), VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES};
        vote.SetTime(GetAdjustedTime());
        SignWithVotingKey(vote, voting_key);
        return proposal.ProcessVote(*m_node.mn_metaman, /*fRateChecksEnabled=*/false, mn_list, vote, exception);
    };

    BOOST_CHECK(vote_from(dmn->collateralOutpoint));
    for (const auto& alias : aliases) {
        // Nodes before v24.0.6 accept and relay these votes, so the relayer is not penalized.
        BOOST_CHECK(mn_list.IsCollateralAlias(alias));
        BOOST_CHECK(!vote_from(alias));
        BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 0);
    }
    const COutPoint unknown{uint256S("cc"), 0};
    BOOST_CHECK(!mn_list.IsCollateralAlias(unknown));
    BOOST_CHECK(!mn_list.IsCollateralAlias(dmn->collateralOutpoint));
    BOOST_CHECK(!vote_from(unknown));
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 20);
    BOOST_CHECK_EQUAL(proposal.GetAbsoluteYesCount(mn_list, VOTE_SIGNAL_FUNDING), 1);
}

BOOST_AUTO_TEST_CASE(invalid_signature_does_not_suppress_valid_vote)
{
    auto& govman = *m_node.govman;
    const CGovernanceObject proposal{MakeProposal(uint256::ONE)};
    const uint256 parent_hash{proposal.GetHash()};
    govman.AddGovernanceObjectForTesting(proposal);
    auto stored = govman.FindConstGovernanceObject(parent_hash);
    BOOST_REQUIRE(stored != nullptr);

    CKey attacker_key;
    attacker_key.MakeNewKey(true);
    CGovernanceVote forged{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES)};
    SignWithVotingKey(forged, attacker_key);

    CGovernanceException exception;
    uint256 hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(forged, exception, hash_to_request));
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 20);
    vote_rec_t vote_record;
    BOOST_CHECK(!stored->GetCurrentMNVotes(mn_collateral, vote_record));

    CGovernanceVote legitimate{forged};
    SignWithVotingKey(legitimate, mn_voting_key);
    BOOST_CHECK_EQUAL(forged.GetHash(), legitimate.GetHash());
    BOOST_CHECK(govman.ProcessVote(legitimate, exception, hash_to_request));
    BOOST_CHECK(govman.HaveVoteForHash(legitimate.GetHash()));
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);

    CBLSSecretKey attacker_operator_key;
    attacker_operator_key.MakeNewKey();
    CGovernanceVote forged_bls{MakeVote(parent_hash, VOTE_SIGNAL_VALID, VOTE_OUTCOME_YES)};
    SignWithOperatorKey(forged_bls, attacker_operator_key);
    BOOST_CHECK(!govman.ProcessVote(forged_bls, exception, hash_to_request));
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 20);
    BOOST_REQUIRE(stored->GetCurrentMNVotes(mn_collateral, vote_record));
    BOOST_CHECK(!vote_record.mapInstances.contains(VOTE_SIGNAL_VALID));

    CGovernanceVote legitimate_bls{forged_bls};
    SignWithOperatorKey(legitimate_bls, mn_operator_key);
    BOOST_CHECK_EQUAL(forged_bls.GetHash(), legitimate_bls.GetHash());
    BOOST_CHECK(govman.ProcessVote(legitimate_bls, exception, hash_to_request));
    BOOST_CHECK(govman.HaveVoteForHash(legitimate_bls.GetHash()));
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_VALID), 1);
}

// Funding a proposal is the one decision reserved for the voting key; every other signal may be
// signed by the operator (BLS) key. Mixing the two up must not be accepted either way around.
//
// Rate checks are live on this path (unlike the orphan replay above, which disables them), so each
// vote below has to be the first *accepted* one for its (masternode, signal) pair: a rejected vote
// leaves no vote instance behind, but a second accepted vote for the same signal would be turned
// away by the 1h GOVERNANCE_UPDATE_MIN limit instead of the rule under test.
BOOST_AUTO_TEST_CASE(proposal_funding_votes_require_the_voting_key)
{
    auto& govman = *m_node.govman;

    const CGovernanceObject proposal{MakeProposal(uint256::ONE)};
    const uint256 parent_hash{proposal.GetHash()};
    govman.AddGovernanceObjectForTesting(proposal);
    auto stored = govman.FindConstGovernanceObject(parent_hash);
    BOOST_REQUIRE(stored != nullptr);

    // Operator key on a funding vote: valid BLS signature, wrong key for this signal.
    CGovernanceVote funding_by_operator{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES)};
    SignWithOperatorKey(funding_by_operator, mn_operator_key);
    BOOST_REQUIRE(funding_by_operator.IsValid(tip_mn_list(), /*useVotingKey=*/false));

    CGovernanceException exception;
    uint256 hash_to_request;
    BOOST_CHECK(!govman.ProcessVote(funding_by_operator, exception, hash_to_request));
    BOOST_CHECK_EQUAL(exception.GetType(), GOVERNANCE_EXCEPTION_PERMANENT_ERROR);
    BOOST_CHECK_EQUAL(exception.GetNodePenalty(), 20);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 0);

    // Voting key on a funding vote: accepted and counted. Dated a second later so it is a vote in
    // its own right rather than the rejected one above with a different signature glued on.
    CGovernanceVote funding_by_voting_key{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES, 1s)};
    SignWithVotingKey(funding_by_voting_key, mn_voting_key);

    CGovernanceException funding_exception;
    BOOST_CHECK(govman.ProcessVote(funding_by_voting_key, funding_exception, hash_to_request));
    BOOST_CHECK(govman.HaveVoteForHash(funding_by_voting_key.GetHash()));
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);

    // Operator key on a non-funding signal: accepted and counted.
    CGovernanceVote valid_by_operator{MakeVote(parent_hash, VOTE_SIGNAL_VALID, VOTE_OUTCOME_YES)};
    SignWithOperatorKey(valid_by_operator, mn_operator_key);

    CGovernanceException valid_exception;
    BOOST_CHECK(govman.ProcessVote(valid_by_operator, valid_exception, hash_to_request));
    BOOST_CHECK(govman.HaveVoteForHash(valid_by_operator.GetHash()));
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_VALID), 1);

    // A known good vote received twice is dropped quietly, not punished.
    CGovernanceException duplicate_exception;
    BOOST_CHECK(!govman.ProcessVote(funding_by_voting_key, duplicate_exception, hash_to_request));
    BOOST_CHECK_EQUAL(duplicate_exception.GetNodePenalty(), 0);
    BOOST_CHECK_EQUAL(stored->GetAbsoluteYesCount(tip_mn_list(), VOTE_SIGNAL_FUNDING), 1);
}

BOOST_AUTO_TEST_CASE(legacy_governance_cache_is_discarded)
{
    const uint256 parent_hash{MakeProposal(uint256::ONE).GetHash()};
    CKey attacker_key;
    attacker_key.MakeNewKey(true);

    CGovernanceVote forged{MakeVote(parent_hash, VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES)};
    SignWithVotingKey(forged, attacker_key);

    CacheMap<uint256, CGovernanceVote> legacy_invalid_votes{3};
    legacy_invalid_votes.Insert(forged.GetHash(), forged);
    const auto proposal = std::make_shared<CGovernanceObject>(MakeProposal(uint256::ONE));
    const std::map<uint256, std::shared_ptr<CGovernanceObject>> objects{{proposal->GetHash(), proposal}};

    // A version 16 cache, including its invalid-vote field, is dropped as a whole.
    CDataStream legacy{SER_DISK, CLIENT_VERSION};
    legacy << std::string{"CGovernanceManager-Version-16"}
           << std::map<uint256, int64_t>{}
           << legacy_invalid_votes
           << CacheMultiMap<uint256, governance::OrphanVote>{3}
           << objects
           << std::map<COutPoint, TestGovernanceStore::last_object_rec>{}
           << CDeterministicMNList{};

    TestGovernanceStore legacy_store;
    legacy_store.Unserialize(legacy);
    BOOST_CHECK_EQUAL(legacy_store.ObjectCount(), 0U);

    // The current format has no invalid-vote field and round-trips.
    CDataStream current{SER_DISK, CLIENT_VERSION};
    current << std::string{"CGovernanceManager-Version-17"}
            << std::map<uint256, int64_t>{}
            << CacheMultiMap<uint256, governance::OrphanVote>{3}
            << objects
            << std::map<COutPoint, TestGovernanceStore::last_object_rec>{}
            << CDeterministicMNList{};

    TestGovernanceStore store;
    store.Unserialize(current);
    BOOST_CHECK_EQUAL(store.ObjectCount(), 1U);

    CDataStream saved{SER_DISK, CLIENT_VERSION};
    store.Serialize(saved);
    TestGovernanceStore reloaded;
    reloaded.Unserialize(saved);
    BOOST_CHECK_EQUAL(reloaded.ObjectCount(), 1U);
    BOOST_CHECK(saved.empty());
}

//! Puts the first superblock within two cycles of the tip, so a trigger for it is live.
struct GovernanceTriggerSetup : GovernanceVoteSetup {
    static constexpr int SUPERBLOCK_HEIGHT{120};

    GovernanceTriggerSetup() :
        GovernanceVoteSetup({"-dip3params=109:500", "-budgetparams=240:1000:120"})
    {
        m_node.govman->UpdatedBlockTip(WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Tip()));
    }

    //! Different amounts give different payment lists from the same masternode at the same time.
    CGovernanceObject MakeTrigger(int64_t creation_time, CAmount amount, int superblock_height = SUPERBLOCK_HEIGHT) const
    {
        const CGovernancePayment payment{DecodeDestination(proposal_payment_address), amount, uint256::ONE};
        BOOST_REQUIRE(payment.IsValid());
        const CSuperblock sb{superblock_height, {payment}};
        CGovernanceObject govobj{uint256{}, /*revision=*/1, creation_time, uint256{}, sb.GetHexStrData()};
        BOOST_REQUIRE(govobj.GetObjectType() == GovernanceObject::TRIGGER);
        govobj.SetMasternodeOutpoint(mn_collateral);
        govobj.SetSignature(mn_operator_key.Sign(govobj.GetSignatureHash(), /*specificLegacyScheme=*/false)
                                .ToByteVector(/*specificLegacyScheme=*/false));
        return govobj;
    }

    bool ProcessObject(CGovernanceObject& govobj)
    {
        return WITH_LOCK(::cs_main,
                         return m_node.govman->ProcessObject(/*peer_str=*/"test-peer", govobj.GetHash(), govobj));
    }
};

// A trigger that cannot be kept is turned away before its signature is checked or it is stored, so a
// masternode key cannot make a node verify or store such triggers, and it does not use up the
// masternode's trigger allowance. Such triggers are never relayed, so counting them would let a
// masternode use up its allowance on chosen nodes alone and decide which nodes can accept its live
// trigger. Data that cannot be read as a trigger is misbehaviour. A trigger that is not live can come
// from an honest peer whose tip differs from ours, and nodes before v24.0.6 keep and relay triggers
// for heights that cannot hold a superblock.
BOOST_FIXTURE_TEST_CASE(rejected_triggers_are_not_verified_stored_or_counted, GovernanceTriggerSetup)
{
    const int64_t now{GetTime()};
    const int too_far_ahead_height{SUPERBLOCK_HEIGHT + 2 * Params().GetConsensus().nSuperblockCycle};
    for (int i = 0; i < 2 * RATE_BUFFER_SIZE; ++i) {
        for (const bool signed_trigger : {true, false}) {
            CGovernanceObject malformed{MakeFailedTrigger(mn_collateral, mn_operator_key, now + i, /*salt=*/i)};
            CGovernanceObject too_far_ahead{MakeTrigger(now + i, COIN, too_far_ahead_height)};
            CGovernanceObject not_a_superblock_height{MakeTrigger(now + i, COIN, SUPERBLOCK_HEIGHT + 1)};
            if (!signed_trigger) {
                malformed.SetSignature({});
                too_far_ahead.SetSignature({});
                not_a_superblock_height.SetSignature({});
            }
            BOOST_CHECK(!ProcessObject(malformed));
            BOOST_CHECK(!m_node.govman->HaveObjectForHash(malformed.GetHash()));
            for (auto* not_live : {&too_far_ahead, &not_a_superblock_height}) {
                BOOST_CHECK(ProcessObject(*not_live));
                BOOST_CHECK(!m_node.govman->HaveObjectForHash(not_live->GetHash()));
            }
        }
    }

    CGovernanceObject live{MakeTrigger(now, COIN)};
    BOOST_CHECK(ProcessObject(live));
    BOOST_CHECK(m_node.govman->HaveSyncableObjectForHash(live.GetHash()));
}

// Which of a masternode's live triggers pass its rate limit depends on the order a node received
// them in, so a node can refuse the trigger the rest of the network funds. Once masternodes with the
// weight a proposal needs to be funded have voted YES-FUNDING on it, the trigger is accepted anyway.
BOOST_FIXTURE_TEST_CASE(funding_votes_override_the_masternode_rate_limit, GovernanceTriggerSetup)
{
    auto& govman = *m_node.govman;
    const int64_t now{GetTime()};
    for (int i = 0; i < RATE_BUFFER_SIZE - 1; ++i) {
        CGovernanceObject decoy{MakeTrigger(now, 2 * COIN + i)};
        BOOST_CHECK(ProcessObject(decoy));
        BOOST_REQUIRE(govman.HaveSyncableObjectForHash(decoy.GetHash()));
    }

    struct Case {
        vote_signal_enum_t signal{VOTE_SIGNAL_NONE};
        vote_outcome_enum_t outcome{VOTE_OUTCOME_NONE};
        bool operator_key{false};
        std::chrono::seconds time_offset{0};
        bool accepted{false};
    };
    // Only a YES-FUNDING vote signed with the operator key, the key trigger votes are checked
    // against, counts. The fixture has one masternode, so its weight alone reaches the threshold.
    // The votes lift only the rate limit, not the bounds on the trigger's creation time (at most 1h ahead).
    const std::vector<Case> cases{
        {VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_NO, /*operator_key=*/true, /*time_offset=*/0s, /*accepted=*/false},
        {VOTE_SIGNAL_VALID, VOTE_OUTCOME_YES, /*operator_key=*/true, /*time_offset=*/0s, /*accepted=*/false},
        {VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES, /*operator_key=*/false, /*time_offset=*/0s, /*accepted=*/false},
        {VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES, /*operator_key=*/true, /*time_offset=*/2h, /*accepted=*/false},
        {VOTE_SIGNAL_FUNDING, VOTE_OUTCOME_YES, /*operator_key=*/true, /*time_offset=*/0s, /*accepted=*/true},
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        const auto& c{cases[i]};
        CGovernanceObject trigger{MakeTrigger(now + count_seconds(c.time_offset), COIN + i)};
        const uint256 hash{trigger.GetHash()};
        BOOST_CHECK(ProcessObject(trigger));
        BOOST_REQUIRE(!govman.HaveObjectForHash(hash));

        CGovernanceVote vote{MakeVote(hash, c.signal, c.outcome)};
        if (c.operator_key) {
            SignWithOperatorKey(vote, mn_operator_key);
        } else {
            SignWithVotingKey(vote, mn_voting_key);
        }
        CGovernanceException exception;
        uint256 hash_to_request;
        BOOST_CHECK(!govman.ProcessVote(vote, exception, hash_to_request));
        BOOST_REQUIRE_EQUAL(hash_to_request, hash);

        BOOST_CHECK(ProcessObject(trigger));
        BOOST_CHECK_EQUAL(govman.HaveSyncableObjectForHash(hash), c.accepted);
        BOOST_CHECK_EQUAL(govman.HaveVoteForHash(vote.GetHash()), c.accepted);
    }
}

// Scheduling the deferred re-announcement of a trigger created close to the future-deviation limit
// must wait for AddTrigger: a trigger that AddTrigger rejected would otherwise be announced, and
// served on GETDATA, once it aged past RELIABLE_PROPAGATION_TIME. ProcessObject turns such a trigger
// away before this point, so add it the way a locally created object is added.
BOOST_AUTO_TEST_CASE(failed_trigger_is_not_scheduled_for_deferred_relay)
{
    const int64_t now{GetTime()};
    // Inside (now + MAX_TIME_FUTURE_DEVIATION - RELIABLE_PROPAGATION_TIME, now + MAX_TIME_FUTURE_DEVIATION],
    // i.e. 1h - 60s < offset <= 1h: accepted by MasternodeRateCheck, too new to propagate reliably.
    CGovernanceObject govobj{MakeFailedTrigger(mn_collateral, mn_operator_key, now + 3550, /*salt=*/0)};
    const uint256 hash{govobj.GetHash()};
    m_node.govman->AddGovernanceObject(govobj, /*peer_str=*/"test-peer");
    BOOST_REQUIRE(m_node.govman->HaveObjectForHash(hash));
    BOOST_CHECK(!m_node.govman->HaveSyncableObjectForHash(hash));
    BOOST_CHECK(m_node.govman->FetchRelayInventory().empty());

    // Age it past RELIABLE_PROPAGATION_TIME and run the deferred-relay pass.
    SetMockTime(std::chrono::seconds{now + 120});
    m_node.govman->UpdatedBlockTip(WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Tip()));
    BOOST_CHECK(m_node.govman->FetchRelayInventory().empty());
}

BOOST_AUTO_TEST_SUITE_END()
