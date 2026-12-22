# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# What this process is doing (threads, plug-ins, commands) and the record it leaves when it
# crashes (ADR-0083). GPL and DAW-only: nothing under plugins/, modules/ or the MIT libraries
# may link it; tools/license-check and cmake/LicenseIsolation.cmake reject it there.
if(WIN32)
  set(platform_source src/crash_windows.cpp src/images_windows.cpp)
elseif(APPLE)
  set(platform_source src/crash_posix.cpp src/images_macos.cpp)
else()
  set(platform_source src/crash_posix.cpp src/images_linux.cpp)
endif()
supple_add_library(diagnostics-context
  SOURCES src/table.cpp src/scope.cpp src/commands.cpp src/inventory.cpp src/images.cpp
          src/crash.cpp ${platform_source}
  DEPS supple::core-base)
supple_add_tests(diagnostics-context
  SOURCES tests/test_table.cpp tests/test_scope.cpp tests/test_commands.cpp tests/test_inventory.cpp
          tests/test_crash.cpp "${PROJECT_SOURCE_DIR}/tests/progress_listener.cpp"
  LABELS rt)
if(SUPPLE_BUILD_TESTS)
  target_link_libraries(diagnostics-context.tests PRIVATE supple::image-identity)
  # Names each case on stderr as it starts, and any that runs long: a hang on a runner is
  # then a named case in the log, not a silent timeout.
  target_compile_definitions(diagnostics-context.tests PRIVATE PROGRESS_SUITE="diagnostics-context.tests")
endif()
