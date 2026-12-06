#!/usr/bin/env python3
# Copyright (c) 2019-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Test transaction download behavior
"""
from decimal import Decimal
from enum import Enum
import time

from test_framework.mempool_util import (
    fill_mempool,
)
from test_framework.messages import (
    CInv,
    MSG_BLOCK,
    MSG_TX,
    MSG_TYPE_MASK,
    MSG_WITNESS_TX,
    MSG_WTX,
    msg_inv,
    msg_notfound,
    msg_tx,
)
from test_framework.p2p import (
    P2PInterface,
    p2p_lock,
    NONPREF_PEER_TX_DELAY,
    GETDATA_TX_INTERVAL,
    TXID_RELAY_DELAY,
    OVERLOADED_PEER_TX_DELAY
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
)
from test_framework.wallet import MiniWallet


class TestP2PConn(P2PInterface):
    def __init__(self, wtxidrelay=True):
        super().__init__(wtxidrelay=wtxidrelay)
        self.tx_getdata_count = 0

    def on_getdata(self, message):
        for i in message.inv:
            if i.type & MSG_TYPE_MASK == MSG_TX or i.type & MSG_TYPE_MASK == MSG_WTX:
                self.tx_getdata_count += 1


# Constants from txdownloadman
MAX_PEER_TX_REQUEST_IN_FLIGHT = 100
MAX_PEER_TX_ANNOUNCEMENTS = 5000

# Python test constants
NUM_INBOUND = 10
MAX_GETDATA_INBOUND_WAIT = GETDATA_TX_INTERVAL + NONPREF_PEER_TX_DELAY + TXID_RELAY_DELAY

class ConnectionType(Enum):
    """ Different connection types
    1. INBOUND: Incoming connection, not whitelisted
    2. OUTBOUND: Outgoing connection
    3. WHITELIST: Incoming connection, but whitelisted
    """
    INBOUND = 0
    OUTBOUND = 1
    WHITELIST = 2

class TxDownloadTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.extra_args= [['-maxmempool=5', '-persistmempool=0']] * self.num_nodes

    def test_tx_requests(self):
        self.log.info("Test that we request transactions from all our peers, eventually")

        txid = 0xdeadbeef

        self.log.info("Announce the txid from each incoming peer to node 0")
        msg = msg_inv([CInv(t=MSG_WTX, h=txid)])
        for p in self.nodes[0].p2ps:
            p.send_and_ping(msg)

        outstanding_peer_index = [i for i in range(len(self.nodes[0].p2ps))]

        def getdata_found(peer_index):
            p = self.nodes[0].p2ps[peer_index]
            with p2p_lock:
                return p.last_message.get("getdata") and p.last_message["getdata"].inv[-1].hash == txid

        node_0_mocktime = int(time.time())
        while outstanding_peer_index:
            node_0_mocktime += MAX_GETDATA_INBOUND_WAIT
            self.nodes[0].setmocktime(node_0_mocktime)
            self.wait_until(lambda: any(getdata_found(i) for i in outstanding_peer_index))
            for i in outstanding_peer_index:
                if getdata_found(i):
                    outstanding_peer_index.remove(i)

        self.log.info("All outstanding peers received a getdata")

    def test_inv_block(self):
        self.log.info("Generate a transaction on node 0")
        tx = self.wallet.create_self_transfer()
        wtxid = int(tx['wtxid'], 16)

        now = int(time.time())
        self.nodes[0].setmocktime(now)
        self.nodes[1].setmocktime(now)

        self.log.info(
            "Announce the transaction to all nodes from all {} incoming peers, but never send it".format(NUM_INBOUND))
        msg = msg_inv([CInv(t=MSG_WTX, h=wtxid)])
        for p in self.peers:
            p.send_and_ping(msg)

        self.log.info("Put the tx in node 0's mempool")
        self.nodes[0].sendrawtransaction(tx['hex'])

        # Node 0 should put the tx in its inv_to_send queue for sending later.
        assert_equal(self.nodes[0].getpeerinfo()[0]["inbound"], True)
        assert_equal(self.nodes[0].getpeerinfo()[0]["inv_to_send"], 1)
        assert_equal(self.nodes[1].getpeerinfo()[0]['inbound'], False)

        def bumptime(delta):
            self.nodes[0].bumpmocktime(delta)
            self.nodes[1].bumpmocktime(delta)

        # Node 1 should request the tx from a "blocking" inbound peer. Since
        # node 0 sees its connection with node 1 as inbound, it won't announce
        # to node 1 until, on average, INBOUND_INVENTORY_BROADCAST_INTERVAL later.
        bumptime(NONPREF_PEER_TX_DELAY)
        # Make node 1 call `SendMessages`.
        self.nodes[1].p2ps[0].sync_with_ping()

        def requested_tx_from_inbound():
            num_requested = 0
            for p in self.nodes[1].p2ps:
                with p2p_lock:
                    num_requested += p.tx_getdata_count
            return num_requested == 1

        self.wait_until(lambda: requested_tx_from_inbound)

        # Move time to just before node 1 times out the inbound peer. This should
        # cause node 0 to announce the tx to node 1.
        bumptime(GETDATA_TX_INTERVAL - 1)
        # Use an unrelated peer to ensure node 0 calls `SendMessages` at least once
        self.nodes[0].p2ps[0].sync_with_ping()
        assert_equal(self.nodes[0].getpeerinfo()[0]['inv_to_send'], 0)  # May fail rarely, retry the test

        # Actually make node 1 time out its inbound peer.
        bumptime(1)
        self.log.info("Tx should be received at node 1 after {} seconds".format(GETDATA_TX_INTERVAL + NONPREF_PEER_TX_DELAY))

        self.sync_mempools()

    def test_in_flight_max(self):
        self.log.info("Test that we don't load peers with more than {} transaction requests immediately".format(MAX_PEER_TX_REQUEST_IN_FLIGHT))
        txids = [i for i in range(MAX_PEER_TX_REQUEST_IN_FLIGHT + 2)]

        p = self.nodes[0].p2ps[0]

        with p2p_lock:
            p.tx_getdata_count = 0

        mock_time = int(time.time() + 1)
        self.nodes[0].setmocktime(mock_time)
        for i in range(MAX_PEER_TX_REQUEST_IN_FLIGHT):
            p.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=txids[i])]))
        p.sync_with_ping()
        mock_time += NONPREF_PEER_TX_DELAY
        self.nodes[0].setmocktime(mock_time)
        p.wait_until(lambda: p.tx_getdata_count >= MAX_PEER_TX_REQUEST_IN_FLIGHT)
        for i in range(MAX_PEER_TX_REQUEST_IN_FLIGHT, len(txids)):
            p.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=txids[i])]))
        p.sync_with_ping()
        self.log.info("No more than {} requests should be seen within {} seconds after announcement".format(MAX_PEER_TX_REQUEST_IN_FLIGHT, NONPREF_PEER_TX_DELAY + OVERLOADED_PEER_TX_DELAY - 1))
        self.nodes[0].setmocktime(mock_time + NONPREF_PEER_TX_DELAY + OVERLOADED_PEER_TX_DELAY - 1)
        p.sync_with_ping()
        with p2p_lock:
            assert_equal(p.tx_getdata_count, MAX_PEER_TX_REQUEST_IN_FLIGHT)
        self.log.info("If we wait {} seconds after announcement, we should eventually get more requests".format(NONPREF_PEER_TX_DELAY + OVERLOADED_PEER_TX_DELAY))
        self.nodes[0].setmocktime(mock_time + NONPREF_PEER_TX_DELAY + OVERLOADED_PEER_TX_DELAY)
        p.wait_until(lambda: p.tx_getdata_count == len(txids))

    def test_expiry_fallback(self):
        self.log.info('Check that expiry will select another peer for download')
        WTXID = 0xffaa
        peer1 = self.nodes[0].add_p2p_connection(TestP2PConn())
        peer2 = self.nodes[0].add_p2p_connection(TestP2PConn())
        for p in [peer1, peer2]:
            p.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=WTXID)]))
        # One of the peers is asked for the tx
        peer2.wait_until(lambda: sum(p.tx_getdata_count for p in [peer1, peer2]) == 1)
        with p2p_lock:
            _peer_expiry, peer_fallback = (peer1, peer2) if peer1.tx_getdata_count == 1 else (peer2, peer1)
            assert_equal(peer_fallback.tx_getdata_count, 0)
        self.nodes[0].setmocktime(int(time.time()) + GETDATA_TX_INTERVAL + 1)  # Wait for request to _peer_expiry to expire
        peer_fallback.wait_until(lambda: peer_fallback.tx_getdata_count >= 1, timeout=1)
        self.restart_node(0)  # reset mocktime

    def test_disconnect_fallback(self):
        self.log.info('Check that disconnect will select another peer for download')
        WTXID = 0xffbb
        peer1 = self.nodes[0].add_p2p_connection(TestP2PConn())
        peer2 = self.nodes[0].add_p2p_connection(TestP2PConn())
        for p in [peer1, peer2]:
            p.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=WTXID)]))
        # One of the peers is asked for the tx
        peer2.wait_until(lambda: sum(p.tx_getdata_count for p in [peer1, peer2]) == 1)
        with p2p_lock:
            peer_disconnect, peer_fallback = (peer1, peer2) if peer1.tx_getdata_count == 1 else (peer2, peer1)
            assert_equal(peer_fallback.tx_getdata_count, 0)
        peer_disconnect.peer_disconnect()
        peer_disconnect.wait_for_disconnect()
        peer_fallback.wait_until(lambda: peer_fallback.tx_getdata_count >= 1, timeout=1)

    def test_notfound_fallback(self):
        self.log.info('Check that notfounds will select another peer for download immediately')
        WTXID = 0xffdd
        peer1 = self.nodes[0].add_p2p_connection(TestP2PConn())
        peer2 = self.nodes[0].add_p2p_connection(TestP2PConn())
        for p in [peer1, peer2]:
            p.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=WTXID)]))
        # One of the peers is asked for the tx
        peer2.wait_until(lambda: sum(p.tx_getdata_count for p in [peer1, peer2]) == 1)
        with p2p_lock:
            peer_notfound, peer_fallback = (peer1, peer2) if peer1.tx_getdata_count == 1 else (peer2, peer1)
            assert_equal(peer_fallback.tx_getdata_count, 0)
        peer_notfound.send_and_ping(msg_notfound(vec=[CInv(MSG_WTX, WTXID)]))  # Send notfound, so that fallback peer is selected
        peer_fallback.wait_until(lambda: peer_fallback.tx_getdata_count >= 1, timeout=1)

        self.log.info('Check that batched notfounds will select another peer for download immediately')
        WTXIDS = [0xffde, 0xffdf]
        peer_notfound = self.nodes[0].add_outbound_p2p_connection(
            TestP2PConn(), p2p_idx=0, connection_type="outbound-full-relay")
        peer_fallback = self.nodes[0].add_outbound_p2p_connection(
            TestP2PConn(), p2p_idx=1, connection_type="outbound-full-relay")
        peer_notfound.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=wtxid) for wtxid in WTXIDS]))
        peer_notfound.wait_until(lambda: peer_notfound.tx_getdata_count == len(WTXIDS))
        peer_fallback.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=wtxid) for wtxid in WTXIDS]))
        with p2p_lock:
            assert_equal(peer_fallback.tx_getdata_count, 0)
        # Send batched notfound (including a non-tx inv) so that fallback peer is selected for all txs
        peer_notfound.send_and_ping(msg_notfound(vec=[
            CInv(MSG_WTX, WTXIDS[0]),
            CInv(MSG_BLOCK, 0xffee),
            CInv(MSG_WTX, WTXIDS[1]),
        ]))
        peer_fallback.wait_until(lambda: peer_fallback.tx_getdata_count == len(WTXIDS), timeout=1)

    def test_preferred_inv(self, connection_type: ConnectionType):
        if connection_type == ConnectionType.WHITELIST:
            self.log.info('Check invs from preferred (whitelisted) peers are downloaded immediately')
            self.restart_node(0, extra_args=['-whitelist=noban@127.0.0.1'])
        elif connection_type == ConnectionType.OUTBOUND:
            self.log.info('Check invs from preferred (outbound) peers are downloaded immediately')
            self.restart_node(0)
        elif connection_type == ConnectionType.INBOUND:
            self.log.info('Check invs from non-preferred peers are downloaded after {} s'.format(NONPREF_PEER_TX_DELAY))
            self.restart_node(0)
        else:
            raise Exception("invalid connection_type")

        mock_time = int(time.time() + 1)
        self.nodes[0].setmocktime(mock_time)

        if connection_type == ConnectionType.OUTBOUND:
            peer = self.nodes[0].add_outbound_p2p_connection(
               TestP2PConn(), wait_for_verack=True, p2p_idx=1, connection_type="outbound-full-relay")
        else:
            peer = self.nodes[0].add_p2p_connection(TestP2PConn())

        peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=0xff00ff00)]))
        if connection_type != ConnectionType.INBOUND:
            peer.wait_until(lambda: peer.tx_getdata_count >= 1, timeout=1)
        else:
            with p2p_lock:
                assert_equal(peer.tx_getdata_count, 0)
            self.nodes[0].setmocktime(mock_time + NONPREF_PEER_TX_DELAY)
            peer.wait_until(lambda: peer.tx_getdata_count >= 1, timeout=1)

    def test_preferred_tiebreaker_inv(self):
        self.log.info("Test that preferred peers are always selected over non-preferred when ready")

        self.restart_node(0)
        self.nodes[0].setmocktime(int(time.time()))

        # Peer that is immediately asked, but never responds.
        # This will set us up to have two ready requests, one
        # of which is preferred and one which is not
        unresponsive_peer = self.nodes[0].add_outbound_p2p_connection(
           TestP2PConn(), wait_for_verack=True, p2p_idx=0, connection_type="outbound-full-relay")
        unresponsive_peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=0xff00ff00)]))
        unresponsive_peer.wait_until(lambda: unresponsive_peer.tx_getdata_count >= 1, timeout=1)

        # A bunch of incoming (non-preferred) connections that advertise the same tx
        non_pref_peers = []
        NUM_INBOUND = 10
        for _ in range(NUM_INBOUND):
            non_pref_peers.append(self.nodes[0].add_p2p_connection(TestP2PConn()))
            non_pref_peers[-1].send_and_ping(msg_inv([CInv(t=MSG_WTX, h=0xff00ff00)]))

        # Check that no request made due to in-flight
        self.nodes[0].bumpmocktime(NONPREF_PEER_TX_DELAY)
        with p2p_lock:
            for peer in non_pref_peers:
                assert_equal(peer.tx_getdata_count, 0)

        # Now add another outbound (preferred) which is immediately ready for consideration
        # upon advertisement
        pref_peer = self.nodes[0].add_outbound_p2p_connection(
           TestP2PConn(), wait_for_verack=True, p2p_idx=1, connection_type="outbound-full-relay")
        pref_peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=0xff00ff00)]))

        assert_equal(len(self.nodes[0].getpeerinfo()), NUM_INBOUND + 2)

        # Still have to wait for in-flight to timeout
        with p2p_lock:
            assert_equal(pref_peer.tx_getdata_count, 0)

        # Timeout in-flight
        self.nodes[0].bumpmocktime(GETDATA_TX_INTERVAL - NONPREF_PEER_TX_DELAY)

        # Preferred peers are *always* selected next if ready
        pref_peer.wait_until(lambda: pref_peer.tx_getdata_count >= 1, timeout=10)

        # And none for non-preferred
        for non_pref_peer in non_pref_peers:
            with p2p_lock:
                assert_equal(non_pref_peer.tx_getdata_count, 0)

    def test_txid_inv_delay(self, glob_wtxid=False):
        self.log.info('Check that inv from a txid-relay peers are delayed by {} s, with a wtxid peer {}'.format(TXID_RELAY_DELAY, glob_wtxid))
        self.restart_node(0, extra_args=['-whitelist=noban@127.0.0.1'])
        mock_time = int(time.time() + 1)
        self.nodes[0].setmocktime(mock_time)
        peer = self.nodes[0].add_p2p_connection(TestP2PConn(wtxidrelay=False))
        if glob_wtxid:
            # Add a second wtxid-relay connection otherwise TXID_RELAY_DELAY is waived in
            # lack of wtxid-relay peers
            self.nodes[0].add_p2p_connection(TestP2PConn(wtxidrelay=True))
        peer.send_and_ping(msg_inv([CInv(t=MSG_TX, h=0xff11ff11)]))
        with p2p_lock:
            assert_equal(peer.tx_getdata_count, 0 if glob_wtxid else 1)
        self.nodes[0].setmocktime(mock_time + TXID_RELAY_DELAY)
        peer.wait_until(lambda: peer.tx_getdata_count >= 1, timeout=1)

    def test_large_inv_batch(self):
        self.log.info('Test how large inv batches are handled with relay permission')
        self.restart_node(0, extra_args=['-whitelist=relay@127.0.0.1'])
        peer = self.nodes[0].add_p2p_connection(TestP2PConn())
        peer.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=wtxid) for wtxid in range(MAX_PEER_TX_ANNOUNCEMENTS + 1)]))
        peer.wait_until(lambda: peer.tx_getdata_count == MAX_PEER_TX_ANNOUNCEMENTS + 1)

        self.log.info('Test how large inv batches are handled without relay permission')
        self.restart_node(0)
        peer = self.nodes[0].add_p2p_connection(TestP2PConn())
        peer.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=wtxid) for wtxid in range(MAX_PEER_TX_ANNOUNCEMENTS + 1)]))
        peer.wait_until(lambda: peer.tx_getdata_count == MAX_PEER_TX_ANNOUNCEMENTS)
        peer.sync_with_ping()

    def test_duplicate_tx_inv(self):
        self.log.info('Check that duplicate transaction identifiers in one inv message are processed once')
        node = self.nodes[0]
        node.logging(include=['net'])

        def send_invs_and_read_log(peer, invs):
            log_start = node.debug_log_size(encoding='utf-8')
            peer.send_and_ping(msg_inv(invs))
            with open(node.debug_log_path, encoding='utf-8', errors='replace') as debug_log:
                debug_log.seek(log_start)
                return debug_log.read()

        for wtxidrelay, inv_type, inv_name, mismatched_type, mismatched_name, hash_a, hash_b in [
            (False, MSG_TX, 'tx', MSG_WTX, 'wtx', 0xaabbcc, 0xddeeff),
            (True, MSG_WTX, 'wtx', MSG_TX, 'tx', 0x112233, 0x445566),
        ]:
            peer = node.add_p2p_connection(TestP2PConn(wtxidrelay=wtxidrelay))
            inv_a_log = f"got inv: {inv_name} {hash_a:064x}"
            inv_b_log = f"got inv: {inv_name} {hash_b:064x}"
            mismatched_inv_log = f"got inv: {mismatched_name} {hash_a:064x}"

            log = send_invs_and_read_log(peer, [
                CInv(t=mismatched_type, h=hash_a),
                CInv(t=inv_type, h=hash_a),
                CInv(t=inv_type, h=hash_b),
                CInv(t=inv_type, h=hash_a),
                CInv(t=inv_type, h=hash_b),
            ])
            assert_equal(log.count(inv_a_log), 1)
            assert_equal(log.count(inv_b_log), 1)
            assert_equal(log.count(mismatched_inv_log), 0)

            # The duplicate filter is scoped to a single INV message.
            log = send_invs_and_read_log(peer, [
                CInv(t=inv_type, h=hash_a),
                CInv(t=inv_type, h=hash_a),
            ])
            assert_equal(log.count(inv_a_log), 1)
            assert_equal(log.count(inv_b_log), 0)

        self.log.info('Check that MSG_TX and MSG_WITNESS_TX are deduplicated as txids')
        peer = node.add_p2p_connection(TestP2PConn(wtxidrelay=False))
        for first_type, first_name, second_type, second_name, hash_a in [
            (MSG_TX, 'tx', MSG_WITNESS_TX, 'witness-tx', 0x667788),
            (MSG_WITNESS_TX, 'witness-tx', MSG_TX, 'tx', 0x778899),
        ]:
            log = send_invs_and_read_log(peer, [
                CInv(t=first_type, h=hash_a),
                CInv(t=second_type, h=hash_a),
            ])
            assert_equal(log.count(f"got inv: {first_name} {hash_a:064x}"), 1)
            assert_equal(log.count(f"got inv: {second_name} {hash_a:064x}"), 0)

        self.log.info('Check that txids and wtxids are deduplicated separately')
        peer = node.add_p2p_connection(TestP2PConn(wtxidrelay=True))
        for first_type, second_type, hash_a in [
            (MSG_WITNESS_TX, MSG_WTX, 0x8899aa),
            (MSG_WTX, MSG_WITNESS_TX, 0x99aabb),
        ]:
            log = send_invs_and_read_log(peer, [
                CInv(t=first_type, h=hash_a),
                CInv(t=second_type, h=hash_a),
            ])
            assert_equal(log.count(f"got inv: witness-tx {hash_a:064x}"), 1)
            assert_equal(log.count(f"got inv: wtx {hash_a:064x}"), 1)

    def test_spurious_notfound(self):
        self.log.info('Check that spurious notfound is ignored')
        self.nodes[0].p2ps[0].send_without_ping(msg_notfound(vec=[CInv(MSG_TX, 1)]))

    def test_rejects_filter_reset(self):
        self.log.info('Check that rejected tx is not requested again')
        node = self.nodes[0]
        fill_mempool(self, node, tx_sync_fun=self.no_op)
        self.wallet.rescan_utxos()
        mempoolminfee = node.getmempoolinfo()['mempoolminfee']
        peer = node.add_p2p_connection(TestP2PConn())
        low_fee_tx = self.wallet.create_self_transfer(fee_rate=Decimal("0.9")*mempoolminfee)
        assert_equal(node.testmempoolaccept([low_fee_tx['hex']])[0]["reject-reason"], "mempool min fee not met")
        peer.send_and_ping(msg_tx(low_fee_tx['tx']))
        peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=int(low_fee_tx['wtxid'], 16))]))
        node.setmocktime(int(time.time()))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        peer.sync_with_ping()
        assert_equal(peer.tx_getdata_count, 0)

        self.log.info('Check that rejection filter is cleared after new block comes in')
        self.generate(self.wallet, 1, sync_fun=self.no_op)
        peer.sync_with_ping()
        peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=int(low_fee_tx['wtxid'], 16))]))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        peer.wait_for_getdata([int(low_fee_tx['wtxid'], 16)])

    def test_inv_wtxidrelay_mismatch(self):
        self.log.info("Check that INV messages that don't match the wtxidrelay setting are ignored")
        node = self.nodes[0]
        wtxidrelay_on_peer = node.add_p2p_connection(TestP2PConn(wtxidrelay=True))
        wtxidrelay_off_peer = node.add_p2p_connection(TestP2PConn(wtxidrelay=False))
        random_tx = self.wallet.create_self_transfer()

        # MSG_TX INV from wtxidrelay=True peer -> mismatch, ignored
        wtxidrelay_on_peer.send_and_ping(msg_inv([CInv(t=MSG_TX, h=int(random_tx['txid'], 16))]))
        node.setmocktime(int(time.time()))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        wtxidrelay_on_peer.sync_with_ping()
        assert_equal(wtxidrelay_on_peer.tx_getdata_count, 0)

        # MSG_WTX INV from wtxidrelay=False peer -> mismatch, ignored
        wtxidrelay_off_peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=int(random_tx['wtxid'], 16))]))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        wtxidrelay_off_peer.sync_with_ping()
        assert_equal(wtxidrelay_off_peer.tx_getdata_count, 0)

        # MSG_TX INV from wtxidrelay=False peer works
        wtxidrelay_off_peer.send_and_ping(msg_inv([CInv(t=MSG_TX, h=int(random_tx['txid'], 16))]))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        wtxidrelay_off_peer.wait_for_getdata([int(random_tx['txid'], 16)])

        # MSG_WTX INV from wtxidrelay=True peer works
        wtxidrelay_on_peer.send_and_ping(msg_inv([CInv(t=MSG_WTX, h=int(random_tx['wtxid'], 16))]))
        node.bumpmocktime(MAX_GETDATA_INBOUND_WAIT)
        wtxidrelay_on_peer.wait_for_getdata([int(random_tx['wtxid'], 16)])

    def run_test(self):
        self.wallet = MiniWallet(self.nodes[0])

        # Run tests without mocktime that only need one peer-connection first, to avoid restarting the nodes
        self.test_expiry_fallback()
        self.test_disconnect_fallback()
        self.test_notfound_fallback()
        self.test_preferred_tiebreaker_inv()
        self.test_preferred_inv(ConnectionType.INBOUND)
        self.test_preferred_inv(ConnectionType.OUTBOUND)
        self.test_preferred_inv(ConnectionType.WHITELIST)
        self.test_txid_inv_delay()
        self.test_txid_inv_delay(True)
        self.test_large_inv_batch()
        self.test_duplicate_tx_inv()
        self.test_spurious_notfound()

        # Run each test against new bitcoind instances, as setting mocktimes has long-term effects on when
        # the next trickle relay event happens.
        for test, with_inbounds in [
            (self.test_in_flight_max, True),
            (self.test_inv_block, True),
            (self.test_tx_requests, True),
            (self.test_rejects_filter_reset, False),
            (self.test_inv_wtxidrelay_mismatch, False),
        ]:
            self.stop_nodes()
            self.start_nodes()
            self.connect_nodes(1, 0)
            # Setup the p2p connections
            self.peers = []
            if with_inbounds:
                for node in self.nodes:
                    for _ in range(NUM_INBOUND):
                        self.peers.append(node.add_p2p_connection(TestP2PConn()))
                self.log.info("Nodes are setup with {} incoming connections each".format(NUM_INBOUND))
            test()

if __name__ == '__main__':
    TxDownloadTest(__file__).main()
