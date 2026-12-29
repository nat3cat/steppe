# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# The app and its GUI (docs/specs/gui.md, ADR-0005): SDL3 windows (X11 driver; the
# offscreen driver for tests and benchmarks), OpenGL 3.3 core, NanoVG GL3.
find_package(SDL3 REQUIRED CONFIG)
# SDL explicitly marks its headers non-system; keep third-party implementation
# warnings out of the DAW's warning-as-error policy (notably clang-cl intrinsics).
set_property(TARGET SDL3::Headers PROPERTY SYSTEM TRUE)
find_package(OpenGL REQUIRED)

# NanoVG with its GL3 backend (vendored, Zlib; stb_image inside is PD/MIT).
add_library(gui-nanovg STATIC ${PROJECT_SOURCE_DIR}/third_party/nanovg/src/nanovg.c
                              platform/src/nanovg_gl3.c)
target_include_directories(gui-nanovg SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/nanovg/src)
target_link_libraries(gui-nanovg PUBLIC OpenGL::GL)
set_target_properties(gui-nanovg PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(WIN32)
  set(gui_process_source platform/src/process_windows.cpp)
  target_sources(gui-nanovg PRIVATE platform/src/gl_windows.c)
else()
  set(gui_process_source platform/src/process_posix.cpp)
endif()
target_include_directories(gui-nanovg PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/platform/include)
target_link_libraries(gui-nanovg PRIVATE SDL3::SDL3)

supple_add_library(gui-platform
  SOURCES platform/src/window.cpp platform/src/png.cpp ${gui_process_source}
  DEPS supple::core-base
  PRIVATE_DEPS SDL3::SDL3 gui-nanovg supple::rgba-png)
target_include_directories(gui-platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/platform/include)
target_link_libraries(gui-platform PRIVATE supple::product-info)
if(NOT APPLE AND EXISTS "${PROJECT_SOURCE_DIR}/assets/icon/png/app-256.png")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/assets/icon/png/app-256.png")
  file(READ "${PROJECT_SOURCE_DIR}/assets/icon/png/app-256.png" app_icon_bytes HEX)
  string(REGEX REPLACE "(..)" "0x\\1," app_icon_bytes "${app_icon_bytes}")
  configure_file(${PROJECT_SOURCE_DIR}/cmake/package/app_icon.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/app_icon.h @ONLY)
  target_include_directories(gui-platform PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
  target_compile_definitions(gui-platform PRIVATE SUPPLE_APP_ICON=1)
endif()
target_link_libraries(gui-platform PUBLIC gui-nanovg)

# Waveform peak pyramids: builder, disk cache, worker (no GL).
supple_add_library(gui-peaks SOURCES peaks/src/peaks.cpp DEPS supple::audio-file supple::core-base)
target_include_directories(gui-peaks PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/peaks/include)

# The retained toolkit: nodes, stack layout, input, damage, theme.
supple_add_library(gui-ui
  SOURCES
    ui/src/canvas.cpp
    ui/src/controls.cpp
    ui/src/design.cpp
    ui/src/dialog.cpp
    ui/src/forms.cpp
    ui/src/gl.cpp
    ui/src/icons.cpp
    ui/src/list.cpp
    ui/src/node.cpp
    ui/src/popup.cpp
    ui/src/root.cpp
    ui/src/scroll_view.cpp
    ui/src/text_area.cpp
    ui/src/text_field.cpp
    ui/src/text_history.cpp
    ui/src/theme.cpp
    ui/src/widgets.cpp
  DEPS supple::gui-platform supple::core-json
  PRIVATE_DEPS SDL3::SDL3 gui-nanovg supple::lua-source)
target_include_directories(gui-ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/ui/include)

# Actions and keymaps: no GL, testable without a window.
supple_add_library(gui-actions SOURCES actions/src/actions.cpp actions/src/keymap.cpp
  DEPS supple::command-bus supple::core-json supple::core-base
  PRIVATE_DEPS SDL3::SDL3)
target_include_directories(gui-actions PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/actions/include)

# The arrange view: ruler, lanes, track panel and clip launcher.
supple_add_library(gui-views SOURCES
  views/src/arrange.cpp
  views/src/arrange_launcher.cpp
  views/src/chord_field.cpp
  views/src/comp_view.cpp
  views/src/drag_automation.cpp
  views/src/drag_comp.cpp
  views/src/drag_items.cpp
  views/src/envelope_edit.cpp
  views/src/envelope_lane.cpp
  views/src/follow_words.cpp
  views/src/item_automation.cpp
  views/src/item_body.cpp
  views/src/item_crossfades.cpp
  views/src/item_edits.cpp
  views/src/item_gestures.cpp
  views/src/item_menus.cpp
  views/src/lanes.cpp
  views/src/launcher.cpp
  views/src/launcher_header.cpp
  views/src/launcher_menus.cpp
  views/src/lay_out_dialog.cpp
  views/src/modulation_words.cpp
  views/src/mouse_map.cpp
  views/src/object_name.cpp
  views/src/ruler.cpp
  views/src/ruler_menu.cpp
  views/src/scene_laying.cpp
  views/src/selection.cpp
  views/src/tcp.cpp
  views/src/track_layout.cpp
  views/src/track_panel_header.cpp
  views/src/warp_places.cpp
  DEPS supple::gui-ui supple::gui-peaks supple::model supple::timeline supple::core-params SDL3::SDL3)
target_include_directories(gui-views PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/views/include)

supple_add_library(gui-service-watcher SOURCES app/shell/service_watcher.cpp
  DEPS supple::core-base supple::clap)
target_include_directories(gui-service-watcher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)

supple_add_library(gui-persistence SOURCES app/shell/ui_persistence.cpp
  DEPS supple::core-base supple::core-json)
target_include_directories(gui-persistence PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)

# The music editor's draft, its rules, what each action sends and what the
# page says, without widgets.
supple_add_library(gui-music-draft SOURCES
  app/music/music_draft.cpp
  app/music/music_requests.cpp
  app/music/music_view.cpp
  DEPS supple::model supple::engine)
target_include_directories(gui-music-draft PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)

# The app's pieces (shell, generator, actions UI, chrome), shared with tests.
add_library(gui-app STATIC
  app/arrange/audio_edit.cpp
  app/arrange/clip_clipboard.cpp
  app/arrange/clip_context_edit.cpp
  app/arrange/empty_arrangement.cpp
  app/arrange/import_question.cpp
  app/arrange/launch_capture.cpp
  app/arrange/launch_views.cpp
  app/arrange/selection_edit.cpp
  app/arrange/take_follow.cpp
  app/arrange/typed_values.cpp
  app/help/crash_banner.cpp
  app/help/crash_report_text.cpp
  app/help/crash_viewer.cpp
  app/help/help_actions.cpp
  app/help/help_support.cpp
  app/midi/midi_editor.cpp
  app/midi/midi_editor_bar_strip.cpp
  app/midi/midi_editor_cc_lane.cpp
  app/midi/midi_editor_context.cpp
  app/midi/midi_editor_env_edit.cpp
  app/midi/midi_editor_env_lane.cpp
  app/midi/midi_editor_hear.cpp
  app/midi/midi_editor_keys.cpp
  app/midi/midi_editor_menus.cpp
  app/midi/midi_editor_notation.cpp
  app/midi/midi_editor_notes.cpp
  app/midi/midi_editor_panel.cpp
  app/midi/midi_editor_playhead.cpp
  app/midi/midi_editor_pressure.cpp
  app/midi/midi_editor_roll.cpp
  app/midi/midi_editor_turn_lane.cpp
  app/midi/midi_editor_velocity_lane.cpp
  app/midi/midi_editor_wave.cpp
  app/midi/midi_editor_words.cpp
  app/midi/midi_event_list.cpp
  app/midi/midi_roll.cpp
  app/mixer/hardware_audio_matrix.cpp
  app/mixer/live_automation.cpp
  app/mixer/mixer.cpp
  app/mixer/mixer_drag.cpp
  app/mixer/mixer_strips.cpp
  app/mixer/mixer_widgets.cpp
  app/mixer/pan_menu.cpp
  app/mixer/routing_grid.cpp
  app/mixer/routing_matrix.cpp
  app/mixer/routing_model.cpp
  app/mixer/routing_ports.cpp
  app/mixer/strip_learn.cpp
  app/mixer/strip_menus.cpp
  app/mixer/track_menu.cpp
  app/music/music_controls.cpp
  app/music/music_editor.cpp
  app/music/music_editor_inspect.cpp
  app/music/music_editor_instrument.cpp
  app/music/music_editor_lanes.cpp
  app/music/music_editor_menus.cpp
  app/music/music_editor_page.cpp
  app/music/music_editor_results.cpp
  app/music/music_editor_sources.cpp
  app/music/music_editor_words.cpp
  app/music/music_harmonics.cpp
  app/music/music_inside.cpp
  app/music/music_inspector.cpp
  app/music/music_keyboard.cpp
  app/music/music_lanes.cpp
  app/music/music_library_window.cpp
  app/music/music_phrase.cpp
  app/music/music_report.cpp
  app/music/music_scores.cpp
  app/music/music_sheet.cpp
  app/music/music_signals.cpp
  app/music/music_transfer.cpp
  app/music/music_voice_files.cpp
  app/music/music_wires.cpp
  app/music/music_words.cpp
  app/panels/actions_list.cpp
  app/panels/browser_drag.cpp
  app/panels/browser_page.cpp
  app/panels/floating_panel.cpp
  app/panels/history_panel.cpp
  app/panels/inspector.cpp
  app/panels/inspector_clip.cpp
  app/panels/inspector_items.cpp
  app/panels/inspector_page.cpp
  app/panels/inspector_tracks.cpp
  app/panels/side_browser.cpp
  app/panels/side_panel.cpp
  app/panels/status_line.cpp
  app/plugins/fx_attention.cpp
  app/plugins/fx_chain.cpp
  app/plugins/fx_chain_rows.cpp
  app/plugins/fx_menus.cpp
  app/plugins/fx_params.cpp
  app/plugins/fx_preset_menus.cpp
  app/plugins/fx_window.cpp
  app/plugins/learn_dialog.cpp
  app/plugins/param_menu.cpp
  app/plugins/plugin_browser.cpp
  app/plugins/plugin_ports.cpp
  app/plugins/plugin_scales.cpp
  app/plugins/plugin_windows.cpp
  app/rack/mod_source.cpp
  app/rack/modulation_status.cpp
  app/rack/rack_browser.cpp
  app/rack/rack_capture.cpp
  app/rack/rack_controls.cpp
  app/rack/rack_device.cpp
  app/rack/rack_face.cpp
  app/rack/rack_labels.cpp
  app/rack/rack_menus.cpp
  app/rack/rack_pick_list.cpp
  app/rack/rack_plugin_params.cpp
  app/rack/rack_scene.cpp
  app/rack/rack_search.cpp
  app/rack/rack_source.cpp
  app/rack/rack_space.cpp
  app/rack/rack_space_paint.cpp
  app/rack/rack_tabs.cpp
  app/rack/rack_window.cpp
  app/render/render_dialog.cpp
  app/render/render_matrix.cpp
  app/render/render_nodes.cpp
  app/render/render_page.cpp
  app/render/render_performance.cpp
  app/render/render_replies.cpp
  app/render/render_settings.cpp
  app/render/render_version.cpp
  app/render/render_words.cpp
  app/settings/action_controls.cpp
  app/settings/appearance.cpp
  app/settings/audio_device.cpp
  app/settings/audio_settings.cpp
  app/settings/audio_words.cpp
  app/settings/control_map.cpp
  app/settings/mouse_dialog.cpp
  app/settings/preferences.cpp
  app/settings/preferences_dialog.cpp
  app/shell/app_actions.cpp
  app/shell/application.cpp
  app/shell/application_actions.cpp
  app/shell/application_state.cpp
  app/shell/base_actions.cpp
  app/shell/bench.cpp
  app/shell/chrome.cpp
  app/shell/collect_media.cpp
  app/shell/command_job.cpp
  app/shell/edit_runner.cpp
  app/shell/file_actions.cpp
  app/shell/frame_loop.cpp
  app/shell/generate.cpp
  app/shell/locate_media.cpp
  app/shell/native_dialogs.cpp
  app/shell/noted_ids.cpp
  app/shell/options.cpp
  app/shell/question.cpp
  app/shell/recovery.cpp
  app/shell/safe_load.cpp
  app/shell/screensets.cpp
  app/shell/shell.cpp
  app/shell/templates.cpp
  app/shell/ui_commands.cpp
  app/shell/unsaved_work.cpp
  app/shell/warning_words.cpp
  app/transport/sync_dialog.cpp
  app/transport/timecode_dialog.cpp
  app/transport/transport_bar.cpp
  app/transport/transport_deck.cpp
  app/shell/workspace.cpp)
target_include_directories(gui-app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)
target_link_libraries(gui-app PUBLIC supple::gui-music-draft supple::gui-persistence supple::gui-service-watcher supple::gui-actions supple::gui-views supple::gui-ui supple::gui-platform
                      supple::engine supple::diagnostics supple::control-protocol supple::core-params supple::product-info SDL3::SDL3 PRIVATE supple::lua-source)
supple_target_defaults(gui-app)
supple_precompile(gui-app supple/engine/app.h supple/ui/root.h)

add_executable(${PRODUCT_SLUG} app/shell/main.cpp)
if(WIN32)
  set_target_properties(${PRODUCT_SLUG} PROPERTIES WIN32_EXECUTABLE TRUE)
  if(EXISTS "${PROJECT_SOURCE_DIR}/assets/icon/app.ico")
    configure_file(${PROJECT_SOURCE_DIR}/cmake/package/app.rc.in ${CMAKE_CURRENT_BINARY_DIR}/app.rc @ONLY)
    target_sources(${PRODUCT_SLUG} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
  endif()
elseif(APPLE)
  if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    message(FATAL_ERROR "The application bundle supports Apple Silicon (arm64) only")
  endif()
  configure_file(${PROJECT_SOURCE_DIR}/cmake/package/Info.plist.in
    ${CMAKE_CURRENT_BINARY_DIR}/Info.plist @ONLY)
  set_target_properties(${PRODUCT_SLUG} PROPERTIES MACOSX_BUNDLE TRUE
    OUTPUT_NAME "${PRODUCT_SLUG}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
  # Keep the longstanding build-tree command usable. CTest target references
  # resolve directly to the bundle executable via TARGET_FILE.
  add_custom_command(TARGET ${PRODUCT_SLUG} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_CURRENT_BINARY_DIR}/${PRODUCT_SLUG}"
    COMMAND ${CMAKE_COMMAND} -E create_symlink
      "$<TARGET_FILE:${PRODUCT_SLUG}>" "${CMAKE_CURRENT_BINARY_DIR}/${PRODUCT_SLUG}")
endif()
target_link_libraries(${PRODUCT_SLUG} PRIVATE gui-app)
add_dependencies(${PRODUCT_SLUG} ${PRODUCT_SLUG}-bridge font-tree)
supple_target_defaults(${PRODUCT_SLUG})

if(SUPPLE_BUILD_TESTS)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  include_directories(${PROJECT_SOURCE_DIR}/daw)
  if(WIN32)
    link_libraries(ws2_32)
  endif()
  supple_add_tests(gui-platform SOURCES tests/test_platform.cpp DEPS SDL3::SDL3 LABELS gui)
  target_compile_definitions(gui-platform.tests PRIVATE
    SUPPLE_GUI_FONTS_DIR="${PROJECT_SOURCE_DIR}/assets/fonts"
    SUPPLE_GUI_SMOKE_PNG="${CMAKE_CURRENT_BINARY_DIR}/platform-smoke.png")
  # Mesa's allocations outlive the process by design; leak checks would only
  # report the GL driver.
  set_tests_properties(gui-platform.tests PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  supple_add_tests(gui-persistence SOURCES tests/test_persistence.cpp LABELS gui)
  if(SUPPLE_PLATFORM_LINUX)
    # Compile the same writer handoffs with Apple's stop-token compatibility
    # types, so unsupported standard-library overloads fail locally too.
    supple_add_library(gui-persistence-fallback SOURCES app/shell/ui_persistence.cpp
      DEPS supple::core-base supple::core-json)
    target_include_directories(gui-persistence-fallback PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)
    target_compile_definitions(gui-persistence-fallback PUBLIC SUPPLE_TEST_FALLBACK_STOP=1)
    supple_add_tests(gui-persistence-fallback SOURCES tests/test_persistence.cpp LABELS gui)
  endif()
  supple_add_tests(gui-service-watcher SOURCES tests/test_service_watcher.cpp LABELS gui)
  supple_add_tests(gui-peaks SOURCES tests/test_peaks.cpp LABELS gui)
  supple_add_tests(gui-music-draft SOURCES tests/test_music_draft.cpp tests/test_music_requests.cpp tests/test_music_view.cpp LABELS gui)
  supple_add_tests(gui-views
    SOURCES
      tests/test_automation_lanes.cpp
      tests/test_item_drawing.cpp
      tests/test_selection.cpp
      tests/test_track_panel.cpp
      tests/test_views.cpp
    DEPS gui-app LABELS gui)
  target_compile_definitions(gui-views.tests PRIVATE
    SUPPLE_GUI_FONTS_DIR="${PROJECT_SOURCE_DIR}/assets/fonts"
    SUPPLE_GUI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  set_tests_properties(gui-views.tests PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # test_music_jobs: the music editor's job runner, without a window or engine.
  supple_add_tests(gui-actions SOURCES tests/test_actions.cpp tests/test_tap_tempo.cpp tests/test_music_jobs.cpp DEPS supple::engine SDL3::SDL3 LABELS gui)
  # The app driven by keys and clicks, asserting on the session.
  # One CTest entry per file: the whole suite takes most of the timeout on
  # the slower CI runners.
  set(gui_app_sources
    tests/test_app.cpp
    tests/test_app_help.cpp
    tests/test_application.cpp
    tests/test_application_ids.cpp
    tests/test_audio_device.cpp
    tests/test_browser.cpp
    tests/test_clip_laying.cpp
    tests/test_collect_media.cpp
    tests/test_crash_viewer.cpp
    tests/test_docks.cpp
    tests/test_event_list.cpp
    tests/test_file_actions.cpp
    tests/test_fx_window.cpp
    tests/test_gestures.cpp
    tests/test_help.cpp
    tests/test_import.cpp
    tests/test_item_menus.cpp
    tests/test_lane_gestures.cpp
    tests/test_launch_capture.cpp
    tests/test_launcher.cpp
    tests/test_locate_media.cpp
    tests/test_midi_clips.cpp
    tests/test_midi_editor.cpp
    tests/test_midi_follow.cpp
    tests/test_midi_learn.cpp
    tests/test_midi_play.cpp
    tests/test_mixer.cpp
    tests/test_mixer_drags.cpp
    tests/test_mixer_menus.cpp
    tests/test_modulation_words.cpp
    tests/test_music_drawing.cpp
    tests/test_music_editor.cpp
    tests/test_music_files.cpp
    tests/test_music_inside.cpp
    tests/test_music_instruments.cpp
    tests/test_music_keys.cpp
    tests/test_music_parts.cpp
    tests/test_music_racks.cpp
    tests/test_music_scores.cpp
    tests/test_music_stages.cpp
    tests/test_music_transfer.cpp
    tests/test_music_words.cpp
    tests/test_native_dialogs.cpp
    tests/test_opened.cpp
    tests/test_plugin_windows.cpp
    tests/test_preferences.cpp
    tests/test_rack_browser.cpp
    tests/test_rack_capture.cpp
    tests/test_racks.cpp
    tests/test_refusals.cpp
    tests/test_render_dialog.cpp
    tests/test_render_settings.cpp
    tests/test_render_versions.cpp
    tests/test_routing.cpp
    tests/test_ruler.cpp
    tests/test_safe_load.cpp
    tests/test_shell.cpp
    tests/test_side_panel.cpp
    tests/test_sync.cpp
    tests/test_takes.cpp
    tests/test_tcp_sends.cpp
    tests/test_transport_bar.cpp
    tests/test_ui_commands.cpp
    tests/test_workspace.cpp)
  supple_add_tests(gui-app SOURCES ${gui_app_sources} DEPS supple::script-compiler LABELS gui SPLIT)
  supple_precompile(gui-app.tests doctest/doctest.h supple/engine/app.h supple/ui/root.h)
  target_compile_definitions(gui-app.tests PRIVATE SUPPLE_GUI_FONTS_DIR="${PROJECT_SOURCE_DIR}/assets/fonts"
                             SUPPLE_CLAP_DIR="${CMAKE_BINARY_DIR}/plugins/clap"
                             SUPPLE_SESSION_CLAP_DIR="${CMAKE_BINARY_DIR}/plugins/sessions"
                             FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>"
                             FIXTURE_PRESETS_PATH="$<TARGET_FILE:clap-host-preset-fixture>"
                             SUPPLE_GUI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
                             SUPPLE_SKILL_DIR="${PROJECT_SOURCE_DIR}/skill")
  # These cases load stock modules and discover the build-tree agent skill.
  # Building the test target alone must stage its runtime prerequisites.
  add_dependencies(gui-app.tests clap-host-fixtures clap-host-preset-fixture skill-tree ${PRODUCT_SLUG}-mcp)
  if(SUPPLE_BUILD_PLUGINS)
    # Public instruments and effects for browser and editor tests, and the
    # archived readers used to exercise saved chains and their editors.
    add_dependencies(gui-app.tests plugin-zephyr plugin-linden plugin-firefly plugin-strata
                     plugin-scree plugin-cirrus plugin-ibis plugin-aurora plugin-rill plugin-flint
                     plugin-meridian plugin-kestrel plugin-cornice plugin-rime plugin-moraine)
    add_dependencies(gui-app.tests plugin-player plugin-bracken plugin-hickory plugin-yarrow plugin-ghyll plugin-sundew
                     plugin-gorse plugin-treeline plugin-sorrel plugin-teasel plugin-larch)
    target_compile_definitions(gui-app.tests PRIVATE SUPPLE_GUI_TEST_STOCK_PLUGINS=1)
  endif()
  target_compile_definitions(gui-app.tests PRIVATE SUPPLE_BRIDGE_PATH="$<TARGET_FILE:${PRODUCT_SLUG}-bridge>")
  add_dependencies(gui-app.tests ${PRODUCT_SLUG}-bridge)
  foreach(src ${gui_app_sources})
    get_filename_component(stem ${src} NAME_WE)
    set_tests_properties(gui-app.tests.${stem} PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  endforeach()
  # Run the long offscreen files early, while other CTest workers have work.
  # The macOS runners take three times as long for them as a desktop.
  set_tests_properties(gui-app.tests.test_app gui-app.tests.test_browser
                       gui-app.tests.test_clip_laying gui-app.tests.test_file_actions
                       gui-app.tests.test_fx_window gui-app.tests.test_gestures
                       gui-app.tests.test_lane_gestures gui-app.tests.test_launch_capture
                       gui-app.tests.test_launcher gui-app.tests.test_midi_editor
                       gui-app.tests.test_rack_browser
                       gui-app.tests.test_rack_capture gui-app.tests.test_racks
                       gui-app.tests.test_render_dialog gui-app.tests.test_safe_load
                       gui-app.tests.test_shell gui-app.tests.test_takes
                       PROPERTIES TIMEOUT 1200 COST 55)
  supple_add_tests(gui-ui
    SOURCES tests/test_controls.cpp tests/test_text_editing.cpp tests/test_ui.cpp
    DEPS SDL3::SDL3 LABELS gui)
  target_compile_definitions(gui-ui.tests PRIVATE
    SUPPLE_GUI_FONTS_DIR="${PROJECT_SOURCE_DIR}/assets/fonts"
    SUPPLE_GUI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  set_tests_properties(gui-ui.tests PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # The app end to end, offscreen: renders, writes a snapshot, reports timings.
  add_test(NAME gui.app-offscreen
           COMMAND ${PRODUCT_SLUG} --offscreen --no-socket --frames 3 --bench
                   --snapshot ${CMAKE_CURRENT_BINARY_DIR}/app-offscreen.png)
  set_tests_properties(gui.app-offscreen PROPERTIES LABELS "gui"
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # The gallery uses both --theme and --action. Open the mixer and history
  # in Linen and check separately that an unknown action fails the run.
  add_test(NAME gui.app-theme-actions
           COMMAND ${PRODUCT_SLUG} --offscreen --no-socket --frames 2 --audio none --theme linen
                   --action ui.mixer --action ui.history
                   --snapshot ${CMAKE_CURRENT_BINARY_DIR}/app-theme-actions.png)
  set_tests_properties(gui.app-theme-actions PROPERTIES LABELS "gui"
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  add_test(NAME gui.app-unknown-action
           COMMAND ${PRODUCT_SLUG} --offscreen --no-socket --frames 2 --audio none
                   --action ui.no-such-action)
  set_tests_properties(gui.app-unknown-action PROPERTIES LABELS "gui" WILL_FAIL TRUE
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Started from an unwritable directory (as Finder does), nothing is left there.
  add_test(NAME gui.launch-dir
           COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/integration/gui_launch_dir.py
                   $<TARGET_FILE:${PRODUCT_SLUG}>)
  set_tests_properties(gui.launch-dir PROPERTIES LABELS "gui"
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Named screensets saved into the UI file and recalled in a later run.
  add_test(NAME gui.screensets
           COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/integration/gui_screensets.py
                   $<TARGET_FILE:${PRODUCT_SLUG}> $<TARGET_FILE:${PRODUCT_SLUG}-engine>)
  set_tests_properties(gui.screensets PROPERTIES LABELS "gui"
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # An agent drives the running GUI through its control socket and the MCP proxy.
  add_test(NAME gui.agent-over-socket
           COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/integration/gui_agent.py
                   $<TARGET_FILE:${PRODUCT_SLUG}> $<TARGET_FILE:${PRODUCT_SLUG}-mcp>
                   ${CMAKE_CURRENT_BINARY_DIR}/agent-final.png)
  set_tests_properties(gui.agent-over-socket PROPERTIES LABELS "gui"
                       ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Every test here renders with Mesa's software renderer, on the calling
  # thread and with no shader cache thread, so that the pictures do not
  # depend on the machine's GPU driver and ThreadSanitizer sees no driver
  # threads (the driver is not built with it; their reports would say
  # nothing about the app). SDL's libdbus is suppressed for the same reason.
  # The variables mean nothing on macOS and Windows. SUPPLE_TEST_TRANSPORT_PATIENT
  # (every platform): the engine waits as long as a test may for a device to
  # act on a transport request, so a starved runner is never a refusal
  # (realtime.h, transportWaitSeconds).
  get_property(gui_tests DIRECTORY PROPERTY TESTS)
  foreach(test ${gui_tests})
    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "SUPPLE_TEST_TRANSPORT_PATIENT=1"
                 "LIBGL_ALWAYS_SOFTWARE=1" "LP_NUM_THREADS=0" "MESA_SHADER_CACHE_DISABLE=true"
                 "TSAN_OPTIONS=halt_on_error=1:suppressions=${PROJECT_SOURCE_DIR}/tools/ci/tsan-gui.supp")
  endforeach()
endif()

# Imported SDL targets are directory-scoped; stage runtime artifacts here.
include(${PROJECT_SOURCE_DIR}/cmake/Install.cmake)

target_link_libraries(${PRODUCT_SLUG} PRIVATE supple::diagnostics)
