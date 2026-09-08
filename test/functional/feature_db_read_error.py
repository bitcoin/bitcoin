#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.

"""Test corruption behavior on coin and index point-read paths."""
import http.client
import subprocess

from test_framework.authproxy import JSONRPCException
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal


class DBReadErrorTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.extra_args = [[], ['-txindex=1']]

    def setup_network(self):
        self.setup_nodes()

    @staticmethod
    def corrupt_tables(node, directory):
        table_paths = list((node.chain_path / directory).glob('*.ldb'))
        assert table_paths
        for table_path in table_paths:
            with open(table_path, 'r+b') as f:
                file_size = table_path.stat().st_size
                # Hit data blocks in the middle and leave the footer intact, so the database still opens
                for offset in (file_size // 3, file_size // 2, file_size * 2 // 3):
                    f.seek(offset)
                    f.write(b'\xff')

    def trigger_read_error(self, index, directory, read_tx, *, extra_args=None):
        node = self.nodes[index]
        self.stop_node(index)  # Clear the block cache before corruption, including on 32-bit systems
        self.corrupt_tables(node, directory)
        self.start_node(index, extra_args=extra_args)
        with node.assert_debug_log(['LevelDB read failure']):
            try:
                for height in range(1, node.getblockcount() + 1):
                    read_tx(node, node.getblock(node.getblockhash(height))['tx'][0])
            except JSONRPCException as e:
                assert_equal(e.error['code'], -1)
                assert 'Fatal LevelDB error' in e.error['message']
            except (subprocess.CalledProcessError, http.client.CannotSendRequest, ConnectionError):
                pass  # Aborting closes the RPC connection

    def run_test(self):
        self.log.info('Corrupt chainstate and trigger a read through gettxout')
        self.trigger_read_error(0, 'chainstate', lambda node, txid: node.gettxout(txid, 0), extra_args=['-checklevel=0'])
        self.nodes[0].wait_until_stopped(expected_ret_code=[-6, 3, 0xC0000409], expected_stderr="Error: Error reading from database, shutting down.")

        self.log.info('Build txindex and corrupt its tables')
        self.restart_node(1)  # Log recovery on startup writes the index from the WAL into a .ldb table
        self.trigger_read_error(1, 'indexes/txindex', lambda node, txid: node.getrawtransaction(txid))
        assert self.nodes[1].process.poll() is None  # TODO: Abort on runtime index read errors


if __name__ == '__main__':
    DBReadErrorTest(__file__).main()
