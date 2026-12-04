# Copyright (c) 2023-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

add_library(test_util STATIC EXCLUDE_FROM_ALL
  blockfilter.cpp
  coins.cpp
  common.cpp
  coverage.cpp
  json.cpp
  logging.cpp
  mining.cpp
  net.cpp
  random.cpp
  script.cpp
  setup_common.cpp
  time.cpp
  transaction_utils.cpp
  txmempool.cpp
  validation.cpp
  $<$<BOOL:${ENABLE_WALLET}>:${PROJECT_SOURCE_DIR}/src/wallet/test/util.cpp>
)

target_link_libraries(test_util
  PRIVATE
    core_interface
    $<TARGET_NAME_IF_EXISTS:Boost::headers>
    $<$<BOOL:${ENABLE_WALLET}>:SQLite3::SQLite3>
  PUBLIC
    univalue
)

add_executable(test_mldsa65_signer mldsa65_signer.c)
target_include_directories(test_mldsa65_signer PRIVATE ${PROJECT_SOURCE_DIR}/src/crypto/mldsa)
