# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# With clang-cl, even equally optimized callers can lower pow(x, 2) differently.
# Keep the native fader, the references and the diagnostic on the same CRT call.
if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  add_compile_options(/clang:-fno-builtin-pow)
endif()
supple_add_library(console SOURCES src/console9.cpp src/everyconsole.cpp src/stage.cpp
  DEPS supple::core-base)
# Match optimization across the port, upstream and the null-test diagnostic.
# Some compilers fold pow(x, 2) into x*x only when optimizing, changing rounding.
supple_hot_sources(src/console9.cpp src/everyconsole.cpp tests/test_console9.cpp)

if(SUPPLE_BUILD_TESTS)
  set(reference "${PROJECT_SOURCE_DIR}/third_party/airwindows-everyconsole")
  # The unmodified upstream effects, each with a factory of its own name:
  # otherwise they all define the same symbol.
  function(console_reference target)
    set(sources)
    foreach(effect ${ARGN})
      list(APPEND sources "${reference}/${effect}/${effect}.cpp" "${reference}/${effect}/${effect}Proc.cpp")
      set_source_files_properties("${reference}/${effect}/${effect}.cpp"
        PROPERTIES COMPILE_DEFINITIONS "createEffectInstance=create${effect}Reference")
    endforeach()
    add_library(${target} STATIC ${sources})
    target_include_directories(${target} PRIVATE tests/reference)
    # M_PI_2 (EveryConsole) needs _USE_MATH_DEFINES under the Windows CRT.
    target_compile_definitions(${target} PRIVATE _USE_MATH_DEFINES)
  endfunction()
  console_reference(console9-reference Console9Channel Console9Buss)
  supple_compile_options(console9-reference PRIVATE -w -ffp-contract=off
    ${_supple_sanitize_flags} ${_supple_kernel_flags})
  console_reference(everyconsole-reference EveryConsole Console6Channel Console6Buss
    PurestConsole3Channel PurestConsole3Buss)
  supple_compile_options(everyconsole-reference PRIVATE -w -ffp-contract=off ${_supple_sanitize_flags})
  supple_add_tests(console SOURCES
    tests/test_console9.cpp
    tests/test_everyconsole.cpp
    tests/reference/console9_buss.cpp
    tests/reference/console9_channel.cpp
    tests/reference/console6_buss.cpp
    tests/reference/console6_channel.cpp
    tests/reference/every_console.cpp
    tests/reference/purest3_buss.cpp
    tests/reference/purest3_channel.cpp
    DEPS console9-reference everyconsole-reference LABELS rt)
  target_include_directories(console.tests PRIVATE tests/reference)
  target_include_directories(console.tests SYSTEM PRIVATE "${reference}")
  target_compile_definitions(console.tests PRIVATE _USE_MATH_DEFINES)
endif()

add_executable(console9-bench bench/console9_bench.cpp)
target_link_libraries(console9-bench PRIVATE supple::console)
supple_target_defaults(console9-bench)
