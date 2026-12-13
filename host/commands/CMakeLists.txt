# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Engine and sandbox share a command implementation and an offline renderer.
find_package(ZLIB REQUIRED)
supple_add_library(host-commands
  SOURCES src/dsp.cpp src/scan.cpp
  DEPS supple::command-bus supple::sandbox-render supple::core-analysis
  PRIVATE_DEPS supple::script-compiler supple::semantic-params-abi supple::core-params ZLIB::ZLIB)
