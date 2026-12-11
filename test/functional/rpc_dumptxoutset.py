#!/usr/bin/env python3
# Copyright (c) 2019-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the generation of UTXO snapshots using `dumptxoutset`.
"""

from test_framework.blocktools import COINBASE_MATURITY
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
    sha256sum_file,
)


class DumptxoutsetTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1

    def test_rollback_exports(self, snapshot, snapshot_digest):
        node = self.nodes[0]
        blocks = self.generate(node, 10)

        def check_rollback(filename, *args, **kwargs):
            path = node.chain_path / filename
            result = node.dumptxoutset(filename, *args, **kwargs)
            assert_equal(result, {**snapshot, 'path': str(path)})
            assert_equal(sha256sum_file(path), snapshot_digest)
            assert_equal(node.getbestblockhash(), blocks[-1])

        check_rollback("rollback_hash.dat", "rollback", {"rollback": snapshot['base_hash']})

        # Fork from the exported block, then return to the longer branch.
        node.invalidateblock(blocks[0])
        node.setmocktime(0)  # Avoid regenerating the same blocks.
        self.generate(node, 2)
        node.reconsiderblock(blocks[0])
        assert_equal(node.getbestblockhash(), blocks[-1])

        check_rollback("txoutset_fork.dat", "rollback", {"rollback": snapshot['base_height']})
        check_rollback("txoutset_fork_mem.dat", rollback=snapshot['base_height'], in_memory=True)

    def run_test(self):
        """Test a trivial usage of the dumptxoutset RPC command."""
        node = self.nodes[0]
        mocktime = node.getblockheader(node.getblockhash(0))['time'] + 1
        node.setmocktime(mocktime)
        self.generate(node, COINBASE_MATURITY)

        FILENAME = 'txoutset.dat'
        out = node.dumptxoutset(FILENAME, "latest")
        expected_path = node.chain_path / FILENAME

        assert expected_path.is_file()

        for args in ((), (out['path'],)):
            assert_raises_rpc_error(-32601, "AssumeUTXO snapshot loading has been removed", node.loadtxoutset, *args)

        assert_equal(out['coins_written'], 100)
        assert_equal(out['base_height'], 100)
        assert_equal(out['path'], str(expected_path))
        # Blockhash should be deterministic based on mocked time.
        assert_equal(
            out['base_hash'],
            '220aee93f0f5409631f35488898258f0930952bd620063cb4d7d87f7c28a8f50')

        # UTXO snapshot hash should be deterministic based on mocked time.
        snapshot_digest = sha256sum_file(expected_path)
        assert_equal(
            snapshot_digest.hex(),
            'e8c59b1bc1f19061c67eb7a392f4ea17eea83af58646ea2909e270546699c36c')

        assert_equal(
            out['txoutset_hash'], '771d773b5c27b6f35f598ce764652a2cf28fbc268341eb1827844e416c629c7d')
        assert_equal(out['nchaintx'], 101)

        self.log.info("Check rollback exports match the original UTXO set")
        self.test_rollback_exports(out, snapshot_digest)

        # Specifying a path to an existing or invalid file will fail.
        assert_raises_rpc_error(
            -8, '{} already exists'.format(FILENAME),  node.dumptxoutset, FILENAME, "latest")
        invalid_path = node.datadir_path / "invalid" / "path"
        assert_raises_rpc_error(
            -8, "Couldn't open file {}.incomplete for writing".format(invalid_path), node.dumptxoutset, invalid_path, "latest")

        self.log.info("Check invalid combinations of dump type and rollback target")
        assert_raises_rpc_error(-8, 'Invalid snapshot type "" specified', node.dumptxoutset, 'utxos.dat')
        assert_raises_rpc_error(-8, 'Invalid snapshot type "latest" specified with rollback option',
                                node.dumptxoutset, 'utxos.dat', "latest", {"rollback": out['base_height']})
        assert_raises_rpc_error(
            -8, 'Invalid snapshot type "bogus" specified. Please specify "latest" or provide a rollback height or hash', node.dumptxoutset, 'utxos.dat', "bogus")
        assert_raises_rpc_error(
            -8, 'The "rollback" snapshot type requires the rollback option', node.dumptxoutset, 'utxos.dat', "rollback")


if __name__ == '__main__':
    DumptxoutsetTest(__file__).main()
