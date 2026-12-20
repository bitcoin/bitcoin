#!/bin/sh
# CI driver for libsecp521r1 mirroring upstream ci/ci.sh environment variables.
set -eux

export LC_ALL=C

P521_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$P521_DIR"

B="build-ci"
cleanup() {
    rm -rf "$P521_DIR/$B" "$P521_DIR/p521-make.log"
}
trap cleanup EXIT
rm -rf "$B"
mkdir -p "$B"

HOST="${HOST:-}"
WRAPPER_CMD="${WRAPPER_CMD:-}"
WERROR_CFLAGS="${WERROR_CFLAGS:-}"
WIDEMUL="${WIDEMUL:-auto}"
WITH_VALGRIND="${WITH_VALGRIND:-no}"
CTIMETESTS="${CTIMETESTS:-no}"
SYMBOL_CHECK="${SYMBOL_CHECK:-no}"
BUILD="${BUILD:-check}"
CFLAGS_IN="${CFLAGS:-}"
CPPFLAGS_IN="${CPPFLAGS:-}"

# Select compiler, archiver, and nm (respecting HOST cross-compilers).
if [ -n "${CC:-}" ]; then
    P521_CC="$CC"
elif [ -n "$HOST" ]; then
    P521_CC="${HOST}-gcc"
else
    P521_CC="cc"
fi

if [ -n "${AR:-}" ]; then
    P521_AR="$AR"
elif [ -n "$HOST" ] && command -v "${HOST}-ar" >/dev/null 2>&1; then
    P521_AR="${HOST}-ar"
else
    P521_AR="ar"
fi

if [ -n "${NM:-}" ]; then
    P521_NM="$NM"
elif [ -n "$HOST" ] && command -v "${HOST}-nm" >/dev/null 2>&1; then
    P521_NM="${HOST}-nm"
else
    P521_NM="nm"
fi

EXE=""
case "$HOST" in
    *mingw*) EXE=".exe" ;;
esac

# Detect C++ -fpermissive mode vs strict C89 mode.
CXX_MODE="no"
case "$P521_CC $CFLAGS_IN $CPPFLAGS_IN" in
    *g++*|*clang++*|*-fpermissive*|*SECP256K1_CPLUSPLUS_TEST_OVERRIDE*)
        CXX_MODE="yes"
        ;;
esac

# Default optimization level if CFLAGS doesn't specify one.
OPT_FLAG=""
case " $CFLAGS_IN " in
    *" -O"*) ;;
    *) OPT_FLAG="-O2" ;;
esac

if [ "$CXX_MODE" = "yes" ]; then
    P521_WARN="-Wall -Wextra -Wno-long-long -Wno-unused-function"
else
    P521_WARN="-std=c89 -pedantic -Wall -Wextra $WERROR_CFLAGS -Wno-long-long -Wno-unused-function"
fi

# Map WIDEMUL override.
P521_WIDE=""
case "$WIDEMUL" in
    int64)         P521_WIDE="-DUSE_FORCE_WIDEMUL_INT64" ;;
    int128_struct) P521_WIDE="-DUSE_FORCE_WIDEMUL_INT128_STRUCT" ;;
    int128)        P521_WIDE="-DUSE_FORCE_WIDEMUL_INT128" ;;
    auto|"")       P521_WIDE="" ;;
    *)             echo "Unknown WIDEMUL=$WIDEMUL" >&2; exit 1 ;;
esac

# Detect MSan or other sanitizers.
MSAN_ACTIVE="no"
SAN_ACTIVE="no"
case "$CFLAGS_IN" in
    *-fsanitize=memory*) MSAN_ACTIVE="yes"; SAN_ACTIVE="yes" ;;
    *-fsanitize=*)       SAN_ACTIVE="yes" ;;
esac

P521_MODS="-DENABLE_MODULE_ECDH -DENABLE_MODULE_RECOVERY -DENABLE_MODULE_EXTRAKEYS -DENABLE_MODULE_HD -DENABLE_MODULE_SCHNORRSIG -DENABLE_MODULE_MUSIG -DENABLE_MODULE_SILENTPAYMENTS -DENABLE_MODULE_ELLSQ"
P521_DEFS="-DECMULT_WINDOW_SIZE=13 $P521_MODS"
P521_INC="-Iinclude -Isrc -I../src"
P521_ALL_CFLAGS="$OPT_FLAG $CFLAGS_IN $CPPFLAGS_IN $P521_WIDE $P521_WARN"

# Helper to compile and ignore known snapshot compiler ICEs (matching ci/ci.sh).
p521_compile() {
    rc=0
    $P521_CC "$@" > "$P521_DIR/p521-make.log" 2>&1 || rc=$?
    cat "$P521_DIR/p521-make.log"
    if [ "$rc" -ne 0 ]; then
        case "$P521_CC" in
            *snapshot*)
                if grep -q -e "internal compiler error:" -e "PLEASE submit a bug report" "$P521_DIR/p521-make.log"; then
                    echo "Ignoring snapshot compiler ICE in p521/ci/ci.sh"
                    exit 0
                fi
                ;;
        esac
        exit "$rc"
    fi
}

