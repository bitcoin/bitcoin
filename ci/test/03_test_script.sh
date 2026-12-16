#!/usr/bin/env bash
#
# Copyright (c) 2018-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

export LC_ALL=C.UTF-8

set -o errexit -o xtrace -o pipefail

if [ "${DANGER_RUN_CI_ON_HOST}" != "1" ]; then
  echo "This script will make unsafe local and global modifications, so it can only be run inside a container and requires DANGER_RUN_CI_ON_HOST=1"
  exit 1
fi

cd "${BASE_ROOT_DIR}"

export PATH="/path_with space:${PATH}"

echo "Number of available processing units: $(nproc)"
if [ "$CI_OS_NAME" == "macos" ]; then
  top -l 1 -s 0 | awk ' /PhysMem/ {print}'
else
  free -m -h
  echo "System info: $(uname --kernel-name --kernel-release)"
  lscpu
fi
echo "Free disk space:"
df -h

# We force an install of linux-headers again here via $PACKAGES to fix any
# kernel mismatch between a cached docker image and the underlying host.
# This can happen occasionally on hosted runners if the runner image is updated.
if [[ "$CONTAINER_NAME" == "ci_native_asan" ]]; then
  $CI_RETRY_EXE apt-get update --error-on=any
  ${CI_RETRY_EXE} bash -c "apt-get install --no-install-recommends --no-upgrade -y $PACKAGES"
fi

# What host to compile for. See also ./depends/README.md
# Tests that need cross-compilation export the appropriate HOST.
# Tests that run natively guess the host
export HOST=${HOST:-$("$BASE_ROOT_DIR/depends/config.guess")}

echo "=== BEGIN env ==="
env
echo "=== END env ==="

# The CI framework should be flexible where it is run from. For example, from
# a git-archive, a git-worktree, or a normal git repo.
# The iwyu task requires a working git repo, which may not always be
# available, so initialize one with force.
if [[ "${RUN_IWYU}" == true ]]; then
  mv .git .git_ci_backup || true
  git init
  git add ./src  # the git diff command used later for iwyu only cares about ./src
  git config user.email "ci@ci"
  git config user.name "CI"
  git commit -m "dummy CI ./src init for IWYU"
fi

if [ "$RUN_FUZZ_TESTS" = "true" ]; then
  export DIR_FUZZ_IN=${DIR_QA_ASSETS}/fuzz_corpora/
  if [ ! -d "$DIR_FUZZ_IN" ]; then
    ${CI_RETRY_EXE} git clone --depth=1 https://github.com/bitcoin-core/qa-assets "${DIR_QA_ASSETS}"
  fi
  (
    cd "${DIR_QA_ASSETS}"
    echo "Using qa-assets repo from commit ..."
    git log -1
  )
elif [ "$RUN_UNIT_TESTS" = "true" ]; then
  export DIR_UNIT_TEST_DATA=${DIR_QA_ASSETS}/unit_test_data/
  if [ ! -d "$DIR_UNIT_TEST_DATA" ]; then
    mkdir -p "$DIR_UNIT_TEST_DATA"
    ${CI_RETRY_EXE} curl --location --fail https://github.com/bitcoin-core/qa-assets/raw/main/unit_test_data/script_assets_test.json -o "${DIR_UNIT_TEST_DATA}/script_assets_test.json"
  fi
fi

# Make sure default datadir does not exist and is never read by creating a dummy file
if [ "$CI_OS_NAME" == "macos" ]; then
  echo > "${HOME}/Library/Application Support/Bitcoin"
else
  echo > "${HOME}/.bitcoin"
fi

if [ -z "$NO_DEPENDS" ]; then
  if [[ $CI_IMAGE_NAME_TAG == *alpine* ]]; then
    SHELL_OPTS="CONFIG_SHELL=/usr/bin/dash"
  else
    SHELL_OPTS="CONFIG_SHELL="
  fi
  bash -c "$SHELL_OPTS make $MAKEJOBS -C depends HOST=$HOST $DEP_OPTS LOG=1"
fi
if [ "$DOWNLOAD_PREVIOUS_RELEASES" = "true" ]; then
  test/get_previous_releases.py
fi

