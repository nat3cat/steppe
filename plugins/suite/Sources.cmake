# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# The suite's sources by part, for its own libraries and for a product that
# compiles them itself (suite.cmake).
set(SUPPLE_SUITE_RUNTIME_SOURCES containers.cpp declarations.cpp editor.cpp files.cpp filters.cpp
    numbers.cpp playback.cpp runtime.cpp sources.cpp spectral.cpp voices.cpp)
list(TRANSFORM SUPPLE_SUITE_RUNTIME_SOURCES PREPEND "${CMAKE_CURRENT_LIST_DIR}/runtime/src/")
set(SUPPLE_SUITE_SEMANTIC_SOURCES meaning.cpp patch_codec.cpp quantity.cpp routes.cpp schema.cpp)
list(TRANSFORM SUPPLE_SUITE_SEMANTIC_SOURCES PREPEND "${CMAKE_CURRENT_LIST_DIR}/semantic/src/")
