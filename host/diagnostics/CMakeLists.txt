# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# The run a program keeps of itself, and the reports made of the runs that ended badly (ADR-0083).
add_custom_target(diagnostics-build-id
  COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR} -P "${CMAKE_CURRENT_SOURCE_DIR}/build_id.cmake"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/diagnostics_build.h"
  VERBATIM)
supple_add_library(diagnostics
  SOURCES src/frontend.cpp src/run_file.cpp src/report.cpp src/storage.cpp src/reports.cpp
          src/suspects.cpp src/notice.cpp src/samples.cpp src/private_files.cpp
  DEPS supple::core-base supple::core-json supple::product-info supple::diagnostics-context)
add_dependencies(diagnostics diagnostics-build-id)
target_include_directories(diagnostics PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(WIN32)
  target_link_libraries(diagnostics PRIVATE advapi32 bcrypt)
endif()
if(SUPPLE_BUILD_TESTS)
  add_executable(diagnostics-fixture tests/fixture.cpp)
  target_link_libraries(diagnostics-fixture PRIVATE supple::diagnostics supple::command-bus)
  supple_target_defaults(diagnostics-fixture)
  supple_add_tests(diagnostics
    SOURCES tests/test_storage.cpp tests/test_report.cpp tests/test_reports.cpp
            "${PROJECT_SOURCE_DIR}/tests/progress_listener.cpp")
  target_compile_definitions(diagnostics.tests PRIVATE PROGRESS_SUITE="diagnostics.tests")
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME diagnostics.lifecycle
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/lifecycle.py"
            "$<TARGET_FILE:diagnostics-fixture>" "${SUPPLE_SANITIZE}")
  set_tests_properties(diagnostics.lifecycle PROPERTIES LABELS rt)
endif()
