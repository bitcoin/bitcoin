#!/usr/bin/env python3
"""
Ephemeral GCP Spot VM CI orchestrator for libsecp521r1.

Runs the full Linux CI matrix from .github/workflows/ci.yml on high-CPU Spot
VMs in Google Cloud (x86_64 and/or arm64), caches ci/linux-debian.Dockerfile
in Artifact Registry, supports single commits or full commit stacks
(--commits base..HEAD) without pushing to GitHub, and guarantees VM teardown
on exit plus an OS-level self-destruct timer.

Usage examples:
  # One-time setup (enable APIs + create Artifact Registry repo):
  python3 p521/ci/gcp_ci.py setup --project MY_PROJECT

  # Build & cache the Debian CI image once (auto-called by `run` if missing):
  python3 p521/ci/gcp_ci.py build-image --arch x86_64

  # Run full x86_64 Linux CI matrix on HEAD (~5-10 min on n2-standard-32 Spot):
  python3 p521/ci/gcp_ci.py run --ref HEAD --include-p521-extras

  # Validate every commit in a re-stacked branch:
  python3 p521/ci/gcp_ci.py run --commits origin/master..HEAD --arch both

  # Clean up any stray p521-ci-* VMs:
  python3 p521/ci/gcp_ci.py cleanup
"""

import argparse
import concurrent.futures
import datetime
import hashlib
import json
import os
import shlex
import subprocess
import sys
import tempfile
import time
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_REGION = "us-central1"
DEFAULT_AR_REPO = "p521-ci"

ARCH_DEFAULTS = {
    "x86_64": {
        "machine_type": "n2-highcpu-48",
        "image_family": "ubuntu-2404-lts-amd64",
        "image_project": "ubuntu-os-cloud",
        "est_spot_usd_hr": 0.33,
    },
    "arm64": {
        "machine_type": "t2a-standard-8",
        "image_family": "ubuntu-2404-lts-arm64",
        "image_project": "ubuntu-os-cloud",
        "est_spot_usd_hr": 0.09,
    },
}


def run_cmd(cmd, check=True, capture=False, env=None):
    if capture:
        return subprocess.run(
            cmd, check=check, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, env=env,
        )
    return subprocess.run(cmd, check=check, env=env)


def get_project(cli_project):
    if cli_project:
        return cli_project
    if os.environ.get("GCP_PROJECT"):
        return os.environ["GCP_PROJECT"]
    res = run_cmd(["gcloud", "config", "get-value", "project"],
                  check=False, capture=True)
    proj = (res.stdout or "").strip()
    if proj and proj != "(unset)":
        return proj
    sys.exit(
        "ERROR: No GCP project configured. Pass --project PROJECT_ID, set "
        "GCP_PROJECT, or run: gcloud config set project PROJECT_ID"
    )


def dockerfile_hash():
    df = REPO_ROOT / "ci" / "linux-debian.Dockerfile"
    return hashlib.sha256(df.read_bytes()).hexdigest()[:12]


def image_uri(project, region, ar_repo, arch):
    tag = f"{arch}-{dockerfile_hash()}"
    return f"{region}-docker.pkg.dev/{project}/{ar_repo}/linux-debian:{tag}"


def list_region_zones(project, region, preferred_zone=None):
    if preferred_zone:
        zones = [preferred_zone]
    else:
        zones = []
    res = run_cmd(
        ["gcloud", "compute", "zones", "list",
         f"--project={project}",
         f"--filter=region:({region}) AND status=UP",
         "--format=value(name)"],
        check=False, capture=True,
    )
    if res.returncode == 0:
        for line in res.stdout.splitlines():
            z = line.strip()
            if z and z not in zones:
                zones.append(z)
    if not zones:
        zones = [f"{region}-a", f"{region}-b", f"{region}-c", f"{region}-f"]
    return zones


