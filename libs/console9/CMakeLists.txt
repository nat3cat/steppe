# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# With clang-cl, even equally optimized callers can lower pow(x, 2) differently.
# Keep the native fader, its reference and the diagnostic on the same CRT call.
if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  add_compile_options(/clang:-fno-builtin-pow)
endif()
supple_add_library(console9 SOURCES src/console9.cpp DEPS supple::core-base)
# Match optimization across the port, upstream and the null-test diagnostic.
# Some compilers fold pow(x, 2) into x*x only when optimizing, changing rounding.
supple_hot_sources(src/console9.cpp tests/test_console9.cpp)

if(SUPPLE_BUILD_TESTS)
  set(reference "${PROJECT_SOURCE_DIR}/third_party/airwindows-everyconsole")
  add_library(console9-reference STATIC
    "${reference}/Console9Channel/Console9Channel.cpp"
    "${reference}/Console9Channel/Console9ChannelProc.cpp"
    "${reference}/Console9Buss/Console9Buss.cpp"
    "${reference}/Console9Buss/Console9BussProc.cpp")
  target_include_directories(console9-reference PRIVATE tests/reference)
  supple_compile_options(console9-reference PRIVATE -w -ffp-contract=off
    ${_supple_sanitize_flags} ${_supple_kernel_flags})
  # Factories otherwise have the same symbol; leave upstream files untouched.
  set_source_files_properties("${reference}/Console9Channel/Console9Channel.cpp"
    PROPERTIES COMPILE_DEFINITIONS "createEffectInstance=createConsole9ChannelReference")
  set_source_files_properties("${reference}/Console9Buss/Console9Buss.cpp"
    PROPERTIES COMPILE_DEFINITIONS "createEffectInstance=createConsole9BussReference")
  supple_add_tests(console9 SOURCES tests/test_console9.cpp
    tests/reference/channel.cpp tests/reference/buss.cpp DEPS console9-reference LABELS rt)
  target_include_directories(console9.tests PRIVATE tests/reference)
  target_include_directories(console9.tests SYSTEM PRIVATE "${reference}")
endif()

add_executable(console9-bench bench/console9_bench.cpp)
target_link_libraries(console9-bench PRIVATE supple::console9)
supple_target_defaults(console9-bench)
