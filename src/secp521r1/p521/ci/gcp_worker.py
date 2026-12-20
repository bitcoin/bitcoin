#!/usr/bin/env python3
"""
Parallel Linux CI matrix runner for libsecp521r1 (runs on a GCP Spot VM or any
Docker host, and can also be invoked with --list for a local dry-run).

Parses .github/workflows/ci.yml directly so job definitions never drift from
GitHub Actions, runs each job inside an isolated working tree + Docker
container with the exact environment variables and ulimits used in GHA, and
writes per-job logs plus a structured summary.json.
"""

import argparse
import concurrent.futures
import itertools
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

try:
    import yaml
except ImportError:
    yaml = None


# Jobs that take longest run first (LPT scheduling) to minimize wall-clock tail.
JOB_PRIORITY = {
    "valgrind_debian": 100,
    "valgrind_x64_debian": 100,
    "valgrind_i686_debian": 100,
    "valgrind_arm64_debian": 100,
    "msan_debian": 95,
    "exhaustive_debian": 90,
    "sanitizers_debian": 85,
    "p521-fuzz-and-exhaustive": 82,
    "p521-32bit-checks": 80,
    "mingw_debian": 75,
    "s390x_debian": 70,
    "arm32_debian": 70,
    "ppc64le_debian": 70,
    "riscv64_debian": 70,
    "sage": 65,
    "release": 60,
    "i686_debian": 55,
    "x86_64-debian": 50,
    "arm64-debian": 50,
    "cxx_fpermissive_debian": 45,
    "cxx_headers_debian": 10,
}

NON_LINUX_JOBS = {
    "setup_gcp_runners",
    "teardown_gcp_runners",
    "teardown_gcp_x64",
    "teardown_gcp_arm64",
    "teardown_gcp_valgrind_i686",
    "docker_cache",
    "x86_64-macos-native",
    "arm64-macos-native",
    "win64-native",
    "win64-native-headers",
}


def norm_env_val(val):
    if val is None:
        return ""
    if isinstance(val, bool):
        return "true" if val else "false"
    return str(val)


def norm_env_dict(d):
    if not d:
        return {}
    return {str(k): norm_env_val(v) for k, v in d.items()}


def subst_matrix(val, matrix_vals):
    """Resolve simple ${{ matrix.foo }} / ${{ matrix.foo.bar }} expressions."""
    if not isinstance(val, str) or "${{" not in val:
        return val

    def repl(m):
        expr = m.group(1).strip()
        if not expr.startswith("matrix."):
            return m.group(0)
        cur = matrix_vals
        for part in expr.split(".")[1:]:
            if isinstance(cur, dict) and part in cur:
                cur = cur[part]
            else:
                return m.group(0)
        return norm_env_val(cur)

    return re.sub(r"\$\{\{\s*([^}]+?)\s*\}\}", repl, val)


def runner_to_arch(runner_str):
    r = (runner_str or "").lower()
    if "arm64_runner" in r or ("ubuntu" in r and "arm" in r):
        return "arm64"
    if "x64_runner" in r or "x64_2404_runner" in r or "vg_i686_runner" in r or "ubuntu" in r:
        return "x86_64"
    return None


def safe_slug(text):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", text).strip("_")[:120]


def format_env_label(env_overrides):
    if not env_overrides:
        return "default"
    parts = []
    for k in sorted(env_overrides.keys()):
        v = env_overrides[k]
        if len(v) > 28:
            v = v[:25] + "..."
        parts.append(f"{k}={v}")
    return ", ".join(parts)