def image_exists(project, uri):
    res = run_cmd(
        ["gcloud", "artifacts", "docker", "images", "describe", uri,
         f"--project={project}"],
        check=False, capture=True,
    )
    return res.returncode == 0


def create_spot_vm(project, region, preferred_zone, name, arch, machine_type,
                   disk_size_gb, max_minutes, service_account=None):
    if int(max_minutes) < 1:
        raise ValueError(f"--max-minutes must be >= 1 (got {max_minutes!r})")
    cfg = ARCH_DEFAULTS[arch]
    mtype = machine_type or cfg["machine_type"]
    zones = list_region_zones(project, region, preferred_zone)

    # Hard OS-level safety shutdown so a dropped client can never leave a VM running.
    startup_script = (
        "#!/bin/bash\n"
        f"shutdown -P +{int(max_minutes)} 'p521-ci hard safety TTL reached'\n"
    )

    last_err = ""
    for zone in zones:
        print(
            f"[gcp] Creating Spot VM {name} ({mtype}, {arch}, {disk_size_gb}GB, "
            f"TTL={max_minutes}m, ~${cfg['est_spot_usd_hr']:.2f}/hr) in {zone}...",
            flush=True,
        )
        cmd = [
            "gcloud", "compute", "instances", "create", name,
            f"--project={project}",
            f"--zone={zone}",
            f"--machine-type={mtype}",
            "--provisioning-model=SPOT",
            "--instance-termination-action=DELETE",
            f"--image-family={cfg['image_family']}",
            f"--image-project={cfg['image_project']}",
            f"--boot-disk-size={disk_size_gb}GB",
            "--boot-disk-type=pd-balanced",
            *(
                [f"--service-account={service_account}"]
                if service_account else []
            ),
            "--scopes=https://www.googleapis.com/auth/cloud-platform",
            f"--labels=app=p521-ci,arch={arch}",
            f"--metadata=startup-script={startup_script}",
            "--quiet",
        ]
        res = run_cmd(cmd, check=False, capture=True)
        if res.returncode == 0:
            print(f"[gcp] Created {name} in {zone}", flush=True)
            return zone
        last_err = (res.stderr or res.stdout or "").strip()
        if any(tok in last_err for tok in (
            "ZONE_RESOURCE_POOL_EXHAUSTED",
            "does not exist in zone",
            "Machine type with name",
            "RESOURCE_EXHAUSTED",
        )):
            print(f"[gcp] Zone {zone} unavailable for {mtype}; trying next zone...", flush=True)
            continue
        sys.exit(f"ERROR creating VM {name} in {zone}:\n{last_err}")

    sys.exit(f"ERROR: Could not allocate {mtype} in any zone of {region}:\n{last_err}")


def delete_vm(project, zone, name):
    print(f"[gcp] Deleting VM {name} in {zone}...", flush=True)
    res = run_cmd(
        ["gcloud", "compute", "instances", "delete", name,
         f"--project={project}", f"--zone={zone}", "--quiet"],
        check=False, capture=True,
    )
    if res.returncode == 0:
        print(f"[gcp] Deleted {name}", flush=True)
    else:
        err = (res.stderr or "").strip()
        if "was not found" not in err:
            print(f"[gcp] Warning deleting {name}: {err}", flush=True)


def wait_for_ssh(project, zone, name, timeout_s=240):
    print(f"[gcp] Waiting for SSH on {name}...", flush=True)
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        res = run_cmd(
            ["gcloud", "compute", "ssh", name,
             f"--project={project}", f"--zone={zone}",
             "--command=true", "--quiet", "--",
             "-o", "ConnectTimeout=10",
             "-o", "StrictHostKeyChecking=no",
             "-o", "BatchMode=yes"],
            check=False, capture=True,
        )
        if res.returncode == 0:
            return
        time.sleep(5)
    raise RuntimeError(f"Timed out waiting for SSH on {name} in {zone}")


