// Copyright (c) 2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_TXRECONCILIATION_IMPL_H
#define BITCOIN_NODE_TXRECONCILIATION_IMPL_H

#include <net.h>
#include <node/txreconciliation.h>
#include <util/not_null.h>

namespace node {
class TxReconciliationTrackerImpl;

/** Supported transaction reconciliation protocol version */
inline constexpr uint32_t TXRECONCILIATION_VERSION{1};

enum class ReconciliationError
{
    NOT_FOUND,
    ALREADY_REGISTERED,
    WRONG_PHASE,
    WRONG_ROLE,
    FULL_RECON_SET,
    SHORTID_COLLISION,
    PROTOCOL_VIOLATION,
};

/**
 * Transaction reconciliation is a way for nodes to efficiently announce transactions.
 * This class keeps track of all txreconciliation-related communications with the peers.
 * The high-level protocol is:
 * 0.  txreconciliation protocol handshake.
 * 1.  Once we receive a new transaction, add it to the set instead of announcing immediately.
 * 2.  At regular intervals, a txreconciliation initiator requests a sketch from a peer, where a
 *     sketch is a compressed representation of short form IDs of the transactions in their set.
 * 3.  Once the initiator received a sketch from the peer, the initiator computes a local sketch,
 *     and combines the two sketches to attempt finding the difference in *sets*.
 * 4.  If the difference was not larger than estimated, see SUCCESS below.
 * 5.  If the difference was larger than estimated, initial txreconciliation fails. The initiator
 *     requests a larger sketch via an extension round (allowed only once).
 *      - If extension succeeds (a larger sketch is sufficient), see SUCCESS below.
 *      - If extension fails (a larger sketch is insufficient), see FAILURE below.
 *
 * SUCCESS. The initiator knows the full symmetrical difference and can request what the initiator
 *          is missing and announces to the peer what the peer is missing.
 *
 * FAILURE. The initiator notifies the peer about the failure and announces all transactions from
 *          the corresponding set. Once the peer received the failure notification, the peer
 *          announces all transactions from their set.

 * This is a modification of the Erlay protocol (https://arxiv.org/abs/1905.10518) with two
 * changes (sketch extensions instead of bisections, and an extra INV exchange round), both
 * are motivated in BIP-330.
 */
class TxReconciliationTracker {
    const util::NotNullUniquePtr<TxReconciliationTrackerImpl> m_impl;

public:
    explicit TxReconciliationTracker(uint32_t recon_version);
    ~TxReconciliationTracker();

    /**
     * Step 0. Generates initial part of the state (salt) required to reconcile txs with the peer.
     * The salt is used for short ID computation required for txreconciliation.
     * The function returns the salt.
     * A peer can't participate in future txreconciliations without this call.
     * This function must be called only once per peer.
     */
    uint64_t PreRegisterPeer(NodeId peer_id);

    /**
     * Step 0. Once the peer agreed to reconcile txs with us, generate the state required to track
     * ongoing reconciliations. Must be called only after pre-registering.
     * Returns a error if the registering process fails for any reason, nullopt otherwise.
     */
    std::optional<ReconciliationError> RegisterPeer(NodeId peer_id, bool is_peer_inbound, uint32_t peer_recon_version, uint64_t remote_salt);

    /** Check if a peer is registered to reconcile transactions with us. */
    bool IsPeerRegistered(NodeId peer_id) const;

    /**
     * Attempts to forget txreconciliation-related state of the peer (if we previously stored any).
     * After this, we won't be able to reconcile transactions with the peer.
     * Returns whether state was erased (i.e. the peer had been (pre-)registered before).
     */
    bool ForgetPeer(NodeId peer_id);
};
} // namespace node
#endif // BITCOIN_NODE_TXRECONCILIATION_IMPL_H