# 1. Build static library libsecp521r1.a and verify symbol hygiene.
p521_compile $P521_ALL_CFLAGS $P521_DEFS $P521_INC -c src/secp521r1.c -o "$B/secp521r1.o"
p521_compile $P521_ALL_CFLAGS $P521_DEFS $P521_INC -c src/precomputed_ecmult.c -o "$B/precomputed_ecmult.o"
p521_compile $P521_ALL_CFLAGS $P521_DEFS $P521_INC -c src/precomputed_ecmult_gen.c -o "$B/precomputed_ecmult_gen.o"
"$P521_AR" rcs "$B/libsecp521r1.a" "$B/secp521r1.o" "$B/precomputed_ecmult.o" "$B/precomputed_ecmult_gen.o"

# When upstream matrix disables any module, verify P-521 compiles cleanly with that
# reduced module subset (respecting EXTRAKEYS dependency for SCHNORRSIG/MUSIG/SILENTPAYMENTS).
SUBSET_MODS="-DENABLE_MODULE_HD"
SUBSET_TRIGGERED="no"
[ "${ECDH:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_ECDH" || SUBSET_TRIGGERED="yes"
[ "${RECOVERY:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_RECOVERY" || SUBSET_TRIGGERED="yes"
[ "${EXTRAKEYS:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_EXTRAKEYS" || SUBSET_TRIGGERED="yes"
[ "${SCHNORRSIG:-yes}" = "no" ] && SUBSET_TRIGGERED="yes"
[ "${MUSIG:-yes}" = "no" ] && SUBSET_TRIGGERED="yes"
[ "${SILENTPAYMENTS:-yes}" = "no" ] && SUBSET_TRIGGERED="yes"
if [ "${EXTRAKEYS:-yes}" != "no" ]; then
    [ "${SCHNORRSIG:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_SCHNORRSIG"
    [ "${MUSIG:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_MUSIG"
    [ "${SILENTPAYMENTS:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_SILENTPAYMENTS"
fi
[ "${ELLSWIFT:-yes}" != "no" ] && SUBSET_MODS="$SUBSET_MODS -DENABLE_MODULE_ELLSQ" || SUBSET_TRIGGERED="yes"
if [ "$SUBSET_TRIGGERED" = "yes" ]; then
    echo "p521/ci/ci.sh: verifying reduced-module compilation ($SUBSET_MODS)"
    p521_compile $P521_ALL_CFLAGS -DECMULT_WINDOW_SIZE=13 $SUBSET_MODS $P521_INC -c src/secp521r1.c -o "$B/secp521r1_subset.o"
    if [ "${ECDH:-yes}" = "no" ]; then
        p521_compile $P521_ALL_CFLAGS -DECMULT_WINDOW_SIZE=13 $P521_INC -c src/secp521r1.c -o "$B/secp521r1_coreonly.o"
    fi
fi

if [ "$SYMBOL_CHECK" = "yes" ] && [ "$CXX_MODE" = "no" ] && [ "$SAN_ACTIVE" = "no" ]; then
    # Check ALL globally defined symbols in the static archive (fail if nm fails).
    # Allow optional leading '_' (Mach-O / 32-bit COFF), MinGW PE-COFF .refptr stubs,
    # internal precomputed table symbols, and i686 PIC thunks.
    NM_OUT="$("$P521_NM" -g --defined-only "$B/libsecp521r1.a")"
    BAD="$(printf '%s\n' "$NM_OUT" \
        | awk '$2 ~ /^[A-Z]$/ { print $3 }' \
        | grep -v -E '^(\.refptr\.)?_?secp521r1_|^(\.refptr\.)?_?p521_(pre_g|pre_g_261|ecmult_gen_prec_table)$|^_?__x86\.get_pc_thunk\.' || true)"
    if [ -n "$BAD" ]; then
        echo "Unexpected exported symbols in libsecp521r1.a: $BAD" >&2
        exit 1
    fi
fi

# Verify static archive links cleanly against public headers co-included with secp256k1.h.
p521_compile $P521_ALL_CFLAGS $P521_MODS -DSECP521R1_STATIC -Iinclude -I../include \
    src/test_link.c "$B/libsecp521r1.a" -o "$B/test_link${EXE}"
$WRAPPER_CMD "./$B/test_link${EXE}"

# 2. Build and run unit tests (core arithmetic, Wycheproof/Roasbeef/module API, exhaustive, small-order).
CORE_CNT=64
EX_ORD=17
if [ -n "$WRAPPER_CMD" ]; then
    CORE_CNT=16
    EX_ORD=7
fi

p521_compile $P521_ALL_CFLAGS $P521_INC src/tests.c -o "$B/test_core${EXE}"
p521_compile $P521_ALL_CFLAGS $P521_DEFS -DSECP521R1_STATIC $P521_INC src/test_verify.c \
    "$B/libsecp521r1.a" -o "$B/test_verify${EXE}"
p521_compile $P521_ALL_CFLAGS $P521_DEFS $P521_INC src/tests_exhaustive.c \
    "$B/precomputed_ecmult.o" "$B/precomputed_ecmult_gen.o" -o "$B/test_exhaustive${EXE}"
p521_compile $P521_ALL_CFLAGS $P521_DEFS $P521_INC -DEXHAUSTIVE_TEST_ORDER=${EX_ORD} \
    src/tests_exhaustive.c src/precomputed_ecmult.c src/precomputed_ecmult_gen.c -o "$B/test_exhaustive_order${EXE}"

$WRAPPER_CMD "./$B/test_core${EXE}" "$CORE_CNT"
$WRAPPER_CMD "./$B/test_verify${EXE}"
$WRAPPER_CMD "./$B/test_exhaustive${EXE}"
$WRAPPER_CMD "./$B/test_exhaustive_order${EXE}"

# 2b. Also run -DVERIFY builds on all non-Valgrind, non-MSan targets when not
# already enabled by caller CPPFLAGS/CFLAGS (checks all limb/magnitude/coordinate invariants).
RUN_VERIFY="yes"
case " $CFLAGS_IN $CPPFLAGS_IN " in
    *" -DVERIFY "*) RUN_VERIFY="no" ;;
esac
case "$WRAPPER_CMD" in
    *valgrind*) RUN_VERIFY="no" ;;
esac
if [ "$MSAN_ACTIVE" = "yes" ]; then
    RUN_VERIFY="no"
fi
if [ "$RUN_VERIFY" = "yes" ]; then
    p521_compile $P521_ALL_CFLAGS -DVERIFY $P521_INC src/tests.c -o "$B/test_core_v${EXE}"
    p521_compile $P521_ALL_CFLAGS -DVERIFY $P521_DEFS -DSECP521R1_STATIC $P521_INC src/test_verify.c \
        src/secp521r1.c "$B/precomputed_ecmult.o" "$B/precomputed_ecmult_gen.o" -o "$B/test_verify_v${EXE}"
    p521_compile $P521_ALL_CFLAGS -DVERIFY $P521_DEFS $P521_INC src/tests_exhaustive.c \
        "$B/precomputed_ecmult.o" "$B/precomputed_ecmult_gen.o" -o "$B/test_exhaustive_v${EXE}"
    p521_compile $P521_ALL_CFLAGS -DVERIFY $P521_DEFS $P521_INC -DEXHAUSTIVE_TEST_ORDER=${EX_ORD} \
        src/tests_exhaustive.c src/precomputed_ecmult.c src/precomputed_ecmult_gen.c -o "$B/test_exhaustive_order_v${EXE}"

    $WRAPPER_CMD "./$B/test_core_v${EXE}" 16
    $WRAPPER_CMD "./$B/test_verify_v${EXE}"
    $WRAPPER_CMD "./$B/test_exhaustive_v${EXE}"
    $WRAPPER_CMD "./$B/test_exhaustive_order_v${EXE}"
fi

# 3. Run constant-time tests (MSan or Valgrind) when requested.
if [ "$CTIMETESTS" = "yes" ] && [ "$CXX_MODE" = "no" ]; then
    if [ "$MSAN_ACTIVE" = "yes" ]; then
        # Match configure.ac: disable eager param/retval checks for MSan ctime_tests.
        CT_EXTRA="-fno-sanitize-memory-param-retval"
        CT_EXEC=""
    elif [ "$WITH_VALGRIND" = "yes" ]; then
        CT_EXTRA="-g -DVALGRIND"
        if [ -d /usr/local/include/valgrind ]; then
            CT_EXTRA="$CT_EXTRA -I/usr/local/include"
        fi
        CT_EXEC="valgrind --error-exitcode=42"
    else
        CT_EXTRA=""
        CT_EXEC=""
    fi

    if [ -n "$CT_EXTRA" ]; then
        p521_compile $P521_ALL_CFLAGS $CT_EXTRA $P521_DEFS $P521_INC src/ctime_tests.c \
            "$B/precomputed_ecmult.o" "$B/precomputed_ecmult_gen.o" -o "$B/ctime_tests${EXE}"
        $CT_EXEC "./$B/ctime_tests${EXE}"
    fi
fi

# 4. Header & export hygiene check on native host builds.
if [ -z "$HOST" ] && [ -z "$WRAPPER_CMD" ] && [ "$BUILD" != "distcheck" ] && [ "$SAN_ACTIVE" = "no" ] && [ "$CXX_MODE" = "no" ]; then
    if command -v python3 >/dev/null 2>&1; then
        python3 tools/check_headers.py --check-exports "$P521_NM" "$B/libsecp521r1.a"
    fi
fi

echo "p521/ci/ci.sh: all checks passed"
