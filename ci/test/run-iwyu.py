#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import json
import os
import re
import runpy
import shlex
import subprocess
import sys
from pathlib import Path


# Source files directly in src/ where IWYU warnings are treated as errors.
IWYU_SRC_FILES = [
    "chain.cpp",
    "clientversion.cpp",
    "core_io.cpp",
    "headerssync.cpp",
    "init.cpp",
    "key_io.cpp",
    "merkleblock.cpp",
    "net.cpp",
    "net_types.cpp",
    "pow.cpp",
    "rest.cpp",
    "signet.cpp",
]
IWYU_SRC_REGEX = "|".join(re.escape(f) for f in IWYU_SRC_FILES)
# FILES_WITH_ENFORCED_IWYU represents source files where IWYU warnings are treated as errors.
# TODO: Consider enforcing IWYU across the entire codebase.
FILES_WITH_ENFORCED_IWYU = re.compile(
    r"/src/(((bench|common|consensus|crypto|index|init|kernel|policy|policy/fees|primitives|rpc|script|univalue/(lib|test)|util|zmq)/.*"
    r"|node/(block_template_manager|blockstorage|eviction|interfaces|miner|mini_miner|mining_args|utxo_snapshot)"
    r"|test/fuzz/(cmpctblock|kitchen_sink|minisketch|parse_univalue))\.cpp|" + IWYU_SRC_REGEX + r")"
)

IWYU_CI_OUT = Path("/tmp/iwyu_ci.out")


def run(cmd, **kwargs):
    print("+ " + shlex.join(cmd), flush=True)
    kwargs.setdefault("check", True)
    try:
        return subprocess.run(cmd, **kwargs)
    except Exception as e:
        sys.exit(str(e))


def excluded_subtrees(root: Path) -> list[str]:
    return runpy.run_path(str(root / "test/lint/lint_ignore_dirs.py"))["SHARED_EXCLUDED_SUBTREES"]


def run_iwyu(root: Path, build_dir: Path, compile_commands: str, makejobs: str, llvm_version: str) -> None:
    (build_dir / compile_commands).replace(build_dir / "compile_commands.json")
    clang_resource_dir = run(
        [f"clang-{llvm_version}", "-print-resource-dir"],
        stdout=subprocess.PIPE,
        text=True,
    ).stdout.strip()
    with (build_dir / "clang.intrinsics.imp").open("w") as mapping:
        run(
            [
                "python3",
                "/include-what-you-use/mapgen/iwyu-mapgen-clang-intrin.py",
                "--lang",
                "imp",
                f"{clang_resource_dir}/include",
            ],
            stdout=mapping,
        )

    # Stream the output like "2>&1 | tee", and fail if iwyu_tool exits nonzero,
    # as pipefail does in the shell script.
    iwyu_cmd = [
        "python3",
        "/include-what-you-use/iwyu_tool.py",
        "-p",
        str(build_dir),
        makejobs,
        "--",
        "-Xiwyu",
        "--cxx17ns",
        "-Xiwyu",
        f"--mapping_file={root / 'contrib/devtools/iwyu/bitcoin.core.imp'}",
        "-Xiwyu",
        f"--mapping_file={build_dir / 'clang.intrinsics.imp'}",
        "-Xiwyu",
        "--max_line_length=160",
        "-Xiwyu",
        r"--check_also=*/common/types\.h",
        "-Xiwyu",
        r"--check_also=*/consensus/*\.h",
        "-Xiwyu",
        r"--check_also=*/interfaces/*\.h",
        "-Xiwyu",
        r"--check_also=*/primitives/transaction_identifier\.h",
        "-Xiwyu",
        r"--check_also=*/rpc/protocol\.h",
    ]
    print("+ " + shlex.join(iwyu_cmd), flush=True)
    with IWYU_CI_OUT.open("w") as out:
        proc = subprocess.Popen(
            iwyu_cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            sys.stdout.write(line)
            out.write(line)
        sys.stdout.flush()
        returncode = proc.wait()
    if returncode != 0:
        sys.exit(returncode)

    with IWYU_CI_OUT.open() as output:
        run(
            ["python3", "/include-what-you-use/fix_includes.py", "--nosafe_headers"],
            stdin=output,
        )

    # Undo edits to subtree headers. Subtree sources are filtered out of the
    # compilation database above, but IWYU can still edit a subtree header it
    # treats as associated with a source file outside the subtree (e.g.
    # minisketch.h for test/fuzz/minisketch.cpp).
    run(["git", "restore", "--", *excluded_subtrees(root)])
    diff = run(["git", "diff", "-U1"], stdout=subprocess.PIPE)
    run(
        ["./contrib/devtools/clang-format-diff.py", f"-binary=clang-format-{llvm_version}", "-p1", "-i", "-v"],
        input=diff.stdout,
    )


def main() -> None:
    root = Path(os.environ["BASE_ROOT_DIR"])
    os.chdir(root)
    build_dir = Path(os.environ["BASE_BUILD_DIR"])

    # Skip subtrees. They are maintained upstream, and IWYU output for them from
    # this job's IWYU version and mapping files can disagree with upstream (e.g.
    # libmultiprocess runs IWYU in its own CI and passes there).
    subtrees = re.compile("|".join(excluded_subtrees(root)))
    entries = [
        entry for entry in json.loads((build_dir / "compile_commands.json").read_text())
        if not subtrees.search(entry["file"])
    ]
    (build_dir / "compile_commands_iwyu_errors.json").write_text(
        json.dumps([entry for entry in entries if FILES_WITH_ENFORCED_IWYU.search(entry["file"])])
    )
    (build_dir / "compile_commands_iwyu_warnings.json").write_text(
        json.dumps([entry for entry in entries if not FILES_WITH_ENFORCED_IWYU.search(entry["file"])])
    )

    makejobs = os.environ["MAKEJOBS"]
    llvm_version = os.environ["IWYU_LLVM_V"]
    run_iwyu(root, build_dir, "compile_commands_iwyu_errors.json", makejobs, llvm_version)
    if run(["git", "--no-pager", "diff", "--exit-code"], check=False).returncode:
        print("^^^ ⚠️ Failure generated from IWYU")
        sys.exit(1)

    run_iwyu(root, build_dir, "compile_commands_iwyu_warnings.json", makejobs, llvm_version)
    run(["git", "--no-pager", "diff"])


if __name__ == "__main__":
    main()
