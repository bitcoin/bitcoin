# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.

if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
   OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
  message(FATAL_ERROR "The experimental FTLC build targets native x86_64 Linux.")
endif()

# FTLC uses its own object file format.
if(NOT DEFINED CMAKE_C_COMPILER AND "$ENV{CC}" STREQUAL "")
  set(CMAKE_C_COMPILER "${CMAKE_CXX_COMPILER}" CACHE FILEPATH "C compiler.")
endif()
enable_language(C)
file(REAL_PATH "${CMAKE_C_COMPILER}" ftlc_c)
file(REAL_PATH "${CMAKE_CXX_COMPILER}" ftlc_cxx)
if(NOT ftlc_c STREQUAL ftlc_cxx)
  message(FATAL_ERROR "FTLC cannot link objects from another C compiler. Set both compilers to the same ftlc executable.")
endif()
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" --version
  OUTPUT_VARIABLE ftlc_version OUTPUT_STRIP_TRAILING_WHITESPACE
  COMMAND_ERROR_IS_FATAL ANY
)

set(BUILD_TESTS OFF CACHE BOOL "")
set(ENABLE_WALLET OFF CACHE BOOL "")
set(ENABLE_IPC OFF CACHE BOOL "")
set(WITH_CCACHE OFF CACHE BOOL "")

set(SECP256K1_ASM OFF CACHE STRING "Assembly implementation for libsecp256k1.")
set(HAVE_SSE41 OFF)
set(HAVE_AVX2 OFF)
set(HAVE_CLMUL OFF)

function(ftlc_check_options)
  foreach(option IN ITEMS ENABLE_WALLET ENABLE_IPC BUILD_GUI WITH_ZMQ)
    if(${option})
      message(FATAL_ERROR "${option}=ON is not supported with FTLC.")
    endif()
  endforeach()
  if(BUILD_KERNEL_LIB AND BUILD_SHARED_LIBS)
    message(FATAL_ERROR "FTLC cannot build a shared libbitcoinkernel. Set BUILD_SHARED_LIBS=OFF.")
  endif()

  message(WARNING "FTLC support is experimental and lacks some security hardening.")
endfunction()

# Expose just Boost and the kernel headers. Adding all of /usr/include
# would mix the host's libc headers with FTLC's runtime.
set(ftlc_include_dir "${PROJECT_BINARY_DIR}/ftlc/include")

function(ftlc_configure_core)
  file(MAKE_DIRECTORY "${ftlc_include_dir}")
  find_path(FTLC_LINUX_ROOT linux/netlink.h REQUIRED)
  find_path(FTLC_GENERIC_ROOT asm-generic/types.h REQUIRED)

  set(multiarch_include "")
  if(NOT DEFINED CMAKE_LIBRARY_ARCHITECTURE)
    set(multiarch x86_64-linux-gnu)
    cmake_path(APPEND FTLC_LINUX_ROOT "${multiarch}" OUTPUT_VARIABLE multiarch_include)
  endif()
  find_path(FTLC_ASM_ROOT asm/types.h PATHS ${multiarch_include} REQUIRED)
  if(FTLC_ASM_ROOT STREQUAL multiarch_include)
    # Let find_package(Boost) search the matching multiarch library directory.
    set(CMAKE_LIBRARY_ARCHITECTURE "${multiarch}" PARENT_SCOPE)
  endif()

  file(CREATE_LINK "${FTLC_LINUX_ROOT}/linux" "${ftlc_include_dir}/linux" SYMBOLIC)
  file(CREATE_LINK "${FTLC_ASM_ROOT}/asm" "${ftlc_include_dir}/asm" SYMBOLIC)
  file(CREATE_LINK "${FTLC_GENERIC_ROOT}/asm-generic" "${ftlc_include_dir}/asm-generic" SYMBOLIC)
  target_include_directories(core_interface INTERFACE "${ftlc_include_dir}")
  target_compile_definitions(core_interface INTERFACE DISABLE_OPTIMIZED_SHA256)
endfunction()

function(ftlc_configure_boost)
  get_target_property(boost_dirs Boost::headers INTERFACE_INCLUDE_DIRECTORIES)
  find_path(ftlc_boost_root boost/version.hpp HINTS ${boost_dirs} NO_DEFAULT_PATH NO_CACHE REQUIRED)
  file(CREATE_LINK "${ftlc_boost_root}/boost" "${ftlc_include_dir}/boost" SYMBOLIC)
  set_property(TARGET Boost::headers PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${ftlc_include_dir}")
  target_compile_definitions(Boost::headers INTERFACE BOOST_NO_AUTO_PTR)
endfunction()
