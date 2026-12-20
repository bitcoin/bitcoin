#!/usr/bin/env bash
#
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
#
# Usage: ci-local-serialize.sh <name>
#
# Used with the 'local' CI provider, where several self-hosted runners share
# one machine, one container engine and one set of per-job directories.
# Container names, subnets and the build directory are fixed per CI job, so
# two runs of the same job must not overlap. This waits for an exclusive lock
# on <name> and keeps it for the rest of the job: the lock is handed to a
# background process, which the runner kills when the job ends (finished or
# cancelled). It then removes what the previous run of the job left behind.

export LC_ALL=C.UTF-8
set -o errexit -o nounset -o pipefail

name="$1"
cache_dir="${CI_LOCAL_CACHE_DIR:-${HOME}/.cache/bitcoin-ci}"
mkdir -p "${cache_dir}/locks"

echo "Waiting for the '${name}' job lock"
exec 9> "${cache_dir}/locks/${name}.lock"
flock 9
# The holder inherits fd 9. Its lifetime is capped at the maximum job duration
# in case the runner dies without cleaning up its processes.
nohup sleep 6h < /dev/null > /dev/null 2>&1 &
echo "Lock acquired"

docker rm --force "${name}" > /dev/null 2>&1 || true
docker network rm "${name}-net" > /dev/null 2>&1 || true
# The build directory is reused across runs so that ccache sees stable paths.
if [[ "${BASE_BUILD_DIR:-}" == "${cache_dir}/"* ]]; then
  rm -rf "${BASE_BUILD_DIR}"
fi
