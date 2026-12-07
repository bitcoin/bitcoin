#!/usr/bin/env python3
# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class AsmapToolTest(unittest.TestCase):
    def test_invalid_input_preserves_output(self):
        tool = Path(__file__).with_name("asmap-tool.py")
        with tempfile.TemporaryDirectory() as tmpdir:
            output = Path(tmpdir) / "output"
            for command in ("encode", "decode"):
                with self.subTest(command=command):
                    output.write_bytes(b"previous output")
                    result = subprocess.run(
                        [sys.executable, tool, command, "-", output],
                        input=b"192.0.2.0/24 ASwrong\n",
                        capture_output=True,
                    )
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(b"invalid ASN", result.stderr)
                    self.assertEqual(output.read_bytes(), b"previous output")


if __name__ == "__main__":
    unittest.main()
