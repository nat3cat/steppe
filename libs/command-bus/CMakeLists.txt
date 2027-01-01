# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(command-bus SOURCES src/builtin_commands.cpp src/cli.cpp src/command.cpp src/describe.cpp src/dispatcher.cpp src/examples.cpp src/inline_audio.cpp src/jobs.cpp src/lua_stubs.cpp src/reference.cpp src/registry.cpp src/reply_warnings.cpp DEPS supple::core-schema supple::product-info supple::diagnostics-context)
supple_add_tests(command-bus SOURCES tests/test_bus.cpp FILE_PATHS)
