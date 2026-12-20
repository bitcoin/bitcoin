#!/usr/bin/env bash
# Run true EXHAUSTIVE_TEST_ORDER (7, 17, 61) across BOTH 64-bit (int128) and
# 32-bit (field_21x25 / int64) backends, standalone ASan/UBSan fuzzer, and
# real clang libFuzzer smoke when clang is available.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
SKIPPED=""

echo "=== [1/5] EXHAUSTIVE_TEST_ORDER (7, 17, 61) on default 64-bit field_9x58 ==="
make -C p521 clean
make -C p521 check-exhaustive-orders

echo "=== [2/5] EXHAUSTIVE_TEST_ORDER (7, 17, 61) on portable 32-bit field_21x25 ==="
make -C p521 clean
make -C p521 CFLAGS="-O2 -DUSE_FORCE_WIDEMUL_INT64" check-exhaustive-orders

echo "=== [3/5] Embedded low-stack profiles (-DP521_WINDOW_A=4 & =2, -DVERIFY, frame gate) ==="
make -C p521 clean
make -C p521 CFLAGS="-O2 -DP521_WINDOW_A=4 -DVERIFY -Werror -Wframe-larger-than=6144" build/secp521r1.o
make -C p521 CFLAGS="-O2 -DP521_WINDOW_A=4 -DVERIFY -Werror" check-tests
make -C p521 clean
make -C p521 CFLAGS="-O2 -DUSE_FORCE_WIDEMUL_INT64 -DP521_WINDOW_A=4 -DVERIFY -Werror -Wframe-larger-than=6144" build/secp521r1.o
make -C p521 CFLAGS="-O2 -DUSE_FORCE_WIDEMUL_INT64 -DP521_WINDOW_A=4 -DVERIFY -Werror" check-tests
make -C p521 clean
make -C p521 CFLAGS="-O2 -DP521_WINDOW_A=2 -DVERIFY -Werror -Wframe-larger-than=5120" build/secp521r1.o
make -C p521 CFLAGS="-O2 -DP521_WINDOW_A=2 -DVERIFY -Werror" check-tests

echo "=== [4/5] Standalone ASan/UBSan fuzzer (halt_on_error=1) ==="
make -C p521 clean
make -C p521 check-fuzz

echo "=== [5/5] Real clang libFuzzer smoke (-runs=5000) ==="
if command -v clang >/dev/null 2>&1; then
    make -C p521 fuzz-libfuzzer
else
    if [ "${STRICT_CI:-0}" = "1" ]; then
        make -C p521 clean
        echo "FAIL: clang is required for libFuzzer smoke when STRICT_CI=1" >&2
        exit 1
    fi
    echo "clang not installed; skipping libFuzzer smoke"
    SKIPPED="${SKIPPED} clang-libfuzzer"
fi

make -C p521 clean
if [ -n "$SKIPPED" ]; then
    echo "check_fuzz_exhaustive: PASSED WITH SKIPS (${SKIPPED# })."
else
    echo "check_fuzz_exhaustive: ALL EXHAUSTIVE & FUZZING CHECKS PASSED."
fi
