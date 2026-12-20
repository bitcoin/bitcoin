# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.

# Vendored SHRINCS signature verifier.
# Upstream: https://github.com/bitcoin-hashcover/shrincs-native
# Commit: 60891bd4698bc5211d1e62064d7e04a606443eb8
# The sources in this directory are unmodified upstream files; only this
# CMakeLists.txt is new. See README.md for upstream documentation.

enable_language(C)

# Portable C11 verifier, built on every supported platform.
add_library(shrincs_native_scalar OBJECT src/shrincs_generic.c)

# Runtime CPU dispatch.
add_library(shrincs_native STATIC
  src/shrincs_dispatch.c
  $<TARGET_OBJECTS:shrincs_native_scalar>
)

set(shrincs_native_targets shrincs_native shrincs_native_scalar)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  enable_language(ASM)

  # SHA-256 extension variant of the portable verifier.
  add_library(shrincs_native_arm_sha256 OBJECT src/shrincs_generic.c)
  target_compile_definitions(shrincs_native_arm_sha256 PRIVATE SHRINCS_ARM_SHA256)
  target_compile_options(shrincs_native_arm_sha256 PRIVATE -march=armv8-a+sha2)

  add_library(shrincs_native_arm_asm OBJECT src/asm/sha256_arm.S)
  target_include_directories(shrincs_native_arm_asm PRIVATE src)
  target_compile_options(shrincs_native_arm_asm PRIVATE -march=armv8-a+sha2)

  target_sources(shrincs_native PRIVATE
    $<TARGET_OBJECTS:shrincs_native_arm_sha256>
    $<TARGET_OBJECTS:shrincs_native_arm_asm>
  )
  list(APPEND shrincs_native_targets shrincs_native_arm_sha256 shrincs_native_arm_asm)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
  enable_language(ASM)

  # AVX2 backend.
  add_library(shrincs_native_avx2 OBJECT src/shrincs_avx2.c)
  target_compile_options(shrincs_native_avx2 PRIVATE -mavx2 -mbmi -mbmi2)

  # SHA-NI backend.
  add_library(shrincs_native_shani OBJECT src/shrincs_shani.c)
  target_compile_options(shrincs_native_shani PRIVATE -msha -msse4.2)

  # AVX512 + SHA-NI backend.
  add_library(shrincs_native_avx512 OBJECT src/shrincs_avx512.c)
  target_compile_options(shrincs_native_avx512 PRIVATE -msse4.2 -mbmi -mbmi2 -mpopcnt)

  # Hand-written SHA-256 kernels.
  add_library(shrincs_native_x86_asm OBJECT
    src/asm/sha256_avx2.S
    src/asm/sha256_shani.S
    src/asm/sha256_avx512.S
  )
  target_include_directories(shrincs_native_x86_asm PRIVATE src)

  target_sources(shrincs_native PRIVATE
    $<TARGET_OBJECTS:shrincs_native_avx2>
    $<TARGET_OBJECTS:shrincs_native_shani>
    $<TARGET_OBJECTS:shrincs_native_avx512>
    $<TARGET_OBJECTS:shrincs_native_x86_asm>
  )
  list(APPEND shrincs_native_targets
    shrincs_native_avx2
    shrincs_native_shani
    shrincs_native_avx512
    shrincs_native_x86_asm
  )
endif()

foreach(target IN LISTS shrincs_native_targets)
  target_include_directories(${target} PRIVATE include src)
  set_target_properties(${target} PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
  )
endforeach()

target_include_directories(shrincs_native PUBLIC include)
