#!/usr/bin/env python3
# Copyright (c) 2021-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test loading and using an AssumeUTXO snapshot without background validation."""

import re

from test_framework.blocktools import create_block
from test_framework.compressor import compress_amount
from test_framework.messages import MAGIC_BYTES, MAX_MONEY, ser_varint
from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal, assert_raises_rpc_error, ensure_for, sha256sum_file
from test_framework.wallet import MiniWallet


START_HEIGHT = 199
SNAPSHOT_BASE_HEIGHT = 299
SNAPSHOT_HASH = "106b2c56233e378a824cf0d5ff2be42ed32c72f1605c9be288d00942908a40ac"
FINAL_HEIGHT = 399


class AssumeutxoTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 4
        self.rpc_timeout = 120
        self.extra_args = [
            [],
            ["-fastprune", "-prune=1"],
            ["-txindex=1", "-blockfilterindex=1", "-coinstatsindex=1"],
            [],
        ]

    def setup_network(self):
        self.add_nodes(4)
        for node in self.nodes[1:]:
            self.cleanup_folder(node.blocks_path)
            self.cleanup_folder(node.chain_path / "chainstate")
        self.start_nodes(extra_args=self.extra_args)

    def load_snapshot(self, node, path):
        self.stop_node(node.index)
        self.cleanup_folder(node.chain_path / "chainstate")
        self.start_node(node.index, extra_args=[*self.extra_args[node.index], f"-loadtxoutset={path}"], wait_for_full_init=False)
        self.wait_until(lambda: node.getmempoolinfo()['loaded'])

    def assert_snapshot_init_error(self, node, path, message):
        node.assert_start_raises_init_error(extra_args=[*self.extra_args[node.index], f"-loadtxoutset={path}"], expected_msg=re.escape(message), match=ErrorMatch.PARTIAL_REGEX)

    def assert_snapshot_start_error(self, node, path, message):
        self.stop_node(node.index)
        self.assert_snapshot_init_error(node, path, message)
        self.start_node(node.index, extra_args=self.extra_args[node.index], wait_for_full_init=False)

    def assert_limited_services(self, node):
        services = node.getnetworkinfo()['localservicesnames']
        assert 'NETWORK' not in services
        assert 'NETWORK_LIMITED' in services

    def test_invalid_snapshot_scenarios(self, valid_snapshot_path):
        self.log.info("Test different scenarios of loading invalid snapshot files")
        with open(valid_snapshot_path, 'rb') as f:
            valid_snapshot_contents = f.read()
        bad_snapshot_path = valid_snapshot_path + '.mod'
        node = self.nodes[1]
        self.stop_node(node.index)

        def expected_error(msg):
            self.assert_snapshot_init_error(node, bad_snapshot_path, f"Population failed: {msg}")

        with open(bad_snapshot_path, 'wb') as f:
            f.write((0xf00f00f000).to_bytes(5, "big") + valid_snapshot_contents[5:])
        self.assert_snapshot_init_error(node, bad_snapshot_path, "Invalid UTXO set snapshot magic bytes. Please check if this is indeed a snapshot file or if you are using an outdated snapshot format.")

        for version in [0, 1, 3]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:5] + version.to_bytes(2, "little") + valid_snapshot_contents[7:])
            self.assert_snapshot_init_error(node, bad_snapshot_path, f"Version of snapshot {version} does not match any of the supported versions.")

        invalid_magics = [
            (MAGIC_BYTES["mainnet"], "main", True),
            (MAGIC_BYTES["testnet4"], "testnet4", True),
            (MAGIC_BYTES["signet"], "signet", True),
            (bytes(4), "", False),
            (b"\xff" * 4, "", False),
        ]
        for magic, name, real in invalid_magics:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:7] + magic + valid_snapshot_contents[11:])
            if real:
                self.assert_snapshot_init_error(node, bad_snapshot_path, f"The network of the snapshot ({name}) does not match the network of this node (regtest).")
            else:
                self.assert_snapshot_init_error(node, bad_snapshot_path, "This snapshot has been created for an unrecognized network. This could be a custom signet, a new testnet or possibly caused by data corruption.")

        prev_block_hash = self.nodes[0].getblockhash(SNAPSHOT_BASE_HEIGHT - 1)
        for bad_block_hash in ["0" * 64, prev_block_hash]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:11] + bytes.fromhex(bad_block_hash)[::-1] + valid_snapshot_contents[43:])
            msg = f"assumeutxo block hash in snapshot metadata not recognized (hash: {bad_block_hash}). The supported snapshot height is {SNAPSHOT_BASE_HEIGHT}"
            self.assert_snapshot_init_error(node, bad_snapshot_path, msg)

        valid_num_coins = int.from_bytes(valid_snapshot_contents[43:51], "little")
        for offset in [-1, 1]:
            with open(bad_snapshot_path, 'wb') as f:
                f.write(valid_snapshot_contents[:43])
                f.write((valid_num_coins + offset).to_bytes(8, "little"))
                f.write(valid_snapshot_contents[51:])
            expected_error("Bad snapshot - coins left over after deserializing 298 coins" if offset == -1 else "Bad snapshot format or truncated snapshot after deserializing 299 coins")

        cases = [
            (b"\xff" * 32, 0, "43bb0fcc50f3789d50ce41891810bbc571d549a32e2bbaabfc036f73ae2a23f9", None),
            (b"\x02", 32, None, "Bad snapshot data after deserializing 2 coins."),
            (b"\xfd\xff\xff", 32, None, "Mismatch in coins count in snapshot metadata and actual snapshot data"),
            (b"\x01", 33, "0b0e96fd9a556157a68d9e6fe6e2c7562169c730347565ce0725032f824bea34", None),
            (b"\x83", 34, "52084c732f760fbcfb804d854815a9145111e93d7c7f3f7bfcb0ade1ea4f6b99", None),
            (b"\x80", 34, "c1a1308fcf04cbb14fc777467eb5e98e77a921b66eac4ad47877d0b6ed7b15b1", None),
            (b"\x84\x58", 34, None, "Bad snapshot data after deserializing 0 coins"),
            (ser_varint(compress_amount(MAX_MONEY + 1)) + ser_varint(0), 36, None, "Bad snapshot data after deserializing 0 coins - bad tx out value"),
        ]
        for content, offset, wrong_hash, custom_message in cases:
            data_offset = 51 + offset
            with open(bad_snapshot_path, "wb") as f:
                f.write(valid_snapshot_contents[:data_offset])
                f.write(content)
                f.write(valid_snapshot_contents[data_offset + len(content):])
            msg = custom_message.rstrip('.') if custom_message else f"Bad snapshot content hash: expected {SNAPSHOT_HASH}, got {wrong_hash}"
            expected_error(msg)

        snapshot_dir = node.chain_path / "chainstate_snapshot"
        snapshot_dir.mkdir()
        (snapshot_dir / "CURRENT").write_text("invalid\n", encoding="utf8")
        self.assert_snapshot_init_error(node, valid_snapshot_path, f"Unable to load UTXO snapshot {valid_snapshot_path}:")
        self.cleanup_folder(snapshot_dir)
        self.start_node(node.index, extra_args=self.extra_args[node.index])

    def test_invalid_chainstate_scenarios(self, snapshot_file):
        node = self.nodes[0]
        self.stop_node(node.index)

        self.log.info("Test startup with an unknown snapshot base hash")
        snapshot_dir = node.chain_path / "chainstate_snapshot"
        snapshot_dir.mkdir()
        marker = b"z" * 32
        (snapshot_dir / "base_blockhash").write_bytes(marker)
        error = f"Assumeutxo data not found for the given blockhash '{marker.hex()}'."
        with node.assert_debug_log([error]):
            node.assert_start_raises_init_error(expected_msg=f"Error: A fatal internal error occurred, see debug.log for details: {error}")
        (snapshot_dir / "base_blockhash").unlink()
        snapshot_dir.rmdir()

        self.log.info("Test snapshot loading fails when the chainstate has advanced beyond genesis")
        error = "Snapshot loading requires a chainstate at genesis. Use a separate datadir to load a snapshot."
        self.assert_snapshot_init_error(node, snapshot_file, error)
        self.log.info("Test snapshot loading fails before connecting stored blocks into an empty chainstate")
        self.cleanup_folder(node.chain_path / "chainstate")
        with node.assert_debug_log([], unexpected_msgs=["UpdateTip"]):
            self.assert_snapshot_init_error(node, snapshot_file, error)
        self.start_node(node.index)

    def test_snapshot_not_on_most_work_chain(self, snapshot_path):
        source = self.nodes[0]
        node = self.nodes[1]
        parent = source.getblockhash(SNAPSHOT_BASE_HEIGHT - 1)
        block_time = source.getblockheader(source.getbestblockhash())['time'] + 1
        fork1 = create_block(int(parent, 16), height=SNAPSHOT_BASE_HEIGHT, ntime=block_time)
        fork1.solve()
        fork2 = create_block(fork1.hash_int, height=SNAPSHOT_BASE_HEIGHT + 1, ntime=block_time + 1)
        fork2.solve()
        node.submitheader(fork1.serialize().hex())
        node.submitheader(fork2.serialize().hex())
        msg = "A forked headers-chain with more work than the chain with the snapshot base block header exists. Please proceed to sync without AssumeUtxo."
        self.assert_snapshot_start_error(node, snapshot_path, msg)
        for height in range(SNAPSHOT_BASE_HEIGHT + 1, SNAPSHOT_BASE_HEIGHT + 3):
            node.submitheader(source.getblockheader(source.getblockhash(height), False))

    def test_snapshot_block_invalidated(self, snapshot_path):
        source = self.nodes[0]
        node = self.nodes[1]
        for height in [SNAPSHOT_BASE_HEIGHT, SNAPSHOT_BASE_HEIGHT - 1]:
            block_hash = source.getblockhash(height)
            node.invalidateblock(block_hash)
            msg = "The base block header (0c552ced4721c249a389eb9b08cb8da261cd46f0e7b5f9d064d48f3113406853) is part of an invalid chain"
            self.assert_snapshot_start_error(node, snapshot_path, msg)
            node.reconsiderblock(block_hash)

    def run_test(self):
        source = self.nodes[0]
        snapshot_node = self.nodes[1]
        wallet = MiniWallet(source)
        source.setmocktime(source.getblockheader(source.getbestblockhash())['time'])

        expected = [f"verified UTXO commitment at height {SNAPSHOT_BASE_HEIGHT}: {SNAPSHOT_HASH}"]
        with source.assert_debug_log(expected):
            for i in range(SNAPSHOT_BASE_HEIGHT - START_HEIGHT):
                if i % 3 == 0:
                    wallet.send_self_transfer(from_node=source)
                self.generate(source, 1, sync_fun=self.no_op)

        snapshot = source.dumptxoutset("utxos.dat", "latest")
        assert_equal(snapshot['txoutset_hash'], SNAPSHOT_HASH)
        rollback = source.dumptxoutset("rollback.dat", "rollback")
        assert_equal(sha256sum_file(snapshot['path']), sha256sum_file(rollback['path']))
        self.assert_snapshot_start_error(snapshot_node, snapshot['path'], "must appear in the headers chain")
        for height in range(1, SNAPSHOT_BASE_HEIGHT + 1):
            header = source.getblockheader(source.getblockhash(height), False)
            for node in self.nodes[1:]:
                node.submitheader(header)

        self.generate(source, FINAL_HEIGHT - SNAPSHOT_BASE_HEIGHT, sync_fun=self.no_op)
        with source.assert_debug_log(expected):
            self.restart_node(0, extra_args=["-reindex-chainstate"])
            assert_equal(source.getblockcount(), FINAL_HEIGHT)
        self.test_invalid_snapshot_scenarios(snapshot['path'])
        self.test_invalid_chainstate_scenarios(snapshot['path'])
        missing_path = snapshot_node.chain_path / "missing"
        for args in ((), (missing_path,)):
            assert_raises_rpc_error(-32601, "-loadtxoutset=<file>", snapshot_node.loadtxoutset, *args)
        self.stop_node(snapshot_node.index)
        for conflict in ["-reindex", "-reindex-chainstate", "-loadblock=unused", "-stopafterblockimport"]:
            snapshot_node.assert_start_raises_init_error(extra_args=[*self.extra_args[snapshot_node.index], "-prune=0", f"-loadtxoutset={missing_path}", conflict], expected_msg="-loadtxoutset cannot be combined", match=ErrorMatch.PARTIAL_REGEX)
        self.assert_snapshot_init_error(snapshot_node, missing_path, f"Unable to open UTXO snapshot {missing_path} for reading.")
        self.start_node(snapshot_node.index, extra_args=[*self.extra_args[snapshot_node.index], f"-loadtxoutset={missing_path}", "-noloadtxoutset"])
        self.test_snapshot_block_invalidated(snapshot['path'])
        self.test_snapshot_not_on_most_work_chain(snapshot['path'])

        reindex_node = self.nodes[2]
        assert 'NETWORK' in reindex_node.getnetworkinfo()['localservicesnames']
        self.load_snapshot(reindex_node, snapshot['path'])
        self.assert_limited_services(reindex_node)
        self.assert_snapshot_start_error(reindex_node, snapshot['path'], "A snapshot is already loaded. Remove -loadtxoutset to resume it.")
        indexes = reindex_node.getindexinfo()
        assert_equal(len(indexes), 3)
        assert all(not index['synced'] for index in indexes.values())
        for arg in ["-reindex-chainstate", "-reindex"]:
            self.restart_node(2, extra_args=[arg, *self.extra_args[2]])
            assert not (reindex_node.chain_path / "chainstate_snapshot").exists()
            if arg == "-reindex-chainstate":
                self.load_snapshot(reindex_node, snapshot['path'])

        fork_node = self.nodes[3]
        assert 'NETWORK' in fork_node.getnetworkinfo()['localservicesnames']
        self.load_snapshot(fork_node, snapshot['path'])
        self.assert_limited_services(fork_node)

        self.load_snapshot(snapshot_node, snapshot['path'])
        assert "backgroundvalidation" not in snapshot_node.getblockchaininfo()
        historical_hash = snapshot_node.getblockhash(START_HEIGHT + 1)
        assert_raises_rpc_error(-1, "Block not available", snapshot_node.getblock, historical_hash)

        self.connect_nodes(0, 1)
        self.sync_blocks(nodes=(source, snapshot_node))
        assert_equal(snapshot_node.getblockcount(), FINAL_HEIGHT)
        assert_raises_rpc_error(-1, "Block not available", snapshot_node.getblock, historical_hash)

        self.restart_node(1, extra_args=self.extra_args[1])
        assert_equal(snapshot_node.getblockcount(), FINAL_HEIGHT)
        assert_raises_rpc_error(-1, "Block not available", snapshot_node.getblock, historical_hash)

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
