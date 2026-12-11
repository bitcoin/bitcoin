#!/usr/bin/env bash
#
# Copyright (c) 2019-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

export LC_ALL=C.UTF-8

export PIP_PACKAGES="--break-system-packages pycapnp pyzmq"
export BUILD_TARGETS="all install deploy"
export RUN_MACOS_CODESIGN=true
export CMAKE_GENERATOR="Ninja"
export CI_OS_NAME="macos"
export NO_DEPENDS=1
export OSX_SDK=""
printf -v BITCOIN_CONFIG "%q " \
  --preset=dev-mode \
  -DWITH_USDT=OFF \
  -DREDUCE_EXPORTS=ON \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-stack_size -Wl,0x80000" \
  -DCMAKE_LINK_WARNING_AS_ERROR=ON
export BITCOIN_CONFIG
export BITCOIN_CMD="bitcoin -m" # Used in functional tests
# Can't run tcpdump: tcpdump: en0: You don't have permission to capture on that device
export CI_TCPDUMP_OK_TO_FAIL=1
