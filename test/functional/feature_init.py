#!/usr/bin/env python3
# Copyright (c) 2021-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Tests related to node initialization."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import platform
import re
import shutil
import signal
import subprocess

from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import (
    BITCOIN_PID_FILENAME_DEFAULT,
    ErrorMatch,
)
from test_framework.util import assert_equal, sha256sum_file

ALL_INDEX_ARGS = [
    '-txindex=1',
    '-blockfilterindex=1',
    '-coinstatsindex=1',
    '-txospenderindex=1',
]


def get_process_group_kwargs():
    # CTRL_BREAK_EVENT must target a separate process group to avoid
    # terminating the Python test runner.
    return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if platform.system() == 'Windows' else {}


def sigterm_node(node):
    if platform.system() == 'Windows':
        # Don't call Python's terminate() since it calls
        # TerminateProcess(), which unlike SIGTERM doesn't allow
        # bitcoind to perform any shutdown logic.
        os.kill(node.process.pid, signal.CTRL_BREAK_EVENT)
    else:
        node.process.terminate()
    node.wait_until_stopped()


class InitTest(BitcoinTestFramework):
    """
    Ensure that initialization can be interrupted at a number of points and not impair
    subsequent starts.
    """

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.uses_wallet = None

    def check_clean_start(self, node, extra_args):
        """Ensure that node restarts successfully after various interrupts."""
        node.start(extra_args)
        node.wait_for_rpc_connection()
        height = node.getblockcount()
        assert_equal(200, height)

    def init_stress_test_interrupt(self):
        """
        - test terminating initialization after seeing a certain log line.
        """
        self.start_node(0)
        node = self.nodes[0]
        self.generate(node, 200, sync_fun=self.no_op)
        self.stop_node(0)

        reindex_log_line = b'Reindexing block file blk00000.dat'
        lines_to_terminate_after = [
            b'Validating signatures for all blocks',
            b'scheduler thread start',
            b'Starting HTTP server',
            b'Loading P2P addresses',
            b'Loading banlist',
            b'Loading block index',
            b'Checking all blk files are present',
            b'Loaded best chain:',
            b'init message: Verifying blocks',
            b'init message: Starting network threads',
            b'net thread start',
            b'addcon thread start',
            b'initload thread start',
            b'txidx thread start',
            b'blkfltbscidx thread start',
            b'coinstatsidx thread start',
            b'txospenderidx thread start',
            b'msghand thread start',
            b'net thread start',
            b'addcon thread start',
        ]
        if self.is_wallet_compiled():
            lines_to_terminate_after.append(b'Verifying wallet')
        lines_to_terminate_after.append(reindex_log_line)

        for terminate_line in lines_to_terminate_after:
            self.log.info(f"Starting node and will terminate after line {terminate_line}")
            with node.busy_wait_for_debug_log([terminate_line]):
                extra_args = [*ALL_INDEX_ARGS]
                if terminate_line == reindex_log_line:
                    extra_args += ['-reindex']
                node.start(extra_args=extra_args, **get_process_group_kwargs())
            self.log.debug("Terminating node after terminate line was found")
            sigterm_node(node)

        # Prior to deleting/perturbing index files, start node with all indexes enabled.
        # 'check_clean_start' will ensure indexes are synchronized (i.e., data exists to modify)
        self.check_clean_start(node, ALL_INDEX_ARGS)
        self.stop_node(0)

    def init_stress_test_removals(self):
        """
        - test removing certain essential files to test startup error paths.
        """
        self.log.info("Test startup errors after removing certain essential files")
        node = self.nodes[0]

        def start_expecting_error(err_fragment, args):
            node.assert_start_raises_init_error(
                extra_args=args,
                expected_msg=err_fragment,
                match=ErrorMatch.PARTIAL_REGEX,
            )

        deletion_rounds = [
            {
                'filepath_glob': 'blocks/index/*.ldb',
                'error_message': 'Error opening block database.',
                'startup_args': [],
            },
            {
                'filepath_glob': 'chainstate/*.ldb',
                'error_message': 'Error opening coins database.',
                'startup_args': ['-checklevel=4'],
            },
            {
                'filepath_glob': 'blocks/blk*.dat',
                'error_message': 'Error loading block database.',
                'startup_args': ['-checkblocks=200', '-checklevel=4'],
            },
            {
                'filepath_glob': 'indexes/txindex/MANIFEST*',
                'error_message': 'LevelDB error: Corruption: CURRENT points to a non-existent file',
                'startup_args': ['-txindex=1'],
            },
            {
                'filepath_glob': 'indexes/txospenderindex/db/MANIFEST*',
                'error_message': 'LevelDB error: Corruption: CURRENT points to a non-existent file',
                'startup_args': ['-txospenderindex=1'],
            },
            # Removing these files does not result in a startup error:
            # 'indexes/blockfilter/basic/*.dat', 'indexes/blockfilter/basic/db/*.*', 'indexes/coinstatsindex/db/*.*',
            # 'indexes/txindex/*.log', 'indexes/txindex/CURRENT', 'indexes/txindex/LOCK'
        ]

        perturbation_rounds = [
            {
                'filepath_glob': 'blocks/index/*.ldb',
                'error_message': 'Error loading block database.',
                'startup_args': [],
            },
            {
                'filepath_glob': 'chainstate/*.ldb',
                'error_message': 'Error opening coins database.',
                'startup_args': [],
            },
            {
                'filepath_glob': 'blocks/blk*.dat',
                'error_message': 'Corrupted block database detected.',
                'startup_args': ['-checkblocks=200', '-checklevel=4'],
            },
            {
                'filepath_glob': 'indexes/blockfilter/basic/db/*.*',
                'error_message': 'LevelDB error: Corruption',
                'startup_args': ['-blockfilterindex=1'],
            },
            {
                'filepath_glob': 'indexes/coinstatsindex/db/*.*',
                'error_message': 'LevelDB error: Corruption',
                'startup_args': ['-coinstatsindex=1'],
            },
            {
                'filepath_glob': 'indexes/txindex/*.log',
                'error_message': 'LevelDB error: Corruption',
                'startup_args': ['-txindex=1'],
            },
            {
                'filepath_glob': 'indexes/txindex/CURRENT',
                'error_message': 'LevelDB error: Corruption',
                'startup_args': ['-txindex=1'],
            },
            {
                'filepath_glob': 'indexes/txospenderindex/db/*',
                'error_message': 'LevelDB error: Corruption',
                'startup_args': ['-txospenderindex=1'],
            },
            # Perturbing these files does not result in a startup error:
            # 'indexes/blockfilter/basic/*.dat', 'indexes/txindex/MANIFEST*', 'indexes/txindex/LOCK'
        ]

        for round_info in deletion_rounds:
            file_patt = round_info['filepath_glob']
            err_fragment = round_info['error_message']
            startup_args = round_info['startup_args']
            target_files = list(node.chain_path.glob(file_patt))
            assert target_files, f"Failed to find expected files: {file_patt}"

            for target_file in target_files:
                self.log.info(f"Deleting file to ensure failure {target_file}")
                bak_path = str(target_file) + ".bak"
                target_file.rename(bak_path)

            start_expecting_error(err_fragment, startup_args)

            for target_file in target_files:
                bak_path = str(target_file) + ".bak"
                self.log.debug(f"Restoring file from {bak_path} and restarting")
                Path(bak_path).rename(target_file)

            self.check_clean_start(node, ALL_INDEX_ARGS)
            self.stop_node(0)

        self.log.info("Test startup errors after perturbing certain essential files")
        dirs = ["blocks", "chainstate", "indexes"]
        for round_info in perturbation_rounds:
            file_patt = round_info['filepath_glob']
            err_fragment = round_info['error_message']
            startup_args = round_info['startup_args']

            for dir in dirs:
                shutil.copytree(node.chain_path / dir, node.chain_path / f"{dir}_bak")
            target_files = list(node.chain_path.glob(file_patt))
            assert target_files, f"Failed to find expected files: {file_patt}"

            for target_file in target_files:
                self.log.info(f"Perturbing file to ensure failure {target_file}")
                with open(target_file, "r+b") as tf:
                    # Since the genesis block is not checked by -checkblocks, the
                    # perturbation window must be chosen such that a higher block
                    # in blk*.dat is affected.
                    tf.seek(150)
                    tf.write(b"1" * 200)

            start_expecting_error(err_fragment, startup_args)

            for dir in dirs:
                self.cleanup_folder(node.chain_path / dir)
                shutil.move(node.chain_path / f"{dir}_bak", node.chain_path / dir)

    def init_pid_test(self):
        BITCOIN_PID_FILENAME_CUSTOM = "my_fancy_bitcoin_pid_file.foobar"

        self.log.info("Test specifying custom pid file via -pid command line option")
        custom_pidfile_relative = BITCOIN_PID_FILENAME_CUSTOM
        self.log.info(f"-> path relative to datadir ({custom_pidfile_relative})")
        self.restart_node(0, [f"-pid={custom_pidfile_relative}"])
        datadir = self.nodes[0].chain_path
        assert not (datadir / BITCOIN_PID_FILENAME_DEFAULT).exists()
        assert (datadir / custom_pidfile_relative).exists()
        self.stop_node(0)
        assert not (datadir / custom_pidfile_relative).exists()

        custom_pidfile_absolute = Path(self.options.tmpdir) / BITCOIN_PID_FILENAME_CUSTOM
        self.log.info(f"-> absolute path ({custom_pidfile_absolute})")
        self.restart_node(0, [f"-pid={custom_pidfile_absolute}"])
        assert not (datadir / BITCOIN_PID_FILENAME_DEFAULT).exists()
        assert custom_pidfile_absolute.exists()
        self.stop_node(0)
        assert not custom_pidfile_absolute.exists()

    def init_snapshot_test(self):
        node = self.nodes[0]
        snapshot_dir = node.chain_path / "chainstate_snapshot"
        normalized_marker = node.chain_path / "chainstate" / "base_blockhash"
        malformed_msg = "Ignoring malformed AssumeUTXO snapshot directory"
        self.log.info("Ignore a regular file and the snapshot marker left in a fully validated chainstate")
        snapshot_dir.touch()
        normalized_marker.write_bytes(bytes(32))
        with node.assert_debug_log([], unexpected_msgs=[malformed_msg]):
            self.check_clean_start(node, [])
            self.stop_node(0)
        snapshot_dir.unlink()
        normalized_marker.unlink()

        self.log.info("Warn about a malformed snapshot directory")
        snapshot_dir.mkdir()
        with node.assert_debug_log([malformed_msg]):
            self.check_clean_start(node, [])
            self.stop_node(0)
        assert_equal(list(snapshot_dir.iterdir()), [])

        self.log.info("Reject unfinished AssumeUTXO snapshots without changing storage")
        marker = snapshot_dir / "base_blockhash"
        marker.write_bytes(bytes(32))

        def storage_hashes():
            return {path: sha256sum_file(path)
                    for directory in (node.blocks_path, node.chain_path / "chainstate", snapshot_dir)
                    for path in directory.rglob("*") if path.is_file()}

        before = storage_hashes()
        for args in [[], ["-reindex"], ["-reindex-chainstate"]]:
            node.assert_start_raises_init_error(
                extra_args=args,
                expected_msg=f"Error: An AssumeUTXO snapshot was found in {snapshot_dir}. Use a version that supports AssumeUTXO to finish any remaining background validation and restart it once before upgrading, or delete this directory and restart with -reindex to discard the snapshot and rebuild the block index.",
            )
            assert_equal(storage_hashes(), before)
        marker.unlink()
        snapshot_dir.rmdir()

    def break_wait_test(self):
        """Test what happens when a break signal is sent during a
        waitforblockheight RPC call with a long timeout. Ctrl-Break is sent on
        Windows and SIGTERM is sent on other platforms, to trigger the same node
        shutdown sequence that would happen if Ctrl-C were pressed in a
        terminal. (This can be different than the node shutdown sequence that
        happens when the stop RPC is sent.)

        The waitforblockheight call should be interrupted and return right away,
        and not time out."""

        self.log.info("Testing waitforblockheight RPC call followed by break signal")
        node = self.nodes[0]

        self.start_node(node.index, **get_process_group_kwargs())

        current_height = node.getblock(node.getbestblockhash())['height']

        with ThreadPoolExecutor(max_workers=1) as ex:
            # Call waitforblockheight with wait timeout longer than RPC timeout,
            # so it is possible to distinguish whether it times out or returns
            # early. If it times out it will throw an exception, and if it
            # returns early it will return the current block height.
            self.log.debug(f"Calling waitforblockheight with {self.rpc_timeout} sec RPC timeout")
            fut = ex.submit(node.waitforblockheight, height=current_height+1, timeout=self.rpc_timeout*1000*2)

            self.wait_until(lambda: any(c["method"] == "waitforblockheight" for c in node.cli.getrpcinfo()["active_commands"]))

            self.log.debug(f"Sending break signal to pid {node.process.pid}")
            if platform.system() == 'Windows':
                # Note: CTRL_C_EVENT should not be sent here because unlike
                # CTRL_BREAK_EVENT it can not be targeted at a specific process
                # group and may behave unpredictably.
                node.process.send_signal(signal.CTRL_BREAK_EVENT)
            else:
                # Note: signal.SIGINT would work here as well
                node.process.send_signal(signal.SIGTERM)
            node.process.wait()

            result = fut.result()
            self.log.debug(f"waitforblockheight returned {result!r}")
            assert_equal(result["height"], current_height)
            node.wait_until_stopped()

    def init_empty_test(self):
        self.log.info("Test that stopping and restarting a node that has done nothing is not causing a failure")
        options = [
            [],
            ALL_INDEX_ARGS,
        ]
        for option in options:
            self.restart_node(1, option)

    def restart_node_with_fd_limit(self, limit):
        """Restart node 1 with a given soft RLIMIT_NOFILE. Skips if the limit cannot be set."""
        import resource
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        try:
            resource.setrlimit(resource.RLIMIT_NOFILE, (limit, hard))
        except (ValueError, OSError):
            self.log.warning(f"Skipping rlimit test: cannot set soft limit (hard={hard})")
            return
        try:
            self.restart_node(1)
            self.log.debug(f"Node started successfully with RLIM_INFINITY limit (soft={limit})")
        finally:
            resource.setrlimit(resource.RLIMIT_NOFILE, (soft, hard))
            self.log.debug(f"Restored previous RLIMIT_NOFILE limits (soft={soft}, hard={hard})")

    def init_rlimit_test(self):
        """Test that bitcoind starts correctly when the soft RLIMIT_NOFILE limit is RLIM_INFINITY."""
        if self.RLIM_INFINITY is None:
            self.log.warning("Skipping: resource module not available")
            return

        self.log.info("Testing node startup with RLIM_INFINITY fd limit")
        self.restart_node_with_fd_limit(self.RLIM_INFINITY)

    def init_rlimit_large_test(self):
        """Test that bitcoind starts correctly when the soft RLIMIT_NOFILE limit is above INT_MAX."""
        if self.RLIM_INFINITY is None:
            self.log.warning("Skipping: resource module not available")
            return

        self.log.info("Testing node startup with fd limit above INT_MAX")
        self.restart_node_with_fd_limit(1 << 31)

    def init_fd_overflow_test(self):
        node = self.nodes[1]
        if node.running:
            self.stop_node(1)

        # A value larger than any possible int saturates to INT_MAX during arg parsing.
        # Adding in other file descriptor requirements is guaranteed to overflow,
        # so expect an InitError before RaiseFileDescriptorLimit() is called.
        self.log.info("Checking -rpcmaxconnections setting that would overflow int is rejected")
        node.assert_start_raises_init_error(
            extra_args=[f"-rpcmaxconnections={2**64}"],
            expected_msg="Error: Too many file descriptors requested.",
            match=ErrorMatch.PARTIAL_REGEX
        )

        self.log.info("Checking -rpcmaxconnections is ignored when disabling the HTTP server")
        with node.assert_debug_log(
            expected_msgs = ["net thread start"],
            unexpected_msgs = ["Initialized HTTP server"],
            timeout = 10
        ):
            node.start(extra_args=[f"-rpcmaxconnections={2**64}", "-server=0"], **get_process_group_kwargs())
        # No HTTP server, no RPC `stop`
        sigterm_node(node)

        # From net.h
        MAX_PEER_CONNECTIONS = 2000

        self.log.info("Checking -maxconnections is capped before reserving file descriptors")
        for requested, parsed in [(MAX_PEER_CONNECTIONS + 1, MAX_PEER_CONNECTIONS + 1), (2**64, 2**31 - 1)]:
            warning = f"Reducing -maxconnections from {parsed} to {MAX_PEER_CONNECTIONS}."
            self.restart_node(1, extra_args=[f"-maxconnections={requested}"])
            self.stop_node(1, expected_stderr=re.compile(re.escape(warning)))

        if self.RLIM_INFINITY is not None:
            # Get the platform's file descriptor limit, if possible
            import resource
            soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
            # Stay within the -maxconnections cap so the descriptor limit is what reduces it
            soft = min(soft, MAX_PEER_CONNECTIONS)

            # Lower the hard limit so RaiseFileDescriptorLimit() has a ceiling.
            # The hard limit can not be raised again without root privilges,
            # so this test should always be left for last in the process.
            try:
                resource.setrlimit(resource.RLIMIT_NOFILE, (soft, soft))
            except (ValueError, OSError):
                self.log.warning(f"Skipping rlimit test: cannot reduce hard limit (soft={soft}, hard={hard})")
                return

            self.log.info("Checking that large -maxconnections setting gets adjusted for available file descriptors")
            # Note this prints a message to the log and stderr but does not abort the process
            with node.assert_debug_log(expected_msgs=[f"Reducing -maxconnections from {soft} "]):
                self.restart_node(1, extra_args=[f"-maxconnections={soft}"])
            self.stop_node(1, expected_stderr=re.compile(f"Reducing -maxconnections from {soft} "))

            # From httpserver.h
            DEFAULT_MAX_HTTP_CONNECTIONS = 16

            self.log.info("Checking -rpcmaxconnections gets blamed if available file descriptors are insufficient")
            node.assert_start_raises_init_error(
                extra_args=[f"-rpcmaxconnections={DEFAULT_MAX_HTTP_CONNECTIONS + 1}", f"-maxconnections={soft}"],
                expected_msg="Not enough file descriptors available. Try reducing -rpcmaxconnections",
                match=ErrorMatch.PARTIAL_REGEX
            )

    def run_test(self):
        self.init_pid_test()
        self.init_stress_test_interrupt()
        self.init_stress_test_removals()
        self.init_snapshot_test()
        self.break_wait_test()
        self.init_empty_test()
        self.init_rlimit_test()
        self.init_rlimit_large_test()
        self.init_fd_overflow_test()


if __name__ == '__main__':
    InitTest(__file__).main()
