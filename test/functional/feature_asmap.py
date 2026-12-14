#!/usr/bin/env python3
# Copyright (c) 2020-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test asmap config argument for ASN-based IP bucketing.

Verify node behaviour and debug log when launching bitcoind with different
`-asmap` and `-noasmap` arg values, including absolute and relative paths, and
with missing and unparseable files.

The tests are order-independent.

"""
import hashlib
import os
import shutil
import subprocess
import sys

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_process_error,
    assert_raises_rpc_error,
)

ASMAP = 'src/test/data/asmap.raw' # path to unit test skeleton asmap
VERSION = '55dcec00c72b8a33a271dad20271e14cfbe5526aa1dc12e2559f30c376d85a35'
EMBEDDED_VERSION = '03580ade8ec0036ad3d6a5a91602b995c89387f722d3fee58127219de6aafc12' # SHA256 of src/node/data/ip_asn.dat

def expected_messages(filename):
    return [f'Opened asmap file "{filename}" (59 bytes) from disk',
            f'Using asmap version {VERSION} for IP bucketing']

class AsmapTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        # Do addrman checks on all operations and use deterministic addrman
        self.extra_args = [["-checkaddrman=1", "-test=addrman"]]

    def fill_addrman(self, node_id):
        """Add 2 tried addresses to the addrman, followed by 2 new addresses."""
        for addr, tried in [[0, True], [1, True], [2, False], [3, False]]:
            self.nodes[node_id].addpeeraddress(address=f"101.{addr}.0.0", tried=tried, port=8333)

    def test_without_asmap_arg(self):
        self.log.info('Test bitcoind with no -asmap arg passed')
        self.stop_node(0)
        with self.node.assert_debug_log(['Using /16 prefix for IP bucketing']):
            self.start_node(0)
        assert "asmap_version" not in self.node.getnetworkinfo()

    def test_noasmap_arg(self):
        self.log.info('Test bitcoind with -noasmap arg passed')
        self.stop_node(0)
        with self.node.assert_debug_log(['Using /16 prefix for IP bucketing']):
            self.start_node(0, ["-noasmap"])

    def test_asmap_sources(self):
        one = self.datadir / '1'
        two = self.datadir / '2'
        dated_file = self.datadir / '2026-09-asmap.dat'
        for path in (one, two, dated_file):
            shutil.copyfile(self.asmap_raw, path)

        for arg, expected_file in [
            (f'-asmap={self.asmap_raw}', self.asmap_raw),
            ('-asmap=./1', one),
            ('-asmap=2', two),
            (f'-asmap={dated_file.name}', dated_file),
            ('-asmap', None),
            ('-asmap=1', None),
        ]:
            self.log.info(f'Test bitcoind {arg}')
            self.stop_node(0)
            if expected_file is not None:
                messages = expected_messages(expected_file)
                version = VERSION
            elif self.is_embedded_asmap_compiled():
                messages = ['Opened asmap data', 'from embedded byte array', f'Using asmap version {EMBEDDED_VERSION} for IP bucketing']
                version = EMBEDDED_VERSION
            else:
                self.node.assert_start_raises_init_error(extra_args=[arg], expected_msg='Error: Embedded asmap data not available')
                continue
            with self.node.assert_debug_log(messages):
                self.start_node(0, [arg])
            assert_equal(self.node.getnetworkinfo()['asmap_version'], version)

        for path in (one, two, dated_file):
            path.unlink()

    def test_asmap_interaction_with_addrman_containing_entries(self):
        self.log.info("Test bitcoind -asmap restart with addrman containing new and tried entries")
        self.stop_node(0)
        self.start_node(0, [f"-asmap={self.asmap_raw}", "-checkaddrman=1", "-test=addrman"])
        self.fill_addrman(node_id=0)
        rebucket_msg = "Bucketing method was updated, re-bucketing addrman entries from disk"
        with self.node.assert_debug_log(expected_msgs=[], unexpected_msgs=[rebucket_msg]):
            self.restart_node(0, [f"-asmap={self.asmap_raw}", "-checkaddrman=1", "-test=addrman"])
        with self.node.assert_debug_log(
            expected_msgs=[
                "CheckAddrman: new 2, tried 2, total 4 started",
                "CheckAddrman: completed",
            ]
        ):
            self.node.getnodeaddresses()  # getnodeaddresses re-runs the addrman checks

        self.log.info("Test bitcoind restart without -asmap re-buckets the addrman entries")
        with self.node.assert_debug_log(expected_msgs=[rebucket_msg]):
            self.restart_node(0, ["-checkaddrman=1", "-test=addrman"])

    def test_asmap_with_missing_file(self):
        self.log.info('Test bitcoind -asmap with missing map file')
        self.stop_node(0)
        msg = f"Error: Could not find asmap file \"{self.datadir}{os.sep}missing\""
        self.node.assert_start_raises_init_error(extra_args=['-asmap=missing'], expected_msg=msg)

    def test_empty_asmap(self):
        self.log.info('Test bitcoind -asmap with empty map file')
        self.stop_node(0)
        empty_asmap = os.path.join(self.datadir, "ip_asn.map")
        with open(empty_asmap, "w") as f:
            f.write("")
        msg = f"Error: Could not parse asmap file \"{empty_asmap}\""
        self.node.assert_start_raises_init_error(extra_args=[f'-asmap={empty_asmap}'], expected_msg=msg)
        os.remove(empty_asmap)

    def test_asmap_health_check(self):
        self.log.info('Test bitcoind -asmap logs ASMap Health Check with basic stats')
        msg = "ASMap Health Check: 4 clearnet peers are mapped to 3 ASNs with 0 peers being unmapped"
        with self.node.assert_debug_log(expected_msgs=[msg]):
            self.start_node(0, extra_args=[f'-asmap={self.asmap_raw}'])
        raw_addrman = self.node.getrawaddrman()
        asns = []
        for _, entries in raw_addrman.items():
            for _, entry in entries.items():
                asn = entry['mapped_as']
                if asn not in asns:
                    asns.append(asn)
        assert_equal(len(asns), 3)

    def test_export_embedded_asmap(self):
        self.log.info('Test exportasmap RPC')
        export_path = os.path.join(self.datadir, "asmap.dat")

        if not self.is_embedded_asmap_compiled():
            assert_raises_rpc_error(-1, "No embedded ASMap data available", self.node.exportasmap, export_path)
            return

        # Relative paths are resolved against the datadir.
        result = self.node.exportasmap("asmap.dat")
        assert_equal(result["path"], export_path)

        with open(export_path, 'rb') as f:
            data = f.read()
        assert_equal(result["bytes_written"], len(data))

        assert_equal(hashlib.sha256(data).hexdigest(), EMBEDDED_VERSION)
        assert_equal(result["file_hash"], EMBEDDED_VERSION)

        os.truncate(export_path, 1)
        assert_raises_rpc_error(-1, "Failed to open asmap file", self.node.exportasmap, "asmap.dat")
        with open(export_path, 'rb') as f:
            assert_equal(f.read(), data[:1])

        os.remove(export_path)

    def test_asmap_tool(self):
        tool = os.path.join(self.config["environment"]["SRCDIR"], "contrib", "asmap", "asmap-tool.py")
        path = self.datadir / "map.dat"
        for command in ("encode", "decode"):
            self.log.info(f"Test asmap-tool.py {command} with an existing output file")
            cmd = [sys.executable, tool, command]
            path.write_bytes(b"previous contents")
            assert_raises_process_error(
                1, "neither a valid binary asmap file nor valid text input",
                subprocess.check_output, [*cmd, "-", path], input="invalid map input\n", text=True, stderr=subprocess.STDOUT,
            )
            assert_equal(path.read_bytes(), b"")  # TODO: Invalid input should leave the destination intact.

            shutil.copyfile(self.asmap_raw, path)
            expected = subprocess.check_output([*cmd, self.asmap_raw])
            assert expected
            subprocess.run([*cmd, path, path], check=True)
            assert_equal(path.read_bytes(), b"")  # TODO: Converting in place should give the same output as writing to stdout.

    def run_test(self):
        self.node = self.nodes[0]
        self.datadir = self.node.chain_path
        base_dir = self.config["environment"]["SRCDIR"]
        self.asmap_raw = os.path.join(base_dir, ASMAP)
        # The asmap version from the logs is the plain SHA256 of the file
        with open(self.asmap_raw, 'rb') as f:
            assert_equal(hashlib.sha256(f.read()).hexdigest(), VERSION)

        self.test_without_asmap_arg()
        self.test_noasmap_arg()
        self.test_asmap_sources()
        self.test_asmap_interaction_with_addrman_containing_entries()
        self.test_asmap_with_missing_file()
        self.test_empty_asmap()
        self.test_asmap_health_check()
        self.test_export_embedded_asmap()
        self.test_asmap_tool()


if __name__ == '__main__':
    AsmapTest(__file__).main()