def ssh_run(project, zone, name, remote_cmd, check=True):
    return run_cmd(
        ["gcloud", "compute", "ssh", name,
         f"--project={project}", f"--zone={zone}",
         f"--command={remote_cmd}", "--quiet"],
        check=check,
    )


def scp_to_vm(project, zone, name, local_paths, remote_dir):
    cmd = [
        "gcloud", "compute", "scp",
        f"--project={project}", f"--zone={zone}", "--quiet",
        *[str(p) for p in local_paths],
        f"{name}:{remote_dir}",
    ]
    run_cmd(cmd, check=True)


def scp_from_vm(project, zone, name, remote_path, local_path, recurse=False):
    cmd = [
        "gcloud", "compute", "scp",
        f"--project={project}", f"--zone={zone}", "--quiet",
    ]
    if recurse:
        cmd.append("--recurse")
    cmd.extend([f"{name}:{remote_path}", str(local_path)])
    run_cmd(cmd, check=True)


def bootstrap_vm_docker(project, zone, name, region):
    print(f"[gcp] Bootstrapping Docker + Python YAML on {name}...", flush=True)
    cmd = (
        "set -euo pipefail; "
        "sudo apt-get update -qq; "
        "sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq "
        "  docker.io git python3 python3-yaml >/dev/null; "
        "sudo usermod -aG docker \"$USER\" || true; "
        "sudo systemctl enable --now docker >/dev/null 2>&1 || true; "
        f"sudo gcloud auth configure-docker {shlex.quote(region + '-docker.pkg.dev')} --quiet; "
        f"gcloud auth configure-docker {shlex.quote(region + '-docker.pkg.dev')} --quiet; "
        "mkdir -p ~/p521-ci"
    )
    ssh_run(project, zone, name, cmd, check=True)


def cmd_setup(args):
    project = get_project(args.project)
    print(f"[gcp] Enabling Compute Engine & Artifact Registry APIs on {project}...")
    run_cmd([
        "gcloud", "services", "enable",
        "compute.googleapis.com",
        "artifactregistry.googleapis.com",
        f"--project={project}",
    ])

    desc = run_cmd(
        ["gcloud", "artifacts", "repositories", "describe", args.ar_repo,
         f"--project={project}", f"--location={args.region}"],
        check=False, capture=True,
    )
    if desc.returncode == 0:
        print(f"[gcp] Artifact Registry repo {args.ar_repo} already exists in {args.region}.")
    else:
        print(f"[gcp] Creating Artifact Registry Docker repo {args.ar_repo} in {args.region}...")
        run_cmd([
            "gcloud", "artifacts", "repositories", "create", args.ar_repo,
            "--repository-format=docker",
            f"--location={args.region}",
            f"--project={project}",
            "--description=Cached Debian CI images for libsecp521r1",
        ])

    # Set a 90-day cleanup policy note (not mandatory)
    print(
        f"[gcp] Setup complete.\n"
        f"  Project : {project}\n"
        f"  Region  : {args.region}\n"
        f"  AR Repo : {args.region}-docker.pkg.dev/{project}/{args.ar_repo}\n"
        f"Next step : python3 p521/ci/gcp_ci.py build-image --project {project} --arch x86_64"
    )


def build_image_for_arch(project, region, preferred_zone, ar_repo, arch,
                         machine_type=None, force=False, keep_vm=False,
                         service_account=None):
    uri = image_uri(project, region, ar_repo, arch)
    if not force and image_exists(project, uri):
        print(f"[gcp] Cached image already exists: {uri}", flush=True)
        return uri

    ts = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d-%H%M%S")
    vm_name = f"p521-ci-img-{arch.replace('_', '')}-{ts}"
    zone = create_spot_vm(
        project, region, preferred_zone, vm_name, arch,
        machine_type=machine_type, disk_size_gb=60, max_minutes=60,
        service_account=service_account,
    )
    try:
        wait_for_ssh(project, zone, vm_name)
        bootstrap_vm_docker(project, zone, vm_name, region)
        scp_to_vm(
            project, zone, vm_name,
            [REPO_ROOT / "ci" / "linux-debian.Dockerfile"],
            "~/p521-ci/linux-debian.Dockerfile",
        )
        print(f"[gcp] Building & pushing {uri} on {vm_name}...", flush=True)
        remote = (
            "set -euo pipefail; "
            f"sudo docker build -f ~/p521-ci/linux-debian.Dockerfile -t {shlex.quote(uri)} ~/p521-ci; "
            f"sudo docker push {shlex.quote(uri)}"
        )
        ssh_run(project, zone, vm_name, remote, check=True)
        print(f"[gcp] Pushed {uri}", flush=True)
        return uri
    finally:
        if not keep_vm:
            delete_vm(project, zone, vm_name)
        else:
            print(f"[gcp] Keeping VM {vm_name} in {zone} (--keep-vm).", flush=True)


