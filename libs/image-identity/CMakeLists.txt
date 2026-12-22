# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Which executable image a file is and its build id (docs/specs/diagnostics.md). GPL and
# DAW-only: tools/license-check and cmake/LicenseIsolation.cmake keep it out of plugins/,
# modules/ and the MIT libraries.
supple_add_library(image-identity SOURCES src/image.cpp DEPS supple::core-base)
supple_add_tests(image-identity SOURCES tests/test_identity.cpp)
