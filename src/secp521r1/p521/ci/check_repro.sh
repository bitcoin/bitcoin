#!/usr/bin/env bash
# Verify that every generated file under p521/ is byte-for-byte reproducible,
# public headers co-include cleanly in strict C89 and C++17 alongside secp256k1.h,
# and Valgrind constant-time tests pass across all 3 widemul backends.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
SKIPPED=""

echo "=== [1/7] Verifying vendored vector SHA-256 checksums ==="
CHECKSUMS="$(grep -E '^[0-9a-f]{64}  ' p521/vectors/SOURCE || true)"
if [ -z "$CHECKSUMS" ]; then
    echo "FAIL: no SHA-256 checksum lines found in p521/vectors/SOURCE" >&2
    exit 1
fi
(cd p521 && printf '%s\n' "$CHECKSUMS" | sha256sum -c -)

echo "=== [2/7] Verifying pure-Python reference & SafeGCD b=521 bound proof ==="
python3 p521/tools/reference.py
python3 p521/tools/verify_safegcd_bound.py

echo "=== [3/7] Verifying upstream sync manifest & public header hygiene ==="
python3 p521/tools/check_upstream_sync.py
python3 p521/tools/check_headers.py

echo "=== [4/7] Re-running Python generators and checking git status/diff ==="
python3 p521/tools/gen_curve.py
python3 p521/tools/gen_testdata.py
python3 p521/tools/gen_wycheproof.py
python3 p521/tools/gen_moduledata.py
python3 p521/tools/gen_exhaustive_groups.py

if [ -n "$(git status --porcelain -- p521/src/curves p521/src/testdata)" ]; then
    echo "FAIL: generated files drifted from Python generators!" >&2
    git diff -- p521/src/curves p521/src/testdata
    exit 1
fi

echo "=== [5/7] Re-running C precomputed table generators and checking git status/diff ==="
make -C p521 ECMULT_WINDOW_SIZE=13 precompute
if [ -n "$(git status --porcelain -- p521/src/precomputed_ecmult.c p521/src/precomputed_ecmult_gen.c)" ]; then
    make -C p521 clean
    echo "FAIL: precomputed tables drifted from precompute_ecmult*.c!" >&2
    git diff -- p521/src/precomputed_ecmult.c p521/src/precomputed_ecmult_gen.c
    exit 1
fi
make -C p521 clean

echo "=== [6/7] Checking strict C89 and C++17 co-inclusion with secp256k1.h ==="
cc -std=c89 -pedantic -Wall -Wextra -Werror -Iinclude -Ip521/include -x c - -fsyntax-only <<'EOF'
#include "secp256k1.h"
#include "secp521r1.h"
#include "secp521r1_preallocated.h"
#include "secp521r1_ecdh.h"
#include "secp521r1_recovery.h"
#include "secp521r1_extrakeys.h"
#include "secp521r1_hd.h"
#include "secp521r1_schnorrsig.h"
#include "secp521r1_musig.h"
#include "secp521r1_silentpayments.h"
#include "secp521r1_ellsq.h"
int p521_c89_co_inclusion_dummy(void);
EOF
if command -v c++ >/dev/null 2>&1; then
    c++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Ip521/include -x c++ - -fsyntax-only <<'EOF'
#include "secp256k1.h"
#include "secp521r1.h"
#include "secp521r1_preallocated.h"
#include "secp521r1_ecdh.h"
#include "secp521r1_recovery.h"
#include "secp521r1_extrakeys.h"
#include "secp521r1_hd.h"
#include "secp521r1_schnorrsig.h"
#include "secp521r1_musig.h"
#include "secp521r1_silentpayments.h"
#include "secp521r1_ellsq.h"
int main() { return 0; }
EOF
else
    if [ "${STRICT_CI:-0}" = "1" ]; then
        echo "FAIL: c++ is required when STRICT_CI=1" >&2
        exit 1
    fi
    echo "c++ not installed; skipping C++17 co-inclusion check"
    SKIPPED="${SKIPPED} c++17"
fi

echo "=== [7/7] Checking Valgrind ctime_tests across all 3 widemul backends ==="
if command -v valgrind >/dev/null 2>&1; then
    VG_INC=""
    if [ -d /usr/local/include/valgrind ]; then
        VG_INC="-I/usr/local/include"
    fi
    for w in "" "-DUSE_FORCE_WIDEMUL_INT128_STRUCT" "-DUSE_FORCE_WIDEMUL_INT64"; do
        echo "  -> Valgrind ctime_tests (${w:-int128})"
        make -C p521 clean
        make -C p521 CFLAGS="-O2 -g $w" CPPFLAGS="$VG_INC" check-ctime
    done
    make -C p521 clean
else
    if [ "${STRICT_CI:-0}" = "1" ]; then
        echo "FAIL: valgrind is required when STRICT_CI=1" >&2
        exit 1
    fi
    echo "valgrind not installed; skipping 3x Valgrind ctime_tests"
    SKIPPED="${SKIPPED} valgrind-ctime"
fi

if [ -n "$SKIPPED" ]; then
    echo "check_repro: PASSED WITH SKIPS (${SKIPPED# })."
else
    echo "check_repro: ALL REPRODUCIBILITY, CO-INCLUSION, AND CTIME CHECKS PASSED."
fi