def cmd_build_image(args):
    project = get_project(args.project)
    arches = ["x86_64", "arm64"] if args.arch == "both" else [args.arch]
    for arch in arches:
        build_image_for_arch(
            project, args.region, args.zone, args.ar_repo, arch,
            machine_type=args.machine_type, force=args.force, keep_vm=args.keep_vm,
            service_account=args.service_account,
        )


def resolve_commits(ref, commit_range):
    if commit_range:
        res = run_cmd(
            ["git", "-C", str(REPO_ROOT), "rev-list", "--reverse", commit_range],
            capture=True,
        )
        shas = [s.strip() for s in res.stdout.splitlines() if s.strip()]
        if not shas:
            sys.exit(f"ERROR: No commits matched range '{commit_range}'")
        return shas
    res = run_cmd(
        ["git", "-C", str(REPO_ROOT), "rev-parse", "--verify", f"{ref}^{{commit}}"],
        capture=True,
    )
    return [res.stdout.strip()]


def create_git_bundle(commits, bundle_path):
    # Create PID-scoped temporary refs so concurrent gcp_ci.py invocations never collide.
    pid = os.getpid()
    tip_ref = f"refs/heads/_p521_ci_bundle_{pid}_tip"
    tip = commits[-1]
    run_cmd(
        ["git", "-C", str(REPO_ROOT), "update-ref", tip_ref, tip]
    )
    try:
        # Also include all requested commits in case they span non-linear refs
        extra_refs = []
        for i, sha in enumerate(commits[:-1]):
            r = f"refs/heads/_p521_ci_bundle_{pid}_{i}"
            run_cmd(["git", "-C", str(REPO_ROOT), "update-ref", r, sha])
            extra_refs.append(r)
        try:
            run_cmd([
                "git", "-C", str(REPO_ROOT), "bundle", "create",
                str(bundle_path), tip_ref, *extra_refs,
            ])
        finally:
            for r in extra_refs:
                run_cmd(["git", "-C", str(REPO_ROOT), "update-ref", "-d", r], check=False)
    finally:
        run_cmd(
            ["git", "-C", str(REPO_ROOT), "update-ref", "-d", tip_ref],
            check=False,
        )


