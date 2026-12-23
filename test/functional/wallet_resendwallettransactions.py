#!/usr/bin/env python3
# Copyright (c) 2017-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test that the wallet resends transactions periodically."""
import time

from test_framework.address import address_to_scriptpubkey
from test_framework.messages import DEFAULT_MEMPOOL_EXPIRY_HOURS
from test_framework.p2p import (
    P2PDataStore,
    P2PTxInvStore,
)
from test_framework.rpc_error_codes import RPC_INVALID_ADDRESS_OR_KEY
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)
from test_framework.wallet import MiniWallet

# 36 hours is the upper limit of the resend timer, see CWallet::SetNextResend()
RESEND_TIMER_LIMIT = 36 * 60 * 60


class ResendWalletTransactionsTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.noban_tx_relay = True  # Needed due to mocktime

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def test_manual_rebroadcast(self):
        self.log.info("Testing manual rebroadcast")
        self.nodes[0].createwallet("manual")
        wallet = self.nodes[0].get_wallet_rpc("manual")
        def_wallet = self.nodes[0].get_wallet_rpc(self.default_wallet_name)

        def_wallet.sendtoaddress(wallet.getnewaddress(), 1)
        self.generate(self.nodes[0], 1)

        txid1 = def_wallet.sendtoaddress(wallet.getnewaddress(), 1)
        wtxid1 = def_wallet.gettransaction(txid1)["wtxid"]
        txid2 = wallet.sendtoaddress(def_wallet.getnewaddress(), 0.5)
        wtxid2 = wallet.gettransaction(txid2)["wtxid"]

        self.nodes[0].syncwithvalidationinterfacequeue()

        peer = self.nodes[0].add_p2p_connection(P2PTxInvStore())

        with self.nodes[0].assert_debug_log(expected_msgs=[f"Submitting wtx {txid1} to mempool and for broadcast to peers", f"Submitting wtx {txid2} to mempool and for broadcast to peers"]):
            wallet.rebroadcastwallettx(txid1)
            wallet.rebroadcastwallettx(txid2)
            peer.wait_for_broadcast([wtxid1, wtxid2])

    def run_test(self):
        node = self.nodes[0]  # alias

        peer_first = node.add_p2p_connection(P2PTxInvStore())

        self.log.info("Create a new transaction and wait until it's broadcast")
        parent_utxo, indep_utxo = node.listunspent()[:2]
        addr = node.getnewaddress()
        txid = node.send(outputs=[{addr: 1}], inputs=[parent_utxo])["txid"]

        # Can take a few seconds due to transaction trickling
        peer_first.wait_for_broadcast([txid])

        # Add a second peer since txs aren't rebroadcast to the same peer (see m_tx_inventory_known_filter)
        peer_second = node.add_p2p_connection(P2PTxInvStore())

        self.log.info("Create a block")
        # Create and submit a block without the transaction.
        # Transactions are only rebroadcast if there has been a block at least five minutes
        # after the last time we tried to broadcast. Use mocktime and give an extra minute to be sure.
        block_time = int(time.time()) + 6 * 60
        node.setmocktime(block_time)
        self.generateblock(node, output="raw(55)", transactions=[])

        # Set correct m_best_block_time, which is used in ResubmitWalletTransactions
        node.syncwithvalidationinterfacequeue()
        now = int(time.time())

        # Transaction should not be rebroadcast within first 12 hours
        # Leave 2 mins for buffer
        twelve_hrs = 12 * 60 * 60
        two_min = 2 * 60
        node.setmocktime(now + twelve_hrs - two_min)
        node.mockscheduler(60)  # Tell scheduler to call MaybeResendWalletTxs now
        assert_equal(int(txid, 16) in peer_second.get_invs(), False)

        self.log.info("Bump time & check that transaction is rebroadcast")
        # Transaction should be rebroadcast approximately 24 hours in the future,
        # but can range from 12-36. So bump 36 hours to be sure.
        with node.assert_debug_log(['resubmit 1 unconfirmed transactions']):
            node.setmocktime(now + RESEND_TIMER_LIMIT)
            # Tell scheduler to call MaybeResendWalletTxs now.
            node.mockscheduler(60)
            peer_second.wait_for_broadcast([txid])

        self.log.info("Chain of unconfirmed not-in-mempool txs are rebroadcast")
        # We cannot predict the ordering in mapWallet of parent and child, so
        # try a few times to get both.
        evict_time = 0
        for _ in range(10):
            child_inputs = [{"txid": txid, "vout": 0}]
            child_txid = node.sendall(recipients=[addr], inputs=child_inputs)["txid"]
            # Get the child tx's info for manual bumping
            entry_time = node.getmempoolentry(child_txid)["time"]

            # tx must be at least 5 minutes older than the last block to be rebroadcast
            block_time = entry_time + 5 * 60 + 1
            node.setmocktime(block_time)
            self.generateblock(node, output="raw(55)", transactions=[])
            # Set correct m_best_block_time, which is used in ResubmitWalletTransactions
            node.syncwithvalidationinterfacequeue()

            evict_time = block_time + 60 * 60 * DEFAULT_MEMPOOL_EXPIRY_HOURS + 5
            # Flush out currently scheduled resubmit attempt now so that there can't be one right between eviction and check.
            with node.assert_debug_log(['resubmit 2 unconfirmed transactions'], timeout=2):
                node.setmocktime(evict_time)
                node.mockscheduler(60)

            # Evict these txs from the mempool
            indep_send = node.send(outputs=[{node.getnewaddress(): 1}], inputs=[indep_utxo])
            node.getmempoolentry(indep_send["txid"])
            assert_raises_rpc_error(RPC_INVALID_ADDRESS_OR_KEY, "Transaction not in mempool", node.getmempoolentry, txid)
            assert_raises_rpc_error(RPC_INVALID_ADDRESS_OR_KEY, "Transaction not in mempool", node.getmempoolentry, child_txid)

            # Rebroadcast and check that parent and child are both in the mempool
            with node.assert_debug_log(['resubmit 2 unconfirmed transactions'], timeout=2):
                node.setmocktime(evict_time + RESEND_TIMER_LIMIT)
                node.mockscheduler(60)
            node.getmempoolentry(txid)
            node.getmempoolentry(child_txid)

            # clear mempool
            self.generate(node, 1)
            parent_utxo, indep_utxo = node.listunspent()[:2]
            txid = node.send(outputs=[{addr: 1}], inputs=[parent_utxo])["txid"]

        self.log.info("Test rebroadcast of transactions received by others")
        # clear mempool
        self.generate(node, 1)
        self.log.info("A MiniWallet sends a tx to the node over P2P")
        mini_wallet = MiniWallet(node)
        recv_tx = mini_wallet.create_self_transfer()["tx"]
        recv_tx.vout[0].scriptPubKey = address_to_scriptpubkey(node.getnewaddress())
        recv_wtxid = recv_tx.wtxid_hex
        sender_peer = node.add_p2p_connection(P2PDataStore())
        sender_peer.send_txs_and_test([recv_tx], node)
        node.syncwithvalidationinterfacequeue()

        wallet_tx = node.gettransaction(recv_tx.txid_hex)
        assert_equal(wallet_tx["confirmations"], 0)

        self.log.info("Create a block without the transaction")
        node.bumpmocktime(6 * 60)
        self.generateblock(node, output="raw(55)", transactions=[])
        node.syncwithvalidationinterfacequeue()

        self.log.info("Connect p2p who hasn't seen the tx")
        peer = node.add_p2p_connection(P2PTxInvStore())

        self.log.info("Check that rebroadcast happens after 36 hours")
        with node.assert_debug_log(['resubmit 1 unconfirmed transactions']):
            node.bumpmocktime(RESEND_TIMER_LIMIT)
            node.mockscheduler(60)
            peer.wait_for_broadcast([recv_wtxid])

        self.test_manual_rebroadcast()

if __name__ == '__main__':
    ResendWalletTransactionsTest(__file__).main()
