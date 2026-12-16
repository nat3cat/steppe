# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(music-code
  SOURCES src/compile.cpp src/table_slots.cpp src/score.cpp src/words.cpp src/word_edit.cpp src/stage_edit.cpp src/edits.cpp src/controllers.cpp src/midi_lanes.cpp src/phrase.cpp src/part.cpp src/input.cpp src/curve.cpp src/report.cpp src/render.cpp src/trace.cpp src/instrument.cpp src/voice_source.cpp
  DEPS supple::notation supple::timeline supple::audio-file supple::core-json
  PRIVATE_DEPS supple::lua supple::lua-source supple::core-analysis supple::product-info)
# The same restricted C++ function runs offline and inside the live script.
# Embed it with LF line endings so instrument IDs travel across platforms.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/formant.inc)
file(READ src/formant.inc formant)
string(REGEX REPLACE "^(//[^\n]*\n)+" "" formant "${formant}")
string(STRIP "${formant}" formant)
string(REPLACE "\n" "\n    " formant "${formant}")
file(CONFIGURE OUTPUT formant_source.h CONTENT [=[
constexpr char kFormant[] = R"dsp(    @formant@

)dsp";
]=] @ONLY NEWLINE_STYLE LF)
target_include_directories(music-code PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
supple_hot_sources(src/render.cpp src/trace.cpp)
supple_add_tests(music-code SOURCES tests/test_music.cpp tests/test_phrase.cpp tests/test_part.cpp tests/test_edits.cpp tests/test_controllers.cpp tests/test_trace.cpp tests/test_stage_edit.cpp tests/test_voice_source.cpp tests/test_resonate.cpp tests/test_formant.cpp tests/test_turns.cpp tests/test_words.cpp)
