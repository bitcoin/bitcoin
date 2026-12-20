# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

# P-521 Schnorr verification (bip-p521-tapscript) from the src/secp521r1
# subtree (rbitcoin-org/libsecp521r1), portable C. Each .c here includes one
# unit of the subtree: the library, or one of its precomputed tables. An
# object library, so that bitcoin_consensus and the kernel library both
# carry it.
add_library(bitcoin_p521 OBJECT EXCLUDE_FROM_ALL
  secp521r1.c
  precomputed_ecmult.c
  precomputed_ecmult_gen.c
)
target_include_directories(bitcoin_p521
  PRIVATE
    ${PROJECT_SOURCE_DIR}/src/secp521r1/p521/src
    ${PROJECT_SOURCE_DIR}/src/secp521r1/src
  PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src/secp521r1/p521/include>
)
# Verification needs the schnorrsig module, and it the extrakeys module.
# The tables are generated for a window of 13. SECP521R1_STATIC: callers
# link the objects, not a DLL.
target_compile_definitions(bitcoin_p521
  PRIVATE
    ECMULT_WINDOW_SIZE=13
    ENABLE_MODULE_EXTRAKEYS
    ENABLE_MODULE_SCHNORRSIG
  PUBLIC
    SECP521R1_STATIC
)
# Its symbols stay out of the libraries that carry it, as secp256k1's do
# (cmake/secp256k1.cmake): no API visibility attributes, hidden by default.
target_compile_definitions(bitcoin_p521 PRIVATE SECP521R1_NO_API_VISIBILITY_ATTRIBUTES)
# The sanitizer flags reach the C, as they reach secp256k1's, so that the
# verifier is instrumented and MSan sees the memory it writes.
target_link_libraries(bitcoin_p521 PRIVATE sanitize_interface)
# Vendored code, like the other subtrees: no compile commands for tidy and
# iwyu, and its warnings (unused static helpers of the one-file build) do
# not fail the build.
set_target_properties(bitcoin_p521 PROPERTIES
  C_STANDARD 90
  C_EXTENSIONS ON
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON
  EXPORT_COMPILE_COMMANDS OFF
  COMPILE_WARNING_AS_ERROR OFF
)
