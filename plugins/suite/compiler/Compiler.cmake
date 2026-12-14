# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# The same compiler in the host, the stock catalog tool and Script Player.
function(supple_script_compiler target framework)
  set(compiler "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  set(sampler "${compiler}/../runtime/include/supple/sampler.h")
  set(embedded "${CMAKE_CURRENT_BINARY_DIR}/sampler.c")
  set(bin2c "${framework}/cmake/Bin2c.cmake")
  add_custom_command(OUTPUT "${embedded}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${sampler}" "-DOUTPUT=${embedded}"
            -DSYMBOL=supple_sampler_header -P "${bin2c}"
    DEPENDS "${sampler}" "${bin2c}" VERBATIM)
  add_library(${target} STATIC "${embedded}"
    ${compiler}/src/lexer.cpp
    ${compiler}/src/parser.cpp
    ${compiler}/src/builtins.cpp
    ${compiler}/src/sema.cpp
    ${compiler}/src/sema_expr.cpp
    ${compiler}/src/codegen.cpp
    ${compiler}/src/compiler.cpp)
  target_include_directories(${target} PUBLIC ${compiler}/include PRIVATE ${compiler}/src)
endfunction()
