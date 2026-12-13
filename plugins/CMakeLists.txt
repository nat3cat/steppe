# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
add_subdirectory(common)
add_subdirectory(suite)

if(SUPPLE_BUILD_TESTS)
  add_executable(stock-marram.tests common/tests/marram.cpp)
  target_link_libraries(stock-marram.tests PRIVATE supple::script-runtime supple::doctest-main)
  target_compile_features(stock-marram.tests PRIVATE cxx_std_20)
  supple_compile_options(stock-marram.tests PRIVATE -ffp-contract=off -fwrapv ${_supple_sanitize_flags})
  target_link_options(stock-marram.tests PRIVATE ${_supple_sanitize_flags})
  add_test(NAME stock-marram.tests COMMAND stock-marram.tests)
  set_tests_properties(stock-marram.tests PROPERTIES LABELS rt)
  add_executable(stock-nonfinite.tests common/tests/nonfinite.cpp)
  target_link_libraries(stock-nonfinite.tests PRIVATE supple::script-runtime supple::doctest-main)
  target_compile_features(stock-nonfinite.tests PRIVATE cxx_std_20)
  supple_compile_options(stock-nonfinite.tests PRIVATE -ffp-contract=off -fwrapv ${_supple_sanitize_flags})
  target_link_options(stock-nonfinite.tests PRIVATE ${_supple_sanitize_flags})
  add_test(NAME stock-nonfinite.tests COMMAND stock-nonfinite.tests)
  set_tests_properties(stock-nonfinite.tests PROPERTIES LABELS rt)
  add_subdirectory(drumlin/fit)
endif()

