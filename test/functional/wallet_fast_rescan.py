#!/usr/bin/env python3
# Copyright (c) 2022-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test that fast rescan using block filters for descriptor wallets detects
   top-ups correctly and finds the same transactions as the slow variant."""
import os
import sys
import time

from test_framework.address import address_to_scriptpubkey
from test_framework.descriptors import descsum_create
from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import TestNode
from test_framework.util import assert_equal, assert_greater_than
from test_framework.wallet import MiniWallet
from test_framework.wallet_util import get_generate_key


KEYPOOL_SIZE = 100   # smaller than default size to speed-up test
NUM_BLOCKS = 7       # number of blocks to mine


class WalletFastRescanTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.extra_args = [[f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=1']]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def get_wallet_txids(self, node: TestNode, wallet_name: str) -> list[str]:
        w = node.get_wallet_rpc(wallet_name)
        txs = w.listtransactions('*', 1000000)
        return [tx['txid'] for tx in txs]

    def test_fast_rescan(self):
        node = self.nodes[0]
        funding_wallet = MiniWallet(node)

        self.log.info("Create descriptor wallet, import non-range descriptor, and backup wallet")
        WALLET_BACKUP_FILENAME = node.datadir_path / 'wallet.bak'
        node.createwallet(wallet_name='topup_test')
        w = node.get_wallet_rpc('topup_test')
        fixed_key = get_generate_key()
        w.importdescriptors([{"desc": descsum_create(f"wpkh({fixed_key.privkey})"), "timestamp": "now"}])

        descriptors = w.listdescriptors()['descriptors']
        non_ranged_descs = [desc for desc in descriptors if 'range' not in desc]
        assert_equal(len(non_ranged_descs), 1)

        # backup the wallet here so that the restorations later are unaware of the below transactions
        w.backupwallet(WALLET_BACKUP_FILENAME)

        expected_wallet_txids = []
        fast_rescan_messages = []

        self.log.info("Create, broadcast & mine tx sending to non-ranged descriptor")
        addr = w.deriveaddresses(non_ranged_descs[0]['desc'])[0]
        spk = address_to_scriptpubkey(addr)
        self.log.debug(f"-> fixed non-range descriptor address {addr}")
        send_result = funding_wallet.send_to(from_node=node, scriptPubKey=spk, amount=10000)
        expected_wallet_txids.extend([send_result["txid"]])
        generated_block = self.generateblock(node, output="raw(42)", transactions=[send_result["txid"]])
        fast_rescan_messages.append(f"Fast rescan: inspect block {node.getblockcount()} [{generated_block['hash']}] (filter matched)")

        def get_descriptor_end_range(desc_str):
            for descriptor in w.listdescriptors()['descriptors']:
                if descriptor['desc'] == desc_str:
                    return descriptor['range'][1]
            raise AssertionError(f"Descriptor not found: {desc_str}")

        self.log.info("Create, broadcast & mine txs sending to end range address of each descriptor, triggering top-ups")
        for _ in range(1, NUM_BLOCKS-1):
            block_tx_ids = []
            # Get descriptors with updated ranges
            ranged_descs = [desc for desc in w.listdescriptors()['descriptors'] if 'range' in desc]

            for desc_info in ranged_descs:
                desc_str = desc_info['desc']
                start_range, end_range = desc_info['range']
                addr = w.deriveaddresses(desc_str, [end_range, end_range])[0]
                spk = address_to_scriptpubkey(addr)

                self.log.debug(f"-> range [{start_range},{end_range}], last address {addr}")
                send_result = funding_wallet.send_to(from_node=node, scriptPubKey=spk, amount=10000)
                # Assert that the end range has increased post transaction broadcast because of top-ups
                assert_greater_than(get_descriptor_end_range(desc_str), end_range)
                block_tx_ids.append(send_result["txid"])

            expected_wallet_txids.extend(block_tx_ids)
            generated_block = self.generateblock(node, output="raw(42)", transactions=block_tx_ids)
            fast_rescan_messages.append(f"Fast rescan: inspect block {node.getblockcount()} [{generated_block['hash']}] (filter matched)")

        # wallet w (topup_test) is not required to be loaded from here on, unload so that it
        # doesn't needlessly process block generation notifications in the background
        w.unloadwallet()

        self.log.info("Create, broadcast & mine tx unrelated to the wallet")
        send_result = funding_wallet.send_self_transfer(from_node=node)
        # Not storing the fast rescan message in the last block because it contains wallet-unrelated
        # transactions - this block may or may not be fetched due to block filters false positives.
        self.generateblock(node, output="raw(42)", transactions=[send_result['txid']])

        self.log.info("Import wallet backup with block filter index")
        with node.assert_debug_log(['(fast variant using block filters)', *fast_rescan_messages]):
            node.restorewallet('rescan_fast', WALLET_BACKUP_FILENAME)
        txids_fast = self.get_wallet_txids(node, 'rescan_fast')

        self.log.info(" with parallel fast scan")
        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=4'])
        with node.assert_debug_log(['fast variant using block filters (4 threads)', *fast_rescan_messages]):
            node.restorewallet('rescan_fast_par', WALLET_BACKUP_FILENAME)
        txids_fast_par = self.get_wallet_txids(node, 'rescan_fast_par')

        self.log.info("Import non-active descriptors with block filter index")
        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=1'])
        node.createwallet(wallet_name='rescan_fast_nonactive', disable_private_keys=True, blank=True)
        with node.assert_debug_log(['(fast variant using block filters)', *fast_rescan_messages]):
            w = node.get_wallet_rpc('rescan_fast_nonactive')
            w.importdescriptors([{"desc": descriptor['desc'], "timestamp": 0} for descriptor in descriptors])
        txids_fast_nonactive = self.get_wallet_txids(node, 'rescan_fast_nonactive')

        self.log.info(" with parallel fast scan")
        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=4'])
        node.createwallet(wallet_name='rescan_fast_nonactive_par', disable_private_keys=True, blank=True)
        with node.assert_debug_log(['fast variant using block filters (4 threads)', *fast_rescan_messages]):
            w = node.get_wallet_rpc('rescan_fast_nonactive_par')
            w.importdescriptors([{"desc": descriptor['desc'], "timestamp": 0} for descriptor in descriptors])
        txids_fast_nonactive_par = self.get_wallet_txids(node, 'rescan_fast_nonactive_par')

        self.log.info("Rescan in parallel when loading wallets on startup")
        # Mine blocks the unloaded wallet misses, so it rescans when loaded on startup.
        # Short rescans use fewer threads, so mine enough for all 4.
        for _ in range(NUM_BLOCKS):
            self.generateblock(node, output="raw(42)", transactions=[])
        with node.assert_debug_log(['fast variant using block filters (4 threads)']):
            self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=4', '-wallet=rescan_fast_par'])
        assert_equal(node.getblockchaininfo()['initialblockdownload'], False)

        self.log.info("Rescan serially during IBD")
        # A tip older than the maximum tip age puts the node in IBD.
        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=4', '-wallet=rescan_fast_par', f'-mocktime={int(time.time()) + 2 * 24 * 60 * 60}'])
        assert_equal(node.getblockchaininfo()['initialblockdownload'], True)
        with node.assert_debug_log(['fast variant using block filters, -walletpar ignored during IBD'], unexpected_msgs=['threads)']):
            node.get_wallet_rpc('rescan_fast_par').rescanblockchain()

        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=0'])
        self.log.info("Import wallet backup w/o block filter index")
        with node.assert_debug_log(['slow variant inspecting all blocks']):
            node.restorewallet("rescan_slow", WALLET_BACKUP_FILENAME)
        txids_slow = self.get_wallet_txids(node, 'rescan_slow')

        self.log.info("Import non-active descriptors w/o block filter index")
        node.createwallet(wallet_name='rescan_slow_nonactive', disable_private_keys=True, blank=True)
        with node.assert_debug_log(['slow variant inspecting all blocks']):
            w = node.get_wallet_rpc('rescan_slow_nonactive')
            w.importdescriptors([{"desc": descriptor['desc'], "timestamp": 0} for descriptor in descriptors])
        txids_slow_nonactive = self.get_wallet_txids(node, 'rescan_slow_nonactive')

        self.log.info("Verify that all rescans found the same txs in slow and fast variants")
        expected_wallet_txids.sort()
        assert_equal(sorted(txids_slow), expected_wallet_txids)
        assert_equal(sorted(txids_fast), expected_wallet_txids)
        assert_equal(sorted(txids_fast_par), expected_wallet_txids)
        assert_equal(sorted(txids_slow_nonactive), expected_wallet_txids)
        assert_equal(sorted(txids_fast_nonactive), expected_wallet_txids)
        assert_equal(sorted(txids_fast_nonactive_par), expected_wallet_txids)

    def test_thread_creation_failure(self):
        if sys.platform != "linux":
            self.log.info("Skip thread creation failure test: requires Linux resource.prlimit")
            return
        if os.getuid() == 0:
            self.log.info("Skip thread creation failure test: RLIMIT_NPROC does not restrict root")
            return
        import resource

        self.log.info("Rescan serially if the worker threads cannot be created")
        node = self.nodes[0]
        self.restart_node(0, [f'-keypool={KEYPOOL_SIZE}', '-blockfilterindex=1', '-walletpar=4'])
        node.createwallet('rescan_thread_failure')
        w = node.get_wallet_rpc('rescan_thread_failure')
        address = w.getnewaddress()
        w.unloadwallet()

        # Mine blocks the unloaded wallet misses, enough for the rescan to use more than one thread.
        block_hashes = self.generatetoaddress(node, NUM_BLOCKS, address)
        expected_txids = sorted(node.getblock(block_hash)['tx'][0] for block_hash in block_hashes)
        node.wait_for_index_sync()

        limits = resource.prlimit(node.process.pid, resource.RLIMIT_NPROC)
        try:
            # Deny new threads only in the running node. Its existing threads remain usable.
            resource.prlimit(node.process.pid, resource.RLIMIT_NPROC, (0, limits[1]))
            with node.assert_debug_log(['falling back to serial scanning', '(fast variant using block filters)']):
                node.loadwallet('rescan_thread_failure')
        finally:
            resource.prlimit(node.process.pid, resource.RLIMIT_NPROC, limits)
        assert_equal(sorted(self.get_wallet_txids(node, 'rescan_thread_failure')), expected_txids)

        self.log.info("The wallet can be unloaded and loaded again")
        w.unloadwallet()
        node.loadwallet('rescan_thread_failure')
        assert_equal(sorted(self.get_wallet_txids(node, 'rescan_thread_failure')), expected_txids)

    def run_test(self):
        self.test_fast_rescan()
        self.test_thread_creation_failure()


if __name__ == '__main__':
    WalletFastRescanTest(__file__).main()
