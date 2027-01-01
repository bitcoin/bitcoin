#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test relay with a peer that uses protocol version 70012.

The peer announces version 70012 with relay set and the NODE_WITNESS service
flag, and never sends the messages that negotiate newer features (wtxidrelay,
sendaddrv2, sendheaders, sendcmpct, feefilter). 70012 is the highest version
that still gets the final alert and the lowest that supports sendheaders.

Check that the node:
- sends the final alert, and none of the negotiation messages it only sends to newer peers,
- announces new blocks with inv,
- sends sendheaders (which needs 70012, the peer's version) once the peer announces a block,
- announces transactions by txid with MSG_TX and serves them with witness,
- fetches and accepts a transaction that the peer announces with MSG_WITNESS_TX.
"""

import time

from test_framework.messages import (
    CInv,
    MSG_BLOCK,
    MSG_TX,
    MSG_WITNESS_TX,
    NODE_WITNESS,
    msg_getdata,
    msg_inv,
    msg_tx,
)
from test_framework.p2p import (
    NONPREF_PEER_TX_DELAY,
    P2PInterface,
    TXID_RELAY_DELAY,
    p2p_lock,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_not_equal,
)
from test_framework.wallet import MiniWallet

OLD_VERSION = 70012


class OldVersionPeer(P2PInterface):
    def __init__(self):
        super().__init__(support_addrv2=False, wtxidrelay=False)
        self.invs = []
        self.getdata_requests = []
        self.txs_to_serve = {}

    def peer_connect_send_version(self, services):
        super().peer_connect_send_version(services)
        self.on_connection_send_msg.nVersion = OLD_VERSION

    def on_inv(self, message):
        self.invs.extend(message.inv)

    def on_getdata(self, message):
        self.getdata_requests.extend(message.inv)
        for inv in message.inv:
            if inv.hash in self.txs_to_serve:
                self.send_without_ping(msg_tx(self.txs_to_serve[inv.hash]))

    def get_inv(self, inv_hash):
        """Return the received inv for this hash, or None. Call with p2p_lock held."""
        return next((inv for inv in self.invs if inv.hash == inv_hash), None)


class P2POldVersionPeerTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1

    def run_test(self):
        node = self.nodes[0]
        wallet = MiniWallet(node)
        node.setmocktime(int(time.time()))

        self.log.info("Connect a peer with protocol version 70012")
        # v1 transport: BIP324 came long after version 70012
        peer = node.add_p2p_connection(OldVersionPeer(), services=NODE_WITNESS, supports_v2_p2p=False)
        peer_info = node.getpeerinfo()[0]
        assert_equal(peer_info["version"], OLD_VERSION)
        assert_equal(peer_info["relaytxes"], True)

        self.log.info("Check the messages sent to it during the handshake")
        with p2p_lock:
            assert_equal(peer.message_count["alert"], 1)
            assert b"URGENT: Alert key compromised, upgrade required" in peer.last_message["alert"].payload
            # feefilter needs 70013, sendcmpct 70014 and wtxidrelay 70016, and the
            # node only sends sendaddrv2 to peers with version 70016 or higher.
            # sendheaders needs 70012, but is only sent once the node knows a block
            # the peer has, see below.
            unexpected = ["feefilter", "sendcmpct", "wtxidrelay", "sendaddrv2", "sendheaders"]
            assert_equal({m: peer.message_count[m] for m in unexpected}, dict.fromkeys(unexpected, 0))

        self.log.info("Check that a peer with the current version gets them, and no alert")
        current = node.add_p2p_connection(P2PInterface())
        with p2p_lock:
            assert_equal(current.message_count["alert"], 0)
            expected = ["feefilter", "sendcmpct", "wtxidrelay", "sendaddrv2"]
            assert_equal({m: current.message_count[m] >= 1 for m in expected}, dict.fromkeys(expected, True))
        current.peer_disconnect()
        current.wait_for_disconnect()

        self.log.info("Check that a new block is announced with inv")
        block_hash = int(self.generate(node, 1, sync_fun=self.no_op)[0], 16)
        peer.wait_until(lambda: peer.get_inv(block_hash) is not None)
        with p2p_lock:
            assert_equal(peer.get_inv(block_hash).type, MSG_BLOCK)
            assert_equal(peer.message_count["headers"], 0)
            assert_equal(peer.message_count["cmpctblock"], 0)
            assert_equal(peer.message_count["sendheaders"], 0)

        self.log.info("Check that sendheaders is sent once the peer announces a block")
        # The node sends it right after processing the inv, before the pong
        peer.send_and_ping(msg_inv([CInv(MSG_BLOCK, block_hash)]))
        with p2p_lock:
            assert_equal(peer.message_count["sendheaders"], 1)

        self.log.info("Check that a segwit transaction is announced by txid with MSG_TX")
        tx = wallet.send_self_transfer(from_node=node)
        assert_not_equal(tx["txid"], tx["wtxid"])
        txid = int(tx["txid"], 16)
        # Transactions are announced to inbound peers on a timer: advance mocktime until it fires
        for _ in range(30):
            with p2p_lock:
                inv = peer.get_inv(txid)
            if inv is not None:
                break
            node.bumpmocktime(4)
            peer.sync_with_ping()
        assert inv is not None, "transaction was not announced"
        assert_equal(inv.type, MSG_TX)

        self.log.info("Check that getdata with MSG_WITNESS_TX returns the transaction with witness")
        peer.send_without_ping(msg_getdata([CInv(MSG_WITNESS_TX, txid)]))
        peer.wait_until(lambda: "tx" in peer.last_message and peer.last_message["tx"].tx.txid_int == txid)
        with p2p_lock:
            assert_equal(peer.last_message["tx"].tx.wtxid_hex, tx["wtxid"])

        self.log.info("Check that a transaction announced with MSG_WITNESS_TX is fetched and accepted")
        new_tx = wallet.create_self_transfer()
        new_txid = int(new_tx["txid"], 16)
        with p2p_lock:
            peer.txs_to_serve[new_txid] = new_tx["tx"]
        peer.send_and_ping(msg_inv([CInv(MSG_WITNESS_TX, new_txid)]))
        # TXID_RELAY_DELAY applies if the node has not yet processed the
        # disconnection of the wtxidrelay peer
        node.bumpmocktime(NONPREF_PEER_TX_DELAY + TXID_RELAY_DELAY)
        peer.wait_until(lambda: any(inv.hash == new_txid for inv in peer.getdata_requests))
        with p2p_lock:
            request = next(inv for inv in peer.getdata_requests if inv.hash == new_txid)
        assert_equal(request.type, MSG_WITNESS_TX)
        self.wait_until(lambda: new_tx["txid"] in node.getrawmempool())


if __name__ == "__main__":
    P2POldVersionPeerTest(__file__).main()
