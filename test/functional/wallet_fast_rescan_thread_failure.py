#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://www.opensource.org/licenses/mit-license.php.
"""Fall back to serial rescanning if wallet filter workers cannot be created."""

import os
import sys

from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal


class WalletFastRescanThreadFailureTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.wallet_names = []
        self.extra_args = [["-blockfilterindex=1", "-walletpar=4"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()
        if sys.platform != "linux":
            raise SkipTest("Requires Linux resource.prlimit and RLIMIT_NPROC thread limits")
        if os.getuid() == 0:
            raise SkipTest("RLIMIT_NPROC does not restrict root")

    def run_test(self):
        import resource

        node = self.nodes[0]
        self.generateblock(node, output="raw(51)", transactions=[])
        assert_equal(node.getblockchaininfo()["initialblockdownload"], False)

        node.createwallet("rescan", load_on_startup=False)
        wallet = node.get_wallet_rpc("rescan")
        address = wallet.getnewaddress()
        wallet.unloadwallet()

        # This payment must be discovered by the rescan during wallet loading.
        block_hash = self.generatetoaddress(node, 1, address)[0]
        coinbase_txid = node.getblock(block_hash)["tx"][0]
        node.wait_for_index_sync()

        self.log.info("Deny new threads only in the running node, then load the wallet")
        limits = resource.prlimit(node.process.pid, resource.RLIMIT_NPROC)
        try:
            # Existing RPC threads remain usable. Other processes retain their
            # limits, and no threads need to be created to perform a serial scan.
            resource.prlimit(node.process.pid, resource.RLIMIT_NPROC, (0, limits[1]))
            with node.assert_debug_log([
                "falling back to serial scanning",
                "(fast variant using block filters)",
            ]):
                node.loadwallet("rescan")
        finally:
            resource.prlimit(node.process.pid, resource.RLIMIT_NPROC, limits)

        assert_equal(node.listwallets(), ["rescan"])
        assert_equal(wallet.gettransaction(coinbase_txid)["confirmations"], 1)

        self.log.info("The wallet can be unloaded and loaded again")
        wallet.unloadwallet()
        assert_equal(node.listwallets(), [])
        node.loadwallet("rescan")
        assert_equal(wallet.gettransaction(coinbase_txid)["confirmations"], 1)


if __name__ == "__main__":
    WalletFastRescanThreadFailureTest(__file__).main()
