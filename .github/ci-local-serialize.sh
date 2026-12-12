#!/usr/bin/env bash
#
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
#
# Usage: ci-local-serialize.sh <name> <command> [args...]
#
# Used with the 'local' CI provider, where several self-hosted runners share
# one machine and one container engine. Container names and subnets are fixed
# per CI job, so two runs of the same job must not overlap: wait for an
# exclusive lock on <name>, remove what a cancelled run of that job left
# behind, then run the command. The lock is released when this process dies,
# which includes the job being cancelled.

export LC_ALL=C
set -o errexit -o nounset -o pipefail

name="$1"
shift
lock_dir="${CI_LOCAL_CACHE_DIR:-${HOME}/.cache/bitcoin-ci}/locks"
mkdir -p "${lock_dir}"

echo "Waiting for the '${name}' job lock"
# --close: the command must not inherit the lock, or a detached container
# would keep holding it after this job is gone.
# shellcheck disable=SC2016
exec flock --close "${lock_dir}/${name}.lock" bash -c '
  name="$1"
  shift
  docker rm --force "${name}" > /dev/null 2>&1 || true
  docker network rm "${name}-net" > /dev/null 2>&1 || true
  exec "$@"
' _ "${name}" "$@"