if(SUPPLE_BUILD_PLUGINS)
  include(ExternalProject)
  if(POLICY CMP0225)
    cmake_policy(SET CMP0225 NEW)
  endif()
  option(SUPPLE_PLUGIN_VST3 "Also build VST3 versions of the stock plugins" OFF)
  set(VST3_SDK_ROOT "" CACHE PATH "Complete VST3 SDK for opt-in stock-plugin builds")
  # The template's X11 and Win32 editor probes open a real editor window on the screen (see
  # supple_add_template_product): one copy of their names, for the products' own suites and for
  # the exported projects' nested run (plugin.export.source).
  set(on_screen "^(x11-embedding|x11-embedding-overlapped|win32-embedding|win32-embedding-no-host-timer)$")
  # supple_add_template_product(<name> <product> <artifact>): a product of
  # the plugin template at framework 1.16.1 or later, built from the template's
  # tree (plugins/template) with plugins/<product> as its product folder, as
  # an isolated ExternalProject. Its dependencies are this repository's
  # third_party copies, at the template's pins; it makes the CLAP alone
  # unless SUPPLE_PLUGIN_VST3 (with a complete VST3_SDK_ROOT). The CLAP, its
  # license and notices are staged in plugins/clap beside the stock plugins.
  # Its own ctest suite becomes plugin.<name>.ctest.
  function(supple_add_template_product name product artifact)
    set(plugin_renderer_args)
    if(APPLE)
      list(APPEND plugin_renderer_args
           -DFETCHCONTENT_SOURCE_DIR_NANOVG_METAL=${CMAKE_SOURCE_DIR}/third_party/nanovg_metal)
    endif()
    set_property(GLOBAL APPEND PROPERTY SUPPLE_STAGED_PLUGINS "${artifact}")
    set(plugin_build "${CMAKE_BINARY_DIR}/plugins/${name}")
    set(plugin_output_args)
    if(WIN32)
      string(TOUPPER "${CMAKE_BUILD_TYPE}" plugin_config)
      list(APPEND plugin_output_args "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY_${plugin_config}=${plugin_build}/plugins")
    endif()
    # A debug-information format chosen for the outer build (native CI embeds it,
    # /Z7, so ccache can cache the objects) reaches the isolated build too; with
    # none chosen the isolated project keeps its own default.
    set(plugin_debug_format_args)
    if(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT)
      list(APPEND plugin_debug_format_args
           "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=${CMAKE_MSVC_DEBUG_INFORMATION_FORMAT}")
    endif()
    # As for the stock plugins: instrumented for tsan and rtsan, whose hosts
    # are, and not for asan.
    if(SUPPLE_SANITIZE STREQUAL "realtime" OR SUPPLE_SANITIZE STREQUAL "thread")
      set(plugin_sanitize ${SUPPLE_SANITIZE})
    else()
      set(plugin_sanitize "")
    endif()
    set(plugin_build_targets)
    if(SUPPLE_PACKAGE_ONLY)
      # Select existing template targets; leave its shared files unchanged.
      # In particular, macOS packages ship CLAP alone, not AUv2 wrappers.
      list(APPEND plugin_build_targets --target product-plugin_clap product-notices)
    endif()
    set(tp "${CMAKE_SOURCE_DIR}/third_party")
    ExternalProject_Add(plugin-${name}
      SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/template"
      BINARY_DIR "${plugin_build}"
      DOWNLOAD_COMMAND ""
      UPDATE_COMMAND ""
      BUILD_ALWAYS TRUE
      INSTALL_COMMAND ""
      CMAKE_GENERATOR Ninja
      CMAKE_ARGS
        -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
        -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}
        -DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS} ${SUPPLE_FRAME_POINTER_FLAGS}"
        "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS} ${SUPPLE_FRAME_POINTER_FLAGS}"
        "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
        "-DCMAKE_SHARED_LINKER_FLAGS=${CMAKE_SHARED_LINKER_FLAGS}"
        "-DCMAKE_MODULE_LINKER_FLAGS=${CMAKE_MODULE_LINKER_FLAGS}"
        ${plugin_output_args}
        ${plugin_debug_format_args}
        -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
        -DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}
        -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
        -DSUPPLE_PRODUCT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/${product}
        -DSUPPLE_BUILD_GUI=${SUPPLE_BUILD_GUI}
        ${plugin_renderer_args}
        -DSUPPLE_BUILD_TESTS=${SUPPLE_BUILD_TESTS}
        -DSUPPLE_BUILD_VST3=${SUPPLE_PLUGIN_VST3}
        -DVST3_SDK_ROOT=${VST3_SDK_ROOT}
        -DAUDIOUNIT_SDK_ROOT=${CMAKE_SOURCE_DIR}/third_party/AudioUnitSDK-1.1.0
        -DSUPPLE_SANITIZE=${plugin_sanitize}
        -DFETCHCONTENT_FULLY_DISCONNECTED=ON
        -DFETCHCONTENT_SOURCE_DIR_CLAP=${tp}/clap
        -DFETCHCONTENT_SOURCE_DIR_CLAP-WRAPPER=${tp}/clap-wrapper
        -DFETCHCONTENT_SOURCE_DIR_DR_LIBS=${tp}/dr_libs/include
        -DFETCHCONTENT_SOURCE_DIR_PUGL=${tp}/pugl
        -DFETCHCONTENT_SOURCE_DIR_NANOVG=${tp}/nanovg
        -DFETCHCONTENT_SOURCE_DIR_NANOSVG=${tp}/nanosvg
      BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 1 ${plugin_build_targets})
    set(staged "${CMAKE_BINARY_DIR}/plugins/clap")
    if(APPLE)
      set(_stage_notices "${plugin_build}/plugins/${artifact}.clap/Contents/Resources")
      set(_stage_clap ${CMAKE_COMMAND} -E copy_directory "${plugin_build}/plugins/${artifact}.clap" "${staged}/${artifact}.clap")
    else()
      set(_stage_notices "${plugin_build}/plugins")
      set(_stage_clap ${CMAKE_COMMAND} -E copy_if_different "${plugin_build}/plugins/${artifact}.clap" "${staged}/${artifact}.clap")
    endif()
    ExternalProject_Add_Step(plugin-${name} stage
      COMMAND ${CMAKE_COMMAND} -E make_directory "${staged}"
      COMMAND ${_stage_clap}
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_stage_notices}/$<IF:$<BOOL:${APPLE}>,LICENSE.txt,${artifact}-LICENSE.txt>" "${staged}/${artifact}-LICENSE.txt"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_stage_notices}/$<IF:$<BOOL:${APPLE}>,NOTICES.txt,${artifact}-NOTICES.txt>" "${staged}/${artifact}-NOTICES.txt"
      DEPENDEES build
      ALWAYS TRUE)
    if(SUPPLE_BUILD_TESTS)
      # The X11 and Win32 embedding probes open a real editor in a window at
      # a fixed spot on the screen and read its pixels back, and every
      # product's suite shares one screen (one Xvfb on Linux CI). A covered
      # window can read back the window over it: the X11 probe guards
      # against that itself (framework 1.33.5), but the Win32 probe's
      # fallback reads the screen. They run as plugin.<name>.embedding, one
      # product at a time, beside the rest of the suite. macOS's probe
      # captures its own window by number, so it stays in the suite.
      #
      # They also take over a window on whatever screen the suite runs on, so
      # on a developer's desktop they are skipped unless
      # SUPPLE_EDITOR_PROBE_TEST=1 (EditorProbes.cmake); native CI sets it.
      # With the switch on, a selection that finds no probe fails where the platform
      # has them (everywhere but macOS), so a renamed probe cannot pass silently.
      # SUPPLE_GUI_DISPLAY_TEST is not the switch: it also opens the daw/gui
      # and clap-host display tests, which CI leaves off (ADR-0040).
      add_test(NAME plugin.${name}.ctest
        COMMAND ${CMAKE_CTEST_COMMAND} --test-dir "${plugin_build}" --output-on-failure -E "${on_screen}")
      add_test(NAME plugin.${name}.embedding
        COMMAND ${CMAKE_COMMAND} -DCTEST=${CMAKE_CTEST_COMMAND} "-DTEST_DIR=${plugin_build}"
                "-DREGEX=${on_screen}" "-DEXPECT_PROBES=$<NOT:$<BOOL:${APPLE}>>"
                -P "${CMAKE_CURRENT_LIST_DIR}/EditorProbes.cmake")
      # tsan-skip: one at a time, on the software renderer the tsan preset
      # draws with, they take twelve minutes; the template's own tsan preset
      # leaves the editor out as well.
      set_tests_properties(plugin.${name}.embedding PROPERTIES RESOURCE_LOCK plugin-editor-screen
                           LABELS tsan-skip
                           SKIP_REGULAR_EXPRESSION "editor probes skipped")
    endif()
    set(${name}_clap "${staged}/${artifact}.clap" PARENT_SCOPE)
  endfunction()

  # clap-validator's runner (tools/validator/run.sh) is a bash script; on
  # Windows, Git's bash runs it.
  find_program(SUPPLE_BASH bash HINTS "$ENV{ProgramFiles}/Git/bin")

  # The player runs DSP scripts (ADR-0032): its plugins are the scripts in
  # SUPPLE_SCRIPT_LIBRARY's folders, so the checks every stock plugin has run
  # with the player's test scripts (Smoke; Tilt, which keeps state; Pluck,
  # an instrument).
  supple_add_template_product(player suite/player "Script Player")
  if(SUPPLE_BUILD_TESTS)
    set(player_scripts "${CMAKE_CURRENT_SOURCE_DIR}/suite/player/test")
    if(WIN32)
      set(player_env "SUPPLE_SCRIPT_LIBRARY=${player_scripts}/smoke\\;${player_scripts}/library")
    else()
      set(player_env "SUPPLE_SCRIPT_LIBRARY=${player_scripts}/smoke:${player_scripts}/library")
    endif()
    set(player_tests plugin.player.reset plugin.player.semantic.smoke plugin.player.semantic.tilt)
    add_test(NAME plugin.player.reset COMMAND clap-reset-check "${player_clap}")
    set_tests_properties(plugin.player.reset PROPERTIES LABELS "rt;plugin-reset" TIMEOUT 180)
    add_test(NAME plugin.player.semantic.smoke
      COMMAND semantic-conformance "${player_clap}" com.suppleaudio.script-player)
    add_test(NAME plugin.player.semantic.tilt COMMAND semantic-conformance "${player_clap}" com.example.tilt)
    add_test(NAME plugin.player.semantic.pluck COMMAND semantic-conformance "${player_clap}" com.example.pluck)
    list(APPEND player_tests plugin.player.semantic.pluck)
    if(UNIX AND NOT APPLE)
      add_test(NAME plugin.player.unload COMMAND clap-unload-probe "${player_clap}")
      set_tests_properties(plugin.player.unload PROPERTIES LABELS "rt;plugin-unload" TIMEOUT 30)
      list(APPEND player_tests plugin.player.unload)
    endif()
    if(NOT SUPPLE_SANITIZE AND SUPPLE_BASH)
      # The player has factory presets, on which 0.4.1's preset-discovery
      # tests deadlock (the template's validate.cmake skips them too).
      add_test(NAME plugin.player.validator
        COMMAND "${SUPPLE_BASH}" "${CMAKE_SOURCE_DIR}/tools/validator/run.sh"
                --exclude "^preset-discovery-(crawl|load)$" "${player_clap}")
      set_tests_properties(plugin.player.validator PROPERTIES LABELS slow SKIP_RETURN_CODE 77)
      list(APPEND player_tests plugin.player.validator)
    endif()
    set_tests_properties(${player_tests} PROPERTIES ENVIRONMENT "${player_env}")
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
    set_tests_properties(plugin.export.source PROPERTIES LABELS slow TIMEOUT 3600
      PROCESSORS ${export_jobs} COST 1000 RESOURCE_LOCK plugin-editor-screen)
  endif()

  add_subdirectory(stock)
  if(SUPPLE_BUILD_TESTS)
    # Pollard plays its pads with Coppice's engine, kept in both scripts.
    add_test(NAME plugin.pollard.engine-copy
      COMMAND ${CMAKE_COMMAND} -DCOPPICE=${CMAKE_CURRENT_SOURCE_DIR}/coppice/script/coppice.cpp
              -DPOLLARD=${CMAKE_CURRENT_SOURCE_DIR}/pollard/script/pollard.cpp
              -P ${CMAKE_CURRENT_SOURCE_DIR}/pollard/engine-copy.cmake)
  endif()

  # A plugin taken out of the suite leaves its staged files behind, and the
  # app loads every plugin in plugins/clap: keep only what this build makes.
  get_property(staged_plugins GLOBAL PROPERTY SUPPLE_STAGED_PLUGINS)
  file(GLOB staged_files LIST_DIRECTORIES true "${CMAKE_BINARY_DIR}/plugins/clap/*")
  foreach(path IN LISTS staged_files)
    get_filename_component(file "${path}" NAME)
    if(file MATCHES "^(.+)(\\.clap|\\.vst3|\\.component|-LICENSE\\.txt|-NOTICES\\.txt)$"
       AND NOT CMAKE_MATCH_1 IN_LIST staged_plugins)
      message(STATUS "Removing ${file} from plugins/clap: no plugin here builds it any more")
      file(REMOVE_RECURSE "${path}")
    endif()
  endforeach()
endif()