def load_ci_jobs(ci_yml_path, arch_filter="x86_64", include_sage=True,
                 include_release=True, include_p521_extras=False,
                 cmd_mode="both", make_jobs=2, job_filters=None):
    """Parse .github/workflows/ci.yml and return a flat list of job specs."""
    if yaml is None:
        raise RuntimeError(
            "PyYAML is required to parse ci.yml (install python3-yaml)."
        )

    with open(ci_yml_path, "r", encoding="utf-8") as f:
        wf = yaml.safe_load(f)

    top_env = norm_env_dict(wf.get("env"))
    jobs_out = []

    if cmd_mode == "both":
        default_ci_cmd = "./ci/ci.sh && if [ -x ./p521/ci/ci.sh ]; then ./p521/ci/ci.sh; fi"
    elif cmd_mode == "p521-only":
        default_ci_cmd = "./p521/ci/ci.sh"
    elif cmd_mode == "upstream-only":
        default_ci_cmd = "./ci/ci.sh"
    else:
        raise ValueError(f"Unknown cmd_mode: {cmd_mode}")

    for job_id, job in wf.get("jobs", {}).items():
        if job_id in NON_LINUX_JOBS:
            continue
        if job_id == "sage" and not include_sage:
            continue
        if job_id == "release" and not include_release:
            continue

        job_env_raw = norm_env_dict(job.get("env"))
        strategy = job.get("strategy", {})
        matrix = strategy.get("matrix", {})

        # Build matrix combinations
        if matrix:
            keys = [k for k in matrix.keys() if k not in ("include", "exclude")]
            value_lists = [matrix[k] for k in keys]
            combos = [dict(zip(keys, vals)) for vals in itertools.product(*value_lists)]
            for inc in matrix.get("include", []):
                combos.append(dict(inc))
        else:
            combos = [{}]

        for combo in combos:
            runs_on = subst_matrix(norm_env_val(job.get("runs-on", "")), combo)
            cfg = combo.get("configuration")
            if isinstance(cfg, dict) and cfg.get("runner_key"):
                runs_on = str(cfg["runner_key"])
            arch = runner_to_arch(runs_on)
            if arch is None:
                continue
            if arch_filter != "all" and arch != arch_filter:
                continue

            # Merge env: workflow -> job -> configuration.env_vars -> env_vars
            env = dict(top_env)
            for k, v in job_env_raw.items():
                env[k] = subst_matrix(v, combo)

            cfg = combo.get("configuration")
            cfg_env = {}
            if isinstance(cfg, dict):
                cfg_env = norm_env_dict(cfg.get("env_vars"))
                env.update(cfg_env)
            if "env_vars" in combo and isinstance(combo["env_vars"], dict):
                ev = norm_env_dict(combo["env_vars"])
                cfg_env.update(ev)
                env.update(ev)

            env["MAKEFLAGS"] = f"-j{make_jobs}"

            # Build readable label
            label_parts = []
            if "cc" in combo:
                label_parts.append(str(combo["cc"]))
            if isinstance(cfg, dict):
                if cfg.get("binary_arch"):
                    label_parts.append(str(cfg["binary_arch"]))
                if cfg.get("job_name"):
                    label_parts.append(str(cfg["job_name"]))
            if cfg_env:
                label_parts.append(format_env_label(cfg_env))
            label = f"{job_id}[{'; '.join(label_parts)}]" if label_parts else job_id

            # Determine image type and command
            image_kind = "debian"
            if job_id == "cxx_headers_debian":
                if cmd_mode == "p521-only":
                    cmd = (
                        "g++ -Werror -Iinclude -Ip521/include p521/include/*.h && "
                        "clang -Werror -x c++-header -Iinclude -Ip521/include p521/include/*.h"
                    )
                elif cmd_mode == "upstream-only":
                    cmd = (
                        "g++ -Werror include/*.h && "
                        "clang -Werror -x c++-header include/*.h"
                    )
                else:
                    cmd = (
                        "g++ -Werror include/*.h && "
                        "clang -Werror -x c++-header include/*.h && "
                        "if [ -d p521/include ]; then "
                        "  g++ -Werror -Iinclude -Ip521/include p521/include/*.h && "
                        "  clang -Werror -x c++-header -Iinclude -Ip521/include p521/include/*.h; "
                        "fi"
                    )
            elif job_id == "p521_checks_debian":
                cmd = "if [ -x ./p521/ci/check_repro.sh ]; then ./p521/ci/check_repro.sh; fi"
            elif job_id == "p521_fuzz_and_exhaustive_debian":
                cmd = "if [ -x ./p521/ci/check_fuzz_exhaustive.sh ]; then ./p521/ci/check_fuzz_exhaustive.sh; fi"
            elif job_id == "sage":
                image_kind = "sage"
                cmd = "cd sage && sage prove_group_implementations.sage"
            elif job_id == "release":
                # Run autotools distcheck + autotools install + cmake install inside Debian image
                # (installing cmake if not already present in the container).
                cmd = (
                    "set -eux; "
                    "if ! command -v cmake >/dev/null 2>&1; then "
                    "  apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends cmake >/dev/null; "
                    "fi; "
                    "./autogen.sh && ./configure --enable-dev-mode && make distcheck; "
                    "./autogen.sh && ./configure --prefix=/tmp/ci-install && make clean && make install; "
                    "gcc -o /tmp/ecdsa_at examples/ecdsa.c $(PKG_CONFIG_PATH=/tmp/ci-install/lib/pkgconfig pkg-config --cflags --libs libsecp256k1) -Wl,-rpath,/tmp/ci-install/lib && /tmp/ecdsa_at; "
                    "cmake -B /tmp/ci-build -DCMAKE_INSTALL_PREFIX=/tmp/ci-install-cm && cmake --build /tmp/ci-build -j" + str(make_jobs) + " && cmake --install /tmp/ci-build; "
                    "gcc -o /tmp/ecdsa_cm examples/ecdsa.c -I /tmp/ci-install-cm/include -L /tmp/ci-install-cm/lib -l secp256k1 -Wl,-rpath,/tmp/ci-install-cm/lib && /tmp/ecdsa_cm"
                )
            else:
                cmd = default_ci_cmd

            # Honor exact priority (boost valgrind/msan/distcheck/O0)
            prio = JOB_PRIORITY.get(job_id, 50)
            if env.get("BUILD") == "distcheck":
                prio += 15
            if "gcc-snapshot" in env.get("CC", "") or "clang-snapshot" in env.get("CC", ""):
                prio += 5

            jobs_out.append({
                "job_id": job_id,
                "label": label,
                "arch": arch,
                "image_kind": image_kind,
                "env": env,
                "cmd": cmd,
                "priority": prio,
            })

    # Optional p521-bench Linux extras (EXHAUSTIVE_TEST_ORDER + libFuzzer + 32-bit/precomp checks)
    if include_p521_extras and arch_filter in ("x86_64", "all"):
        jobs_out.append({
            "job_id": "p521-fuzz-and-exhaustive",
            "label": "p521-fuzz-and-exhaustive[all orders -DVERIFY + ASan/UBSan + Clang libFuzzer]",
            "arch": "x86_64",
            "image_kind": "debian",
            "env": {"MAKEFLAGS": f"-j{make_jobs}"},
            "cmd": (
                "set -eux; cd p521; "
                "if grep -q '^check-exhaustive-orders:' Makefile; then "
                "  make B=build-ex-orders CFLAGS='-O2 -DVERIFY -Werror' check-exhaustive-orders; "
                "fi; "
                "if grep -q '^check-fuzz:' Makefile; then "
                "  make B=build-fuzz-smoke CFLAGS='-O2 -fsanitize=address,undefined -Werror' check-fuzz; "
                "fi; "
                "if grep -q '^fuzz-libfuzzer:' Makefile; then "
                "  make B=build-fuzz-lf CC=clang fuzz-libfuzzer; "
                "fi"
            ),
            "priority": JOB_PRIORITY["p521-fuzz-and-exhaustive"],
        })
        jobs_out.append({
            "job_id": "p521-32bit-checks",
            "label": "p521-32bit-checks[int128_struct + windows + modules + gen repro + coinclusion + 3x valgrind ctime]",
            "arch": "x86_64",
            "image_kind": "debian",
            "env": {"MAKEFLAGS": f"-j{make_jobs}"},
            "cmd": (
                "set -eux; cd p521; "
                "make B=build-struct CFLAGS='-O2 -DUSE_FORCE_WIDEMUL_INT128_STRUCT' check; "
                "make B=build-w2 ECMULT_WINDOW_SIZE=2 CFLAGS='-O2' check; "
                "make B=build-w8 ECMULT_WINDOW_SIZE=8 CFLAGS='-O2' check; "
                "make B=build-nomod P521_MODULES='' CFLAGS='-O2' build-nomod/libsecp521r1.a build-nomod/test_core build-nomod/test_link && ./build-nomod/test_core 16 && ./build-nomod/test_link; "
                "make B=build-exonly P521_MODULES='-DENABLE_MODULE_EXTRAKEYS' CFLAGS='-O2' build-exonly/libsecp521r1.a build-exonly/test_core build-exonly/test_link && ./build-exonly/test_link; "
                "make B=build-ellonly P521_MODULES='-DENABLE_MODULE_ELLSQ' CFLAGS='-O2' build-ellonly/libsecp521r1.a build-ellonly/test_core build-ellonly/test_link && ./build-ellonly/test_link; "
                "make B=build-ecdhrec P521_MODULES='-DENABLE_MODULE_ECDH -DENABLE_MODULE_RECOVERY' CFLAGS='-O2' build-ecdhrec/libsecp521r1.a build-ecdhrec/test_core build-ecdhrec/test_link && ./build-ecdhrec/test_link; "
                "make B=build-sp P521_MODULES='-DENABLE_MODULE_EXTRAKEYS -DENABLE_MODULE_SILENTPAYMENTS' CFLAGS='-O2' build-sp/libsecp521r1.a build-sp/test_core build-sp/test_link && ./build-sp/test_link; "
                "make B=build-musig P521_MODULES='-DENABLE_MODULE_EXTRAKEYS -DENABLE_MODULE_MUSIG' CFLAGS='-O2 -Werror' build-musig/libsecp521r1.a build-musig/test_core build-musig/test_link && ./build-musig/test_link; "
                "make B=build-pre CFLAGS='-O2' precompute; "
                "python3 tools/gen_curve.py; "
                "python3 tools/gen_exhaustive_groups.py; "
                "python3 tools/gen_testdata.py; "
                "python3 tools/gen_moduledata.py; "
                "python3 tools/gen_wycheproof.py; "
                "python3 tools/check_headers.py; "
                "python3 tools/check_upstream_sync.py; "
                "git diff --exit-code src/; "
                "make B=build-ctime64 CFLAGS='-O2' check-ctime; "
                "make B=build-ctime-struct CFLAGS='-O2 -DUSE_FORCE_WIDEMUL_INT128_STRUCT' check-ctime; "
                "make B=build-ctime32 CFLAGS='-O2 -DUSE_FORCE_WIDEMUL_INT64' check-ctime"
            ),
            "priority": JOB_PRIORITY["p521-32bit-checks"],
        })

    if job_filters:
        wanted = set(job_filters)
        jobs_out = [
            j for j in jobs_out
            if j["job_id"] in wanted or any(pat in j["label"] for pat in wanted)
        ]

    # Longest-first deterministic ordering
    jobs_out.sort(key=lambda j: (-j["priority"], j["label"]))
    return jobs_out


