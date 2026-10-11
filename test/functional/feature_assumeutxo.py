#!/usr/bin/env python3
# Copyright (c) 2021-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test for assumeutxo, a means of quickly bootstrapping a node using
a serialized version of the UTXO set at a certain height, which corresponds
to a hash that has been compiled into bitcoind.

The assumeutxo value generated and used here is committed to in
`CRegTestParams::m_assumeutxo_data` in `src/kernel/chainparams.cpp`.
"""
from test_framework.blocktools import (
        create_block,
)
from test_framework.compressor import (
    compress_amount,
)
from test_framework.messages import (
    MAGIC_BYTES,
    MAX_MONEY,
    ser_varint,
    tx_from_hex,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_not_equal,
    assert_raises_rpc_error,
    dumb_sync_blocks,
    ensure_for,
    sha256sum_file,
)
from test_framework.wallet import (
    getnewdestination,
    MiniWallet,
)

START_HEIGHT = 199
SNAPSHOT_BASE_HEIGHT = 299
SNAPSHOT_HASH = "106b2c56233e378a824cf0d5ff2be42ed32c72f1605c9be288d00942908a40ac"
FINAL_HEIGHT = 399


class AssumeutxoTest(BitcoinTestFramework):

    def set_test_params(self):
        """Use the pregenerated, deterministic chain up to height 199."""
        self.num_nodes = 4
        self.rpc_timeout = 120
        self.extra_args = [
            [],
            ["-fastprune", "-prune=1", "-blockfilterindex=1", "-coinstatsindex=1"],
            ["-persistmempool=0","-txindex=1", "-blockfilterindex=1", "-coinstatsindex=1"],
            []
        ]

    def setup_network(self):
        """Start with the nodes disconnected so that one can generate a snapshot
        including blocks the other hasn't yet seen."""
        self.add_nodes(4)
        self.start_nodes(extra_args=self.extra_args)

    def test_invalid_snapshot_scenarios(self, valid_snapshot_path):
        self.log.info("Test different scenarios of loading invalid snapshot files")
        with open(valid_snapshot_path, 'rb') as f:
            valid_snapshot_contents = f.read()
        bad_snapshot_path = valid_snapshot_path + '.mod'
        node = self.nodes[1]

        def expected_error(msg):
            assert_raises_rpc_error(-32603, f"Unable to load UTXO snapshot: Population failed: {msg}", node.loadtxoutset, bad_snapshot_path)

        self.log.info("  - snapshot file with invalid file magic")
        parsing_error_code = -22
        bad_magic = 0xf00f00f000
        with open(bad_snapshot_path, 'wb') as f:
            f.write(bad_magic.to_bytes(5, "big") + valid_snapshot_contents[5:])
        assert_raises_rpc_error(parsing_error_code, "Unable to parse metadata: Invalid UTXO set snapshot magic bytes. Please check if this is indeed a snapshot file or if you are using an outdated snapshot format.", node.loadtxoutset, bad_snapshot_path)

        self.log.info("  - snapshot file with unsupported version")
        for version in [0, 1, 3]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:5] + version.to_bytes(2, "little") + valid_snapshot_contents[7:])
            assert_raises_rpc_error(parsing_error_code, f"Unable to parse metadata: Version of snapshot {version} does not match any of the supported versions.", node.loadtxoutset, bad_snapshot_path)

        self.log.info("  - snapshot file with mismatching network magic")
        invalid_magics = [
            # magic, name, real
            [MAGIC_BYTES["mainnet"], "main", True],
            [MAGIC_BYTES["testnet4"], "testnet4", True],
            [MAGIC_BYTES["signet"], "signet", True],
            [0x00000000.to_bytes(4, 'big'), "", False],
            [0xffffffff.to_bytes(4, 'big'), "", False],
        ]
        for [magic, name, real] in invalid_magics:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:7] + magic + valid_snapshot_contents[11:])
            if real:
                assert_raises_rpc_error(parsing_error_code, f"Unable to parse metadata: The network of the snapshot ({name}) does not match the network of this node (regtest).", node.loadtxoutset, bad_snapshot_path)
            else:
                assert_raises_rpc_error(parsing_error_code, "Unable to parse metadata: This snapshot has been created for an unrecognized network. This could be a custom signet, a new testnet or possibly caused by data corruption.", node.loadtxoutset, bad_snapshot_path)

        self.log.info("  - snapshot file referring to a block that is not in the assumeutxo parameters")
        prev_block_hash = self.nodes[0].getblockhash(SNAPSHOT_BASE_HEIGHT - 1)
        bogus_block_hash = "0" * 64  # Represents any unknown block hash
        for bad_block_hash in [bogus_block_hash, prev_block_hash]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:11] + bytes.fromhex(bad_block_hash)[::-1] + valid_snapshot_contents[43:])

            msg = f"Unable to load UTXO snapshot: assumeutxo block hash in snapshot metadata not recognized (hash: {bad_block_hash}). The supported snapshot height is {SNAPSHOT_BASE_HEIGHT}."
            assert_raises_rpc_error(-32603, msg, node.loadtxoutset, bad_snapshot_path)

        self.log.info("  - snapshot file with wrong number of coins")
        valid_num_coins = int.from_bytes(valid_snapshot_contents[43:43 + 8], "little")
        for off in [-1, +1]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:43])
                f.write((valid_num_coins + off).to_bytes(8, "little"))
                f.write(valid_snapshot_contents[43 + 8:])
            expected_error(msg="Bad snapshot - coins left over after deserializing 298 coins." if off == -1 else "Bad snapshot format or truncated snapshot after deserializing 299 coins.")

        self.log.info("  - snapshot file with alternated but parsable UTXO data results in different hash")
        cases = [
            # (content, offset, wrong_hash, custom_message)
            [b"\xff" * 32, 0, "43bb0fcc50f3789d50ce41891810bbc571d549a32e2bbaabfc036f73ae2a23f9", None],  # wrong outpoint hash
            [(2).to_bytes(1, "little"), 32, None, "Bad snapshot data after deserializing 2 coins."],  # wrong txid coins count
            [b"\xfd\xff\xff", 32, None, "Mismatch in coins count in snapshot metadata and actual snapshot data"],  # txid coins count exceeds coins left
            [b"\x01", 33, "0b0e96fd9a556157a68d9e6fe6e2c7562169c730347565ce0725032f824bea34", None],  # wrong outpoint index
            [b"\x83", 34, "52084c732f760fbcfb804d854815a9145111e93d7c7f3f7bfcb0ade1ea4f6b99", None],  # wrong coin code VARINT
            [b"\x80", 34, "c1a1308fcf04cbb14fc777467eb5e98e77a921b66eac4ad47877d0b6ed7b15b1", None],  # another wrong coin code
            [b"\x84\x58", 34, None, "Bad snapshot data after deserializing 0 coins"],  # wrong coin case with height 364 and coinbase 0
            [
                # compressed txout value + scriptpubkey
                ser_varint(compress_amount(MAX_MONEY + 1)) + ser_varint(0),
                # txid + coins per txid + vout + coin height
                32 + 1 + 1 + 2,
                None,
                "Bad snapshot data after deserializing 0 coins - bad tx out value"
            ],  # Amount exceeds MAX_MONEY
        ]

        for content, offset, wrong_hash, custom_message in cases:
            with open(bad_snapshot_path, "wb") as f:
                # Prior to offset: Snapshot magic, snapshot version, network magic, hash, coins count
                f.write(valid_snapshot_contents[:(5 + 2 + 4 + 32 + 8 + offset)])
                f.write(content)
                f.write(valid_snapshot_contents[(5 + 2 + 4 + 32 + 8 + offset + len(content)):])

            msg = custom_message if custom_message is not None else f"Bad snapshot content hash: expected {SNAPSHOT_HASH}, got {wrong_hash}."
            expected_error(msg)

    def test_headers_not_synced(self, valid_snapshot_path):
        for node in self.nodes[1:]:
            msg = "Unable to load UTXO snapshot: The base block header (0c552ced4721c249a389eb9b08cb8da261cd46f0e7b5f9d064d48f3113406853) must appear in the headers chain. Make sure all headers are syncing, and call loadtxoutset again."
            assert_raises_rpc_error(-32603, msg, node.loadtxoutset, valid_snapshot_path)

    def test_invalid_chainstate_scenarios(self):
        self.log.info("Test different scenarios of invalid snapshot chainstate in datadir")

        self.log.info("  - snapshot chainstate referring to a block that is not in the assumeutxo parameters")
        self.stop_node(0)
        chainstate_snapshot_path = self.nodes[0].chain_path / "chainstate_snapshot"
        chainstate_snapshot_path.mkdir()
        with open(chainstate_snapshot_path / "base_blockhash", 'wb') as f:
            f.write(b'z' * 32)

        def expected_error(log_msg="", error_msg=""):
            with self.nodes[0].assert_debug_log([log_msg]):
                self.nodes[0].assert_start_raises_init_error(expected_msg=error_msg)

        expected_error_msg = "Error: A fatal internal error occurred, see debug.log for details: Assumeutxo data not found for the given blockhash '7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a'."
        error_details = "Assumeutxo data not found for the given blockhash"
        expected_error(log_msg=error_details, error_msg=expected_error_msg)

        # resurrect node again
        (chainstate_snapshot_path / "base_blockhash").unlink()
        chainstate_snapshot_path.rmdir()
        self.start_node(0)

    def test_invalid_mempool_state(self, dump_output_path):
        self.log.info("Test bitcoind should fail when mempool not empty.")
        node=self.nodes[2]
        tx = MiniWallet(node).send_self_transfer(from_node=node)

        assert tx['txid'] in node.getrawmempool()

        # Attempt to load the snapshot on Node 2 and expect it to fail
        msg = "Unable to load UTXO snapshot: Can't activate a snapshot when mempool not empty"
        assert_raises_rpc_error(-32603, msg, node.loadtxoutset, dump_output_path)

        self.restart_node(2, extra_args=self.extra_args[2])

    def test_invalid_file_path(self):
        self.log.info("Test bitcoind should fail when file path is invalid.")
        node = self.nodes[0]
        path = node.datadir_path / node.chain / "invalid" / "path"
        assert_raises_rpc_error(-8, "Couldn't open file {} for reading.".format(path), node.loadtxoutset, path)

    def test_snapshot_with_less_work(self, dump_output_path):
        self.log.info("Test bitcoind should fail when snapshot has less accumulated work than this node.")
        node = self.nodes[0]
        msg = "Unable to load UTXO snapshot: Population failed: Work does not exceed active chainstate."
        assert_raises_rpc_error(-32603, msg, node.loadtxoutset, dump_output_path)

    def test_snapshot_block_invalidated(self, dump_output_path):
        self.log.info("Test snapshot is not loaded when base block is invalid.")
        node = self.nodes[0]
        # We are testing the case where the base block is invalidated itself
        # and also the case where one of its parents is invalidated.
        for height in [SNAPSHOT_BASE_HEIGHT, SNAPSHOT_BASE_HEIGHT - 1]:
            block_hash = node.getblockhash(height)
            node.invalidateblock(block_hash)
            assert_equal(node.getblockcount(), height - 1)
            msg = "Unable to load UTXO snapshot: The base block header (0c552ced4721c249a389eb9b08cb8da261cd46f0e7b5f9d064d48f3113406853) is part of an invalid chain."
            assert_raises_rpc_error(-32603, msg, node.loadtxoutset, dump_output_path)
            node.reconsiderblock(block_hash)

    def test_snapshot_not_on_most_work_chain(self, dump_output_path):
        self.log.info("Test snapshot is not loaded when the node knows the headers of another chain with more work.")
        node0 = self.nodes[0]
        node1 = self.nodes[1]
        # Create an alternative chain of 2 new blocks, forking off the main chain at the block before the snapshot block.
        # This simulates a longer chain than the main chain when submitting these two block headers to node 1 because it is only aware of
        # the main chain headers up to the snapshot height.
        parent_block_hash = node0.getblockhash(SNAPSHOT_BASE_HEIGHT - 1)
        block_time = node0.getblock(node0.getbestblockhash())['time'] + 1
        fork_block1 = create_block(int(parent_block_hash, 16), height=SNAPSHOT_BASE_HEIGHT, ntime=block_time)
        fork_block1.solve()
        fork_block2 = create_block(fork_block1.hash_int, height=SNAPSHOT_BASE_HEIGHT + 1, ntime=block_time + 1)
        fork_block2.solve()
        node1.submitheader(fork_block1.serialize().hex())
        node1.submitheader(fork_block2.serialize().hex())
        msg = "A forked headers-chain with more work than the chain with the snapshot base block header exists. Please proceed to sync without AssumeUtxo."
        assert_raises_rpc_error(-32603, msg, node1.loadtxoutset, dump_output_path)
        # Cleanup: submit two more headers of the snapshot chain to node 1, so that it is the most-work chain again and loading
        # the snapshot in future subtests succeeds
        main_block1 = node0.getblock(node0.getblockhash(SNAPSHOT_BASE_HEIGHT + 1), 0)
        main_block2 = node0.getblock(node0.getblockhash(SNAPSHOT_BASE_HEIGHT + 2), 0)
        node1.submitheader(main_block1)
        node1.submitheader(main_block2)

    def assert_only_network_limited_service(self, node):
        node_services = node.getnetworkinfo()['localservicesnames']
        assert 'NETWORK' not in node_services
        assert 'NETWORK_LIMITED' in node_services

    def run_test(self):
        source = self.nodes[0]
        snapshot_node = self.nodes[1]
        wallet = MiniWallet(source)
        for node in self.nodes:
            node.setmocktime(node.getblockheader(node.getbestblockhash())['time'])

        expected = [f"verified UTXO commitment at height {SNAPSHOT_BASE_HEIGHT}: {SNAPSHOT_HASH}"]
        with source.assert_debug_log(expected):
            for i in range(SNAPSHOT_BASE_HEIGHT - START_HEIGHT):
                if i % 3 == 0:
                    wallet.send_self_transfer(from_node=source)
                self.generate(source, 1, sync_fun=self.no_op)
                if i == 4:
                    active_hash = source.getbestblockhash()
                    source.invalidateblock(active_hash)
                    stale_hash = self.generateblock(source, output="raw(aaaa)", transactions=[], sync_fun=self.no_op)["hash"]
                    source.invalidateblock(stale_hash)
                    source.reconsiderblock(active_hash)
                    stale_block = source.getblock(stale_hash, 0)

        snapshot = source.dumptxoutset("utxos.dat", "latest")
        rollback = source.dumptxoutset("rollback.dat", "rollback")
        assert_equal(snapshot['txoutset_hash'], SNAPSHOT_HASH)
        assert_equal(sha256sum_file(snapshot['path']), sha256sum_file(rollback['path']))

        previous_height = SNAPSHOT_BASE_HEIGHT - 1
        rollback_height = source.dumptxoutset("rollback-height.dat", rollback=previous_height)
        rollback_hash = source.dumptxoutset("rollback-hash.dat", rollback=source.getblockhash(previous_height))
        assert_equal(sha256sum_file(rollback_height['path']), sha256sum_file(rollback_hash['path']))
        assert_not_equal(sha256sum_file(snapshot['path']), sha256sum_file(rollback_height['path']))

        self.test_headers_not_synced(snapshot['path'])
        for height in range(START_HEIGHT + 1, SNAPSHOT_BASE_HEIGHT + 1):
            header = source.getblockheader(source.getblockhash(height), False)
            for node in self.nodes[1:]:
                node.submitheader(header)

        self.generate(source, FINAL_HEIGHT - SNAPSHOT_BASE_HEIGHT, sync_fun=self.no_op)
        with source.assert_debug_log(expected):
            self.restart_node(0, extra_args=["-reindex-chainstate"])
            assert_equal(source.getblockcount(), FINAL_HEIGHT)
        self.test_invalid_snapshot_scenarios(snapshot['path'])
        self.test_invalid_chainstate_scenarios()
        self.test_invalid_mempool_state(snapshot['path'])
        self.test_invalid_file_path()
        self.test_snapshot_with_less_work(snapshot['path'])
        self.test_snapshot_block_invalidated(snapshot['path'])
        self.test_snapshot_not_on_most_work_chain(snapshot['path'])

        reindex_node = self.nodes[2]
        assert 'NETWORK' in reindex_node.getnetworkinfo()['localservicesnames']
        reindex_node.loadtxoutset(snapshot['path'])
        assert_raises_rpc_error(-32603, "Can't activate a snapshot-based chainstate more than once", reindex_node.loadtxoutset, snapshot['path'])
        self.assert_only_network_limited_service(reindex_node)
        for arg in ["-reindex-chainstate", "-reindex"]:
            self.restart_node(2, extra_args=[arg, *self.extra_args[2]])
            assert not (reindex_node.chain_path / "chainstate_snapshot").exists()
            if arg == "-reindex-chainstate":
                reindex_node.loadtxoutset(snapshot['path'])

        fork_node = self.nodes[3]
        self.generate(fork_node, SNAPSHOT_BASE_HEIGHT - START_HEIGHT - 1, sync_fun=self.no_op)
        assert 'NETWORK' in fork_node.getnetworkinfo()['localservicesnames']
        fork_node.loadtxoutset(snapshot['path'])
        self.assert_only_network_limited_service(fork_node)

        loaded = snapshot_node.loadtxoutset(snapshot['path'])
        assert_equal(loaded['coins_loaded'], SNAPSHOT_BASE_HEIGHT)
        assert_equal(loaded['base_height'], SNAPSHOT_BASE_HEIGHT)
        assert "backgroundvalidation" not in snapshot_node.getblockchaininfo()
        assert all(not index['synced'] for index in snapshot_node.getindexinfo().values())

        snapshot_hash = loaded['tip_hash']
        coinbase = source.getblock(snapshot_hash, 2)['tx'][0]
        descriptor = coinbase['vout'][0]['scriptPubKey']['desc']
        scan = snapshot_node.scantxoutset('start', [descriptor])
        assert_equal(scan['bestblock'], snapshot_hash)
        assert (coinbase['txid'], 0) in [(coin['txid'], coin['vout']) for coin in scan['unspents']]

        spend_hash = snapshot_node.getblockhash(START_HEIGHT + 1)
        prev_tx = source.getblock(spend_hash, 3)['tx'][0]
        prevout = {"txid": prev_tx['txid'], "vout": 0, "scriptPubKey": prev_tx['vout'][0]['scriptPubKey']['hex']}
        raw_tx = snapshot_node.createrawtransaction([prevout], {getnewdestination()[2]: 24.99})
        signed_tx = snapshot_node.signrawtransactionwithkey(raw_tx, [source.get_deterministic_priv_key().key], [prevout])['hex']
        snapshot_node.sendrawtransaction(signed_tx)
        assert tx_from_hex(signed_tx).txid_hex in snapshot_node.getrawmempool()

        snapshot_node.submitblock(stale_block)
        snapshot_node.getchaintips()
        snapshot_node.getblock(stale_hash)
        historical_hash = snapshot_node.getblockhash(START_HEIGHT + 1)
        assert_raises_rpc_error(-1, "Block not available (not fully downloaded)", snapshot_node.getblock, historical_hash)

        pause_height = FINAL_HEIGHT - 40
        dumb_sync_blocks(src=source, dst=snapshot_node, height=pause_height)
        assert self.has_blockfile(snapshot_node, "00000")
        assert self.has_blockfile(snapshot_node, "00001")
        assert not self.has_blockfile(snapshot_node, "00002")
        assert snapshot_node.pruneblockchain(pause_height) >= START_HEIGHT

        self.connect_nodes(0, 1)
        self.sync_blocks(nodes=(source, snapshot_node))
        assert_equal(snapshot_node.getblockcount(), FINAL_HEIGHT)
        assert_raises_rpc_error(-1, "Block not available (not fully downloaded)", snapshot_node.getblock, historical_hash)

        self.restart_node(1, extra_args=self.extra_args[1], wait_for_full_init=False)
        assert_equal(snapshot_node.getblockcount(), FINAL_HEIGHT)
        assert all(not index['synced'] for index in snapshot_node.getindexinfo().values())
        assert_raises_rpc_error(-1, "Block not available (not fully downloaded)", snapshot_node.getblock, historical_hash)

        source.invalidateblock(source.getblockhash(SNAPSHOT_BASE_HEIGHT))
        fork = self.generate(source, FINAL_HEIGHT - SNAPSHOT_BASE_HEIGHT + 2, sync_fun=self.no_op)
        fork_node.setmocktime(source.getblockheader(fork[-1])['time'])
        for block_hash in fork:
            fork_node.submitheader(source.getblockheader(block_hash, False))
        with fork_node.assert_debug_log(["doesn't have the snapshot block in its best chain"]):
            self.connect_nodes(3, 0)
        ensure_for(duration=1, f=lambda: fork_node.getblockcount() == SNAPSHOT_BASE_HEIGHT)


if __name__ == '__main__':
    AssumeutxoTest(__file__).main()
