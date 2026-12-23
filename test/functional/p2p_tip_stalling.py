#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Test requesting blocks from additional peers when a block download stalls close to the tip.

The stalling logic of IBD (see p2p_ibd_stalling.py) only works if we are more than 1024
blocks away from the tip. If there are fewer blocks left to download, a block that a peer
doesn't deliver is requested from additional peers instead.
"""

import time

from test_framework.blocktools import (
    create_block,
)
from test_framework.messages import (
    CBlockHeader,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxOut,
    HeaderAndShortIDs,
    MSG_BLOCK,
    MSG_TYPE_MASK,
    msg_block,
    msg_cmpctblock,
    msg_headers,
    msg_sendcmpct,
)
from test_framework.p2p import (
    P2PDataStore,
    p2p_lock,
)
from test_framework.script import (
    CScript,
    OP_TRUE,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
)

# The block download window. With this many blocks left, the stalling logic of IBD isn't triggered.
NUM_BLOCKS = 1024


class P2PStaller(P2PDataStore):
    """A peer that serves the blocks from its block store, except for the stall block."""
    def __init__(self, stall_block):
        self.stall_block = stall_block
        self.stall_block_requested = False
        super().__init__()

    def on_getdata(self, message):
        for inv in message.inv:
            if (inv.type & MSG_TYPE_MASK) == MSG_BLOCK:
                if inv.hash == self.stall_block:
                    self.stall_block_requested = True
                    self.stall_block_request_time = time.monotonic()
                else:
                    self.send_without_ping(msg_block(self.block_store[inv.hash]))

    def on_getheaders(self, message):
        pass


class P2PTipStallingTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2

    def setup_network(self):
        self.setup_nodes()
        # Don't connect the nodes

    def prepare_blocks(self):
        self.log.info("Prepare blocks without sending them to any node")
        self.block_dict = {}
        self.blocks = []

        node = self.nodes[0]
        tip = int(node.getbestblockhash(), 16)
        block_time = node.getblock(node.getbestblockhash())['time'] + 1
        for height in range(1, NUM_BLOCKS + 1):
            self.blocks.append(create_block(tip, height=height, ntime=block_time))
            self.blocks[-1].solve()
            tip = self.blocks[-1].hash_int
            block_time += 1
            self.block_dict[self.blocks[-1].hash_int] = self.blocks[-1]

    def all_sync_send_with_ping(self, peers):
        for p in peers:
            if p.is_connected:
                p.sync_with_ping()

    def sync_twice(self, peers):
        # Sync twice, so that a getdata sent after the first pong would have been received
        self.all_sync_send_with_ping(peers)
        self.all_sync_send_with_ping(peers)

    def bump_mocktime(self, node, seconds):
        self.mocktime += seconds
        node.setmocktime(self.mocktime)

    def num_requested(self, peers):
        return sum(peer.stall_block_requested for peer in peers)

    def check_additional_request(self, node, peers):
        """Check that the stall block is requested from exactly one more peer, and not before 30 seconds have passed"""
        expected = self.num_requested(peers) + 1
        self.bump_mocktime(node, 30)
        self.sync_twice(peers)
        assert_equal(self.num_requested(peers), expected - 1)
        self.bump_mocktime(node, 1)
        self.wait_until(lambda: self.num_requested(peers) == expected)
        self.sync_twice(peers)
        assert_equal(self.num_requested(peers), expected)

    def add_stalling_peers(self, node, num_peers, headers):
        """Add outbound peers that announce the headers, and never deliver the first block"""
        stall_block = self.blocks[0].hash_int
        headers_message = msg_headers()
        headers_message.headers = [CBlockHeader(b) for b in headers]
        peers = []
        for id in range(num_peers):
            peers.append(node.add_outbound_p2p_connection(P2PStaller(stall_block), p2p_idx=id, connection_type="outbound-full-relay"))
            peers[-1].block_store = self.block_dict
            peers[-1].send_and_ping(headers_message)
        # Wait until all blocks are received (except for the stall block), so that no other blocks are in flight.
        self.wait_until(lambda: sum(len(peer['inflight']) for peer in node.getpeerinfo()) == 1)
        self.sync_twice(peers)
        assert_equal(self.num_requested(peers), 1)
        return peers

    def test_near_tip_stalling_lowbandwidth(self):
        self.log.info("Test that -lowbandwidth nodes don't request a block from additional peers close to the tip")
        self.restart_node(0, extra_args=["-lowbandwidth"])
        node = self.nodes[0]
        self.mocktime = int(time.time())
        node.setmocktime(self.mocktime)
        # Only announce the stall block, so that no other blocks are downloaded
        peers = self.add_stalling_peers(node, num_peers=3, headers=self.blocks[:1])

        for _ in range(3):
            self.bump_mocktime(node, 31)
            self.sync_twice(peers)
            assert_equal(self.num_requested(peers), 1)

        node.disconnect_p2ps()
        self.restart_node(0)

    def test_near_tip_stalling_block_received(self):
        self.log.info("Test that receiving another block delays the request from an additional peer")
        node = self.nodes[0]
        self.mocktime = int(time.time())
        node.setmocktime(self.mocktime)
        peers = self.add_stalling_peers(node, num_peers=2, headers=self.blocks[:1])

        self.bump_mocktime(node, 25)
        peers[1].send_and_ping(msg_block(self.blocks[1]))

        self.log.info("Check that the block is not requested 30 seconds after the first request")
        self.bump_mocktime(node, 6)
        self.sync_twice(peers)
        assert_equal(self.num_requested(peers), 1)

        self.log.info("Check that the block is requested 30 seconds after the other block was received")
        self.bump_mocktime(node, 24)
        self.sync_twice(peers)
        assert_equal(self.num_requested(peers), 1)
        self.bump_mocktime(node, 1)
        self.wait_until(lambda: self.num_requested(peers) == 2)

        node.disconnect_p2ps()
        # Restart, so that the mocktime of this test doesn't affect the next one
        self.restart_node(0)

    def test_near_tip_stalling(self):
        self.log.info("Test stalling close to the tip")
        node = self.nodes[0]
        # only send <= 1024 headers, so that the window can't overshoot and the ibd stalling mechanism isn't triggered
        # make sure it works at different lengths
        for header_length in [1, 10, 1024]:
            self.log.info(f"Add four stalling peers, sending {header_length} headers")
            self.mocktime = int(time.time())
            node.setmocktime(self.mocktime)
            first_request_time = self.mocktime
            peers = self.add_stalling_peers(node, num_peers=4, headers=self.blocks[:header_length])

            self.log.info("Check that after 30 seconds we request the block from a second peer")
            self.check_additional_request(node, peers)

            self.log.info("Check that after another 30 seconds we request the block from a third peer")
            self.check_additional_request(node, peers)
            third_request_time = self.mocktime

            self.log.info("Check that after another 30 seconds we aren't requesting it from a fourth peer yet")
            self.bump_mocktime(node, 31)
            self.sync_twice(peers)
            assert_equal(self.num_requested(peers), 3)

            self.log.info("Check that the block download timeout scales with the three peers we are downloading from")
            # The node is in IBD, where the timeout is
            # 10 minutes BLOCK_DOWNLOAD_TIMEOUT_BASE + 2*5 minutes BLOCK_DOWNLOAD_TIMEOUT_PER_PEER
            self.mocktime = first_request_time + 20 * 60
            node.setmocktime(self.mocktime)
            self.sync_twice(peers)
            assert_equal(node.num_test_p2p_connections(), 4)

            self.log.info("Check that the three stalling peers are disconnected after the timeout, and the block is requested from the last peer")
            self.mocktime = third_request_time + 20 * 60 + 1
            node.setmocktime(self.mocktime)
            self.wait_until(lambda: node.num_test_p2p_connections() == 1)
            self.wait_until(lambda: self.num_requested(peers) == 4)

            self.log.info("Check that the last stalling peer is disconnected after 10 minutes")
            self.bump_mocktime(node, 10 * 60)
            self.sync_twice(peers)
            assert_equal(node.num_test_p2p_connections(), 1)
            self.bump_mocktime(node, 1)
            for peer in peers:
                peer.wait_for_disconnect()

        self.log.info("Check that the sync succeeds if one of several peers the block is requested from delivers it")
        stall_block = self.blocks[0].hash_int
        self.mocktime = int(time.time())
        node.setmocktime(self.mocktime)
        peers = self.add_stalling_peers(node, num_peers=4, headers=self.blocks)
        self.check_additional_request(node, peers)
        self.check_additional_request(node, peers)
        first_peer, second_peer, third_peer = sorted([p for p in peers if p.stall_block_requested], key=lambda p: p.stall_block_request_time)
        second_peer.send_and_ping(msg_block(self.block_dict[stall_block]))
        assert_equal(node.getblockcount(), NUM_BLOCKS)
        assert_equal(sum(len(peer['inflight']) for peer in node.getpeerinfo()), 0)

        self.log.info("Check that the other peers are not disconnected, even if they deliver the block late")
        first_peer.send_and_ping(msg_block(self.block_dict[stall_block]))
        # Go past the block download timeout of all three peers (20 minutes), in two steps to
        # stay below the inactivity timeout. Don't go as far as the headers sync timeout.
        with node.assert_debug_log(expected_msgs=[], unexpected_msgs=["Timeout downloading block"]):
            for _ in range(2):
                self.bump_mocktime(node, 11 * 60)
                self.sync_twice(peers)
        assert_equal(node.num_test_p2p_connections(), 4)
        assert_equal(self.num_requested(peers), 3)
        node.disconnect_p2ps()

    def test_at_tip_stalling(self):
        self.log.info("Test stalling and interaction with compact blocks when at tip")
        node = self.nodes[1]
        peers = []
        # Create blocks with a recent timestamp, so that the node leaves IBD after connecting them
        blocks = []
        tip = int(node.getbestblockhash(), 16)
        block_time = int(time.time())
        for height in range(1, 5):
            blocks.append(create_block(tip, height=height, ntime=block_time))
            blocks[-1].solve()
            tip = blocks[-1].hash_int
            block_time += 1
        # Create a block with a tx (would be invalid, but this doesn't matter since we will only ever send the header)
        tx = CTransaction()
        tx.vin.append(CTxIn(COutPoint(blocks[1].vtx[0].txid_int, 0), scriptSig=b""))
        tx.vout.append(CTxOut(49 * 100000000, CScript([OP_TRUE])))
        block = create_block(tip, height=5, ntime=block_time, txlist=[tx])
        block.solve()

        def add_outbound_staller():
            peer = node.add_outbound_p2p_connection(P2PStaller(block.hash_int), p2p_idx=len(peers), connection_type="outbound-full-relay")
            peers.append(peer)
            return peer

        def num_requested():
            return self.num_requested(peers)

        def sync_twice():
            self.sync_twice(peers)

        def bump_mocktime():
            self.bump_mocktime(node, 31)

        cmpct_block = HeaderAndShortIDs()
        cmpct_block.initialize_from_block(block)
        headers_message = msg_headers()
        headers_message.headers = [CBlockHeader(block)]

        def announce_by_cmpctblock(peer):
            peer.send_and_ping(msg_cmpctblock(cmpct_block.to_p2p()))
            with p2p_lock:
                assert "getblocktxn" in peer.last_message

        self.log.info("Three peers provide the chain, so that they are selected as high-bandwidth compact block peers")
        hb_peers = [add_outbound_staller() for _ in range(3)]
        for peer, peer_blocks in zip(hb_peers, [blocks[:2], blocks[2:3], blocks[3:]]):
            peer.send_and_ping(msg_sendcmpct(announce=True, version=2))
            for b in peer_blocks:
                peer.send_and_ping(msg_block(b))
            assert_equal(node.getbestblockhash(), peer_blocks[-1].hash_hex)
        self.wait_until(lambda: all(info['bip152_hb_to'] for info in node.getpeerinfo()[:3]))

        self.log.info("Another peer announces the next block by header, and the block is requested from it")
        first_peer = add_outbound_staller()
        first_peer.send_and_ping(headers_message)
        self.wait_until(lambda: num_requested() == 1)

        self.log.info("Check that the block is not requested from an inbound peer")
        inbound_peer = node.add_p2p_connection(P2PStaller(block.hash_int))
        inbound_peer.send_and_ping(headers_message)
        self.mocktime = int(time.time())
        bump_mocktime()
        inbound_peer.sync_with_ping()
        inbound_peer.sync_with_ping()
        assert not inbound_peer.stall_block_requested

        self.log.info("Check that a compact block request for the block doesn't delay additional requests")
        announce_by_cmpctblock(hb_peers[0])
        hb_peers[1].send_and_ping(headers_message)
        self.wait_until(lambda: num_requested() == 2)

        self.log.info("Check that the block is requested from one more outbound peer every 30 seconds")
        hb_peers[2].send_and_ping(headers_message)
        sync_twice()
        assert_equal(num_requested(), 2)
        bump_mocktime()
        self.wait_until(lambda: num_requested() == 3)

        self.log.info("Check that the block is not requested in full from more than three peers")
        for _ in range(3):
            add_outbound_staller().send_and_ping(headers_message)
        bump_mocktime()
        sync_twice()
        assert_equal(num_requested(), 3)

        self.log.info("Check that a full block request that turns into a compact block download makes room for another request")
        announce_by_cmpctblock(hb_peers[1])
        self.wait_until(lambda: num_requested() == 4)
        announce_by_cmpctblock(hb_peers[2])
        bump_mocktime()
        self.wait_until(lambda: num_requested() == 5)

        self.log.info("Check that the block is not requested from more than six peers in total")
        first_peer.send_and_ping(msg_sendcmpct(announce=False, version=2))
        announce_by_cmpctblock(first_peer)
        bump_mocktime()
        sync_twice()
        assert_equal(num_requested(), 5)
        assert_equal(sum(len(info['inflight']) for info in node.getpeerinfo()), 6)
        assert not hb_peers[0].stall_block_requested
        inbound_peer.sync_with_ping()
        inbound_peer.sync_with_ping()
        assert not inbound_peer.stall_block_requested

    def run_test(self):
        self.prepare_blocks()
        self.test_near_tip_stalling_lowbandwidth()
        self.test_near_tip_stalling_block_received()
        self.test_near_tip_stalling()
        self.test_at_tip_stalling()


if __name__ == '__main__':
    P2PTipStallingTest(__file__).main()