def run_ci_for_arch(args, project, arch, commits, bundle_path, run_id):
    uri = build_image_for_arch(
        project, args.region, args.zone, args.ar_repo, arch,
        machine_type=None, force=False, keep_vm=False,
        service_account=args.service_account,
    )

    local_log_dir = Path(args.log_dir) / f"{run_id}-{arch}"
    local_log_dir.mkdir(parents=True, exist_ok=True)
    exit_code = 1

    vm_name = f"p521-ci-{arch.replace('_', '')}-{run_id}"
    zone = create_spot_vm(
        project, args.region, args.zone, vm_name, arch,
        machine_type=args.machine_type,
        disk_size_gb=args.disk_size_gb,
        max_minutes=args.max_minutes,
        service_account=args.service_account,
    )

    try:
        wait_for_ssh(project, zone, vm_name)
        bootstrap_vm_docker(project, zone, vm_name, args.region)

        print(f"[gcp:{arch}] Uploading bundle ({bundle_path.stat().st_size / 1e6:.1f} MB) & scripts...", flush=True)
        scp_to_vm(
            project, zone, vm_name,
            [
                bundle_path,
                REPO_ROOT / "p521" / "ci" / "gcp_worker.py",
                REPO_ROOT / ".github" / "workflows" / "ci.yml",
            ],
            "~/p521-ci/",
        )

        worker_flags = [
            "--ci-yml", "$HOME/p521-ci/ci.yml",
            "--arch", arch,
            "--repo-mirror", "$HOME/p521-ci/repo.git",
            "--image", shlex.quote(uri),
            "--out-dir", "$HOME/p521-ci/out",
            "--work-root", "/var/tmp/p521-ci-work",
            "--make-jobs", str(args.make_jobs),
            "--cmd-mode", args.cmd_mode,
        ]
        if args.parallelism:
            worker_flags.extend(["--parallelism", str(args.parallelism)])
        if args.no_sage:
            worker_flags.append("--no-sage")
        if args.no_release:
            worker_flags.append("--no-release")
        if args.include_p521_extras:
            worker_flags.append("--include-p521-extras")
        if args.stop_on_commit_failure:
            worker_flags.append("--stop-on-commit-failure")
        if args.filter:
            worker_flags.append("--filter")
            worker_flags.extend(shlex.quote(f) for f in args.filter)
        worker_flags.append("--commits")
        worker_flags.extend(commits)

        # Mount a 48GB tmpfs for isolated workdirs if the VM has >= 48 GiB RAM
        remote_script = (
            "set -euo pipefail; "
            f"sudo docker pull {shlex.quote(uri)}; "
            "rm -rf ~/p521-ci/repo.git ~/p521-ci/out && mkdir -p ~/p521-ci/out; "
            "git clone --mirror --quiet ~/p521-ci/repo.bundle ~/p521-ci/repo.git; "
            "sudo mkdir -p /var/tmp/p521-ci-work; "
            "MEM_KB=$(awk '/MemTotal/ {print $2}' /proc/meminfo); "
            "if [ \"$MEM_KB\" -ge 50000000 ]; then "
            "  sudo mount -t tmpfs -o size=48G tmpfs /var/tmp/p521-ci-work; "
            "  sudo chmod 1777 /var/tmp/p521-ci-work; "
            "  echo '[vm] Mounted 48G tmpfs on /var/tmp/p521-ci-work'; "
            "else "
            "  sudo chmod 1777 /var/tmp/p521-ci-work; "
            "fi; "
            f"sudo -E python3 ~/p521-ci/gcp_worker.py {' '.join(worker_flags)}"
        )

        print(f"[gcp:{arch}] Starting CI worker on {vm_name}...", flush=True)
        res = ssh_run(project, zone, vm_name, remote_script, check=False)
        exit_code = res.returncode

        # Download summary.json + failed logs (or all logs)
        print(f"[gcp:{arch}] Downloading results to {local_log_dir}...", flush=True)
        try:
            scp_from_vm(project, zone, vm_name, "~/p521-ci/out/summary.json",
                        local_log_dir / "summary.json")
            summary = json.loads((local_log_dir / "summary.json").read_text())
            if args.download_all_logs:
                scp_from_vm(project, zone, vm_name, "~/p521-ci/out/*",
                            local_log_dir, recurse=True)
            else:
                # Download only failing job logs so transfer stays instant
                for c in summary.get("commits", []):
                    short = c["short_sha"]
                    failed = [j for j in c.get("jobs", []) if not j["passed"]]
                    if failed:
                        c_dir = local_log_dir / short
                        c_dir.mkdir(parents=True, exist_ok=True)
                        for j in failed:
                            scp_from_vm(
                                project, zone, vm_name,
                                f"~/p521-ci/out/{short}/{j['log_file']}",
                                c_dir / j["log_file"],
                            )
        except Exception as exc:
            print(f"[gcp:{arch}] Warning downloading logs: {exc}", flush=True)

        return exit_code, local_log_dir
    finally:
        if not args.keep_vm:
            delete_vm(project, zone, vm_name)
        else:
            print(f"[gcp:{arch}] Keeping VM {vm_name} in {zone} (--keep-vm).", flush=True)


