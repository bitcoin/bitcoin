#!/usr/bin/env python3
# Copyright (c) 2018-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the getblockfilter RPC."""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal, assert_is_hex_string, assert_raises_rpc_error,
    )

FILTER_TYPES = ["basic"]

class GetBlockFilterTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [["-blockfilterindex"], []]

    def run_test(self):
        # Create two chains by disconnecting nodes 0 & 1, mining, then reconnecting
        self.disconnect_nodes(0, 1)

        self.generate(self.nodes[0], 3, sync_fun=self.no_op)
        self.generate(self.nodes[1], 4, sync_fun=self.no_op)

        assert_equal(self.nodes[0].getblockcount(), 3)
        chain0_hashes = [self.nodes[0].getblockhash(block_height) for block_height in range(4)]

        # Reorg node 0 to a new chain
        self.connect_nodes(0, 1)
        self.sync_blocks()

        assert_equal(self.nodes[0].getblockcount(), 4)
        chain1_hashes = [self.nodes[0].getblockhash(block_height) for block_height in range(4)]

        # Test getblockfilter returns a filter for all blocks and filter types on active chain
        for block_hash in chain1_hashes:
            for filter_type in FILTER_TYPES:
                result = self.nodes[0].getblockfilter(block_hash, filter_type)
                assert_is_hex_string(result['filter'])

        # Test getblockfilter returns a filter for all blocks and filter types on stale chain
        for block_hash in chain0_hashes:
            for filter_type in FILTER_TYPES:
                result = self.nodes[0].getblockfilter(block_hash, filter_type)
                assert_is_hex_string(result['filter'])

        # Test getblockfilter with unknown block
        bad_block_hash = "0123456789abcdef" * 4
        assert_raises_rpc_error(-5, "Block not found", self.nodes[0].getblockfilter, bad_block_hash, "basic")

        # Test getblockfilter for a known header before connecting its block
        block = self.generateblock(self.nodes[1], output="raw(55)", transactions=[], submit=False)
        self.nodes[0].submitheader(block["hex"][:160])

        # The header is known, but the block has never been connected
        assert_raises_rpc_error(
            -5, "Filter not found. Block was not connected to active chain.",
            self.nodes[0].getblockfilter, block["hash"], "basic",
        )

        # Test getblockfilter with undefined filter type
        genesis_hash = self.nodes[0].getblockhash(0)
        assert_raises_rpc_error(-5, "Unknown filtertype", self.nodes[0].getblockfilter, genesis_hash, "unknown")

        # Test rewinding across a parent whose height entry was overwritten before an unclean restart
        self.restart_node(0)
        self.nodes[0].invalidateblock(chain1_hashes[1])
        self.nodes[0].wait_for_index_sync()
        self.nodes[0].kill_process()
        self.start_node(0)
        assert_equal(self.nodes[0].getblockcount(), 4)
        self.nodes[1].invalidateblock(self.nodes[1].getbestblockhash())
        self.connect_nodes(0, 1)
        tip = self.generatetodescriptor(self.nodes[1], 2, "raw(55)", sync_fun=self.no_op)[-1]
        assert_equal(self.nodes[1].getbestblockhash(), tip)
        self.sync_blocks()
        assert_is_hex_string(self.nodes[0].getblockfilter(tip)['filter'])
        assert_is_hex_string(self.nodes[0].getblockfilter(chain0_hashes[1])['filter'])

        # Test getblockfilter fails on node without compact block filter index
        self.restart_node(0, extra_args=["-blockfilterindex=0"])
        for filter_type in FILTER_TYPES:
            assert_raises_rpc_error(-1, "Index is not enabled for filtertype {}".format(filter_type),
                                    self.nodes[0].getblockfilter, genesis_hash, filter_type)

        node = self.nodes[0]
        self.stop_node(0)
        (node.chain_path / "indexes" / "blockfilter" / "basic" / "fltr00000.dat").unlink()
        self.start_node(0)  # TODO: Startup must reject a committed tip whose filter is missing
        assert_raises_rpc_error(-32603, "Filter not found. This error is unexpected and indicates index corruption.", node.getblockfilter, tip)

if __name__ == '__main__':
    GetBlockFilterTest(__file__).main()
