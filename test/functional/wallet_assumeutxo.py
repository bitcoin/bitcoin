#!/usr/bin/env python3
# Copyright (c) 2023-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test wallet behavior after loading an AssumeUTXO snapshot."""

from test_framework.address import address_to_scriptpubkey
from test_framework.descriptors import descsum_create
from test_framework.messages import COIN
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error
from test_framework.wallet import MiniWallet
from test_framework.wallet_util import get_generate_key


START_HEIGHT = 199
SNAPSHOT_BASE_HEIGHT = 299
FINAL_HEIGHT = 399


class AssumeutxoTest(BitcoinTestFramework):
    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def set_test_params(self):
        self.num_nodes = 2
        self.rpc_timeout = 120

    def setup_network(self):
        self.add_nodes(self.num_nodes)
        snapshot_node = self.nodes[1]
        self.cleanup_folder(snapshot_node.blocks_path)
        self.cleanup_folder(snapshot_node.chain_path / "chainstate")
        self.start_nodes()
        source = self.nodes[0]
        for height in range(1, START_HEIGHT + 1):
            snapshot_node.submitheader(source.getblockheader(source.getblockhash(height), False))

    def run_test(self):
        source, snapshot_node = self.nodes
        wallet = MiniWallet(source)
        source.setmocktime(source.getblockheader(source.getbestblockhash())['time'])

        source.createwallet("w")
        w = source.get_wallet_rpc("w")
        w_address = w.getnewaddress()
        source.createwallet("w2")
        source.get_wallet_rpc("w2").backupwallet("backup_w2.dat")

        for i in range(SNAPSHOT_BASE_HEIGHT - START_HEIGHT):
            if i % 3 == 0:
                wallet.send_self_transfer(from_node=source)
            (block_hash,) = self.generate(source, 1, sync_fun=self.no_op)
            snapshot_node.submitheader(source.getblockheader(block_hash, False))

        w.backupwallet("backup_w.dat")
        snapshot = source.dumptxoutset("utxos.dat", "latest")
        assert_equal(snapshot['txoutset_hash'], "106b2c56233e378a824cf0d5ff2be42ed32c72f1605c9be288d00942908a40ac")

        w_script = address_to_scriptpubkey(w_address)
        for i in range(FINAL_HEIGHT - SNAPSHOT_BASE_HEIGHT):
            if i % 3 == 0:
                wallet.send_to(from_node=source, scriptPubKey=w_script, amount=COIN)
            self.generate(source, 1, sync_fun=self.no_op)

        self.restart_node(snapshot_node.index, extra_args=[f"-loadtxoutset={snapshot['path']}"])

        snapshot_node.restorewallet("w", "backup_w.dat")
        assert_equal(snapshot_node.getbalance(), 0)

        loading_error = "Wallet loading failed. Error loading wallet. Wallet requires blocks to be downloaded, but historical blocks are unavailable after loading an assumeutxo snapshot. Restart with -reindex to rebuild from genesis."
        assert_raises_rpc_error(-4, loading_error, snapshot_node.restorewallet, "w2", "backup_w2.dat")

        snapshot_node.createwallet("w1", disable_private_keys=True)
        w1 = snapshot_node.get_wallet_rpc("w1")
        key = get_generate_key()
        block_info = snapshot_node.getblockchaininfo()
        timestamp = 0
        result = w1.importdescriptors([{
            "desc": descsum_create(f"pkh({key.pubkey})"),
            "timestamp": timestamp,
            "label": "Descriptor import test",
        }])
        expected_error = f"Rescan failed for descriptor with timestamp {timestamp}. There was an error reading a block from time {block_info['time']}, which is after or within 7200 seconds of key creation, and could contain transactions pertaining to the desc. As a result, transactions and coins using this desc may not appear in the wallet. This error is caused by historical blocks that are unavailable after loading an assumeutxo snapshot. Restart with -reindex to rebuild them."
        assert_equal(result[0]['error']['message'], expected_error)

        rescan_error = "Failed to rescan historical blocks that are unavailable after loading an assumeutxo snapshot. Restart with -reindex to rebuild them."
        assert_raises_rpc_error(-1, rescan_error, w1.rescanblockchain, 100)

        self.connect_nodes(0, 1)
        self.sync_blocks(nodes=(source, snapshot_node))
        assert_equal(snapshot_node.get_wallet_rpc("w").getbalance(), 34)
        assert_raises_rpc_error(-4, loading_error, snapshot_node.restorewallet, "w2_retry", "backup_w2.dat")
        assert_raises_rpc_error(-1, rescan_error, w1.rescanblockchain, 100)


if __name__ == '__main__':
    AssumeutxoTest(__file__).main()