def cmd_run(args):
    if args.max_minutes < 1:
        print(f"ERROR: --max-minutes must be >= 1 (got {args.max_minutes})", file=sys.stderr)
        return 2
    project = get_project(args.project)
    commits = resolve_commits(args.ref, args.commits)
    arches = ["x86_64", "arm64"] if args.arch == "both" else [args.arch]
    run_id = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d-%H%M%S")

    print(f"[gcp] Run ID : {run_id}")
    print(f"[gcp] Project: {project} (region={args.region})")
    print(f"[gcp] Arches : {', '.join(arches)}")
    print(f"[gcp] Commits ({len(commits)}):")
    for sha in commits:
        subj = run_cmd(
            ["git", "-C", str(REPO_ROOT), "show", "-s", "--format=%h %s", sha],
            capture=True,
        ).stdout.strip()
        print(f"  - {subj}")

    with tempfile.TemporaryDirectory(prefix="p521-ci-bundle-") as td:
        bundle_path = Path(td) / "repo.bundle"
        create_git_bundle(commits, bundle_path)

        overall_rc = 0
        if len(arches) == 1:
            rc, log_dir = run_ci_for_arch(args, project, arches[0], commits, bundle_path, run_id)
            overall_rc = rc
            print(f"\n[gcp] Results saved under: {log_dir}")
        else:
            with concurrent.futures.ThreadPoolExecutor(max_workers=len(arches)) as pool:
                futs = {
                    pool.submit(run_ci_for_arch, args, project, a, commits, bundle_path, run_id): a
                    for a in arches
                }
                for fut in concurrent.futures.as_completed(futs):
                    arch = futs[fut]
                    rc, log_dir = fut.result()
                    print(f"\n[gcp:{arch}] Exit code={rc}, logs={log_dir}")
                    if rc != 0:
                        overall_rc = rc

    return overall_rc


def cmd_cleanup(args):
    project = get_project(args.project)
    res = run_cmd(
        ["gcloud", "compute", "instances", "list",
         f"--project={project}",
         "--filter=labels.app=p521-ci",
         "--format=value(name,zone)"],
        capture=True,
    )
    rows = [line.split() for line in res.stdout.splitlines() if line.strip()]
    if not rows:
        print(f"[gcp] No p521-ci VMs found in project {project}.")
        return 0
    for name, zone in rows:
        delete_vm(project, zone, name)
    return 0


def cmd_list_matrix(args):
    worker = REPO_ROOT / "p521" / "ci" / "gcp_worker.py"
    cmd = [
        sys.executable, str(worker),
        "--ci-yml", str(REPO_ROOT / ".github" / "workflows" / "ci.yml"),
        "--arch", args.arch,
        "--cmd-mode", args.cmd_mode,
        "--list",
    ]
    if args.no_sage:
        cmd.append("--no-sage")
    if args.no_release:
        cmd.append("--no-release")
    if args.include_p521_extras:
        cmd.append("--include-p521-extras")
    if args.filter:
        cmd.append("--filter")
        cmd.extend(args.filter)
    res = run_cmd(cmd, check=False)
    return res.returncode


