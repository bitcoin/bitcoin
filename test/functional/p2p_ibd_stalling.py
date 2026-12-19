#!/usr/bin/env python3
# Copyright (c) 2022-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""
Test stalling logic during IBD
"""

import time

from test_framework.blocktools import (
        create_block,
)
from test_framework.messages import (
        MSG_BLOCK,
        MSG_TYPE_MASK,
)
from test_framework.p2p import (
        CBlockHeader,
        msg_block,
        msg_headers,
        P2PDataStore,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
        assert_equal,
)


class P2PStaller(P2PDataStore):
    def __init__(self, stall_blocks):
        self.stall_blocks = stall_blocks
        super().__init__()

    def on_getdata(self, message):
        for inv in message.inv:
            self.getdata_requests.append(inv.hash)
            if (inv.type & MSG_TYPE_MASK) == MSG_BLOCK:
                if (inv.hash not in self.stall_blocks):
                    self.send_without_ping(msg_block(self.block_store[inv.hash]))

    def on_getheaders(self, message):
        pass


class P2PIBDStallingTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1

    def run_test(self):
        self.test_stalling()
        self.test_manual_peer_stalling()
        self.test_block_download_timeout()

    def test_stalling(self):
        NUM_BLOCKS = 1025
        NUM_PEERS = 5
        node = self.nodes[0]
        tip = int(node.getbestblockhash(), 16)
        blocks = []
        height = 1
        block_time = node.getblock(node.getbestblockhash())['time'] + 1
        self.log.info("Prepare blocks without sending them to the node")
        block_dict = {}
        for _ in range(NUM_BLOCKS):
            blocks.append(create_block(tip, height=height, ntime=block_time))
            blocks[-1].solve()
            tip = blocks[-1].hash_int
            block_time += 1
            height += 1
            block_dict[blocks[-1].hash_int] = blocks[-1]
        stall_index = 0
        second_stall_index = 500
        stall_blocks = [blocks[stall_index].hash_int, blocks[second_stall_index].hash_int]

        headers_message = msg_headers()
        headers_message.headers = [CBlockHeader(b) for b in blocks[:NUM_BLOCKS-1]]
        peers = []

        self.log.info("Check that a staller does not get disconnected if the 1024 block lookahead buffer is filled")
        node.setmocktime(int(time.time()) + 1)
        for id in range(NUM_PEERS):
            peers.append(node.add_outbound_p2p_connection(P2PStaller(stall_blocks), p2p_idx=id, connection_type="outbound-full-relay"))
            peers[-1].block_store = block_dict
            peers[-1].send_and_ping(headers_message)

        # Wait until all blocks are received (except for the stall blocks), so that no other blocks are in flight.
        self.wait_until(lambda: sum(len(peer['inflight']) for peer in node.getpeerinfo()) == len(stall_blocks))

        self.all_sync_send_with_ping(peers)
        # If there was a peer marked for stalling, it would get disconnected
        node.bumpmocktime(3)
        self.all_sync_send_with_ping(peers)
        assert_equal(node.num_test_p2p_connections(), NUM_PEERS)

        self.log.info("Check that increasing the window beyond 1024 blocks triggers stalling logic")
        headers_message.headers = [CBlockHeader(b) for b in blocks]
        with node.assert_debug_log(expected_msgs=['Stall started']):
            for p in peers:
                p.send_without_ping(headers_message)
            self.all_sync_send_with_ping(peers)

        self.log.info("Check that the stalling peer is disconnected after 2 seconds")
        node.bumpmocktime(3)
        peers[0].wait_for_disconnect()
        assert_equal(node.num_test_p2p_connections(), NUM_PEERS - 1)
        self.wait_until(lambda: self.is_block_requested(peers, stall_blocks[0]))
        # Make sure that SendMessages() is invoked, which assigns the missing block
        # to another peer and starts the stalling logic for them
        self.all_sync_send_with_ping(peers)

        self.log.info("Check that the stalling timeout gets doubled to 4 seconds for the next staller")
        # No disconnect after just 3 seconds
        node.bumpmocktime(3)
        self.all_sync_send_with_ping(peers)
        assert_equal(node.num_test_p2p_connections(), NUM_PEERS - 1)

        node.bumpmocktime(2)
        self.wait_until(lambda: sum(x.is_connected for x in node.p2ps) == NUM_PEERS - 2)
        self.wait_until(lambda: self.is_block_requested(peers, stall_blocks[0]))
        self.all_sync_send_with_ping(peers)

        self.log.info("Check that the stalling timeout gets doubled to 8 seconds for the next staller")
        # No disconnect after just 7 seconds
        node.bumpmocktime(7)
        self.all_sync_send_with_ping(peers)
        assert_equal(node.num_test_p2p_connections(), NUM_PEERS - 2)

        node.bumpmocktime(2)
        self.wait_until(lambda: sum(x.is_connected for x in node.p2ps) == NUM_PEERS - 3)
        self.wait_until(lambda: self.is_block_requested(peers, stall_blocks[0]))
        self.all_sync_send_with_ping(peers)

        self.log.info("Provide the first withheld block and check that stalling timeout gets reduced back to 2 seconds")
        with node.assert_debug_log(expected_msgs=['Decreased stalling timeout to 2 seconds'], unexpected_msgs=['Stall started']):
            for p in peers:
                if p.is_connected and (stall_blocks[0] in p.getdata_requests):
                    p.send_without_ping(msg_block(block_dict[stall_blocks[0]]))
            self.all_sync_send_with_ping(peers)

        self.log.info("Check that all outstanding blocks up to the second stall block get connected")
        self.wait_until(lambda: node.getblockcount() == second_stall_index)

    def test_manual_peer_stalling(self):
        self.log.info("Test that a manual peer is paused but not disconnected for stalling block download")
        BLOCK_DOWNLOAD_COOLDOWN = 2 * 60
        NUM_BLOCKS = 1025
        node = self.nodes[0]
        self.restart_node(0)
        tip = int(node.getbestblockhash(), 16)
        blocks = []
        initial_height = node.getblockcount()
        height = initial_height + 1
        block_time = node.getblock(node.getbestblockhash())['time'] + 1
        block_dict = {}
        for _ in range(NUM_BLOCKS):
            blocks.append(create_block(tip, height=height, ntime=block_time))
            blocks[-1].solve()
            tip = blocks[-1].hash_int
            block_time += 1
            height += 1
            block_dict[blocks[-1].hash_int] = blocks[-1]
        stall_block = blocks[0].hash_int

        headers_message = msg_headers()
        headers_message.headers = [CBlockHeader(b) for b in blocks]

        node.setmocktime(int(time.time()) + 1)

        self.log.info("Add a manual peer that stalls on block 0")
        manual_peer = node.add_outbound_p2p_connection(
            P2PStaller([stall_block]), p2p_idx=0, connection_type="manual")
        manual_peer.block_store = block_dict
        assert_equal(node.getpeerinfo()[0]['connection_type'], 'manual')

        # Send headers to manual peer first so it gets block 0 assigned.
        manual_peer.send_and_ping(headers_message)

        self.log.info("Add outbound peers that serve all blocks")
        outbound_peers = []
        for i in range(4):
            p = node.add_outbound_p2p_connection(
                P2PStaller([]), p2p_idx=i + 1, connection_type="outbound-full-relay")
            p.block_store = block_dict
            p.send_and_ping(headers_message)
            outbound_peers.append(p)

        all_peers = [manual_peer] + outbound_peers

        self.log.info("Wait until only the stall block remains in flight from the manual peer")
        self.wait_until(lambda: sum(len(peer['inflight']) for peer in node.getpeerinfo()) == 1)
        self.all_sync_send_with_ping(all_peers)
        assert_equal(manual_peer.getdata_requests.count(stall_block), 1)
        assert_equal(self.is_block_requested(outbound_peers, stall_block), False)

        self.log.info("Advance time past stalling timeout and pause block downloads from the manual peer")
        with node.assert_debug_log(["Pausing block downloads from stalling manual peer"]):
            node.bumpmocktime(3)
            manual_peer.sync_with_ping()

        assert_equal(manual_peer.is_connected, True)
        assert_equal(node.num_test_p2p_connections(), len(all_peers))
        assert_equal(manual_peer.getdata_requests.count(stall_block), 1)
        assert_equal(sum(len(peer['inflight']) for peer in node.getpeerinfo() if peer['connection_type'] == 'manual'), 0)

        self.log.info("Verify the released block is assigned to another peer")
        self.all_sync_send_with_ping(outbound_peers)
        self.wait_until(lambda: self.is_block_requested(outbound_peers, stall_block))

        self.log.info("Verify that IBD completes while the manual peer is paused")
        self.wait_until(lambda: node.getblockcount() == NUM_BLOCKS + initial_height)

        self.log.info("Verify the manual peer is not assigned blocks during the cooldown")
        post_cooldown_block = create_block(tip, height=height, ntime=block_time)
        post_cooldown_block.solve()
        manual_peer.block_store[post_cooldown_block.hash_int] = post_cooldown_block
        post_cooldown_headers = msg_headers()
        post_cooldown_headers.headers = [CBlockHeader(post_cooldown_block)]
        manual_peer.send_and_ping(post_cooldown_headers)
        assert_equal(post_cooldown_block.hash_int in manual_peer.getdata_requests, False)

        self.log.info("Verify the manual peer can request blocks after the cooldown")
        node.bumpmocktime(BLOCK_DOWNLOAD_COOLDOWN + 1)
        manual_peer.sync_with_ping()
        self.wait_until(lambda: post_cooldown_block.hash_int in manual_peer.getdata_requests)
        self.wait_until(lambda: node.getblockcount() == NUM_BLOCKS + initial_height + 1)

    def test_block_download_timeout(self):
        BLOCK_DOWNLOAD_TIMEOUT = 10 * 60  # One block interval, as there are no other peers to download from
        node = self.nodes[0]
        self.restart_node(0)
        tip = node.getblock(node.getbestblockhash())
        first_block = create_block(int(tip['hash'], 16), height=tip['height'] + 1, ntime=tip['time'] + 1)
        first_block.solve()
        second_block = create_block(first_block.hash_int, height=tip['height'] + 2, ntime=tip['time'] + 2)
        second_block.solve()
        blocks = [first_block, second_block]
        node.setmocktime(int(time.time()) + 1)

        def connect_staller():
            peer = node.add_outbound_p2p_connection(
                P2PStaller([b.hash_int for b in blocks]), p2p_idx=0, connection_type="outbound-full-relay")
            peer.send_and_ping(msg_headers([CBlockHeader(b) for b in blocks]))
            assert_equal(node.getpeerinfo()[0]['inflight'], [tip['height'] + 1, tip['height'] + 2])
            return peer

        def check_timeout(peer):
            peer.sync_with_ping()
            assert_equal(node.num_test_p2p_connections(), 1)
            with node.assert_debug_log([f"Timeout downloading block {first_block.hash_hex}"]):
                node.bumpmocktime(1)
                peer.wait_for_disconnect()
            self.wait_until(lambda: node.num_test_p2p_connections() == 0)

        self.log.info("Check that a peer not delivering any requested block is disconnected after the block download timeout")
        peer = connect_staller()
        node.bumpmocktime(BLOCK_DOWNLOAD_TIMEOUT)
        check_timeout(peer)

        self.log.info("Check that receiving a later block does not reset the timeout of the first block in flight")
        peer = connect_staller()
        node.bumpmocktime(BLOCK_DOWNLOAD_TIMEOUT)
        peer.send_and_ping(msg_block(second_block))
        assert_equal(node.getpeerinfo()[0]['inflight'], [tip['height'] + 1])
        check_timeout(peer)

    def all_sync_send_with_ping(self, peers):
        for p in peers:
            if p.is_connected:
                p.sync_with_ping()

    def is_block_requested(self, peers, hash):
        for p in peers:
            if p.is_connected and (hash in p.getdata_requests):
                return True
        return False


if __name__ == '__main__':
    P2PIBDStallingTest(__file__).main()