def run_one_job(idx, total, job, repo_mirror, commit_sha, work_root, log_dir,
                debian_image, sage_image):
    t0 = time.monotonic()
    slug = f"{idx:03d}_{safe_slug(job['label'])}"
    workdir = work_root / slug
    log_path = log_dir / f"{slug}.log"
    image = sage_image if job["image_kind"] == "sage" else debian_image

    try:
        if workdir.exists():
            shutil.rmtree(workdir, ignore_errors=True)
        # Fast isolated clone from local mirror + checkout target commit
        subprocess.run(
            ["git", "clone", "--quiet", "--no-checkout", "--shared",
             str(repo_mirror), str(workdir)],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        subprocess.run(
            ["git", "-C", str(workdir), "checkout", "--quiet", commit_sha],
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

        docker_cmd = [
            "docker", "run", "--rm",
            "--ulimit", "nofile=32768",
            "--volume", f"{workdir}:/work",
            "--workdir", "/work",
        ]
        if job["image_kind"] == "sage":
            docker_cmd.extend(["--user", "root"])
        for k, v in sorted(job["env"].items()):
            docker_cmd.extend(["--env", f"{k}={v}"])
        docker_cmd.append(image)
        docker_cmd.extend([
            "bash", "-c",
            "git config --global --add safe.directory /work && " + job["cmd"],
        ])

        with open(log_path, "wb") as lf:
            header = (
                f"=== JOB {idx}/{total}: {job['label']} ===\n"
                f"=== COMMIT: {commit_sha} ===\n"
                f"=== IMAGE: {image} ===\n"
                f"=== CMD: {job['cmd']} ===\n\n"
            ).encode("utf-8")
            lf.write(header)
            lf.flush()
            proc = subprocess.run(
                docker_cmd,
                stdout=lf,
                stderr=subprocess.STDOUT,
            )
            rc = proc.returncode
    except Exception as exc:
        with open(log_path, "ab") as lf:
            lf.write(f"\n[gcp_worker exception]: {exc}\n".encode("utf-8"))
        rc = 125
    finally:
        # Free disk/tmpfs immediately after each job
        shutil.rmtree(workdir, ignore_errors=True)

    elapsed = time.monotonic() - t0
    return {
        "index": idx,
        "job_id": job["job_id"],
        "label": job["label"],
        "arch": job["arch"],
        "rc": rc,
        "passed": rc == 0,
        "elapsed_s": round(elapsed, 2),
        "log_file": str(log_path.name),
    }


def main():
    ap = argparse.ArgumentParser(description="Parallel Linux CI matrix worker")
    ap.add_argument("--ci-yml", default=".github/workflows/ci.yml",
                    help="Path to ci.yml workflow file")
    ap.add_argument("--arch", default="auto",
                    choices=["auto", "x86_64", "arm64", "all"],
                    help="Target architecture filter (default: auto-detect host)")
    ap.add_argument("--list", action="store_true",
                    help="Dry-run: list expanded jobs and exit")
    ap.add_argument("--repo-mirror", help="Path to local bare/normal git repo mirror")
    ap.add_argument("--commits", nargs="+",
                    help="Commit SHA(s) to validate in order")
    ap.add_argument("--image", help="Debian Docker image tag")
    ap.add_argument("--sage-image", default="sagemath/sagemath:latest",
                    help="SageMath Docker image tag")
    ap.add_argument("--out-dir", default="/var/tmp/p521-ci-out",
                    help="Output directory for logs and summary.json")
    ap.add_argument("--work-root", default="/var/tmp/p521-ci-work",
                    help="Scratch directory for isolated per-job worktrees")
    ap.add_argument("--parallelism", type=int, default=0,
                    help="Max concurrent containers (0 = auto based on nproc)")
    ap.add_argument("--make-jobs", type=int, default=2,
                    help="MAKEFLAGS -j value per container (default: 2)")
    ap.add_argument("--cmd-mode", default="both",
                    choices=["both", "p521-only", "upstream-only"],
                    help="Which CI scripts to execute")
    ap.add_argument("--no-sage", action="store_true",
                    help="Skip SageMath prover job")
    ap.add_argument("--no-release", action="store_true",
                    help="Skip release autotools/cmake job")
    ap.add_argument("--include-p521-extras", action="store_true",
                    help="Also run p521-bench fuzz-and-exhaustive + 32-bit/precomp checks")
    ap.add_argument("--filter", nargs="*", default=None,
                    help="Only run jobs whose job_id matches or label contains substring")
    ap.add_argument("--stop-on-commit-failure", action="store_true",
                    help="Abort remaining commits if a commit has any failing job")
    args = ap.parse_args()

    arch = args.arch
    if arch == "auto":
        m = platform.machine().lower()
        arch = "arm64" if m in ("aarch64", "arm64") else "x86_64"

    jobs = load_ci_jobs(
        args.ci_yml,
        arch_filter=arch,
        include_sage=not args.no_sage,
        include_release=not args.no_release,
        include_p521_extras=args.include_p521_extras,
        cmd_mode=args.cmd_mode,
        make_jobs=args.make_jobs,
        job_filters=args.filter,
    )

    if args.list:
        print(f"Expanded {len(jobs)} jobs for arch={arch} (cmd_mode={args.cmd_mode}):")
        for i, j in enumerate(jobs, 1):
            print(f"  {i:3d}. [{j['arch']:6s}] [{j['image_kind']:6s}] {j['label']}")
        return 0

    if not args.repo_mirror or not args.commits or not args.image:
        ap.error("--repo-mirror, --commits, and --image are required unless --list is used")

    ncpu = os.cpu_count() or 4
    parallelism = args.parallelism or max(1, ncpu // max(1, args.make_jobs))
    out_dir = Path(args.out_dir)
    work_root = Path(args.work_root)
    out_dir.mkdir(parents=True, exist_ok=True)
    work_root.mkdir(parents=True, exist_ok=True)

    # Apply sanitizer mmap_rnd_bits workaround on Linux hosts (matches GHA)
    subprocess.run(["sudo", "sysctl", "-w", "vm.mmap_rnd_bits=28"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Pre-pull Sage image once if needed so workers don't race
    if any(j["image_kind"] == "sage" for j in jobs):
        print(f"Pulling {args.sage_image}...", flush=True)
        subprocess.run(["docker", "pull", args.sage_image], check=True)

    overall_start = time.monotonic()
    summary = {
        "arch": arch,
        "ncpu": ncpu,
        "parallelism": parallelism,
        "make_jobs": args.make_jobs,
        "cmd_mode": args.cmd_mode,
        "commits": [],
        "all_passed": True,
    }

    for c_idx, sha in enumerate(args.commits, 1):
        short_sha = sha[:12]
        c_log_dir = out_dir / short_sha
        c_log_dir.mkdir(parents=True, exist_ok=True)
        c_work = work_root / short_sha
        c_work.mkdir(parents=True, exist_ok=True)

        # Get commit subject
        subj = subprocess.check_output(
            ["git", "-C", args.repo_mirror, "show", "-s", "--format=%s", sha],
            text=True,
        ).strip()
        print(
            f"\n=== Commit {c_idx}/{len(args.commits)}: {short_sha} ({subj}) "
            f"— {len(jobs)} jobs, parallelism={parallelism} (MAKEFLAGS=-j{args.make_jobs}) ===",
            flush=True,
        )

        c_t0 = time.monotonic()
        results = []
        done_count = 0
        fail_count = 0

        with concurrent.futures.ThreadPoolExecutor(max_workers=parallelism) as pool:
            futs = [
                pool.submit(
                    run_one_job,
                    i, len(jobs), job,
                    Path(args.repo_mirror), sha, c_work, c_log_dir,
                    args.image, args.sage_image,
                )
                for i, job in enumerate(jobs, 1)
            ]
            for fut in concurrent.futures.as_completed(futs):
                res = fut.result()
                results.append(res)
                done_count += 1
                status = "PASS" if res["passed"] else f"FAIL(rc={res['rc']})"
                if not res["passed"]:
                    fail_count += 1
                elapsed_c = time.monotonic() - c_t0
                print(
                    f"[{done_count:3d}/{len(jobs)}] {status:12s} "
                    f"({res['elapsed_s']:6.1f}s | wall {elapsed_c:6.1f}s) "
                    f"{res['label']}",
                    flush=True,
                )

        shutil.rmtree(c_work, ignore_errors=True)
        results.sort(key=lambda r: r["index"])
        c_elapsed = round(time.monotonic() - c_t0, 2)
        c_passed = (fail_count == 0)
        if not c_passed:
            summary["all_passed"] = False

        summary["commits"].append({
            "sha": sha,
            "short_sha": short_sha,
            "subject": subj,
            "total": len(jobs),
            "passed": len(jobs) - fail_count,
            "failed": fail_count,
            "all_passed": c_passed,
            "elapsed_s": c_elapsed,
            "jobs": results,
        })

        print(
            f"--- Commit {short_sha}: {len(jobs) - fail_count}/{len(jobs)} passed "
            f"in {c_elapsed:.1f}s ---",
            flush=True,
        )
        if not c_passed:
            print("Failed jobs:", flush=True)
            for r in results:
                if not r["passed"]:
                    print(f"  - {r['label']} (rc={r['rc']}, log={short_sha}/{r['log_file']})", flush=True)
            if args.stop_on_commit_failure:
                break

    summary["total_elapsed_s"] = round(time.monotonic() - overall_start, 2)
    with open(out_dir / "summary.json", "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)

    print(
        f"\n=== ALL DONE in {summary['total_elapsed_s']:.1f}s | "
        f"overall={'PASS' if summary['all_passed'] else 'FAIL'} ===",
        flush=True,
    )
    return 0 if summary["all_passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
