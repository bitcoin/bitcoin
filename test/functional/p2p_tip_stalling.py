#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Test requesting blocks from additional peers when a block download stalls close to the tip.

The stalling logic of IBD (see p2p_ibd_stalling.py) only works if the block download window
of 1024 blocks can't move. If there are fewer blocks left to download, a block that a peer
doesn't deliver is requested from additional peers instead.
"""

import time

from test_framework.blocktools import (
    create_block,
)
from test_framework.messages import (
    CBlockHeader,
    MSG_BLOCK,
    MSG_TYPE_MASK,
    msg_block,
    msg_headers,
)
from test_framework.p2p import (
    P2PDataStore,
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
        self.num_nodes = 1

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

    def run_test(self):
        self.prepare_blocks()
        self.test_near_tip_stalling_lowbandwidth()
        self.test_near_tip_stalling_block_received()
        self.test_near_tip_stalling()


if __name__ == '__main__':
    P2PTipStallingTest(__file__).main()
