# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# Shared target helpers. Every first-party target goes through
# supple_target_defaults(); third-party targets never do.

set(SUPPLE_SANITIZE "" CACHE STRING
    "Sanitizer set for first-party targets: '', address, undefined, thread, realtime (comma-separated)")
option(SUPPLE_WERROR "Treat warnings as errors on first-party targets" OFF)
option(SUPPLE_CCACHE_PCH "Use private precompiled headers with Clang and ccache" OFF)

# The engine is linked into several tools and tests. Let an explicitly
# selected linker win, and use LLD for native Linux builds when available.
if(SUPPLE_PLATFORM_LINUX AND NOT CMAKE_CROSSCOMPILING AND NOT DEFINED CMAKE_LINKER_TYPE
   AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "fuse-ld" AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
  find_program(SUPPLE_LLD ld.lld)
  if(SUPPLE_LLD)
    set(CMAKE_LINKER_TYPE LLD)
  endif()
endif()

# Likewise use ccache for native Linux builds when it is installed. A launcher that is set, also
# to nothing, wins, and CI sets its own.
if(SUPPLE_PLATFORM_LINUX AND NOT CMAKE_CROSSCOMPILING AND NOT DEFINED ENV{CI}
   AND NOT DEFINED CMAKE_C_COMPILER_LAUNCHER AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(SUPPLE_CCACHE ccache)
  if(SUPPLE_CCACHE)
    # Worktrees share what they compile: paths below the source tree are passed on relative to the
    # build folder. Debug information would still name the worktree that compiled first, so there
    # the tree is "."; a debugger started in it finds the sources.
    set(CMAKE_C_COMPILER_LAUNCHER ccache "base_dir=${PROJECT_SOURCE_DIR}")
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_C_COMPILER_LAUNCHER})
    add_compile_options("-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=.")
  endif()
endif()

# For targets that are only right where they were compiled: a PCH names its headers by absolute
# path, and tests find files beside them by __FILE__. ccache keeps them for each worktree alone.
function(supple_keep_absolute_paths target)
  foreach(language C CXX)
    get_target_property(launcher ${target} ${language}_COMPILER_LAUNCHER)
    if(launcher MATCHES ";base_dir=")
      list(FILTER launcher EXCLUDE REGEX "^base_dir=")
      set_property(TARGET ${target} PROPERTY ${language}_COMPILER_LAUNCHER "${launcher}")
      # The last mapping wins.
      target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:${language}>:-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=${PROJECT_SOURCE_DIR}>")
    endif()
  endforeach()
endfunction()

# Most caches already skip parsing on hits, and worktrees can't share a PCH. In CI also speed up
# cold builds.
function(supple_precompile target)
  if(MSVC AND CMAKE_CXX_COMPILER_LAUNCHER STREQUAL "ccache")
    # ccache rejects our clang-cl /clang: options.
    set_property(TARGET ${target} PROPERTY CXX_COMPILER_LAUNCHER "")
  elseif(SUPPLE_CCACHE_PCH AND CMAKE_CXX_COMPILER_LAUNCHER MATCHES "^ccache(;|$)"
         AND CMAKE_CXX_COMPILER_ID MATCHES "Clang$")
    # Scope ccache's PCH settings to these targets. Omit timestamps from
    # the PCH and reject time macros that ccache can no longer check.
    supple_keep_absolute_paths(${target})
    set_property(TARGET ${target} APPEND PROPERTY CXX_COMPILER_LAUNCHER
      "sloppiness=pch_defines,time_macros")
    target_compile_options(${target} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -fno-pch-timestamp>"
      "$<$<COMPILE_LANGUAGE:CXX>:-Werror=date-time>")
  elseif(CMAKE_CXX_COMPILER_LAUNCHER)
    return()
  endif()
  foreach(header IN LISTS ARGN)
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:<${header}$<ANGLE-R>>")
  endforeach()
endfunction()

# Give the sample loops and checksums a little optimization in Debug.
# Keep symbols, assertions and strict floating point. Leave sanitizer
# flags alone, and keep unity builds together with a target-level option.
set(_supple_kernel_flags "")
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT SUPPLE_SANITIZE)
  if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # clang-cl translates CMake's Debug /Ob0 to -fno-inline even with /clang:-O2
    # or /Ob2. Restore inlining at the frontend only for the optimized kernels.
    set(_supple_kernel_flags /clang:-O2 /clang:-Xclang /clang:-finline-functions)
  else()
    set(_supple_kernel_flags -O2)
  endif()
