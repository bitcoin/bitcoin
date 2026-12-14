#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
"""Test that bench_bitcoin exports each result."""

import json
from pathlib import Path
import subprocess

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal


class BenchOutputTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 0
        self.setup_clean_chain = True

    def setup_network(self):
        pass

    def skip_test_if_missing_module(self):
        self.skip_if_no_bitcoin_bench()

    def results(self, name, *args):
        output = Path(self.options.tmpdir) / f"{name}.json"
        subprocess.run([
            *self.get_binaries().bench_argv(),
            f"-filter={name}",
            "-sanity-check",
            f"-output-json={output}",
            *args,
        ], check=True)
        return json.loads(output.read_text(encoding="utf8"))["results"]

    def run_test(self):
        results = self.results("SHA512", "-asymptote=10,20,40")
        assert_equal([r["complexityN"] for r in results], [40])  # TODO: Export all three sizes

        results = self.results("MerkleRoot")
        assert_equal([r["name"] for r in results], ["MerkleRootWithMutation"])  # TODO: Export both runs


if __name__ == "__main__":
    BenchOutputTest(__file__).main()
