# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# The suite layer (ADR-0032): what turns a product of the plugin template
# into a member of the suite. Here: the DSP script runtime and the script
# compiler. Both build without the rest of the monorepo, as the player and
# source exports need.

set(SUPPLE_TEMPLATE_FRAMEWORK ${CMAKE_SOURCE_DIR}/plugins/template/framework)
include(${CMAKE_CURRENT_SOURCE_DIR}/Sources.cmake)

# The runtime: <supple/script.h> and its implementation over the framework's
# DSP library.
add_library(script-runtime STATIC ${SUPPLE_SUITE_RUNTIME_SOURCES})
target_include_directories(script-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/runtime/include)
target_include_directories(script-runtime SYSTEM PRIVATE ${SUPPLE_TEMPLATE_FRAMEWORK})
target_link_libraries(script-runtime PUBLIC supple::core-base)
supple_target_defaults(script-runtime)
supple_hot_sources(${SUPPLE_SUITE_RUNTIME_SOURCES})
add_library(supple::script-runtime ALIAS script-runtime)

# The compiler: front end and MIR code generation (supple/script_compiler.h).
include(${CMAKE_CURRENT_SOURCE_DIR}/compiler/Compiler.cmake)
supple_script_compiler(script-compiler "${SUPPLE_TEMPLATE_FRAMEWORK}")
target_link_libraries(script-compiler PUBLIC supple::script-runtime PRIVATE supple::mir supple::fast-float)
supple_target_defaults(script-compiler)
add_library(supple::script-compiler ALIAS script-compiler)

# The SDK-free part of the framework is shared by the host and plug-ins.
add_library(suite-framework-core STATIC ${SUPPLE_TEMPLATE_FRAMEWORK}/core/Param.cpp
                                        ${SUPPLE_TEMPLATE_FRAMEWORK}/core/Definition.cpp)
target_include_directories(suite-framework-core SYSTEM PUBLIC ${SUPPLE_TEMPLATE_FRAMEWORK})
target_compile_features(suite-framework-core PUBLIC cxx_std_20)
target_compile_options(suite-framework-core PRIVATE -w ${_supple_sanitize_flags})
# The normalized gain conversion must round like the script using it.
supple_compile_options(suite-framework-core PRIVATE -ffp-contract=off)
supple_hot_sources(${SUPPLE_TEMPLATE_FRAMEWORK}/core/Definition.cpp)