endif()

function(supple_hot_sources)
  if(_supple_kernel_flags)
    set_source_files_properties(${ARGN} PROPERTIES SKIP_PRECOMPILE_HEADERS ON
      COMPILE_OPTIONS "${_supple_kernel_flags}")
  endif()
endfunction()

if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag(-Wno-perf-constraint-implies-noexcept SUPPLE_APPLE_RT_NOEXCEPT_WARNING)
endif()

set(_supple_sanitize_flags "")
if(SUPPLE_SANITIZE)
  string(REPLACE "," ";" _san_list "${SUPPLE_SANITIZE}")
  foreach(_san IN LISTS _san_list)
    if(_san STREQUAL "address")
      list(APPEND _supple_sanitize_flags -fsanitize=address -fno-omit-frame-pointer)
    elseif(_san STREQUAL "undefined")
      list(APPEND _supple_sanitize_flags -fsanitize=undefined -fno-sanitize-recover=undefined)
      # Clang's function check reads the eight bytes before every indirect
      # call's target for a type signature. DSP scripts call into code MIR
      # generates, and MIR's interpreter into thunks it generates, at the
      # start of pages it maps, where those bytes may not be mapped: the
      # check crashes the call (an interpreted stock module did).
      if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND _supple_sanitize_flags -fno-sanitize=function)
      endif()
    elseif(_san STREQUAL "thread")
      list(APPEND _supple_sanitize_flags -fsanitize=thread)
    elseif(_san STREQUAL "realtime")
      if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "RealtimeSanitizer requires Clang")
      endif()
      list(APPEND _supple_sanitize_flags -fsanitize=realtime)
    else()
      message(FATAL_ERROR "Unknown sanitizer '${_san}'")
    endif()
  endforeach()
endif()

# Frame pointers (ADR-0083). The crash collector walks frame-pointer chains, which
# only exist where the compiler keeps rbp/x29 as a frame register: always on arm64
# macOS, but optimised x86-64 and Linux arm64 code drops it. First-party targets keep
# frame pointers on Linux and macOS in every preset, leaf functions included where the
# compiler can (GCC and Clang on both architectures). Third-party code stays as built.
# Windows uses the OS unwinder. The stock build takes the same list directly.
set(_supple_frame_pointer_flags "")
if(NOT WIN32)
  include(CheckCXXCompilerFlag)
  list(APPEND _supple_frame_pointer_flags -fno-omit-frame-pointer)
  check_cxx_compiler_flag(-mno-omit-leaf-frame-pointer SUPPLE_HAS_LEAF_FRAME_POINTER)
  if(SUPPLE_HAS_LEAF_FRAME_POINTER)
    list(APPEND _supple_frame_pointer_flags -mno-omit-leaf-frame-pointer)
  endif()
endif()
# clang-cl accepts warning switches directly, but ignores some GNU driver
# flags (notably -ffp-contract). Forward every such option explicitly.
function(supple_compile_options target scope)
  set(flags ${ARGN})
  if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    list(TRANSFORM flags REPLACE "^(-.*)$" "/clang:\\1")
    list(TRANSFORM flags REPLACE ":(-W[^>]+)>$" ":/clang:\\1>")
  endif()
  target_compile_options(${target} ${scope} ${flags})
endfunction()

