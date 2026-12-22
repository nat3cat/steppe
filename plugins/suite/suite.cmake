# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
# The suite in a plugin of the template, included from a product's
# targets.cmake with SUPPLE_SUITE set to this folder: the script runtime,
# the semantic-params documents and layer, and the glue that runs scripts,
# added to the product's targets. The player adds the script compiler; a
# source export adds its script.

include(${CMAKE_CURRENT_LIST_DIR}/Sources.cmake)

# In-tree builds can reuse the runtime, compiler and semantic layer. Standalone
# products carry their own MIT sources and link no libraries from the host; so do
# in-tree builds whose plug-ins compile otherwise than the host (the static CRT on
# Windows, ASan and UBSan), from where the host keeps the same sources.
if (NOT TARGET suite-runtime)
    set(suite_base ${SUPPLE_SUITE}/base)
    set(suite_json ${SUPPLE_SUITE}/json)
    set(suite_fast_float ${SUPPLE_SUITE}/third_party/fast_float)
    if (NOT EXISTS "${suite_base}/src/chars.cpp")
        set(suite_base ${SUPPLE_SUITE}/../../libs/core-base)
        set(suite_json ${SUPPLE_SUITE}/../../libs/core-json)
        set(suite_fast_float ${SUPPLE_SUITE}/../../third_party/fast_float)
    endif()

    add_library(suite-runtime STATIC ${SUPPLE_SUITE_RUNTIME_SOURCES})
    target_include_directories(suite-runtime PUBLIC ${SUPPLE_SUITE}/runtime/include ${suite_base}/include)
    target_include_directories(suite-runtime SYSTEM PRIVATE ${SUPPLE_FRAMEWORK})
    # Arithmetic as the script compiler's code does it: no fused multiply-adds.
    # clang-cl ignores the GNU spelling, so it takes it through /clang:.
    if (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_options(suite-runtime PRIVATE /clang:-ffp-contract=off)
    elseif (NOT MSVC)
        target_compile_options(suite-runtime PRIVATE -ffp-contract=off)
    endif()
    supple_defaults(suite-runtime)

    target_sources(product-core PRIVATE
        ${suite_base}/src/chars.cpp
        ${suite_json}/src/value.cpp
        ${suite_json}/src/parse.cpp
        ${suite_json}/src/write.cpp
        ${suite_json}/src/merge.cpp
        ${suite_json}/src/pointer.cpp
        ${SUPPLE_SUITE_SEMANTIC_SOURCES})
    target_include_directories(product-core PUBLIC ${SUPPLE_SUITE}/semantic/include
                                                  ${suite_base}/include ${suite_json}/include)
    target_include_directories(product-core SYSTEM PRIVATE ${suite_fast_float}/include)
endif()

target_sources(product-core PRIVATE
    ${SUPPLE_SUITE}/glue/src/script_definition.cpp
    ${SUPPLE_SUITE}/glue/src/script_files.cpp)
target_include_directories(product-core PUBLIC ${SUPPLE_SUITE}/glue/include)
target_link_libraries(product-core PUBLIC suite-runtime)
if (TARGET product-impl)
    target_sources(product-impl PRIVATE
        ${SUPPLE_SUITE}/semantic/src/semantic_layer.cpp
        ${SUPPLE_SUITE}/glue/src/script_layer.cpp)
    # A script's own editor, and the route list, where there is a GUI.
    if (TARGET product-gui)
        target_sources(product-impl PRIVATE ${SUPPLE_SUITE}/glue/src/script_editor.cpp
                                            ${SUPPLE_SUITE}/glue/src/route_list.cpp)
    endif()
endif()
