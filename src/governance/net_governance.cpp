// Copyright (c) 2024-2025 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <governance/net_governance.h>

#include <chainparams.h>
#include <common/bloom.h>
#include <evo/deterministicmns.h>
#include <governance/governance.h>
#include <governance/object.h>
#include <logging.h>
#include <masternode/sync.h>
#include <net.h>
#include <netfulfilledman.h>
#include <netmessagemaker.h>
#include <scheduler.h>
#include <streams.h>
#include <version.h>

#include <vector>

class CConnman;

namespace {
bool IsEmptyBloomFilter(const CBloomFilter& filter)
{
    // CBloomFilter does not expose its backing bytes. Governance uses an empty
    // filter as an object-fetch signal, so inspect the serialized vector field.
    CDataStream serialized_filter{SER_NETWORK, PROTOCOL_VERSION};
    serialized_filter << filter;

    std::vector<unsigned char> filter_data;
    serialized_filter >> filter_data;
    return filter_data.empty();
}
} // namespace

void NetGovernance::Schedule(CScheduler& scheduler)
{
    // Code below is meant to be running only if governance validation is enabled
    //
    if (!m_gov_manager.IsValid()) return;
    scheduler.scheduleEvery(
        [this]() -> void {
            if (!m_node_sync.IsSynced()) return;

            // Request governance objects for orphan votes
            auto vecOrphanHashes = m_gov_manager.GetOrphanVoteObjectHashes();
            if (!vecOrphanHashes.empty()) {
                LogPrint(BCLog::GOBJECT, "NetGovernance::Schedule -- requesting %d orphan objects\n",
                         vecOrphanHashes.size());
                const CConnman::NodesSnapshot snap{m_connman, CConnman::FullyConnectedOnly};
                for (const uint256& nHash : vecOrphanHashes) {
                    for (CNode* pnode : snap.Nodes()) {
                        if (!pnode->CanRelay()) continue;
                        CNetMsgMaker msgMaker(pnode->GetCommonVersion());
                        CBloomFilter filter; // Empty filter - we want the object, not votes
                        m_connman.PushMessage(pnode, msgMaker.Make(NetMsgType::MNGOVERNANCESYNC, nHash, filter));
                    }
                }
            }

            // CHECK AND REMOVE - REPROCESS GOVERNANCE OBJECTS
            m_gov_manager.CheckAndRemove();
        },
        std::chrono::minutes{5});

    scheduler.scheduleEvery(
        [this]() -> void {
            auto relay_invs = m_gov_manager.FetchRelayInventory();
            for (const auto& inv : relay_invs) {
                m_peer_manager->PeerRelayInv(inv);
            }
        },
        // Tests need tighter timings to avoid timeouts, use more relaxed pacing otherwise
        Params().IsMockableChain() ? std::chrono::seconds{1} : std::chrono::seconds{5});
}

