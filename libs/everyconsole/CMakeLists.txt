# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(everyconsole SOURCES src/everyconsole.cpp DEPS supple::core-base)
supple_hot_sources(src/everyconsole.cpp)

if(SUPPLE_BUILD_TESTS)
  set(reference "${PROJECT_SOURCE_DIR}/third_party/airwindows-everyconsole")
  set(reference_sources)
  foreach(effect EveryConsole Console6Channel Console6Buss PurestConsole3Channel PurestConsole3Buss)
    list(APPEND reference_sources "${reference}/${effect}/${effect}.cpp"
                                  "${reference}/${effect}/${effect}Proc.cpp")
    # Factories otherwise have the same symbol; leave upstream files untouched.
    set_source_files_properties("${reference}/${effect}/${effect}.cpp"
      PROPERTIES COMPILE_DEFINITIONS "createEffectInstance=create${effect}Reference")
  endforeach()
  add_library(everyconsole-reference STATIC ${reference_sources})
  target_include_directories(everyconsole-reference PRIVATE tests/reference)
  # M_PI_2 (EveryConsole) needs _USE_MATH_DEFINES under the Windows CRT.
  target_compile_definitions(everyconsole-reference PRIVATE _USE_MATH_DEFINES)
  supple_compile_options(everyconsole-reference PRIVATE -w -ffp-contract=off ${_supple_sanitize_flags})
  supple_add_tests(everyconsole SOURCES
    tests/reference/console6_buss.cpp
    tests/reference/console6_channel.cpp
    tests/reference/every_console.cpp
    tests/reference/purest3_buss.cpp
    tests/reference/purest3_channel.cpp
    tests/test_everyconsole.cpp
    DEPS everyconsole-reference supple::console9 LABELS rt)
  target_include_directories(everyconsole.tests PRIVATE tests/reference)
  target_include_directories(everyconsole.tests SYSTEM PRIVATE "${reference}")
  target_compile_definitions(everyconsole.tests PRIVATE _USE_MATH_DEFINES)
endif()
