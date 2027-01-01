#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import argparse
import os
import re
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


def print_version():
    bitcoind = get_build_dir() / "bin" / "bitcoind.exe"
    run([str(bitcoind), "-version"])


def check_imports():
    bitcoind = get_build_dir() / "bin" / "bitcoind.exe"
    output = run(
        ["dumpbin.exe", "/imports", str(bitcoind)],
        capture_output=True,
        text=True,
    ).stdout
    dlls = re.findall(r"^\s*(\S+\.dll)\s*$", output, re.IGNORECASE | re.MULTILINE)
    print("\n".join(dlls))

    # Ensure the executable is linked against the expected C runtime.
    dlls = {name.lower() for name in dlls}
    uses_ucrt = any(name.startswith("api-ms-win-crt-") for name in dlls)
    if not uses_ucrt:
        sys.exit("Imported DLLs do not match the expected UCRT C runtime.")


def check_manifests():
    release_dir = get_build_dir() / "bin"
    manifest_path = release_dir / "bitcoind.manifest"

    cmd_bitcoind_manifest = [
        "mt.exe",
        "-nologo",
        f"-inputresource:{release_dir / 'bitcoind.exe'}",
        f"-out:{manifest_path}",
    ]
    run(cmd_bitcoind_manifest)
    print(manifest_path.read_text())

    skipped = {  # Skip as they currently do not have manifests
        "fuzz.exe",
        "bench_bitcoin.exe",
    }
    for entry in release_dir.iterdir():
        if entry.suffix.lower() != ".exe":
            continue
        if entry.name in skipped:
            print(f"Skipping {entry.name} (no manifest present)")
            continue
        print(f"Checking {entry.name}")
        run(["mt.exe", "-nologo", f"-inputresource:{entry}", "-validate_manifest"])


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
    cmd_download_prev_rel = [
        sys.executable,
        str(workspace / "test" / "get_previous_releases.py"),
    ]
    run(cmd_download_prev_rel)
    run([sys.executable, "-m", "pip", "install", "pyzmq"])

    dest = workspace / "unit_test_data"
    download_script_assets(dest)


def run_functional_tests():
    workspace = Path.cwd()
    num_procs = str(os.process_cpu_count())
    test_runner_cmd = [
        sys.executable,
        str(get_build_dir() / "test" / "functional" / "test_runner.py"),
        "--jobs",
        num_procs,
        "--quiet",
        f"--tmpdirprefix={workspace / 'func 🧪'}",
        "--combinedlogslen=99999999",
        *shlex.split(os.environ.get("TEST_RUNNER_EXTRA", "").strip()),
        # Tests using ancient releases fail on Windows because of emojis in the test data directory.
        "--exclude",
        "feature_unsupported_utxo_db.py",
        "--exclude",
        "wallet_ancient_migration.py",
    ]
    run(test_runner_cmd)

    # Run ancient release tests sequentially in ASCII-only tmp dir,
    # because they are excluded above due to lack of UTF-8 support in the
    # ancient release.
    for test_name in ["feature_unsupported_utxo_db", "wallet_ancient_migration"]:
        cmd = [
            sys.executable,
            str(get_build_dir() / "test" / "functional" / f"{test_name}.py"),
            "--previous-releases",
            "--tmpdir",
            str(workspace / f"test_{test_name}"),
        ]
        run(cmd)


def run_unit_tests():
    workspace = Path.cwd()
    os.environ["DIR_UNIT_TEST_DATA"] = str(workspace / "unit_test_data")
    os.environ["QT_ASSUME_STDERR_HAS_CONSOLE"] = "1"
    # Can't use ctest here like other jobs as we don't have a CMake build tree.
    commands = [
        [str(get_build_dir() / "bin" / "test_bitcoin-qt.exe")],
        # Intentionally run sequentially here, to catch test case failures caused by dirty global state from prior test cases:
        [str(get_build_dir() / "bin" / "test_bitcoin.exe"), "-l", "test_suite"],
        [str(get_build_dir() / "bin" / "test_kernel.exe")],
        [str(get_build_dir() / "src" / "secp256k1" / "bin" / "exhaustive_tests.exe")],
        [str(get_build_dir() / "src" / "secp256k1" / "bin" / "noverify_tests.exe")],
        [str(get_build_dir() / "src" / "secp256k1" / "bin" / "tests.exe")],
        [str(get_build_dir() / "src" / "univalue" / "object.exe")],
        [str(get_build_dir() / "src" / "univalue" / "unitester.exe")],
    ]
    for cmd in commands:
        run(cmd)


def main():
    parser = argparse.ArgumentParser(description="Utility to run Windows CI steps.")
    steps = {
        f.__name__: f
        for f in [
            print_version,
            check_imports,
            check_manifests,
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
