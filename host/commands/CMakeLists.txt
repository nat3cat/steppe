# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Engine and sandbox share a command implementation and an offline renderer.
supple_add_library(host-commands
  SOURCES
    src/clap_export.cpp
    src/dsp.cpp
    src/dsp_export.cpp
    src/dsp_preview.cpp
    src/dsp_test.cpp
    src/dsp_test_command.cpp
    src/fresh_instance.cpp
    src/measure.cpp
    src/scan.cpp
    src/script_commands.cpp
    src/script_edits.cpp
    src/script_library.cpp
    src/script_store.cpp
    src/source_export.cpp
    src/test_signals.cpp
  DEPS supple::command-bus supple::sandbox-render supple::core-analysis
  PRIVATE_DEPS supple::script-compiler supple::semantic-params-abi supple::core-params supple::rgba-png)
