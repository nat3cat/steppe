# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Cross-library tests: rt-safety gate, integration, fuzz, golden renders.
if(SUPPLE_BUILD_TESTS AND SUPPLE_SANITIZE MATCHES "realtime")
  add_executable(rtsan-selfcheck rt-safety/rtsan_selfcheck.cpp)
  target_link_libraries(rtsan-selfcheck PRIVATE supple::core-base)
  supple_target_defaults(rtsan-selfcheck)
  target_compile_options(rtsan-selfcheck PRIVATE -Wno-function-effects)
  add_test(NAME rtsan-selfcheck COMMAND rtsan-selfcheck)
  set_tests_properties(rtsan-selfcheck PROPERTIES WILL_FAIL TRUE)

  # Announcing a plug-in on an audio path is caught, also in a process that keeps no record.
  add_executable(rtsan-announce-check rt-safety/rtsan_announce_check.cpp)
  target_link_libraries(rtsan-announce-check PRIVATE supple::core-base supple::diagnostics-context)
  supple_target_defaults(rtsan-announce-check)
  target_compile_options(rtsan-announce-check PRIVATE -Wno-function-effects)
  add_test(NAME rtsan-announce-check.audio COMMAND rtsan-announce-check audio)
  set_tests_properties(rtsan-announce-check.audio PROPERTIES WILL_FAIL TRUE)
  add_test(NAME rtsan-announce-check.cold COMMAND rtsan-announce-check cold)
endif()

# The text of a voice's own delay buffer through Script Player's compiler: a
# host reset keeps its ScratchBuffer memory and plays as a fresh pool.
if(SUPPLE_BUILD_TESTS)
  add_executable(music-delay-reset.tests music_delay_reset.cpp
    ${PROJECT_SOURCE_DIR}/libs/music/src/delay_pool_source.cpp)
  target_include_directories(music-delay-reset.tests PRIVATE
    "${PROJECT_SOURCE_DIR}/plugins/suite/compiler/tests"
    "$<TARGET_PROPERTY:music-code,INCLUDE_DIRECTORIES>")
  target_link_libraries(music-delay-reset.tests PRIVATE supple::script-compiler supple::core-base
                        supple::doctest-main)
  supple_target_defaults(music-delay-reset.tests)
  add_test(NAME music-delay-reset.tests COMMAND music-delay-reset.tests)
  set_tests_properties(music-delay-reset.tests PROPERTIES LABELS "music-code;script-compiler")
endif()

# The fuzz targets run in the fuzz preset alone. Compiled here too (not on Windows, whose
# history target loads its fixture with dlopen), so that a change to what they call shows.
if(SUPPLE_BUILD_TESTS AND NOT WIN32 AND NOT SUPPLE_BUILD_FUZZERS)
  add_library(fuzz-sources OBJECT fuzz/core_json_fuzz.cpp fuzz/command_bus_fuzz.cpp
    fuzz/notation_fuzz.cpp fuzz/project_fuzz.cpp fuzz/history_fuzz.cpp)
  target_link_libraries(fuzz-sources PRIVATE supple::core-json supple::command-bus
    supple::notation supple::engine)
  target_compile_definitions(fuzz-sources PRIVATE FIXTURE_CLAP_PATH="")
  supple_target_defaults(fuzz-sources)
endif()
