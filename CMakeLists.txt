# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
cmake_minimum_required(VERSION 3.25)

include(cmake/Product.cmake)
project(${PRODUCT_SLUG} VERSION ${PRODUCT_VERSION} LANGUAGES C CXX)
if(APPLE)
  # Enable Objective-C first. Otherwise Objective-C++ also claims .m,
  # including the stock editors' C-based Metal renderer.
  enable_language(OBJC OBJCXX)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SUPPLE_BUILD_FUZZERS "Build the fuzz targets (the fuzz preset)" OFF)
option(SUPPLE_BUILD_TESTS "Build unit tests" ON)
option(SUPPLE_BUILD_PLUGINS "Build the stock plugins (template-derived)" ON)
option(SUPPLE_BUILD_GUI "Build GUI components" ON)
option(SUPPLE_PACKAGE_ONLY "Build only the stock plugin formats shipped in packages" OFF)
if(SUPPLE_PACKAGE_ONLY AND SUPPLE_BUILD_TESTS)
  message(FATAL_ERROR "SUPPLE_PACKAGE_ONLY requires SUPPLE_BUILD_TESTS=OFF; native CI builds the full suite")
endif()

include(cmake/Platforms.cmake)
include(cmake/Defaults.cmake)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

if(SUPPLE_BUILD_TESTS)
  enable_testing()
endif()

# Generated identity header: <supple/product.h>
configure_file(cmake/product.h.in ${CMAKE_BINARY_DIR}/generated/supple/product.h @ONLY)
add_library(product-info INTERFACE)
target_include_directories(product-info INTERFACE ${CMAKE_BINARY_DIR}/generated)
add_library(supple::product-info ALIAS product-info)

add_subdirectory(third_party)
# Native device library is DAW-only, never part of isolated plugin builds.
include(cmake/PortAudio.cmake)
add_subdirectory(libs)
add_subdirectory(plugins)
add_subdirectory(modules)
add_subdirectory(host)
add_subdirectory(mcp)
add_subdirectory(daw)
# The build's copy of the agent skill, where host::skillDir() looks in a build tree.
add_custom_target(skill-tree ALL
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/skill
  COMMAND ${CMAKE_COMMAND} -Ddest=${CMAKE_BINARY_DIR}/skill -P ${PROJECT_SOURCE_DIR}/cmake/StageSkill.cmake
  COMMENT "Copying the agent skill into the build tree"
  VERBATIM)
# The interface fonts likewise, for host::fontsDir().
add_custom_target(font-tree ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${PROJECT_SOURCE_DIR}/assets/fonts ${CMAKE_BINARY_DIR}/fonts
  COMMENT "Copying the interface fonts into the build tree"
  VERBATIM)
add_subdirectory(tests)
if(SUPPLE_BUILD_TESTS)
  # The stock plugins' factory samples' encoder (tools/factory-samples/render.py), run by hand.
  add_subdirectory(tools/factory-samples)
endif()
if(SUPPLE_BUILD_FUZZERS)
  add_subdirectory(tests/fuzz)
endif()
if(WIN32)
  supple_windows_utf8_manifests("${PROJECT_SOURCE_DIR}")
endif()

# MIT code must not link GPL code; checked over the finished link graph.
include(cmake/LicenseIsolation.cmake)
supple_check_license_isolation()

# License gate: fails the build when a dependency is not declared. Python is
# required (building.md lists it on every platform), so the gate is never skipped.
add_custom_target(license-check ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/license-check/check.py --root ${CMAKE_SOURCE_DIR}
  COMMENT "Checking third-party licenses"
  VERBATIM)
if(TARGET package-runtime)
  add_dependencies(package-runtime license-check)
endif()
if(SUPPLE_BUILD_TESTS)
  add_test(NAME license-check
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/license-check/check.py --root ${CMAKE_SOURCE_DIR})
  add_test(NAME license-check.tests
           COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_SOURCE_DIR}/tools/license-check)
  # Two types of one name are one to the linker, which no compiler or sanitizer reports.
  add_test(NAME one-definition
           COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/ci/one_definition.py ${CMAKE_SOURCE_DIR})
  if(EXISTS "${CMAKE_SOURCE_DIR}/.git")  # it checks the files Git knows
    add_test(NAME docs-check COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/docs-check/check.py)
  endif()
  add_test(NAME docs-check.tests
           COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_SOURCE_DIR}/tools/docs-check)
  if(SUPPLE_PLATFORM_LINUX)  # it uses process groups and shebang fakes
    add_test(NAME tools.reaper-check.tests
             COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_SOURCE_DIR}/tools/reaper-check)
  endif()
endif()
