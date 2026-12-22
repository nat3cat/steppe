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
    ${compiler}/src/builtins.cpp
    ${compiler}/src/codegen/calls.cpp
    ${compiler}/src/codegen/codegen.cpp
    ${compiler}/src/codegen/places.cpp
    ${compiler}/src/codegen/statements.cpp
    ${compiler}/src/codegen/values.cpp
    ${compiler}/src/compiler.cpp
    ${compiler}/src/lexer.cpp
    ${compiler}/src/parser.cpp
    ${compiler}/src/program.cpp
    ${compiler}/src/sema/calls.cpp
    ${compiler}/src/sema/constants.cpp
    ${compiler}/src/sema/convert.cpp
    ${compiler}/src/sema/declarations.cpp
    ${compiler}/src/sema/expressions.cpp
    ${compiler}/src/sema/flow.cpp
    ${compiler}/src/sema/hooks.cpp
    ${compiler}/src/sema/member_rules.cpp
    ${compiler}/src/sema/plugin_model.cpp
    ${compiler}/src/sema/scope.cpp
    ${compiler}/src/sema/sema.cpp
    ${compiler}/src/sema/statements.cpp
    ${compiler}/src/sema/types.cpp)
  target_include_directories(${target} PUBLIC ${compiler}/include PRIVATE ${compiler}/src)
endfunction()

# Standalone builds, static-CRT Windows modules and unsanitized plug-ins
# in ASan builds need a private compiler. The others use the host build.
function(supple_player_compiler)
  set(SUPPLE_MIR_DIR "${SUPPLE_SUITE}/../../third_party/mir-1.0.0" CACHE PATH "MIR 1.0.0's sources")

  add_library(suite-mir STATIC ${SUPPLE_MIR_DIR}/mir.c ${SUPPLE_MIR_DIR}/mir-gen.c)
  target_include_directories(suite-mir SYSTEM PUBLIC ${SUPPLE_MIR_DIR})
  set_target_properties(suite-mir PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
  if(MSVC)  # -fwrapv: scripts' integers wrap
    target_compile_options(suite-mir PRIVATE /clang:-w /clang:-fsigned-char /clang:-fwrapv /clang:-std=gnu11)
  else()
    target_compile_options(suite-mir PRIVATE -w -fsigned-char -fwrapv)
  endif()
  supple_vendored(suite-mir)
  supple_sanitize(suite-mir)
  if (SUPPLE_SANITIZE MATCHES "address")
      # MIR's string hash reads unaligned words, which x86-64 and AArch64 allow.
      target_compile_options(suite-mir PRIVATE -fno-sanitize=alignment)
  endif()

  supple_script_compiler(suite-compiler "${SUPPLE_FRAMEWORK}")
  target_include_directories(suite-compiler SYSTEM PRIVATE ${SUPPLE_FRAMEWORK})
  target_include_directories(suite-compiler SYSTEM PRIVATE ${suite_fast_float}/include)
  target_link_libraries(suite-compiler PUBLIC suite-runtime PRIVATE suite-mir)
  supple_defaults(suite-compiler)
endfunction()
