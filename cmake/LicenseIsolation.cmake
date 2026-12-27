# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
#
# plugins/, modules/ and the libraries below are MIT and must not link anything else of
# ours, nor a DAW-only dependency (ADR-0003, ADR-0062). At the end of configuration this
# walks the link graph of every library built there and fails when it reaches a target
# that is not on this side of the boundary. tools/license-check/check.py reads the same
# list and checks the includes.
set(SUPPLE_MIT_LIBRARIES core-base core-json core-schema core-params core-dsp
                         core-analysis harmony)

# Every target created in `directory` and below.
function(supple_directory_targets directory result)
  get_property(found DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(child IN LISTS children)
    supple_directory_targets("${child}" below)
    list(APPEND found ${below})
  endforeach()
  set(${result} "${found}" PARENT_SCOPE)
endfunction()

# The third_party/ directories the manifest restricts to the DAW.
function(supple_daw_only_directories result)
  file(READ "${PROJECT_SOURCE_DIR}/third_party/manifest.json" manifest)
  string(JSON count LENGTH "${manifest}" dependencies)
  set(found "")
  if(count GREATER 0)
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
      string(JSON scope ERROR_VARIABLE missing GET "${manifest}" dependencies ${index} scope)
      string(JSON directory ERROR_VARIABLE missing_directory GET "${manifest}" dependencies ${index} dir)
      if(scope STREQUAL "daw-only" AND NOT missing_directory)
        list(APPEND found "${directory}")
      endif()
    endforeach()
  endif()
  set(${result} "${found}" PARENT_SCOPE)
endfunction()

# TRUE when `target` may be linked by MIT code.
function(supple_is_permissive target daw_only result)
  set(${result} FALSE PARENT_SCOPE)
  get_target_property(imported "${target}" IMPORTED)
  if(imported OR target STREQUAL "product-info")  # system libraries; the generated identity header
    set(${result} TRUE PARENT_SCOPE)
    return()
  endif()
  get_target_property(directory "${target}" SOURCE_DIR)
  # The build's patched copy of a dependency (framework/cmake/PatchedSource.cmake) is what
  # third_party/<name> is.
  string(REPLACE "${PROJECT_BINARY_DIR}/_deps/" "" copied "${directory}")
  if(NOT copied STREQUAL directory AND copied MATCHES "^([^/]+)-patched(/.*)?$")
    if(CMAKE_MATCH_1 IN_LIST daw_only)
      return()
    endif()
    set(directory "${PROJECT_SOURCE_DIR}/third_party/${CMAKE_MATCH_1}${CMAKE_MATCH_2}")
  endif()
  set(roots plugins modules third_party)
  foreach(library IN LISTS SUPPLE_MIT_LIBRARIES)
    list(APPEND roots "libs/${library}")
  endforeach()
  foreach(root IN LISTS roots)
    string(FIND "${directory}/" "${PROJECT_SOURCE_DIR}/${root}/" at)
    if(at EQUAL 0)
      foreach(property SOURCES INTERFACE_INCLUDE_DIRECTORIES)
        get_target_property(paths "${target}" ${property})
        foreach(restricted IN LISTS daw_only)
          string(FIND "${paths}" "third_party/${restricted}/" named)
          if(NOT named EQUAL -1)
            return()
          endif()
        endforeach()
      endforeach()
      set(${result} TRUE PARENT_SCOPE)
      return()
    endif()
  endforeach()
endfunction()

# The first target `start` reaches through its link libraries that MIT code may not link.
function(supple_reaches_restricted start daw_only result)
  set(${result} "" PARENT_SCOPE)
  set(todo "${start}")
  set(seen "")
  while(todo)
    list(POP_FRONT todo item)
    if(NOT TARGET "${item}")
      continue()
    endif()
    get_target_property(real "${item}" ALIASED_TARGET)
    if(real)
      set(item "${real}")
    endif()
    if(item IN_LIST seen)
      continue()
    endif()
    list(APPEND seen "${item}")
    supple_is_permissive("${item}" "${daw_only}" permissive)
    if(NOT permissive)
      set(${result} "${item}" PARENT_SCOPE)
      return()
    endif()
    foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(libraries "${item}" ${property})
      if(libraries)
        foreach(library IN LISTS libraries)
          # Generator expressions are not evaluated; any name inside one that is a target
          # is followed, which can only over-report.
          string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*" names "${library}")
          list(APPEND todo ${names})
        endforeach()
      endif()
    endforeach()
  endwhile()
endfunction()

function(supple_check_license_isolation)
  supple_daw_only_directories(daw_only)
  supple_directory_targets("${PROJECT_SOURCE_DIR}" all_targets)
  foreach(target IN LISTS all_targets)
    # A program is not checked: the test tools in plugins/common link the GPL plug-in host
    # and are GPL combined works, which their MIT sources allow.
    get_target_property(type "${target}" TYPE)
    if(type STREQUAL "UTILITY" OR type STREQUAL "EXECUTABLE")
      continue()
    endif()
    get_target_property(directory "${target}" SOURCE_DIR)
    file(RELATIVE_PATH directory "${PROJECT_SOURCE_DIR}" "${directory}")
    if(NOT directory MATCHES "^(plugins|modules|libs)(/|$)")
      continue()
    endif()
    if(directory MATCHES "^libs/([^/]+)" AND NOT CMAKE_MATCH_1 IN_LIST SUPPLE_MIT_LIBRARIES)
      continue()
    endif()
    supple_reaches_restricted("${target}" "${daw_only}" reached)
    if(reached)
      message(FATAL_ERROR
        "license isolation: '${target}' (${directory}) links '${reached}', directly or through "
        "another target. Plug-ins, modules and the MIT libraries may link only each other and "
        "dependencies that third_party/manifest.json does not restrict to the DAW (AGENTS.md rule 1).")
    endif()
  endforeach()
endfunction()
