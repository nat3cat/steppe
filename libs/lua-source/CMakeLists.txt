# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(lua-source SOURCES src/source.cpp src/decimal.cpp DEPS supple::core-base)
supple_add_tests(lua-source SOURCES tests/test_source.cpp)
