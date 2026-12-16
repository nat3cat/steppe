# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(music-code
  SOURCES src/compile.cpp src/table_slots.cpp src/score.cpp src/edits.cpp src/controllers.cpp src/midi_lanes.cpp src/phrase.cpp src/part.cpp src/input.cpp src/curve.cpp src/report.cpp src/render.cpp src/trace.cpp src/instrument.cpp src/voice_source.cpp
  DEPS supple::notation supple::timeline supple::audio-file supple::core-json
  PRIVATE_DEPS supple::lua supple::lua-source supple::core-analysis supple::product-info)
supple_hot_sources(src/render.cpp src/trace.cpp)
supple_add_tests(music-code SOURCES tests/test_music.cpp tests/test_phrase.cpp tests/test_part.cpp tests/test_edits.cpp tests/test_controllers.cpp tests/test_trace.cpp tests/test_voice_source.cpp tests/test_resonate.cpp)
