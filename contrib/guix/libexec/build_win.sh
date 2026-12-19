#!/usr/bin/env bash
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
export LC_ALL=C.UTF-8
set -o errexit -o pipefail

# shellcheck source=setup.sh
source "$(dirname "${BASH_SOURCE[0]}")/setup.sh"

depends_opts=(NO_QT=1)
cmake_opts=()
if [ "$HOST" = aarch64-w64-mingw32 ]; then
    export build_CC=gcc build_CXX=g++
    unset C_INCLUDE_PATH CPLUS_INCLUDE_PATH
    depends_opts+=(CC="${HOST}-clang" CXX="${HOST}-clang++" NO_WALLET=1 NO_ZMQ=1 NO_IPC=1)
    cmake_opts+=(-DBUILD_TESTS=OFF -DBUILD_BITCOIN_BIN=OFF -DENABLE_WALLET=OFF
                 -DWITH_ZMQ=OFF -DWITH_EMBEDDED_ASMAP=OFF)
else
    mingw_w64_toolchain
fi

BASE_CACHE="${BASE_CACHE:-$PWD/depends/built}/GUIX/BUILD"

# Build the depends tree
make -C depends --jobs="$JOBS" HOST="$HOST" \
                                   ${V:+V=1} \
                                   ${SOURCES_PATH+SOURCES_PATH="$SOURCES_PATH"} \
                                   ${BASE_CACHE+BASE_CACHE="$BASE_CACHE"} \
                                   ${build_CC+build_CC="$build_CC"} \
                                   ${build_CXX+build_CXX="$build_CXX"} \
                                   "${depends_opts[@]}"

# CFLAGS
HOST_CFLAGS="-O2 -g"
HOST_CFLAGS+=$(find /gnu/store -maxdepth 1 -mindepth 1 -type d -exec echo -n " -ffile-prefix-map={}=/usr" \;)
HOST_CFLAGS+=" -fdebug-prefix-map=${DISTSRC}/src=."
HOST_CFLAGS+=" -fno-ident"

# CXXFLAGS
HOST_CXXFLAGS="$HOST_CFLAGS"

# LDFLAGS
HOST_LDFLAGS="-Wl,--no-insert-timestamp -Wl,--fatal-warnings"

mkdir -p "$DISTSRC"
(
    cd "$DISTSRC"

    # Extract the source tarball
    tar --strip-components=1 -xf "${GIT_ARCHIVE}"

    # Configure this DISTSRC for $HOST
    env CFLAGS="${HOST_CFLAGS}" CXXFLAGS="${HOST_CXXFLAGS}" LDFLAGS="${HOST_LDFLAGS}" \
    cmake -S . -B build \
          --toolchain "${BASEPREFIX}/${HOST}/toolchain.cmake" \
          -DBUILD_BENCH=OFF \
          -DBUILD_FUZZ_BINARY=OFF \
          -DBUILD_GUI=OFF \
          -DBUILD_GUI_TESTS=OFF \
          -DCMAKE_INSTALL_PREFIX="${INSTALLPATH}" \
          -DREDUCE_EXPORTS=ON \
          -DWITH_CCACHE=OFF \
          "${cmake_opts[@]}"

    # Build Bitcoin Core
    cmake --build build -j "$JOBS"

    # Install built Bitcoin Core
    cmake --install build
)

if [ "$HOST" = aarch64-w64-mingw32 ]; then
    mkdir -p "$ACTUAL_OUTDIR"
    cp "$INSTALLPATH"/bin/{bitcoind,bitcoin-cli}.exe "$ACTUAL_OUTDIR/"
fi

rm -rf "$DISTSRC"/build

exit 0