BITCOIN_CONFIG_ALL=(-DCMAKE_COMPILE_WARNING_AS_ERROR=ON -DCMAKE_INSTALL_PREFIX="$BASE_OUTDIR" -Werror=dev)
if [ -z "$NO_DEPENDS" ]; then
  BITCOIN_CONFIG_ALL+=(-DCMAKE_TOOLCHAIN_FILE="$DEPENDS_DIR/$HOST/toolchain.cmake")
fi

ccache --zero-stats

# Folder where the build is done.
BASE_BUILD_DIR=${BASE_BUILD_DIR:-$BASE_SCRATCH_DIR/build-$HOST}

if [[ "${RUN_IWYU}" == true || "${RUN_TIDY}" == true ]]; then
  BITCOIN_CONFIG_ALL+=(-DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
fi

eval "BITCOIN_CONFIG=($BITCOIN_CONFIG)"
cmake -S "$BASE_ROOT_DIR" -B "$BASE_BUILD_DIR" "${BITCOIN_CONFIG_ALL[@]}" "${BITCOIN_CONFIG[@]}" || (
  cd "${BASE_BUILD_DIR}"
  # shellcheck disable=SC2046
  cat $(cmake -P "${BASE_ROOT_DIR}/ci/test/GetCMakeLogFiles.cmake")
  false
)

eval "BUILD_TARGETS=($BUILD_TARGETS)"

cmake --build "${BASE_BUILD_DIR}" "$MAKEJOBS" --target "${BUILD_TARGETS[@]}" || (
  echo "Build failure. Verbose build follows."
  cmake --build "${BASE_BUILD_DIR}" -j1 --target "${BUILD_TARGETS[@]}" --verbose
  false
)

ccache --version | head -n 1 && ccache --show-stats --verbose
ccache --print-stats | python3 -c '
import os
import sys

for line in sys.stdin:
    key, value = line.split("\t", 1)
    # "primary storage" fallback only needed for ccache version 4.5.1
    if key in ("local_storage_hit", "primary_storage_hit"):
        hits = int(value)
    elif key in ("local_storage_miss", "primary_storage_miss"):
        miss = int(value)

calls = hits + miss
# codegen has no calls, so skip that here
if calls:
    rate = (hits / calls * 100)
    print(f"{rate:.2f}")
    if rate < 75:
        container = os.environ["CONTAINER_NAME"]
        print(
            "::notice title=low ccache hitrate::"
            f"Ccache hit-rate in {container} was {rate:.2f}%"
        )
'
du -sh "${DEPENDS_DIR}"/*/
du -sh "${PREVIOUS_RELEASES_DIR}"

if [ -n "${CI_LIMIT_STACK_SIZE}" ]; then
  ulimit -s 512
fi

WITH_SANITIZER_ENV=(python3 "${BASE_BUILD_DIR}/test/with_sanitizer_env.py")

if [[ ${BARE_METAL_RISCV} == "true" ]]; then
    export BASE_BUILD_DIR
    "${BASE_ROOT_DIR}/ci/test/link-riscv.sh"
fi

if [ -n "$USE_VALGRIND" ]; then
  "${BASE_ROOT_DIR}/ci/test/wrap-valgrind.py"
fi

if [ "$RUN_CHECK_DEPS" = "true" ]; then
  "${BASE_ROOT_DIR}/contrib/devtools/check-deps.sh" "${BASE_BUILD_DIR}"
fi

if [[ "$RUN_MACOS_CODESIGN" == "true" ]]; then
  unzip "${BASE_BUILD_DIR}/bitcoin-macos-app.zip" -d "${BASE_BUILD_DIR}/deploy"
  codesign --verify --deep --strict "${BASE_BUILD_DIR}/deploy/Bitcoin-Qt.app"
fi

# Return a list of the network interfaces on the machine, for example: docker0 lo enp3s0 wlp2s0
function get_interfaces()
{
  if command -v ifconfig >/dev/null 2>&1; then
    ifconfig | awk -F ':| ' '/^[^[:space:]]/ { print $1 }'
  else
    ls /sys/class/net/
  fi
}

# Generate a file name for storing raw packets captured by tcpdump.
function tcpdump_file()
{
  local test_name="$1"
  local interface_name="$2"
  echo "/tmp/tcpdump_${test_name}_$interface_name"
}

# Start tcpdump on each interface in the background.
function traffic_monitor_begin()
{
  local test_name="$1"
  local interfaces ifname

  interfaces="$(get_interfaces)"
  for ifname in $interfaces ; do
    local direction="out"
    local filter=""
    local f
    if [[ "$ifname" == lo* ]] ; then
      # Only report as unwanted traffic to local interfaces to port 53 (DNS)
      # because that is usually forwarded to upstream resolvers on the internet.
      # In addition, docker runs a local resolver on 127.0.0.11:random_port.
      filter="port 53 or host 127.0.0.11"
      # libpcap drops outgoing packets on loopback because it sees them again
      # as incoming, so --direction=out would capture nothing here.
      direction="inout"
    fi
    f=$(tcpdump_file "$test_name" "$ifname")
    tcpdump -nU --immediate-mode -i "$ifname" --direction="$direction" -w "$f" "$filter" >"${f}.log" 2>&1 &
    echo $! >"${f}.pid"

    # Wait 5s for tcpdump to print "listening on".
    if [ "$CI_TCPDUMP_OK_TO_FAIL" != "1" ] ; then
      local tcpdump_ready=0
      for _ in {1..50}; do
        if grep -q "listening on" "${f}.log"; then
          tcpdump_ready=1
          break
        fi
        sleep 0.1
      done
      if [[ $tcpdump_ready -eq 0 ]] ; then
        echo "Timeout waiting for tcpdump to start capturing packets on $ifname:" >&2
        cat "${f}.log"
        return 1
      fi
    fi
  done
  return 0
}

# Read tcpdump raw packet files that are generated by traffic_monitor_begin() and if any of them contain
# data, then print the packets and exit with an error.
function traffic_monitor_end()
{
  local test_name="$1"
  local interfaces ifname

  interfaces="$(get_interfaces)"
  for ifname in $interfaces ; do
    local f
    f=$(tcpdump_file "$test_name" "$ifname")
    if [ ! -e "$f" ] && [ "$CI_TCPDUMP_OK_TO_FAIL" = "1" ] ; then
      # In some CI environments this script is not running as root and so the
      # tcpdump errors and does not create $f. Those would set
      # CI_TCPDUMP_OK_TO_FAIL=1 and we skip them silently here.
      continue
    fi
    pid=$(cat "${f}.pid")
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    # We are running as root and those files are created with owner:group =
    # tcpdump:tcpdump and then `tcpdump -r` refuses to read them with an error
    # "permission denied" if they are not owned by root:root.
    chown root:root "$f"
    local out
    out="$(tcpdump -n -r "$f" tcp or udp)"
    if [ -n "$out" ] ; then
      echo "Error: detected outbound TCP or UDP packets on a non loopback interface or DNS queries during $test_name tests:" >&2
      tcpdump -nvX -r "$f" tcp or udp
      return 1
    fi
  done
  return 0
}

# Test that DNS traffic is detected.
if [ "$CI_TCPDUMP_OK_TO_FAIL" != "1" ] ; then
  traffic_monitor_begin "dnstest"
  f=$(tcpdump_file "dnstest" "lo")
  tcpdump_file_size_before=$(wc -c < "$f")
  printf "aabbcc" > /dev/udp/127.0.0.11/53 || true
  for _ in {1..50}; do
    tcpdump_file_size_after=$(wc -c < "$f")
    if [[ $tcpdump_file_size_before -lt $tcpdump_file_size_after ]] ; then
      break
    fi
    sleep 0.1
  done
  if traffic_monitor_end "dnstest" ; then
    echo "Error: deliberate DNS traffic was not detected" >&2
    exit 1
  fi
fi

if [ "$RUN_UNIT_TESTS" = "true" ]; then
  traffic_monitor_begin "unit"
  DIR_UNIT_TEST_DATA="${DIR_UNIT_TEST_DATA}" \
  LD_LIBRARY_PATH="${DEPENDS_DIR}/${HOST}/lib" \
  CTEST_OUTPUT_ON_FAILURE=ON \
  "${WITH_SANITIZER_ENV[@]}" \
    ctest --test-dir "${BASE_BUILD_DIR}" \
    --stop-on-failure \
    "${MAKEJOBS}" \
    --timeout $(( TEST_RUNNER_TIMEOUT_FACTOR * 60 ))
  traffic_monitor_end "unit"
fi

if [ "$RUN_FUNCTIONAL_TESTS" = "true" ]; then
  traffic_monitor_begin "functional"
  # parses TEST_RUNNER_EXTRA as an array which allows for multiple arguments such as TEST_RUNNER_EXTRA='--exclude "rpc_bind.py --ipv6"'
  eval "TEST_RUNNER_EXTRA=($TEST_RUNNER_EXTRA)"
  LD_LIBRARY_PATH="${DEPENDS_DIR}/${HOST}/lib" \
  "${BASE_BUILD_DIR}/test/functional/test_runner.py" \
    "${MAKEJOBS}" \
    --tmpdirprefix "${BASE_SCRATCH_DIR}/test_runner/" \
    --ansi \
    --combinedlogslen=99999999 \
    --timeout-factor="${TEST_RUNNER_TIMEOUT_FACTOR}" \
    "${TEST_RUNNER_EXTRA[@]}" \
    --quiet \
    --failfast
  traffic_monitor_end "functional"
fi

if [ "${RUN_TIDY}" = "true" ]; then
  cmake -B /tidy-build -DLLVM_DIR=/usr/lib/llvm-"${TIDY_LLVM_V}"/cmake -DCMAKE_BUILD_TYPE=Release -S "${BASE_ROOT_DIR}"/contrib/devtools/bitcoin-tidy
  cmake --build /tidy-build "$MAKEJOBS"
  cmake --build /tidy-build --target bitcoin-tidy-tests "$MAKEJOBS"

  set -eo pipefail
  # Filter out:
  # * qt qrc and moc generated files
  jq 'map(select(.file | test("src/qt/.*_autogen/.*\\.cpp$") | not))' "${BASE_BUILD_DIR}/compile_commands.json" > tmp.json
  mv tmp.json "${BASE_BUILD_DIR}/compile_commands.json"

  cd "${BASE_BUILD_DIR}/src/"
  if ! ( run-clang-tidy-"${TIDY_LLVM_V}" -config-file="${BASE_ROOT_DIR}/src/.clang-tidy" -quiet -load="/tidy-build/libbitcoin-tidy.so" "${MAKEJOBS}" | tee tmp.tidy-out.txt ); then
    grep -C5 "error: " tmp.tidy-out.txt
    echo "^^^ ⚠️ Failure generated from clang-tidy"
    false
  fi
fi

if [[ "${RUN_IWYU}" == true ]]; then
  # Skip subtrees. They are maintained upstream, and IWYU output for them from
  # this job's IWYU version and mapping files can disagree with upstream (e.g.
  # libmultiprocess runs IWYU in its own CI and passes there).
  SUBTREES=$(python3 -c 'import runpy, sys; print("|".join(runpy.run_path(sys.argv[1])["SHARED_EXCLUDED_SUBTREES"]))' "${BASE_ROOT_DIR}/test/lint/lint_ignore_dirs.py")
  jq --arg patterns "$SUBTREES" 'map(select(.file | test($patterns) | not))' "${BASE_BUILD_DIR}/compile_commands.json" > "${BASE_BUILD_DIR}/compile_commands_no_subtrees.json"
  mv "${BASE_BUILD_DIR}/compile_commands_no_subtrees.json" "${BASE_BUILD_DIR}/compile_commands.json"

  # Source files directly in src/ where IWYU warnings are treated as errors.
  IWYU_SRC_FILES=(
    chain.cpp
    clientversion.cpp
    core_io.cpp
    headerssync.cpp
    init.cpp
    key_io.cpp
    merkleblock.cpp
    net.cpp
    net_types.cpp
    pow.cpp
    rest.cpp
    signet.cpp
  )
  IWYU_SRC_REGEX="$(IFS='|'; echo "${IWYU_SRC_FILES[*]//./\\.}")"
  # FILES_WITH_ENFORCED_IWYU represents source files where IWYU warnings are treated as errors.
  # TODO: Consider enforcing IWYU across the entire codebase.
  FILES_WITH_ENFORCED_IWYU="/src/(((bench|common|consensus|crypto|index|init|kernel|policy/fees|primitives|rpc|script|univalue/(lib|test)|util|zmq)/.*|node/(block_template_manager|blockstorage|eviction|interfaces|miner|mining_args|utxo_snapshot)|test/fuzz/(kitchen_sink|minisketch|parse_univalue))\.cpp|${IWYU_SRC_REGEX})"
  jq --arg patterns "$FILES_WITH_ENFORCED_IWYU" 'map(select(.file | test($patterns)))' "${BASE_BUILD_DIR}/compile_commands.json" > "${BASE_BUILD_DIR}/compile_commands_iwyu_errors.json"
  jq --arg patterns "$FILES_WITH_ENFORCED_IWYU" 'map(select(.file | test($patterns) | not))' "${BASE_BUILD_DIR}/compile_commands.json" > "${BASE_BUILD_DIR}/compile_commands_iwyu_warnings.json"

  cd "${BASE_ROOT_DIR}"

  run_iwyu() {
    mv "${BASE_BUILD_DIR}/$1" "${BASE_BUILD_DIR}/compile_commands.json"
    python3 /include-what-you-use/mapgen/iwyu-mapgen-clang-intrin.py --lang imp "$("clang-${IWYU_LLVM_V}" -print-resource-dir)/include" > "${BASE_BUILD_DIR}/clang.intrinsics.imp"
    python3 /include-what-you-use/iwyu_tool.py \
             -p "${BASE_BUILD_DIR}" "${MAKEJOBS}" -- \
             -Xiwyu --cxx17ns \
             -Xiwyu --mapping_file="${BASE_ROOT_DIR}/contrib/devtools/iwyu/bitcoin.core.imp" \
             -Xiwyu --mapping_file="${BASE_BUILD_DIR}/clang.intrinsics.imp" \
             -Xiwyu --max_line_length=160 \
             -Xiwyu --check_also='*/common/types\.h' \
             -Xiwyu --check_also='*/consensus/*\.h' \
             -Xiwyu --check_also='*/interfaces/*\.h' \
             -Xiwyu --check_also='*/primitives/transaction_identifier\.h' \
             -Xiwyu --check_also='*/rpc/protocol\.h' \
             2>&1 | tee /tmp/iwyu_ci.out
    python3 "/include-what-you-use/fix_includes.py" --nosafe_headers < /tmp/iwyu_ci.out
    # Undo edits to subtree headers. Subtree sources are filtered out of the
    # compilation database above, but IWYU can still edit a subtree header it
    # treats as associated with a source file outside the subtree (e.g.
    # minisketch.h for test/fuzz/minisketch.cpp).
    python3 -c '
import runpy
import subprocess

subtrees = runpy.run_path("test/lint/lint_ignore_dirs.py")["SHARED_EXCLUDED_SUBTREES"]
subprocess.run(["git", "restore", "--", *subtrees], check=True)
'
    git diff -U1 | ./contrib/devtools/clang-format-diff.py -binary="clang-format-${IWYU_LLVM_V}" -p1 -i -v
  }

  run_iwyu "compile_commands_iwyu_errors.json"
  if ! ( git --no-pager diff --exit-code ); then
    echo "^^^ ⚠️ Failure generated from IWYU"
    false
  fi

  run_iwyu "compile_commands_iwyu_warnings.json"
  git --no-pager diff
fi

if [ "$RUN_FUZZ_TESTS" = "true" ]; then
  traffic_monitor_begin "fuzz"
  eval "FUZZ_TESTS_ARGS=($FUZZ_TESTS_CONFIG)"
  LD_LIBRARY_PATH="${DEPENDS_DIR}/${HOST}/lib" \
  "${BASE_BUILD_DIR}/test/fuzz/test_runner.py" \
    "${FUZZ_TESTS_ARGS[@]}" \
    "${MAKEJOBS}" \
    -l DEBUG \
    "${DIR_FUZZ_IN}" \
    --empty_min_time=60
  traffic_monitor_end "fuzz"
fi
