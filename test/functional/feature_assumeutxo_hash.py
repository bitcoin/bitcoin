#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the AssumeUTXO commitment check during ordinary block validation."""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet import MiniWallet


START_HEIGHT = 199
SNAPSHOT_HEIGHT = 299
SNAPSHOT_HASH = "106b2c56233e378a824cf0d5ff2be42ed32c72f1605c9be288d00942908a40ac"


class AssumeutxoHashTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1

    def setup_network(self):
        self.add_nodes(1)
        self.start_nodes()

    def run_test(self):
        node = self.nodes[0]
        node.setmocktime(node.getblockheader(node.getbestblockhash())['time'])
        wallet = MiniWallet(node)

        expected = [f"verified UTXO commitment at height {SNAPSHOT_HEIGHT}: {SNAPSHOT_HASH}"]
        with node.assert_debug_log(expected):
            for offset in range(SNAPSHOT_HEIGHT - START_HEIGHT):
                if offset % 3 == 0:
                    wallet.send_self_transfer(from_node=node)
                self.generate(node, 1)

        with node.assert_debug_log(expected):
            self.restart_node(0, extra_args=["-reindex-chainstate"])
            assert_equal(node.getblockcount(), SNAPSHOT_HEIGHT)


if __name__ == '__main__':
    AssumeutxoHashTest(__file__).main()