# The semantic layer's documents: JSON, meaning, patches, schemas.
# Self-contained, as exports carry it. (The layer itself, semantic_layer.cpp,
# is built with the plugin that uses it.)
add_library(suite-semantic STATIC ${SUPPLE_SUITE_SEMANTIC_SOURCES})
target_include_directories(suite-semantic PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/semantic/include)
target_link_libraries(suite-semantic PUBLIC suite-framework-core supple::core-json)
set_target_properties(script-compiler script-runtime suite-framework-core suite-semantic PROPERTIES
                      POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
supple_target_defaults(suite-semantic)
add_library(supple::suite-semantic ALIAS suite-semantic)

if(SUPPLE_BUILD_TESTS)
  add_executable(suite-semantic.tests semantic/tests/test_semantics.cpp)
  target_link_libraries(suite-semantic.tests PRIVATE supple::suite-semantic supple::doctest-main)
  supple_target_defaults(suite-semantic.tests)
  add_test(NAME suite-semantic.tests COMMAND suite-semantic.tests)
endif()

if(SUPPLE_BUILD_TESTS)
  add_executable(script-compiler.tests compiler/tests/test_compiler.cpp compiler/tests/test_modules.cpp)
  target_include_directories(script-compiler.tests PRIVATE compiler/tests)
  # The framework's DelayLine, the reference the runtime's line must match.
  target_include_directories(script-compiler.tests SYSTEM PRIVATE ${SUPPLE_TEMPLATE_FRAMEWORK})
  target_link_libraries(script-compiler.tests PRIVATE supple::script-compiler supple::doctest-main)
  if(WIN32)
    target_link_libraries(script-compiler.tests PRIVATE psapi)  # QueryWorkingSetEx
  endif()
  target_compile_definitions(script-compiler.tests PRIVATE
                             SUPPLE_SKILL_GUIDES="${PROJECT_SOURCE_DIR}/skill/guides")
  supple_target_defaults(script-compiler.tests)
  supple_keep_absolute_paths(script-compiler.tests)  # its tests find files by __FILE__
  add_test(NAME script-compiler.tests COMMAND script-compiler.tests)
  set_tests_properties(script-compiler.tests PROPERTIES LABELS "script-compiler")
endif()

if(SUPPLE_BUILD_TESTS)
  # The examples compiled as C++, as a source export builds them: warnings
  # are the script author's business (not -Werror), signed overflow wraps.
  add_executable(script-examples.tests compiler/tests/test_examples.cpp compiler/tests/test_groups.cpp)
  target_include_directories(script-examples.tests PRIVATE compiler/tests examples)
  target_link_libraries(script-examples.tests PRIVATE supple::script-compiler supple::doctest-main)
  target_compile_features(script-examples.tests PRIVATE cxx_std_20)
  supple_keep_absolute_paths(script-examples.tests)
  supple_compile_options(script-examples.tests PRIVATE -ffp-contract=off -fwrapv ${_supple_sanitize_flags})
  target_link_options(script-examples.tests PRIVATE ${_supple_sanitize_flags})
  target_compile_definitions(script-examples.tests PRIVATE SUPPLE_SCRIPT_EXAMPLES="${CMAKE_CURRENT_SOURCE_DIR}/examples")
  add_test(NAME script-examples.tests COMMAND script-examples.tests)
  set_tests_properties(script-examples.tests PROPERTIES LABELS "script-compiler")
  # Random scripts, each compiled as C++ too (compiler/tests/fuzz). The suite
  # runs these seeds; other ones look for new disagreements.
  set(SUPPLE_SCRIPT_FUZZ_FIRST 0 CACHE STRING "First seed of script-fuzz.tests")
  set(SUPPLE_SCRIPT_FUZZ_COUNT 40 CACHE STRING "How many seeds script-fuzz.tests runs")
  set(fuzz "${CMAKE_CURRENT_SOURCE_DIR}/compiler/tests/fuzz")
  add_custom_command(OUTPUT fuzzed_scripts.cpp
    COMMAND ${Python3_EXECUTABLE} "${fuzz}/generate_scripts.py" ${SUPPLE_SCRIPT_FUZZ_FIRST}
            ${SUPPLE_SCRIPT_FUZZ_COUNT} "${CMAKE_CURRENT_BINARY_DIR}/fuzzed_scripts.cpp"
    DEPENDS "${fuzz}/generate_scripts.py" VERBATIM)
  add_executable(script-fuzz.tests "${fuzz}/test_fuzz.cpp" fuzzed_scripts.cpp)
  target_include_directories(script-fuzz.tests PRIVATE "${fuzz}" compiler/tests)
  target_link_libraries(script-fuzz.tests PRIVATE supple::script-compiler supple::doctest-main)
  target_compile_features(script-fuzz.tests PRIVATE cxx_std_20)
  supple_compile_options(script-fuzz.tests PRIVATE -ffp-contract=off -fwrapv ${_supple_sanitize_flags})
  # The C++ half is the reference, so it is compiled as written: Clang 23 at
  # -O1 folds (0.0f / b) * n to 0 even when b is false and the value is NaN.
  supple_compile_options(script-fuzz.tests PRIVATE -O0 -w)
  target_link_options(script-fuzz.tests PRIVATE ${_supple_sanitize_flags})
  add_test(NAME script-fuzz.tests COMMAND script-fuzz.tests)
  set_tests_properties(script-fuzz.tests PROPERTIES LABELS "script-compiler")
  # The skill's copy of the examples (skill/generated/dsp-examples.md).
  add_test(NAME script-examples.guide-drift
    COMMAND ${CMAKE_COMMAND} -DEXAMPLES=${CMAKE_CURRENT_SOURCE_DIR}/examples
            -DOUT=${PROJECT_SOURCE_DIR}/skill/generated/dsp-examples.md -DCHECK=ON
            -P ${PROJECT_SOURCE_DIR}/tools/gen/dsp_examples.cmake)
endif()

# One staging command for the standalone source kit. Track each input and
# output so incremental builds can skip it and a deleted file rebuilds it.
set(kit "${CMAKE_BINARY_DIR}/plugins/script-export")
set(stage "${CMAKE_CURRENT_BINARY_DIR}/stage-kit.cmake")
set(copy "file(REMOVE_RECURSE [[${kit}]])\n")
macro(kit_files root dest)
  foreach(entry ${ARGN})
    if(IS_DIRECTORY "${root}/${entry}")
      file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${root}" "${root}/${entry}/*")
    else()
      set(files "${entry}")
    endif()
    foreach(path IN LISTS files)
      list(APPEND kit_inputs "${root}/${path}")
      list(APPEND kit_outputs "${kit}/${dest}/${path}")
      get_filename_component(folder "${kit}/${dest}/${path}" DIRECTORY)
      string(APPEND copy "file(COPY [[${root}/${path}]] DESTINATION [[${folder}]])\n")
    endforeach()
  endforeach()
endmacro()
kit_files("${CMAKE_SOURCE_DIR}/plugins/template" template framework CMakeLists.txt CMakePresets.json .gitignore)
kit_files("${CMAKE_CURRENT_SOURCE_DIR}" suite runtime semantic/include semantic/src
          glue suite.cmake Sources.cmake LICENSE)
kit_files("${CMAKE_CURRENT_SOURCE_DIR}/export" files .)
kit_files("${CMAKE_SOURCE_DIR}/libs/core-base" suite/base
          include/supple/base/ascii.h include/supple/base/chars.h
          include/supple/base/result.h src/chars.cpp LICENSE)
kit_files("${CMAKE_SOURCE_DIR}/libs/core-json" suite/json include src LICENSE)
kit_files("${CMAKE_SOURCE_DIR}/third_party" suite/third_party fast_float)
file(GENERATE OUTPUT "${stage}" CONTENT "${copy}")
add_custom_command(OUTPUT kit.stamp BYPRODUCTS ${kit_outputs}
  COMMAND "${CMAKE_COMMAND}" -P "${stage}"
  COMMAND "${CMAKE_COMMAND}" -E touch kit.stamp
  DEPENDS ${kit_inputs} "${stage}" COMMENT "Staging the script export kit" VERBATIM)
add_custom_target(script-export-kit ALL DEPENDS kit.stamp)
