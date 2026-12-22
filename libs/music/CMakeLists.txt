# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(music-code
  SOURCES
    src/budget.cpp
    src/buffer.cpp
    src/buffer_math.cpp
    src/buffer_shape.cpp
    src/buffer_transform.cpp
    src/compile.cpp
    src/component.cpp
    src/component_lua.cpp
    src/controllers.cpp
    src/curve.cpp
    src/delay_pool_source.cpp
    src/edits.cpp
    src/harmonic_edit.cpp
    src/harmonics.cpp
    src/input.cpp
    src/instrument.cpp
    src/lua_string.cpp
    src/midi_lanes.cpp
    src/module_lua.cpp
    src/part.cpp
    src/phrase.cpp
    src/rack_module.cpp
    src/render.cpp
    src/report.cpp
    src/score.cpp
    src/stage_edit.cpp
    src/standard.cpp
    src/table_slots.cpp
    src/trace.cpp
    src/voice_source.cpp
    src/word_edit.cpp
    src/words.cpp
  DEPS supple::notation supple::timeline supple::audio-file supple::core-json
  PRIVATE_DEPS supple::lua supple::lua-source supple::core-analysis supple::product-info)
# Use the same restricted C++ functions offline and inside live scripts.
# Embed them with LF line endings so instrument IDs travel across platforms.
function(music_oscillator_source file name)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/${file}.inc)
  file(READ src/${file}.inc body)
  string(REGEX REPLACE "^(//[^\n]*\n)+" "" body "${body}")
  string(STRIP "${body}" body)
  string(REPLACE "\n" "\n    " body "${body}")
  file(CONFIGURE OUTPUT ${file}_source.h CONTENT [=[
constexpr char k@name@[] = R"dsp(    @body@

)dsp";
]=] @ONLY NEWLINE_STYLE LF)
endfunction()
music_oscillator_source(formant Formant)
music_oscillator_source(harmonics Harmonics)
# The other per-sample kernels, embedded by the same rules but
# with their historical spacing in generated scripts, which must not change
# by a byte (ADR-0153): a FUNCTION follows a blank line, a BLOCK is followed
# by one, and neither indents an empty line. STATEMENTS stay unindented, one
# emitted line each; instrument.cpp renames their identifiers per node.
function(music_kernel_source file name style)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/${file}.inc)
  file(READ src/${file}.inc body)
  string(REGEX REPLACE "^(//[^\n]*\n)+" "" body "${body}")
  string(STRIP "${body}" body)
  if(style STREQUAL "STATEMENTS")
    set(text "${body}\n")
  else()
    string(REGEX REPLACE "\n([^\n])" "\n    \\1" body "${body}")
    if(style STREQUAL "FUNCTION")
      set(text "\n    ${body}\n")
    else()
      set(text "    ${body}\n\n")
    endif()
  endif()
  file(CONFIGURE OUTPUT ${file}_source.h CONTENT [=[
constexpr char k@name@[] = R"dsp(@text@)dsp";
]=] @ONLY NEWLINE_STYLE LF)
endfunction()
music_kernel_source(edge Edge FUNCTION)
music_kernel_source(envelope Envelope FUNCTION)
music_kernel_source(resonate Mode BLOCK)
music_kernel_source(state_variable StateVariable STATEMENTS)
music_kernel_source(one_pole OnePole STATEMENTS)
music_kernel_source(drift Drift STATEMENTS)
target_include_directories(music-code PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
supple_hot_sources(src/render.cpp src/trace.cpp)
supple_add_tests(music-code SOURCES
  tests/test_buffer.cpp
  tests/test_component.cpp
  tests/test_component_voice.cpp
  tests/test_controllers.cpp
  tests/test_delay_pool.cpp
  tests/test_edits.cpp
  tests/test_formant.cpp
  tests/test_harmonic_edit.cpp
  tests/test_harmonics.cpp
  tests/test_kernels.cpp
  tests/test_lua_standard.cpp
  tests/test_module_export.cpp
  tests/test_music.cpp
  tests/test_part.cpp
  tests/test_phrase.cpp
  tests/test_resonate.cpp
  tests/test_signal_delay.cpp
  tests/test_stage_edit.cpp
  tests/test_trace.cpp
  tests/test_turns.cpp
  tests/test_voice_source.cpp
  tests/test_words.cpp)
# The component interpreter shares Script Player's scalar formulas through one
# self-contained MIT header (<supple/script_scalar.h>); an include path only,
# so the music library does not link any plugin target.
target_include_directories(music-code PRIVATE "${PROJECT_SOURCE_DIR}/plugins/suite/runtime/include")
if(TARGET music-code.tests)
  target_sources(music-code.tests PRIVATE tests/test_budget.cpp)
  # signal_delay.h uses the same Lua headers as the score compiler.
  target_link_libraries(music-code.tests PRIVATE supple::lua)
  target_include_directories(music-code.tests PRIVATE "${PROJECT_SOURCE_DIR}/plugins/suite/runtime/include")
endif()

# The signal reference (skill/generated/music-signals.md) is printed from the
# operation registry; a test fails when the committed copy is out of date. It
# reads constants only, so it takes the library's include paths without
# linking or waiting for it.
add_executable(music-signals-ref tools/music_signals_ref.cpp)
target_include_directories(music-signals-ref PRIVATE
  "$<TARGET_PROPERTY:music-code,INCLUDE_DIRECTORIES>")
supple_target_defaults(music-signals-ref)
if(SUPPLE_BUILD_TESTS)
  add_test(NAME music-code.signals-drift
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:music-signals-ref>
            -DREFERENCE=${PROJECT_SOURCE_DIR}/skill/generated/music-signals.md
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_signals.cmake)
endif()
