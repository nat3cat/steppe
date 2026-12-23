# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
add_subdirectory(common)
add_subdirectory(suite)

if(SUPPLE_BUILD_TESTS)
  foreach(test marram nonfinite)
    set(target stock-${test}.tests)
    add_executable(${target} common/tests/${test}.cpp)
    target_link_libraries(${target} PRIVATE supple::script-runtime supple::doctest-main)
    target_compile_features(${target} PRIVATE cxx_std_20)
    supple_compile_options(${target} PRIVATE -ffp-contract=off -fwrapv ${_supple_sanitize_flags})
    target_link_options(${target} PRIVATE ${_supple_sanitize_flags})
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS rt)
  endforeach()
  add_subdirectory(legacy/drumlin/fit)
endif()

if(SUPPLE_BUILD_PLUGINS)
  option(SUPPLE_PLUGIN_VST3 "Also build VST3 versions of the stock plugins" OFF)
  set(VST3_SDK_ROOT "" CACHE PATH "Complete VST3 SDK for opt-in stock-plugin builds")
  # Nested source exports include their own native editor probes.
  set(on_screen "^(x11-embedding|x11-embedding-overlapped|win32-embedding|win32-embedding-no-host-timer)$")
  # clap-validator's runner (tools/validator/run.sh) is a bash script; on
  # Windows, Git's bash runs it.
  find_program(SUPPLE_BASH bash HINTS "$ENV{ProgramFiles}/Git/bin")

  add_subdirectory(stock)
  if(SUPPLE_BUILD_TESTS)
    set(player_clap "${CMAKE_BINARY_DIR}/plugins/clap/Script Player.clap")
    # Every example script as the player's library, through the reset check
    # (and so, in the rtsan preset, under RealtimeSanitizer).
    set(example_library "${CMAKE_CURRENT_BINARY_DIR}/script-examples")
    file(REMOVE_RECURSE "${example_library}")
    # (Not the sampler, which is silent without a sample: processor-tests
    # plays it a file.)
    file(GLOB example_scripts CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/suite/examples/*.cpp")
    list(FILTER example_scripts EXCLUDE REGEX "/sampler\\.cpp$")
    foreach(script IN LISTS example_scripts)
      get_filename_component(name "${script}" NAME_WE)
      configure_file("${script}" "${example_library}/${name}/${name}.cpp" COPYONLY)
    endforeach()
    add_test(NAME plugin.player.examples.reset COMMAND clap-reset-check "${player_clap}")
    set_tests_properties(plugin.player.examples.reset PROPERTIES LABELS "rt;plugin-reset" TIMEOUT 300
      ENVIRONMENT "SUPPLE_SCRIPT_LIBRARY=${example_library}")
    # Reserve the jobs used by the nested standalone builds. Other tests
    # can run alongside them, except for probes sharing the same display.
    if(APPLE)
      set(export_jobs 2)
    else()
      set(export_jobs 3)
    endif()
    add_test(NAME plugin.export.source
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/suite/tests/source_export.py
              --sandbox $<TARGET_FILE:${PRODUCT_SLUG}-sandbox> --player "${player_clap}"
              --conformance $<TARGET_FILE:semantic-conformance>
              --kit "${CMAKE_BINARY_DIR}/plugins/script-export" --work "${CMAKE_BINARY_DIR}/plugins/export-test"
              --cmake "${CMAKE_COMMAND}" --ctest "${CMAKE_CTEST_COMMAND}" --jobs ${export_jobs}
              --cc "${CMAKE_C_COMPILER}" --cxx "${CMAKE_CXX_COMPILER}" --config "${CMAKE_BUILD_TYPE}"
              "--on_screen=${on_screen}" "--toolchain=${CMAKE_TOOLCHAIN_FILE}"
              "--deployment=${CMAKE_OSX_DEPLOYMENT_TARGET}" "--architectures=${CMAKE_OSX_ARCHITECTURES}")
    set_tests_properties(plugin.export.source PROPERTIES LABELS "slow;asan-skip" TIMEOUT 3600
      PROCESSORS ${export_jobs} COST 1000 RESOURCE_LOCK plugin-editor-screen)
  endif()

  # A plugin taken out of the suite leaves its staged files behind, and the
  # app loads every plugin in plugins/clap: keep only what this build makes.
  function(clean_plugin_stage stage products)
    get_property(staged_plugins GLOBAL PROPERTY "${products}")
    file(GLOB staged_files LIST_DIRECTORIES true "${CMAKE_BINARY_DIR}/plugins/${stage}/*")
    foreach(path IN LISTS staged_files)
      get_filename_component(file "${path}" NAME)
      if(file MATCHES "^(.+)(\\.clap|\\.vst3|\\.component|-LICENSE\\.txt|-NOTICES\\.txt)$"
         AND NOT CMAKE_MATCH_1 IN_LIST staged_plugins)
        message(STATUS "Removing ${file} from plugins/${stage}: no plugin here builds it any more")
        file(REMOVE_RECURSE "${path}")
      endif()
    endforeach()
  endfunction()
  clean_plugin_stage(clap SUPPLE_STAGED_PLUGINS)
  clean_plugin_stage(sessions SUPPLE_SESSION_READERS)
endif()