void NetGovernance::ProcessMessage(CNode& peer, const std::string& msg_type, CDataStream& vRecv)
{
    if (!m_gov_manager.IsValid()) return;
    if (!m_node_sync.IsBlockchainSynced()) return;

    // ANOTHER USER IS ASKING US TO HELP THEM SYNC GOVERNANCE OBJECT DATA
    if (msg_type == NetMsgType::MNGOVERNANCESYNC) {
        // Ignore such requests until we are fully synced.
        // We could start processing this after masternode list is synced
        // but this is a heavy one so it's better to finish sync first.
        if (!m_node_sync.IsSynced()) return;

        uint256 nProp;
        vRecv >> nProp;

        CBloomFilter filter;
        try {
            vRecv >> filter;
        } catch (const std::ios_base::failure& e) {
            // An oversized filter now throws pre-allocation; punish here instead of the outer catch.
            m_peer_manager->PeerMisbehaving(peer.GetId(), 100, strprintf("misformatted govsync bloom filter. peer=%d error=%s", peer.GetId(), e.what()));
            return;
        }

        // The per-object vote-sync path tests this peer-supplied filter against every
        // cached vote (CBloomFilter::contains() loops nHashFuncs times). An unbounded
        // nHashFuncs would force billions of MurmurHash3 evaluations per vote while the
        // message-processing mutex is held. Enforce the same bound filterload uses.
        if (!filter.IsWithinSizeConstraints()) {
            m_peer_manager->PeerMisbehaving(peer.GetId(), 100);
            return;
        }

        LogPrint(BCLog::GOBJECT, "MNGOVERNANCESYNC -- syncing governance objects to our peer %s\n", peer.GetLogString());
        const bool full_sync{nProp == uint256()};
        const bool object_fetch{!full_sync && IsEmptyBloomFilter(filter)};
        // Nonzero govsync with an empty filter is used to retry missing-object
        // fetches for orphan votes. Only full sync and actual known-object vote
        // sync are fulfilled-request limited.
        const bool track_request{full_sync || (!object_fetch && m_gov_manager.HaveSyncableObjectForHash(nProp))};
        const std::string fulfilled_request{full_sync ?
                                                NetMsgType::MNGOVERNANCESYNC :
                                                strprintf("%s-votes-%s", NetMsgType::MNGOVERNANCESYNC,
                                                          nProp.ToString())};
        assert(m_netfulfilledman.IsValid());
        if (track_request && m_netfulfilledman.HasFulfilledRequest(peer.addr, fulfilled_request)) {
            // Asking for the same governance data multiple times in a short period of time is no good
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCESYNC -- peer already asked me for %s\n",
                     full_sync ? "the list" : strprintf("votes for %s", nProp.ToString()));
            m_peer_manager->PeerMisbehaving(peer.GetId(), 20);
            return;
        }
        if (track_request) {
            m_netfulfilledman.AddFulfilledRequest(peer.addr, fulfilled_request);
        }

        if (object_fetch) {
            if (m_gov_manager.HaveObjectForFetch(nProp)) {
                CNetMsgMaker msgMaker(peer.GetCommonVersion());
                m_connman.PushMessage(&peer, msgMaker.Make(NetMsgType::INV,
                                                           std::vector<CInv>{CInv{MSG_GOVERNANCE_OBJECT, nProp}}));
            }
            return;
        }

        if (full_sync) {
            // Full sync of all governance objects
            auto invs = m_gov_manager.GetSyncableObjectInvs();
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCESYNC -- syncing %d objects to peer=%d\n", invs.size(), peer.GetId());

            CNetMsgMaker msgMaker(peer.GetCommonVersion());
            m_connman.PushMessage(&peer, msgMaker.Make(NetMsgType::SYNCSTATUSCOUNT, MASTERNODE_SYNC_GOVOBJ,
                                                       static_cast<int>(invs.size())));
            for (const auto& inv : invs) {
                m_peer_manager->PeerPushInventory(peer.GetId(), inv);
            }
        } else {
            // Sync votes for a specific governance object
            auto invs = m_gov_manager.GetSyncableVoteInvs(nProp, filter);
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCESYNC -- syncing %d votes for %s to peer=%d\n", invs.size(),
                     nProp.ToString(), peer.GetId());

            CNetMsgMaker msgMaker(peer.GetCommonVersion());
            m_connman.PushMessage(&peer, msgMaker.Make(NetMsgType::SYNCSTATUSCOUNT, MASTERNODE_SYNC_GOVOBJ_VOTE,
                                                       static_cast<int>(invs.size())));
            for (const auto& inv : invs) {
                m_peer_manager->PeerPushInventory(peer.GetId(), inv);
            }
        }
    }
    // A NEW GOVERNANCE OBJECT HAS ARRIVED
    else if (msg_type == NetMsgType::MNGOVERNANCEOBJECT) {
        // MAKE SURE WE HAVE A VALID REFERENCE TO THE TIP BEFORE CONTINUING
        CGovernanceObject govobj;
        vRecv >> govobj;

        uint256 nHash = govobj.GetHash();

        std::string strHash = nHash.ToString();

        LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECT -- Received object: %s\n", strHash);

        // Only accept an object if this peer announced it or we requested it from this peer. The
        // net-layer per-peer request tracker is the authorization source (already bounded), so no
        // separate governance-side request cache is needed. Consume only after the sync gate, so a
        // message dropped while not synced does not burn the authorization for a later retransmit.
        const bool announced_or_requested = WITH_LOCK(
            ::cs_main, return m_peer_manager->PeerConsumeObjectRequest(peer.GetId(), CInv{MSG_GOVERNANCE_OBJECT, nHash}));
        if (!announced_or_requested) {
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECT -- Received unrequested object: %s\n", strHash);
            return;
        }

        if (WITH_LOCK(::cs_main, return m_gov_manager.ProcessObject(peer.GetLogString(), nHash, govobj))) {
            WITH_LOCK(::cs_main, m_peer_manager->PeerForgetObjectRequest(CInv{MSG_GOVERNANCE_OBJECT, nHash}));
        } else if (govobj.GetObjectType() != GovernanceObject::TRIGGER ||
                   !m_gov_manager.GetMNManager().GetListAtChainTip().IsCollateralAlias(govobj.GetMasternodeOutpoint())) {
            // apply node's ban score
            m_peer_manager->PeerMisbehaving(peer.GetId(), 20);
        }
    }

    // A NEW GOVERNANCE OBJECT VOTE HAS ARRIVED
    else if (msg_type == NetMsgType::MNGOVERNANCEOBJECTVOTE) {
        CGovernanceVote vote;
        // Catch malformed/truncated votes locally so the wire-cap rejection
        // in CGovernanceVote scores the peer instead of falling through to
        // the outer log-only handler.
        try {
            vRecv >> vote;
        } catch (const std::ios_base::failure&) {
            m_peer_manager->PeerMisbehaving(peer.GetId(), 100, "malformed governance vote");
            return;
        }

        uint256 nHash = vote.GetHash();

        // Ignore such messages until masternode list is synced
        if (!m_node_sync.IsBlockchainSynced()) {
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECTVOTE -- masternode list not synced\n");
            return;
        }

        const auto tip_mn_list = m_gov_manager.GetMNManager().GetListAtChainTip();
        LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECTVOTE -- Received vote: %s\n", vote.ToString(tip_mn_list));

        std::string strHash = nHash.ToString();

        // Only accept a vote if this peer announced it or we requested it from this peer. Consume
        // after the sync gate (see MNGOVERNANCEOBJECT above) so a vote dropped while not synced does
        // not burn the authorization for a later retransmit.
        const bool announced_or_requested = WITH_LOCK(
            ::cs_main,
            return m_peer_manager->PeerConsumeObjectRequest(peer.GetId(), CInv{MSG_GOVERNANCE_OBJECT_VOTE, nHash}));
        if (!announced_or_requested) {
            LogPrint(BCLog::GOBJECT, /* Continued */
                     "MNGOVERNANCEOBJECTVOTE -- Received unrequested vote object: %s, hash: %s, peer = %d\n",
                     vote.ToString(tip_mn_list), strHash, peer.GetId());
            return;
        }

        CGovernanceException exception;
        uint256 hashToRequest;
        if (m_gov_manager.ProcessVote(vote, exception, hashToRequest)) {
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECTVOTE -- %s new\n", strHash);
            WITH_LOCK(::cs_main, m_peer_manager->PeerForgetObjectRequest(CInv{MSG_GOVERNANCE_OBJECT_VOTE, nHash}));
            m_node_sync.BumpAssetLastTime("MNGOVERNANCEOBJECTVOTE");

            if (!m_node_sync.IsSynced()) {
                LogPrint(BCLog::GOBJECT, "%s -- won't relay until fully synced\n", __func__);
                return;
            }
            auto dmn = tip_mn_list.GetMNByCollateral(vote.GetMasternodeOutpoint());
            if (!dmn) {
                return;
            }
            m_gov_manager.RelayVote(vote);
            // TODO: figure out why immediate sending of inventory doesn't work here!
            // m_peer_manager->PeerRelayInv(CInv{MSG_GOVERNANCE_OBJECT_VOTE, nHash});
        } else {
            LogPrint(BCLog::GOBJECT, "MNGOVERNANCEOBJECTVOTE -- Rejected vote, error = %s\n", exception.what());
            if (hashToRequest != uint256()) {
                // Orphan vote - request the missing governance object
                CNetMsgMaker msgMaker(peer.GetCommonVersion());
                CBloomFilter filter; // Empty filter - we just want the object, not votes
                m_connman.PushMessage(&peer, msgMaker.Make(NetMsgType::MNGOVERNANCESYNC, hashToRequest, filter));
            }
            if ((exception.GetNodePenalty() != 0) && m_node_sync.IsSynced()) {
                m_peer_manager->PeerMisbehaving(peer.GetId(), exception.GetNodePenalty());
            }
        }
    }
}

