#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import argparse
import os
import shlex
import subprocess
import sys
from pathlib import Path

sys.path.append(str(Path(__file__).resolve().parent.parent / "test"))
from download_utils import download_script_assets


def run(cmd, **kwargs):
    print("+ " + shlex.join(cmd), flush=True)
    kwargs.setdefault("check", True)
    try:
        return subprocess.run(cmd, **kwargs)
    except Exception as e:
        sys.exit(str(e))


def unpack_binaries():
    run(["tar", "-xf", "macos-arm64-binaries.tar"])
    bitcoind = Path.cwd() / "bin" / "bitcoind"
    run([str(bitcoind), "-version"])


def prepare_tests():
    workspace = Path.cwd()
    config_path = workspace / "test" / "config.ini"
    sanitizer_env_path = workspace / "test" / "with_sanitizer_env.py"
    sanitizer_env_path.with_suffix(".py.in").rename(sanitizer_env_path)
    rpcauth_path = workspace / "share" / "rpcauth" / "rpcauth.py"
    replacements = {
        "SRCDIR=": f"SRCDIR={workspace}",
        "BUILDDIR=": f"BUILDDIR={workspace}",
        "RPCAUTH=": f"RPCAUTH={rpcauth_path}",
    }
    lines = config_path.read_text().splitlines()
    for index, line in enumerate(lines):
        for prefix, new_value in replacements.items():
            if line.startswith(prefix):
                lines[index] = new_value
                break
    content = "\n".join(lines) + "\n"
    config_path.write_text(content)
    print(content)
    run([sys.executable, str(workspace / "test" / "get_previous_releases.py")])

    dest = workspace / "unit_test_data"
    download_script_assets(dest)


def run_unit_tests():
    workspace = Path.cwd()
    os.environ["DIR_UNIT_TEST_DATA"] = str(workspace / "unit_test_data")
    os.environ["DYLD_LIBRARY_PATH"] = str(workspace / "lib")
    # Can't use ctest here like other jobs as we don't have a CMake build tree.
    commands = [
        ["./bin/test_bitcoin-qt"],
        # Intentionally run sequentially here, to catch test case failures caused by dirty global state from prior test cases:
        ["./bin/test_bitcoin", "-l", "test_suite"],
        ["./bin/test_kernel"],
        ["./src/secp256k1/bin/exhaustive_tests"],
        ["./src/secp256k1/bin/noverify_tests"],
        ["./src/secp256k1/bin/tests"],
        ["./src/univalue/object"],
        ["./src/univalue/unitester"],
    ]
    for cmd in commands:
        run(cmd)


def run_functional_tests():
    workspace = Path.cwd()
    os.environ["DYLD_LIBRARY_PATH"] = str(workspace / "lib")
    os.environ["UV_HTTP_RETRIES"] = "5"
    num_procs = str(os.cpu_count())
    test_runner_cmd = [
        # Use uv (with .python-version) so a prebuilt pycapnp wheel is available without Homebrew Cap'n Proto.
        "uv",
        "run",
        "--with",
        "pycapnp",
        "--with",
        "pyzmq",
        str(workspace / "test" / "functional" / "test_runner.py"),
        "--jobs",
        num_procs,
        "--quiet",
        f"--tmpdirprefix={workspace / '_ _'}",
        "--combinedlogslen=99999999",
        *shlex.split(os.environ.get("TEST_RUNNER_EXTRA", "").strip()),
    ]
    run(test_runner_cmd)


def main():
    parser = argparse.ArgumentParser(description="Utility to run macOS cross CI steps.")
    steps = {
        f.__name__: f
        for f in [
            unpack_binaries,
            prepare_tests,
            run_unit_tests,
            run_functional_tests,
        ]
    }
    parser.add_argument("step", choices=steps, help="CI step to perform.")
    args = parser.parse_args()

    os.environ.setdefault(
        "PREVIOUS_RELEASES_DIR",
        str(Path.cwd() / "previous_releases"),
    )

    steps[args.step]()


if __name__ == "__main__":
    main()
