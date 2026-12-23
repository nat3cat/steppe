# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(mcp SOURCES src/server.cpp src/serve.cpp src/native_writer.cpp src/start_command.cpp
                   DEPS supple::control-protocol supple::product-info)
# The proxy shows its tools while the app is closed: the lists of the engine of the same build.
set(_tools "${CMAKE_CURRENT_BINARY_DIR}")
set(_bin2c "${PROJECT_SOURCE_DIR}/plugins/template/framework/cmake/Bin2c.cmake")
add_custom_command(OUTPUT "${_tools}/core_tools.c" "${_tools}/all_tools.c"
  COMMAND ${CMAKE_COMMAND} "-DENGINE=$<TARGET_FILE:${PRODUCT_SLUG}-engine>" "-DBIN2C=${_bin2c}"
          "-DOUT=${_tools}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_tools.cmake"
  DEPENDS ${PRODUCT_SLUG}-engine "${_bin2c}" tools/embed_tools.cmake VERBATIM)
add_executable(${PRODUCT_SLUG}-mcp src/proxy_main.cpp "${_tools}/core_tools.c" "${_tools}/all_tools.c")
target_link_libraries(${PRODUCT_SLUG}-mcp PRIVATE supple::mcp)
supple_target_defaults(${PRODUCT_SLUG}-mcp)
if(SUPPLE_BUILD_TESTS)
  supple_add_tests(mcp SOURCES tests/test_mcp.cpp tests/test_mcp_audio.cpp tests/test_start_command.cpp)
endif()
