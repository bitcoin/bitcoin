#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import argparse
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.append(str(Path(__file__).resolve().parent.parent / "test"))
from download_utils import download_script_assets


def get_build_dir() -> Path:
    return Path.cwd() / "build🏗️"


def run(cmd, **kwargs):
    print("+ " + shlex.join(cmd), flush=True)
    kwargs.setdefault("check", True)
    try:
        return subprocess.run(cmd, **kwargs)
    except Exception as e:
        sys.exit(str(e))


def unpack_binaries():
    build_dir = get_build_dir()
    build_dir.mkdir(parents=True, exist_ok=False)
    run(["tar", "-xf", "macos-arm64-binaries.tar", "-C", str(build_dir)])
    bitcoind = build_dir / "bin" / "bitcoind"
    run([str(bitcoind), "-version"])


def prepare_tests():
    # Best-effort emulation of test/CMakeLists.txt.
    workspace = Path.cwd()
    config_path = get_build_dir() / "test" / "config.ini"
    shutil.copytree(
        workspace / "test" / "functional",
        get_build_dir() / "test" / "functional",
    )
    shutil.copytree(
        workspace / "src" / "test" / "data",
        get_build_dir() / "src" / "test" / "data",
    )
    (workspace / "test" / "with_sanitizer_env.py.in").rename(
        get_build_dir() / "test" / "with_sanitizer_env.py",
    )
    rpcauth_path = workspace / "share" / "rpcauth" / "rpcauth.py"
    replacements = {
        "SRCDIR=": f"SRCDIR={workspace}",
        "BUILDDIR=": f"BUILDDIR={get_build_dir()}",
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
    build_dir = get_build_dir()
    os.environ["DYLD_LIBRARY_PATH"] = str(build_dir / "lib")
    # Can't use ctest here like other jobs as we don't have a CMake build tree.
    commands = [
        [str(build_dir / "bin" / "test_bitcoin-qt")],
        # Intentionally run sequentially here, to catch test case failures caused by dirty global state from prior test cases:
        [str(build_dir / "bin" / "test_bitcoin"), "-l", "test_suite"],
        [str(build_dir / "bin" / "test_kernel")],
        [str(build_dir / "src" / "secp256k1" / "bin" / "exhaustive_tests")],
        [str(build_dir / "src" / "secp256k1" / "bin" / "noverify_tests")],
        [str(build_dir / "src" / "secp256k1" / "bin" / "tests")],
        [str(build_dir / "src" / "univalue" / "object")],
        [str(build_dir / "src" / "univalue" / "unitester")],
    ]
    for cmd in commands:
        run(cmd)


def run_functional_tests():
    workspace = Path.cwd()
    os.environ["DYLD_LIBRARY_PATH"] = str(get_build_dir() / "lib")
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
        str(get_build_dir() / "test" / "functional" / "test_runner.py"),
        "--jobs",
        num_procs,
        "--quiet",
        f"--tmpdirprefix={workspace / 'func 🧪'}",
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