bool NetGovernance::AlreadyHave(const CInv& inv)
{
    if (inv.type != MSG_GOVERNANCE_OBJECT && inv.type != MSG_GOVERNANCE_OBJECT_VOTE) {
        return false;
    }
    // When governance isn't loaded (e.g. -disablegovernance), claim we already have
    // the item so we don't fetch or track it in the net-layer request tracker.
    if (!m_gov_manager.IsValid()) return true;
    return !m_gov_manager.ConfirmInventoryRequest(inv);
}

bool NetGovernance::ProcessGetData(CNode& pfrom, const CInv& inv, const CNetMsgMaker& msgMaker)
{
    if (inv.type == MSG_GOVERNANCE_OBJECT) {
        if (!m_gov_manager.HaveObjectForHash(inv.hash)) return false;
        CDataStream ss(SER_NETWORK, pfrom.GetCommonVersion());
        ss.reserve(1000);
        if (!m_gov_manager.SerializeObjectForHash(inv.hash, ss)) return false;
        m_connman.PushMessage(&pfrom, msgMaker.Make(NetMsgType::MNGOVERNANCEOBJECT, Span{ss}));
        return true;
    }
    if (inv.type == MSG_GOVERNANCE_OBJECT_VOTE) {
        if (!m_gov_manager.HaveVoteForHash(inv.hash)) return false;
        CDataStream ss(SER_NETWORK, pfrom.GetCommonVersion());
        ss.reserve(1000);
        if (!m_gov_manager.SerializeVoteForHash(inv.hash, ss)) return false;
        m_connman.PushMessage(&pfrom, msgMaker.Make(NetMsgType::MNGOVERNANCEOBJECTVOTE, Span{ss}));
        return true;
    }
    return false;
}
