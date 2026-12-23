#!/usr/bin/env python3
# Copyright (c) 2017-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test external signer.

Verify that a bitcoind node can use an external signer command.
See also wallet_signer.py for tests that require wallet context.
"""
import json
import os
import platform
import shutil
import subprocess
import sys

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)


class RPCSignerTest(BitcoinTestFramework):
    def mock_signer_path(self):
        path = os.path.join(os.path.dirname(os.path.realpath(__file__)), 'mocks', 'signer.py')
        return subprocess.list2cmdline([sys.executable, path])

    def set_test_params(self):
        self.num_nodes = 4

        self.extra_args = [
            [],
            [f"-signer={self.mock_signer_path()}", '-keypool=10'],
            [f"-signer={self.mock_signer_path()}", '-keypool=10'],
            ["-signer=./fake.py"],
        ]

    def skip_test_if_missing_module(self):
        self.skip_if_no_external_signer()

    def set_mock_result(self, node, res):
        with open(os.path.join(node.cwd, "mock_result"), "w") as f:
            f.write(res)

    def clear_mock_result(self, node):
        os.remove(os.path.join(node.cwd, "mock_result"))

    def run_test(self):
        self.log.debug(f"-signer={self.mock_signer_path()}")

        assert_raises_rpc_error(-1, 'Error: restart bitcoind with -signer=<cmd>',
            self.nodes[0].enumeratesigners
        )

        # Handle script missing:
        assert_raises_rpc_error(
            -1,
            "CreateProcess failed: The system cannot find the file specified."
            if platform.system() == "Windows"
            else "execve failed: No such file or directory",
            self.nodes[3].enumeratesigners,
        )

        self.restart_node(3, ['-signer="unterminated'])
        assert_raises_rpc_error(-1, 'Unterminated quote in signer command', self.nodes[3].enumeratesigners)

        signer_dir = os.path.join(self.options.tmpdir, 'signer path with spaces')
        os.mkdir(signer_dir)
        signer_path = os.path.join(signer_dir, 'signer.py')
        shutil.copyfile(os.path.join(os.path.dirname(os.path.realpath(__file__)), 'mocks', 'signer.py'), signer_path)
        command = subprocess.list2cmdline([sys.executable, signer_path])
        self.restart_node(3, [f'-signer={command}'])
        assert_equal(self.nodes[3].enumeratesigners(), {'signers': [{'fingerprint': '00000001', 'name': 'trezor_t'}]})

        # Verify the exact arguments received by the signer, without requiring a network share.
        command = subprocess.list2cmdline([
            sys.executable, '-c',
            "import json, sys; print(json.dumps([dict(fingerprint='00000001', model=json.dumps(sys.argv[1:]))]))",
        ])
        command += (
            r' "\\server\share\hwi.exe" "C:\Program Files\HWI\hwi.exe"'
            r' "C:\Program Files\HWI\\" "a\\b" "a \"b\"" "a\\\" b" ""'
        )
        self.restart_node(3, [f'-signer={command}'])
        assert_equal(
            json.loads(self.nodes[3].enumeratesigners()['signers'][0]['name']),
            [
                r'\\server\share\hwi.exe',
                r'C:\Program Files\HWI\hwi.exe',
                'C:\\Program Files\\HWI\\',
                r'a\\b',
                'a "b"',
                'a\\" b',
                '',
                'enumerate',
            ],
        )

        # Handle error thrown by script
        self.set_mock_result(self.nodes[1], "2")
        assert_raises_rpc_error(-1, 'RunCommandParseJSON error',
            self.nodes[1].enumeratesigners
        )
        self.clear_mock_result(self.nodes[1])

        self.set_mock_result(self.nodes[1], '0 [{"type": "trezor", "model": "trezor_t", "error": "fingerprint not found"}]')
        assert_raises_rpc_error(-1, 'fingerprint not found',
            self.nodes[1].enumeratesigners
        )
        self.clear_mock_result(self.nodes[1])

        # Duplicate fingerprints
        self.set_mock_result(self.nodes[1],
            '0 ['
            '{"fingerprint": "00000001", "type": "trezor", "model": "trezor_t"}, '
            '{"fingerprint": "00000001", "type": "trezor", "model": "trezor_t"}, '
            '{"fingerprint": "00000002", "type": "trezor", "model": "trezor_one"}'
            ']')
        assert_equal(self.nodes[1].enumeratesigners(), {"signers": [
            {"fingerprint": "00000001", "name": "trezor_t"},
            {"fingerprint": "00000002", "name": "trezor_one"},
        ]})
        self.clear_mock_result(self.nodes[1])

        # Invalid fingerprints are rejected
        for fingerprint in ["", "0000001", "000000001", "0000000g", "zzzzzzzz"]:
            self.set_mock_result(self.nodes[1], '0 [{"type": "trezor", "model": "trezor_t", "fingerprint": "%s"}]' % fingerprint)
            assert_raises_rpc_error(-1, 'invalid fingerprint', self.nodes[1].enumeratesigners)
            self.clear_mock_result(self.nodes[1])

        assert_equal({'fingerprint': '00000001', 'name': 'trezor_t'} in self.nodes[1].enumeratesigners()['signers'], True)

if __name__ == '__main__':
    RPCSignerTest(__file__).main()
