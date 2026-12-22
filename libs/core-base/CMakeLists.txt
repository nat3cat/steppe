# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
supple_add_library(core-base
  SOURCES
    src/chars.cpp
    src/closest.cpp
    src/files.cpp
    src/job_threads.cpp
    src/main_thread_wake.cpp
    src/md5.cpp
    src/paths.cpp
    src/result.cpp
    src/rt.cpp
    src/sha256.cpp
    src/sleep.cpp
    src/thread.cpp
    src/units.cpp
    src/waitable.cpp
  DEPS supple::product-info PRIVATE_DEPS supple::fast-float)
supple_hot_sources(src/sha256.cpp)

if(WIN32)
  target_link_libraries(core-base PRIVATE Synchronization psapi)
endif()

supple_add_tests(core-base SOURCES tests/test_text.cpp tests/test_paths.cpp tests/test_waitable.cpp tests/test_result.cpp tests/test_chars.cpp tests/test_rt_primitives.cpp tests/test_main_thread_wake.cpp tests/test_thread.cpp tests/test_files.cpp tests/test_job_threads.cpp tests/test_environment.cpp tests/test_sha256.cpp tests/test_md5.cpp tests/test_sleep.cpp LABELS rt)

if(SUPPLE_BUILD_TESTS)
  add_executable(core-base-stop.tests tests/test_stop.cpp)
  target_link_libraries(core-base-stop.tests PRIVATE supple::core-base supple::doctest-main)
  supple_target_defaults(core-base-stop.tests)
  add_test(NAME core-base-stop.tests COMMAND core-base-stop.tests)
  add_executable(core-base-stop-fallback.tests tests/test_stop.cpp)
  target_link_libraries(core-base-stop-fallback.tests PRIVATE supple::core-base supple::doctest-main)
  target_compile_definitions(core-base-stop-fallback.tests PRIVATE SUPPLE_TEST_FALLBACK_STOP=1)
  supple_target_defaults(core-base-stop-fallback.tests)
  add_test(NAME core-base-stop-fallback.tests COMMAND core-base-stop-fallback.tests)
endif()
