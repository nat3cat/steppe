# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
find_package(ZLIB REQUIRED)
supple_add_library(rgba-png SOURCES src/encode.cpp PRIVATE_DEPS ZLIB::ZLIB)
