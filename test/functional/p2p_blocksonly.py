#!/usr/bin/env python3
# Copyright (c) 2019-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test p2p blocksonly mode & block-relay-only connections."""

import time

from test_framework.blocktools import create_block
from test_framework.messages import (
    CBlockHeader,
    msg_getdata,
    msg_headers,
    msg_tx,
    msg_inv,
    CInv,
    MSG_WTX,
)
from test_framework.p2p import P2PInterface, P2PTxInvStore
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, ensure_for
from test_framework.wallet import MiniWallet


class P2PBlocksOnly(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.extra_args = [["-blocksonly"]]

    def run_test(self):
        self.miniwallet = MiniWallet(self.nodes[0])

        self.blocksonly_mode_tests()
        self.blocks_relay_conn_tests()
        self.blockdownload_timeout_scaling_tests()

    def blocksonly_mode_tests(self):
        self.log.info("Tests with node running in -blocksonly mode")
        assert_equal(self.nodes[0].getnetworkinfo()['localrelay'], False)

        self.nodes[0].add_p2p_connection(P2PInterface())
        tx, txid, wtxid, tx_hex = self.check_p2p_tx_violation()

        self.log.info('Check that tx invs also violate the protocol')
        self.nodes[0].add_p2p_connection(P2PInterface())
        with self.nodes[0].assert_debug_log(['transaction (0000000000000000000000000000000000000000000000000000000000001234) inv sent in violation of protocol, disconnecting peer']):
            self.nodes[0].p2ps[0].send_without_ping(msg_inv([CInv(t=MSG_WTX, h=0x1234)]))
            self.nodes[0].p2ps[0].wait_for_disconnect()
            del self.nodes[0].p2ps[0]

        self.log.info('Check that txs from rpc are not rejected and relayed to other peers')
        tx_relay_peer = self.nodes[0].add_p2p_connection(P2PInterface())
        assert_equal(self.nodes[0].getpeerinfo()[0]['relaytxes'], True)

        assert_equal(self.nodes[0].testmempoolaccept([tx_hex])[0]['allowed'], True)
        with self.nodes[0].assert_debug_log(['received getdata for: wtx {} peer'.format(wtxid)]):
            self.nodes[0].sendrawtransaction(tx_hex)
            tx_relay_peer.wait_for_tx(txid)
            assert_equal(self.nodes[0].getmempoolinfo()['size'], 1)

        self.log.info("Restarting node 0 with relay permission and blocksonly")
        self.restart_node(0, ["-persistmempool=0", "-whitelist=relay@127.0.0.1", "-blocksonly"])
        assert_equal(self.nodes[0].getrawmempool(), [])
        first_peer = self.nodes[0].add_p2p_connection(P2PInterface())
        second_peer = self.nodes[0].add_p2p_connection(P2PInterface())
        peer_1_info = self.nodes[0].getpeerinfo()[0]
        assert_equal(peer_1_info['permissions'], ['relay'])
        assert_equal(first_peer.relay, 1)
        peer_2_info = self.nodes[0].getpeerinfo()[1]
        assert_equal(peer_2_info['permissions'], ['relay'])
        assert_equal(self.nodes[0].testmempoolaccept([tx_hex])[0]['allowed'], True)

        self.log.info('Check that the tx from first_peer with relay-permission is relayed to others (ie.second_peer)')
        with self.nodes[0].assert_debug_log(["received getdata"]):
            # Note that normally, first_peer would never send us transactions since we're a blocksonly node.
            # By activating blocksonly, we explicitly tell our peers that they should not send us transactions,
            # and Bitcoin Core respects that choice and will not send transactions.
            # But if, for some reason, first_peer decides to relay transactions to us anyway, we should relay them to
            # second_peer since we gave relay permission to first_peer.
            # See https://github.com/bitcoin/bitcoin/issues/19943 for details.
            first_peer.send_without_ping(msg_tx(tx))
            self.log.info('Check that the peer with relay-permission is still connected after sending the transaction')
            assert_equal(first_peer.is_connected, True)
            second_peer.wait_for_tx(txid)
            assert_equal(self.nodes[0].getmempoolinfo()['size'], 1)
        self.log.info("Relay-permission peer's transaction is accepted and relayed")

        self.nodes[0].disconnect_p2ps()
        self.generate(self.nodes[0], 1)

    def blocks_relay_conn_tests(self):
        self.log.info('Tests with node in normal mode with block-relay-only connections')
        self.restart_node(0, ["-noblocksonly"])  # disables blocks only mode
        assert_equal(self.nodes[0].getnetworkinfo()['localrelay'], True)

        # Ensure we disconnect if a block-relay-only connection sends us a transaction
        self.nodes[0].add_outbound_p2p_connection(P2PInterface(), p2p_idx=0, connection_type="block-relay-only")
        assert_equal(self.nodes[0].getpeerinfo()[0]['relaytxes'], False)
        _, _, wtxid, tx_hex = self.check_p2p_tx_violation()

        self.log.info("Tests with node in normal mode with block-relay-only connection, sending an inv")
        conn = self.nodes[0].add_outbound_p2p_connection(P2PInterface(), p2p_idx=0, connection_type="block-relay-only")
        assert_equal(self.nodes[0].getpeerinfo()[0]['relaytxes'], False)
        self.check_p2p_inv_violation(conn)

        self.log.info(
            "Check that getdata(tx) from a block-relay-only connection is ignored"
        )
        conn = self.nodes[0].add_outbound_p2p_connection(
            P2PInterface(), p2p_idx=0, connection_type="block-relay-only"
        )
        conn.send_and_ping(msg_getdata([CInv(t=MSG_WTX, h=0x12345)]))
        assert_equal(self.nodes[0].getpeerinfo()[0]["relaytxes"], False)
        assert "notfound" not in conn.last_message

        self.log.info("Check that txs from RPC are not sent to blockrelay connection")
        conn = self.nodes[0].add_outbound_p2p_connection(P2PTxInvStore(), p2p_idx=1, connection_type="block-relay-only")
        tx_relay_peer = self.nodes[0].add_outbound_p2p_connection(P2PTxInvStore(), p2p_idx=2, connection_type="outbound-full-relay")

        self.nodes[0].sendrawtransaction(tx_hex)

        # Bump time forward to ensure m_next_inv_send_time timer pops
        self.nodes[0].setmocktime(int(time.time()) + 60)

        tx_relay_peer.sync_with_ping()
        conn.sync_with_ping()
        assert int(wtxid, 16) in tx_relay_peer.get_invs()
        assert int(wtxid, 16) not in conn.get_invs()

    def blockdownload_timeout_scaling_tests(self):
        def check_scaling_per_mode(mode, no_scaling, tx_relay, ibd):
            self.log.info("Testing block download timeout scaling with " + mode + " and ibd=" + str(ibd))

            if ibd:
                self.restart_node(0, extra_args=[mode, "-minimumchainwork=0xffff"])
                assert self.nodes[0].getblockchaininfo()["initialblockdownload"]
            else:
                self.restart_node(0, extra_args=[mode])
                assert not self.nodes[0].getblockchaininfo()["initialblockdownload"]

            node = self.nodes[0]
            assert_equal(node.getnetworkinfo()['localrelay'], tx_relay)

            first_peer = node.add_p2p_connection(P2PInterface())
            second_peer = node.add_p2p_connection(P2PInterface())

            best_block = node.getbestblockhash()
            tip = int(best_block, 16)
            tip_height = node.getblockcount()
            best_block_time = node.getblock(best_block)['time']
            block1 = create_block(tip, height=tip_height + 1, ntime=best_block_time + 1)
            block1.solve()
            block2 = create_block(block1.hash_int, height=tip_height + 2, ntime=best_block_time + 2)
            block2.solve()

            with node.assert_debug_log(["Requesting block " + block1.hash_hex]):
                first_peer.send_and_ping(msg_headers(headers=[CBlockHeader(block1)]))

            with node.assert_debug_log(["Requesting block " + block2.hash_hex]):
                second_peer.send_and_ping(msg_headers(headers=[CBlockHeader(block2)]))

            # Bump mocktime to just above 10 minutes.
            node.setmocktime(int(time.time()) + 620)

            def peers_disconnected():
                self.wait_until(lambda: len(node.getpeerinfo()) == 0)

            # If this mode disables timeout scaling, both peers should be disconnected.
            if no_scaling:
                peers_disconnected()
                return

            ensure_for(duration=5, f=lambda: len(node.getpeerinfo()) == 2)

            # Bumping again to above 15 minutes should cause both nodes to disconnect
            node.setmocktime(int(time.time()) + 920)
            peers_disconnected()

        for mode, no_scaling, tx_relay, ibd in [("-noblocksonly", True, True, False),
                                                ("-noblocksonly", False, True, True),
                                                ("-blocksonly", True, False, False),
                                                ("-blocksonly", False, False, True),
                                                ("-lowbandwidth", False, False, False),
                                                ("-lowbandwidth", False, False, True)]:
            check_scaling_per_mode(mode, no_scaling, tx_relay, ibd)

    def check_p2p_inv_violation(self, peer):
        self.log.info("Check that tx-invs from P2P are rejected and result in disconnect")
        with self.nodes[0].assert_debug_log(["inv sent in violation of protocol, disconnecting peer"]):
            peer.send_without_ping(msg_inv([CInv(t=MSG_WTX, h=0x12345)]))
            peer.wait_for_disconnect()
        self.nodes[0].disconnect_p2ps()

    def check_p2p_tx_violation(self):
        self.log.info('Check that txs from P2P are rejected and result in disconnect')
        spendtx = self.miniwallet.create_self_transfer()

        with self.nodes[0].assert_debug_log(['transaction sent in violation of protocol, disconnecting peer=0']):
            self.nodes[0].p2ps[0].send_without_ping(msg_tx(spendtx['tx']))
            self.nodes[0].p2ps[0].wait_for_disconnect()
            assert_equal(self.nodes[0].getmempoolinfo()['size'], 0)
        self.nodes[0].disconnect_p2ps()

        return spendtx['tx'], spendtx['txid'], spendtx['wtxid'], spendtx['hex']


if __name__ == '__main__':
    P2PBlocksOnly(__file__).main()
