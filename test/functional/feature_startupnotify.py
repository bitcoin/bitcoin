#!/usr/bin/env python3
# Copyright (c) 2020-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test -startupnotify."""
import platform

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
)

NODE_DIR = "node0"
FILE_NAME = "test.txt"


class StartupNotifyTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1

    def run_test(self):
        tmpdir_file = self.nodes[0].datadir_path / FILE_NAME
        assert not tmpdir_file.exists()

        self.log.info("Test -startupnotify command is run when node starts")
        notify_cmd = f"echo '{FILE_NAME}' >> {NODE_DIR}/{FILE_NAME}"
        if platform.system() == "Windows":
            # Keep the notification subprocess alive after it has written the
            # file. On Windows a notification child used to inherit bitcoind's
            # debug.log handle; if it outlived the node, the framework could not
            # remove the datadir on exit (WinError 32). This makes the cleanup
            # path deterministic instead of relying on a rare race.
            notify_cmd += " & ping -n 10 127.0.0.1 > nul"
        self.restart_node(0, extra_args=[f"-startupnotify={notify_cmd}"])
        self.wait_until(lambda: tmpdir_file.exists())

        self.log.info("Test -startupnotify is executed once")

        def get_count():
            with open(tmpdir_file, "r") as f:
                file_content = f.read()
                return file_content.count(FILE_NAME)

        self.wait_until(lambda: get_count() > 0)
        assert_equal(get_count(), 1)

        self.log.info("Test node is fully started")
        assert_equal(self.nodes[0].getblockcount(), 200)


if __name__ == '__main__':
    StartupNotifyTest(__file__).main()
