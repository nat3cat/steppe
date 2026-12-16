# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(music-code
  SOURCES src/compile.cpp src/score.cpp src/phrase.cpp src/input.cpp src/curve.cpp src/report.cpp src/render.cpp src/instrument.cpp
  DEPS supple::notation supple::timeline supple::audio-file supple::core-json
  PRIVATE_DEPS supple::lua supple::lua-source supple::core-analysis supple::product-info)
supple_hot_sources(src/render.cpp)
supple_add_tests(music-code SOURCES tests/test_music.cpp tests/test_phrase.cpp)
