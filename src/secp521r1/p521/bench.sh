#!/usr/bin/env bash
# Run libsecp521r1 tests and apples-to-apples benchmarks vs upstream libsecp256k1,
# recording host CPU/OS/compiler details for reproducible comparisons.
set -euo pipefail

cd "$(dirname "$0")"
CC="${CC:-cc}"
CFLAGS="${CFLAGS:--O2}"

echo "=== Machine & Toolchain ==="
uname -a
"$CC" --version | head -n 2
if [ -r /proc/cpuinfo ]; then
    grep -m1 "model name" /proc/cpuinfo || true
elif command -v sysctl >/dev/null 2>&1; then
    sysctl -n machdep.cpu.brand_string 2>/dev/null || true
fi
echo "CC=$CC CFLAGS=$CFLAGS"
if command -v git >/dev/null 2>&1; then
    echo "commit=$(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
fi
echo ""

make CC="$CC" CFLAGS="$CFLAGS" bench