function(supple_target_defaults target)
  target_compile_features(${target} PUBLIC cxx_std_20)
  set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
  get_target_property(_type ${target} TYPE)
  if(_type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()
  # Determinism (Principle 5): no FMA contraction, so Clang and GCC compute
  # identical DSP and analysis results. Never add -ffast-math.
  set(flags -ffp-contract=off)
  list(APPEND flags -Wall -Wextra -Wpedantic -Wshadow
                                           -Wcast-align -Wnull-dereference -Wdouble-promotion
                                           $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor>
                                           $<$<COMPILE_LANGUAGE:CXX>:-Wold-style-cast>
                                           $<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>)
  supple_compile_options(${target} PRIVATE ${flags})
  # Parameter tables use designated initializers with default member values
  # on purpose (docs/specs/core-params.md); Clang's -Wextra would flag every
  # omitted field.
  supple_compile_options(${target} PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-missing-designated-field-initializers>
    $<$<CXX_COMPILER_ID:GNU>:-Wno-missing-field-initializers>)
  if(SUPPLE_WERROR)
    target_compile_options(${target} PRIVATE $<IF:$<BOOL:${MSVC}>,/WX,-Werror>)
  endif()
  if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND SUPPLE_APPLE_RT_NOEXCEPT_WARNING)
    # AppleClang diagnoses existing nonblocking signatures without explicit
    # noexcept. Keep their types and RT annotations; suppress only this
    # signature advisory, not function-effect checks or other warnings.
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wno-perf-constraint-implies-noexcept>)
  endif()
  if(_supple_frame_pointer_flags)
    target_compile_options(${target} PRIVATE ${_supple_frame_pointer_flags})
  endif()
  if(_supple_sanitize_flags)
    target_compile_options(${target} PRIVATE ${_supple_sanitize_flags})
    target_link_options(${target} PRIVATE ${_supple_sanitize_flags})
  endif()
endfunction()

# supple_add_library(<name> [SOURCES ...] [DEPS ...])
# Creates target <name> (e.g. core-json) with alias supple::<name>.
# Header-only when SOURCES is empty.
function(supple_add_library name)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;PRIVATE_DEPS" ${ARGN})
  if(ARG_SOURCES)
    add_library(${name} STATIC ${ARG_SOURCES})
    target_include_directories(${name} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
                                       PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${name} PUBLIC ${ARG_DEPS} PRIVATE ${ARG_PRIVATE_DEPS})
    set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  else()
    add_library(${name} INTERFACE)
    target_include_directories(${name} INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(${name} INTERFACE ${ARG_DEPS})
  endif()
  supple_target_defaults(${name})
  add_library(supple::${name} ALIAS ${name})
endfunction()

# supple_add_tests(<lib> SOURCES ... [DEPS ...] [LABELS ...] [SPLIT] [FILE_PATHS])
# Builds <lib>.tests (doctest) and registers it with CTest. SPLIT registers
# one CTest entry per source file instead (<lib>.tests.<file stem>, doctest's
# source-file filter), so a large suite runs in parallel and each part stays
# within the test timeout (under the sanitizers, and on slower CI runners).
# FILE_PATHS: the tests find files by __FILE__.
function(supple_add_tests lib)
  if(NOT SUPPLE_BUILD_TESTS)
    return()
  endif()
  cmake_parse_arguments(ARG "SPLIT;FILE_PATHS" "" "SOURCES;DEPS;LABELS" ${ARGN})
  set(t ${lib}.tests)
  add_executable(${t} ${ARG_SOURCES})
  target_link_libraries(${t} PRIVATE ${lib} ${ARG_DEPS} supple::doctest-main)
  supple_target_defaults(${t})
  if(ARG_FILE_PATHS)
    supple_keep_absolute_paths(${t})
  endif()
  set(names)
  if(ARG_SPLIT)
    foreach(src ${ARG_SOURCES})
      get_filename_component(stem ${src} NAME_WE)
      # Either separator: clang-cl's __FILE__ uses backslashes.
      add_test(NAME ${t}.${stem} COMMAND ${t} "-sf=*/${stem}.cpp,*\\${stem}.cpp")
      list(APPEND names ${t}.${stem})
    endforeach()
  else()
    add_test(NAME ${t} COMMAND ${t})
    set(names ${t})
  endif()
  set_tests_properties(${names} PROPERTIES LABELS "${lib};${ARG_LABELS}")
  if(ARG_SPLIT)
    # A filter that matched nothing would pass silently: fail it instead.
    set_tests_properties(${names} PROPERTIES FAIL_REGULAR_EXPRESSION "test cases: +0 [|]")
  endif()
  if(ARG_LABELS MATCHES "rt")
    set_tests_properties(${names} PROPERTIES ENVIRONMENT
      "RTSAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=print_stacktrace=1")
  endif()
endfunction()
