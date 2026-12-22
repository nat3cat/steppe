# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# libFuzzer targets (README.md), built by the `fuzz` preset, which instruments every
# library for coverage. The smoke tests replay the seed corpora.
if(NOT CMAKE_CXX_FLAGS MATCHES "fuzzer-no-link")
  message(FATAL_ERROR "The fuzz targets need every library instrumented: use the fuzz preset "
    "(cmake --preset fuzz)")
endif()

# <corpus> is a directory of seeds, copied so that a campaign never writes into the sources.
function(supple_add_fuzzer name library corpus)
  string(REPLACE "-" "_" source "${name}")
  add_executable(${name}.fuzz ${source}_fuzz.cpp)
  target_link_libraries(${name}.fuzz PRIVATE supple::${library})
  target_compile_options(${name}.fuzz PRIVATE -fsanitize=fuzzer)
  target_link_options(${name}.fuzz PRIVATE -fsanitize=fuzzer)
  supple_target_defaults(${name}.fuzz)
  file(COPY "${corpus}/" DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/${name}
    PATTERN "*.events" EXCLUDE)
  add_test(NAME ${name}.fuzz-smoke
    COMMAND ${name}.fuzz -runs=100 -timeout=30 ${CMAKE_CURRENT_BINARY_DIR}/${name})
  # libstdc++'s stable_sort temporary buffer uses get_temporary_buffer's operator new/free
  # pair, which Clang's ASan flags.
  set_tests_properties(${name}.fuzz-smoke PROPERTIES LABELS fuzz
    ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0:alloc_dealloc_mismatch=0")
endfunction()

supple_add_fuzzer(core-json core-json ${CMAKE_CURRENT_SOURCE_DIR}/corpus)
supple_add_fuzzer(command-bus command-bus ${CMAKE_CURRENT_SOURCE_DIR}/bus-corpus)
supple_add_fuzzer(notation notation ${PROJECT_SOURCE_DIR}/libs/notation/tests/corpus/valid)
# The parse and validate path of project.open.
supple_add_fuzzer(project engine ${CMAKE_CURRENT_SOURCE_DIR}/project-corpus)
# The real command catalogue, then a save and reopen of the final session.
supple_add_fuzzer(history engine ${CMAKE_CURRENT_SOURCE_DIR}/history-corpus)
target_compile_definitions(history.fuzz PRIVATE FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>")
add_dependencies(history.fuzz clap-host-fixtures)

add_custom_target(fuzzers DEPENDS core-json.fuzz command-bus.fuzz notation.fuzz project.fuzz history.fuzz)