def main():
    ap = argparse.ArgumentParser(
        description="Ephemeral GCP Spot VM CI orchestrator for libsecp521r1"
    )
    ap.add_argument("--project", default=None,
                    help="GCP project ID (default: $GCP_PROJECT or gcloud config)")
    ap.add_argument("--region", default=DEFAULT_REGION,
                    help=f"GCP region (default: {DEFAULT_REGION})")
    ap.add_argument("--zone", default=None,
                    help="Preferred GCP zone (default: auto-fallback within region)")
    ap.add_argument("--ar-repo", default=DEFAULT_AR_REPO,
                    help=f"Artifact Registry Docker repo name (default: {DEFAULT_AR_REPO})")
    ap.add_argument("--service-account", default=None,
                    help="Least-privilege VM service account email (recommended; avoids Compute default SA)")

    sub = ap.add_subparsers(dest="subcmd", required=True)

    p_setup = sub.add_parser("setup", help="Enable APIs and create Artifact Registry repo")
    p_setup.set_defaults(func=cmd_setup)

    p_img = sub.add_parser("build-image", help="Build & cache ci/linux-debian.Dockerfile in Artifact Registry")
    p_img.add_argument("--arch", default="x86_64", choices=["x86_64", "arm64", "both"])
    p_img.add_argument("--machine-type", default=None)
    p_img.add_argument("--force", action="store_true", help="Rebuild even if tag exists")
    p_img.add_argument("--keep-vm", action="store_true")
    p_img.set_defaults(func=cmd_build_image)

    p_run = sub.add_parser("run", help="Run Linux CI matrix on ephemeral GCP Spot VM(s)")
    p_run.add_argument("--ref", default="HEAD", help="Single git ref/SHA to test (default: HEAD)")
    p_run.add_argument("--commits", default=None,
                       help="Git revision range to test commit-by-commit (e.g. origin/master..HEAD)")
    p_run.add_argument("--arch", default="x86_64", choices=["x86_64", "arm64", "both"])
    p_run.add_argument("--machine-type", default=None,
                       help="Override machine type (default: n2-standard-32 / t2a-standard-16)")
    p_run.add_argument("--disk-size-gb", type=int, default=100)
    p_run.add_argument("--max-minutes", type=int, default=120,
                       help="Hard OS auto-shutdown TTL in minutes (default: 120)")
    p_run.add_argument("--parallelism", type=int, default=0,
                       help="Concurrent containers per VM (0 = auto nproc/make_jobs)")
    p_run.add_argument("--make-jobs", type=int, default=2,
                       help="MAKEFLAGS -j per container (default: 2)")
    p_run.add_argument("--cmd-mode", default="both", choices=["both", "p521-only", "upstream-only"])
    p_run.add_argument("--no-sage", action="store_true")
    p_run.add_argument("--no-release", action="store_true")
    p_run.add_argument("--include-p521-extras", action="store_true",
                       help="Also run p521-bench fuzz-and-exhaustive + 32-bit/precomp checks")
    p_run.add_argument("--filter", nargs="*", default=None,
                       help="Only run matching job_ids or label substrings")
    p_run.add_argument("--stop-on-commit-failure", action="store_true")
    p_run.add_argument("--download-all-logs", action="store_true")
    p_run.add_argument("--log-dir", default=str(REPO_ROOT / "local" / "gcp-ci-logs"))
    p_run.add_argument("--keep-vm", action="store_true")
    p_run.set_defaults(func=cmd_run)

    p_clean = sub.add_parser("cleanup", help="Delete any leftover p521-ci VMs")
    p_clean.set_defaults(func=cmd_cleanup)

    p_list = sub.add_parser("list-matrix", help="Dry-run: list expanded Linux jobs from ci.yml")
    p_list.add_argument("--arch", default="all", choices=["x86_64", "arm64", "all"])
    p_list.add_argument("--cmd-mode", default="both", choices=["both", "p521-only", "upstream-only"])
    p_list.add_argument("--no-sage", action="store_true")
    p_list.add_argument("--no-release", action="store_true")
    p_list.add_argument("--include-p521-extras", action="store_true")
    p_list.add_argument("--filter", nargs="*", default=None)
    p_list.set_defaults(func=cmd_list_matrix)

    args = ap.parse_args()
    rc = args.func(args)
    return 0 if rc is None else int(rc)


if __name__ == "__main__":
    sys.exit(main())
