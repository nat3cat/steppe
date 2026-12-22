# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
add_subdirectory(model)

supple_add_library(engine
  SOURCES
    src/analysis_commands.cpp
    src/app.cpp
    src/app/audition_player.cpp
    src/app/automation_writer.cpp
    src/app/autosave_recovery.cpp
    src/app/autosaves.cpp
    src/app/edit_history.cpp
    src/app/engine_host.cpp
    src/app/fx_queries.cpp
    src/app/launch_captures.cpp
    src/app/left_sessions.cpp
    src/app/param_links.cpp
    src/app/midi_learn.cpp
    src/app/plan_media.cpp
    src/app/plugin_edits.cpp
    src/app/plugin_failures.cpp
    src/app/plugin_library.cpp
    src/app/plugin_suspects.cpp
    src/app/project_file.cpp
    src/app/project_scripts.cpp
    src/app/record_targets.cpp
    src/app/recording_check.cpp
    src/app/recording_hashes.cpp
    src/app/render_registry.cpp
    src/app/scratch_session.cpp
    src/app/sync_follower.cpp
    src/app/take_placement.cpp
    src/app/transport_control.cpp
    src/app_autosave.cpp
    src/app_engine.cpp
    src/app_library.cpp
    src/app_plugins.cpp
    src/app_project.cpp
    src/app_recording.cpp
    src/app_recovery.cpp
    src/audio_args.cpp
    src/audio_lead.cpp
    src/audio_quantize_command.cpp
    src/audition_commands.cpp
    src/audition_output.cpp
    src/automation_item_commands.cpp
    src/automation_points.cpp
    src/backend_midi.cpp
    src/branch_commands.cpp
    src/buffer_pool.cpp
    src/cable_commands.cpp
    src/clip_checks.cpp
    src/clip_commands.cpp
    src/clip_context.cpp
    src/clip_conversion.cpp
    src/clip_follow.cpp
    src/clip_player.cpp
    src/clip_player_audio.cpp
    src/clip_player_carry.cpp
    src/clip_player_midi.cpp
    src/command_helpers.cpp
    src/command_validation.cpp
    src/commands.cpp
    src/comp_commands.cpp
    src/comp_run.cpp
    src/consolidate_commands.cpp
    src/context_commands.cpp
    src/crash_report_commands.cpp
    src/cycle_refusals.cpp
    src/describe_session.cpp
    src/device_commands.cpp
    src/dummy_backend.cpp
    src/engine.cpp
    src/engine_status_command.cpp
    src/envelope_capture.cpp
    src/envelope_commands.cpp
    src/export_commands.cpp
    src/follow_tables.cpp
    src/freeze_commands.cpp
    src/fx_chain_commands.cpp
    src/fx_commands.cpp
    src/fx_describe_command.cpp
    src/fx_preset_commands.cpp
    src/fx_presets.cpp
    src/fx_value_commands.cpp
    src/group_commands.cpp
    src/hardware_midi.cpp
    src/heal_commands.cpp
    src/history_commands.cpp
    src/instance_pool.cpp
    src/item_apply_fx_command.cpp
    src/item_commands.cpp
    src/item_paste.cpp
    src/known_hashes.cpp
    src/launch_capture.cpp
    src/launch_commands.cpp
    src/launch_commit.cpp
    src/launch_control.cpp
    src/launch_log.cpp
    src/launch_place.cpp
    src/launch_queue.cpp
    src/launch_refusals.cpp
    src/launcher_args.cpp
    src/lead_sheet.cpp
    src/learn_commands.cpp
    src/live_workers.cpp
    src/log_commands.cpp
    src/media_cache.cpp
    src/media_collect_commands.cpp
    src/media_collect_plan.cpp
    src/media_files.cpp
    src/media_import.cpp
    src/meters.cpp
    src/metronome.cpp
    src/midi_bus.cpp
    src/midi_clock_outputs.cpp
    src/midi_commands.cpp
    src/midi_context.cpp
    src/midi_control.cpp
    src/midi_edit.cpp
    src/midi_input.cpp
    src/midi_merge.cpp
    src/midi_output.cpp
    src/midi_port_commands.cpp
    src/midi_ports.cpp
    src/midi_preview.cpp
    src/midi_target.cpp
    src/midi_text_commands.cpp
    src/midi_turns.cpp
    src/midi_ump.cpp
    src/midi_words.cpp
    src/mix_commands.cpp
    src/mix_runtime.cpp
    src/modulate_command.cpp
    src/modulation_commands.cpp
    src/modulation_target.cpp
    src/module_catalog.cpp
    src/module_commands.cpp
    src/module_edit_commands.cpp
    src/module_library.cpp
    src/module_params.cpp
    src/module_reference.cpp
    src/music_args.cpp
    src/music_automation.cpp
    src/music_commands.cpp
    src/music_describe.cpp
    src/music_examples.cpp
    src/music_input.cpp
    src/music_installed.cpp
    src/music_instrument.cpp
    src/music_library.cpp
    src/music_list.cpp
    src/music_material.cpp
    src/music_midi.cpp
    src/music_mix.cpp
    src/music_module.cpp
    src/music_part.cpp
    src/music_patch.cpp
    src/music_publish.cpp
    src/music_rack.cpp
    src/music_rack_destination.cpp
    src/music_request.cpp
    src/music_results.cpp
    src/music_revise.cpp
    src/music_revision.cpp
    src/music_timing.cpp
    src/music_trace.cpp
    src/music_transfer.cpp
    src/music_voice_file.cpp
    src/new_media.cpp
    src/offline.cpp
    src/owner_args.cpp
    src/page_fault_watch.cpp
    src/param_ref.cpp
    src/pending_folder.cpp
    src/performance_layout.cpp
    src/plan.cpp
    src/plan_compile.cpp
    src/plan_events.cpp
    src/plan_modulation.cpp
    src/plan_notes.cpp
    src/plan_prepare.cpp
    src/plan_process.cpp
    src/plan_stage.cpp
    src/plan_takes.cpp
    src/playback_view.cpp
    src/playrate_commands.cpp
    src/playrate_dsp.cpp
    src/playrate_timeline.cpp
    src/plugin_commands.cpp
    src/plugin_inspect.cpp
    src/plugin_module.cpp
    src/plugin_output_queue.cpp
    src/portaudio_backend.cpp
    src/portaudio_native.cpp
    src/preset_store.cpp
    src/preview_file.cpp
    src/project_collect.cpp
    src/project_commands.cpp
    src/project_plugins_command.cpp
    src/project_recover_commands.cpp
    src/project_set_command.cpp
    src/project_template_commands.cpp
    src/rack_capture.cpp
    src/rack_capture_commands.cpp
    src/rack_clip_commands.cpp
    src/rack_commands.cpp
    src/rack_compile.cpp
    src/rack_graph.cpp
    src/rack_latency.cpp
    src/rack_layout.cpp
    src/rack_level_commands.cpp
    src/rack_links.cpp
    src/rack_listeners.cpp
    src/rack_midi.cpp
    src/rack_modules.cpp
    src/rack_patch_commands.cpp
    src/rack_pool.cpp
    src/rack_preset.cpp
    src/rack_preset_commands.cpp
    src/rack_preset_load.cpp
    src/rack_probe.cpp
    src/rack_process.cpp
    src/rate_runtime.cpp
    src/rate_sources.cpp
    src/realtime.cpp
    src/realtime_adoption.cpp
    src/realtime_callback.cpp
    src/realtime_load.cpp
    src/realtime_recording.cpp
    src/realtime_renderer.cpp
    src/realtime_start.cpp
    src/realtime_sync.cpp
    src/realtime_transport.cpp
    src/record_commands.cpp
    src/recorder.cpp
    src/recording_files.cpp
    src/render_args.cpp
    src/render_audition_command.cpp
    src/render_chain.cpp
    src/render_commands.cpp
    src/render_host.cpp
    src/render_metadata.cpp
    src/render_names.cpp
    src/render_performance.cpp
    src/render_plan.cpp
    src/render_queue_commands.cpp
    src/render_run.cpp
    src/render_settings.cpp
    src/render_settings_commands.cpp
    src/render_view.cpp
    src/route_commands.cpp
    src/route_matrix_command.cpp
    src/ruler_commands.cpp
    src/runtime_protection.cpp
    src/scene_capture_command.cpp
    src/scene_commands.cpp
    src/scene_launch.cpp
    src/scene_section_commands.cpp
    src/section_context.cpp
    src/session_lock.cpp
    src/staged_file.cpp
    src/stretch.cpp
    src/suspects.cpp
    src/sync_commands.cpp
    src/sync_runtime.cpp
    src/sync_settings.cpp
    src/take_bake_command.cpp
    src/take_commands.cpp
    src/take_hits_commands.cpp
    src/take_stretch_commands.cpp
    src/tempo_commands.cpp
    src/track_commands.cpp
    src/track_duplicate_command.cpp
    src/track_set_command.cpp
    src/track_template_commands.cpp
    src/transients.cpp
    src/transport_commands.cpp
    src/workers.cpp
    src/zero_crossing.cpp
  DEPS supple::model supple::clap-host supple::diagnostics-context supple::audio-file supple::timeline supple::semantic-params-abi
       supple::command-bus supple::lua-bus supple::notation supple::core-params supple::core-analysis
       supple::core-dsp supple::signalsmith-stretch supple::console supple::rack
  PRIVATE_DEPS supple::music-code supple::lua-source supple::diagnostics supple::image-identity supple::rack-stock supple::product-info supple::script-compiler supple::host-commands supple::audio-codecs ${CMAKE_DL_LIBS})

supple_precompile(engine supple/engine/app.h)
supple_hot_sources(src/playrate_dsp.cpp src/stretch.cpp src/plan_process.cpp src/plan_stage.cpp src/plan_events.cpp src/plan_takes.cpp)
target_include_directories(engine SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/portaudio-19.7.0/include)
if(APPLE)
  target_sources(engine PRIVATE src/midi_mac.mm)
  set(_midi_objcxx_options -fobjc-arc -std=c++20)
  if(SUPPLE_APPLE_RT_NOEXCEPT_WARNING)
    list(APPEND _midi_objcxx_options -Wno-perf-constraint-implies-noexcept)
  endif()
  set_source_files_properties(src/midi_mac.mm PROPERTIES COMPILE_OPTIONS "${_midi_objcxx_options}")
  target_link_libraries(engine PRIVATE "-framework CoreMIDI" "-framework CoreFoundation")
elseif(WIN32)
  target_sources(engine PRIVATE src/midi_windows.cpp)
  target_link_libraries(engine PRIVATE winmm)
endif()
if(APPLE OR WIN32)
  target_link_libraries(engine PRIVATE supple::portaudio)
  if(WIN32)
    target_link_libraries(engine PRIVATE avrt)
    target_include_directories(engine SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/asiosdk-2.3.4/common)
  endif()
endif()

if(SUPPLE_PLATFORM_LINUX)
  target_sources(engine PRIVATE src/jack_backend.cpp src/jack_placement.cpp)
endif()

# engine.tests: one source list for every platform, and a Linux addition for
# what exists only there (the JACK backend through a stand-in libjack, and the
# Linux memory/latency protections). A case inside a portable file that needs
# Linux is fenced with a one-line reason (`SUPPLE_TEST_JACK` for JACK), so a
# new test file runs on macOS and Windows unless it says why not.
# SUPPLE_TEST_PORTABLE_ONLY builds the portable list alone on Linux: a local
# check that no portable file reaches the Linux addition.
option(SUPPLE_TEST_PORTABLE_ONLY "Build engine.tests without its Linux-only addition" OFF)
set(_engine_linux_tests OFF)
if(SUPPLE_PLATFORM_LINUX AND NOT SUPPLE_TEST_PORTABLE_ONLY)
  set(_engine_linux_tests ON)
endif()
set(_engine_test_sources
  tests/bridge_patience.cpp
  tests/test_app.cpp
  tests/test_app_modulation.cpp
  tests/test_app_plugin_edits.cpp
  tests/test_audio_warp.cpp
  tests/test_audition.cpp
  tests/test_automation_passes.cpp
  tests/test_automation_write.cpp
  tests/test_autosave.cpp
  tests/test_bridge_engine.cpp
  tests/test_clip_launcher.cpp
  tests/test_clip_player.cpp
  tests/test_clip_player_fade_out.cpp
  tests/test_clip_player_first_note.cpp
  tests/test_clip_player_follow.cpp
  tests/test_clip_player_live.cpp
  tests/test_clip_player_modulation.cpp
  tests/test_clip_player_rack.cpp
  tests/test_clip_player_rate.cpp
  tests/test_clip_player_rate_armed.cpp
  tests/test_clip_player_rate_chain.cpp
  tests/test_clip_player_rate_commit.cpp
  tests/test_clip_player_rate_fades.cpp
  tests/test_clip_player_rate_held.cpp
  tests/test_clip_player_rate_live.cpp
  tests/test_clip_player_rate_presses.cpp
  tests/test_clip_player_rate_retry.cpp
  tests/test_clip_player_rate_stretch.cpp
  tests/test_clip_player_rate_stretch_chain.cpp
  tests/test_clip_player_rate_trajectory.cpp
  tests/test_clip_player_rate_trajectory_queued.cpp
  tests/test_clip_player_rate_wrap.cpp
  tests/test_commands.cpp
  tests/test_context_commands.cpp
  tests/test_crash_commands.cpp
  tests/test_device_transitions.cpp
  tests/test_dsp.cpp
  tests/test_edit_history.cpp
  tests/test_engine_host.cpp
  tests/test_first_save.cpp
  tests/test_freeze.cpp
  tests/test_fx_commands.cpp
  tests/test_groups.cpp
  tests/test_idle_hold.cpp
  tests/test_instance_pool.cpp
  tests/test_item_edits.cpp
  tests/test_latest_job.cpp
  tests/test_launch_access.cpp
  tests/test_launch_capture_kept.cpp
  tests/test_launch_capture_stretch.cpp
  tests/test_launch_sequence.cpp
  tests/test_launch_sequence_live.cpp
  tests/test_launch_sequence_repeat.cpp
  tests/test_launch_unheard.cpp
  tests/test_launch_unheard_f6.cpp
  tests/test_launch_unheard_rate.cpp
  tests/test_learn.cpp
  tests/test_live_workers.cpp
  tests/test_load_overrides.cpp
  tests/test_media_files.cpp
  tests/test_meters.cpp
  tests/test_midi_bus.cpp
  tests/test_midi_preview.cpp
  tests/test_midi_turns.cpp
  tests/test_midi_word_routes.cpp
  tests/test_midi_words.cpp
  tests/test_mix_edits.cpp
  tests/test_modulation_engine.cpp
  tests/test_module_library.cpp
  tests/test_mono_plugins.cpp
  tests/test_music_answers.cpp
  tests/test_music_automation_history.cpp
  tests/test_music_commands.cpp
  tests/test_music_component.cpp
  tests/test_music_controllers.cpp
  tests/test_music_edits.cpp
  tests/test_music_history.cpp
  tests/test_music_instrument.cpp
  tests/test_music_instrument_words.cpp
  tests/test_music_library.cpp
  tests/test_music_list.cpp
  tests/test_music_module.cpp
  tests/test_music_part.cpp
  tests/test_music_part_history.cpp
  tests/test_music_playing.cpp
  tests/test_music_processing.cpp
  tests/test_music_rack.cpp
  tests/test_music_rack_instrument.cpp
  tests/test_music_results.cpp
  tests/test_music_revise.cpp
  tests/test_music_sampler.cpp
  tests/test_music_saved.cpp
  tests/test_music_stage_edit.cpp
  tests/test_music_transfer.cpp
  tests/test_music_travel.cpp
  tests/test_music_voice_file.cpp
  tests/test_music_voice_revision.cpp
  tests/test_music_word_edit.cpp
  tests/test_native_engine.cpp
  tests/test_new_media.cpp
  tests/test_offline.cpp
  tests/test_offline_bridge.cpp
  tests/test_page_faults.cpp
  tests/test_paste_history.cpp
  tests/test_patch_edits.cpp
  tests/test_pdc.cpp
  tests/test_plan_dump.cpp
  tests/test_playrate.cpp
  tests/test_plugin_describe.cpp
  tests/test_plugin_failures.cpp
  tests/test_plugin_outputs.cpp
  tests/test_preset_store.cpp
  tests/test_project_collect.cpp
  tests/test_project_scripts.cpp
  tests/test_project_media_collect.cpp
  tests/test_rack_capture_signal.cpp
  tests/test_rack_clip.cpp
  tests/test_rack_levels.cpp
  tests/test_rack_links.cpp
  tests/test_rack_patches.cpp
  tests/test_rack_patches_play.cpp
  tests/test_rack_recipes.cpp
  tests/test_rack_voices.cpp
  tests/test_racks.cpp
  tests/test_realtime_arming.cpp
  tests/test_realtime_bridge.cpp
  tests/test_realtime_device.cpp
  tests/test_realtime_lookahead.cpp
  tests/test_realtime_midi.cpp
  tests/test_realtime_mix.cpp
  tests/test_realtime_monitoring.cpp
  tests/test_realtime_plans.cpp
  tests/test_realtime_playrate.cpp
  tests/test_realtime_plugins.cpp
  tests/test_realtime_recording.cpp
  tests/test_realtime_threaded.cpp
  tests/test_realtime_threads.cpp
  tests/test_realtime_transport.cpp
  tests/test_realtime_wakes.cpp
  tests/test_record_targets.cpp
  tests/test_recording_commit.cpp
  tests/test_recording_shutdown.cpp
  tests/test_recording_takes.cpp
  tests/test_recovery.cpp
  tests/test_render.cpp
  tests/test_render_audition.cpp
  tests/test_render_commands.cpp
  tests/test_render_performance.cpp
  tests/test_render_registry.cpp
  tests/test_scene_section.cpp
  tests/test_scratch_session.cpp
  tests/test_scripts.cpp
  tests/test_signal_safety.cpp
  tests/test_strips.cpp
  tests/test_suspects.cpp
  tests/test_sync.cpp
  tests/test_take_comp.cpp
  tests/test_take_copy.cpp
  tests/test_take_stack.cpp
  tests/test_track_commands.cpp
  tests/test_turn_playback.cpp
  tests/test_turn_routes.cpp
  tests/test_workers.cpp)
if(_engine_linux_tests)
  list(APPEND _engine_test_sources
    tests/test_jack.cpp tests/test_jack_placement.cpp tests/test_runtime_protection.cpp)
endif()

# The headless DAW CLI: <slug>-engine (named from cmake/Product.cmake).
add_executable(${PRODUCT_SLUG}-engine tools/engine_main.cpp)
target_link_libraries(${PRODUCT_SLUG}-engine PRIVATE supple::engine supple::mcp supple::product-info
                      supple::diagnostics)
supple_target_defaults(${PRODUCT_SLUG}-engine)

if(NOT SUPPLE_BUILD_TESTS)
  return()
endif()
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# --- engine.tests -------------------------------------------------------------
supple_add_tests(engine SOURCES ${_engine_test_sources} DEPS supple::product-info supple::music-code LABELS rt SPLIT)
# Helpers with no test case of their own (a SPLIT entry for them would match nothing).
target_sources(engine.tests PRIVATE
  tests/command_fixtures.cpp
  ${PROJECT_SOURCE_DIR}/host/clap-host/tests/shared_page.cpp
  tests/native_cpus.cpp
  tests/native_files.cpp
  tests/native_threads.cpp
  tests/plan_dump.cpp)
target_include_directories(engine.tests PRIVATE src ${PROJECT_SOURCE_DIR}/tests/fuzz)
# The crash.* commands' tests write sample reports with the diagnostics library.
target_link_libraries(engine.tests PRIVATE supple::diagnostics supple::host-commands supple::image-identity)
supple_precompile(engine.tests doctest/doctest.h supple/engine/app.h)
add_dependencies(engine.tests clap-host-fixtures clap-host-vst3-fixtures ${PRODUCT_SLUG}-bridge)
if(SUPPLE_BUILD_PLUGINS)
  add_dependencies(engine.tests plugin-player plugin-marram plugin-drumlin script-export-kit)
endif()
target_compile_definitions(engine.tests PRIVATE FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>"
                           FIXTURE_VST3_PATH="${CMAKE_BINARY_DIR}/host/clap-host/test-vst3.vst3"
                           BRIDGE_PATH="$<TARGET_FILE:${PRODUCT_SLUG}-bridge>"
                           STOCK_CLAP_DIR="${CMAKE_BINARY_DIR}/plugins/clap"
                           SUPPLE_SCRIPT_EXAMPLES="${PROJECT_SOURCE_DIR}/plugins/suite/examples"
                           SUPPLE_RACK_RECIPES="${PROJECT_SOURCE_DIR}/docs/guides/rack-recipes.md"
                           SAVED_MUSIC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/saved_music"
                           SUPPLE_EDITORS=$<BOOL:${SUPPLE_BUILD_GUI}>)
# These take minutes under TSan or on a Windows runner, past the presets' 600 s on a busy
# machine. Clang's presets run them; the GCC preset need only compile them.
foreach(_long clip_player_rate clip_player_rate_chain clip_player_rate_fades clip_player_rate_presses
        clip_player_rate_retry clip_player_rate_stretch clip_player_rate_stretch_chain
        clip_player_rate_trajectory clip_player_rate_trajectory_queued clip_player_rate_wrap
        launch_capture_stretch launch_sequence launch_sequence_live launch_sequence_repeat
        module_library realtime_playrate)
  set_tests_properties(engine.tests.test_${_long} PROPERTIES TIMEOUT 1200 LABELS "engine;rt;gcc-skip")
endforeach()
# Only Linux builds locally: this catches a POSIX-only header or call, or the
# JACK fixtures, outside a conditional in the portable list before native CI.
add_test(NAME engine.portable-sources
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/portable_sources.py ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(engine.portable-sources PROPERTIES LABELS engine)

if(_engine_linux_tests)
  # A stand-in libjack: the JACK backend is tested without a server or device.
  add_library(engine-fake-jack MODULE tests/fake_jack.cpp)
  set_target_properties(engine-fake-jack PROPERTIES PREFIX "" OUTPUT_NAME "fake-libjack")
  supple_target_defaults(engine-fake-jack)
  # Its handle types are its own (as a real libjack's, which is C and carries
  # no signature for -fsanitize=function to check).
  target_compile_options(engine-fake-jack PRIVATE $<$<CXX_COMPILER_ID:Clang>:-fno-sanitize=function>)
  add_dependencies(engine.tests engine-fake-jack)
  target_compile_definitions(engine.tests PRIVATE SUPPLE_TEST_JACK=1 FAKE_JACK_PATH="$<TARGET_FILE:engine-fake-jack>")
  target_link_libraries(engine.tests PRIVATE ${CMAKE_DL_LIBS})
endif()

# --- Test programs of their own -------------------------------------------------
# <name>.tests, linked to the engine unless DEPS says otherwise; FIXTURES adds the
# hermetic CLAP plug-ins.
function(engine_test_program name)
  cmake_parse_arguments(ARG "FIXTURES" "" "SOURCES;DEPS" ${ARGN})
  if(NOT ARG_DEPS)
    set(ARG_DEPS supple::engine)
  endif()
  add_executable(${name}.tests ${ARG_SOURCES})
  target_link_libraries(${name}.tests PRIVATE ${ARG_DEPS} supple::doctest-main)
  target_include_directories(${name}.tests PRIVATE src)
  if(ARG_FIXTURES)
    target_compile_definitions(${name}.tests PRIVATE FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>")
    add_dependencies(${name}.tests clap-host-fixtures)
  endif()
  supple_target_defaults(${name}.tests)
  add_test(NAME ${name}.tests COMMAND ${name}.tests)
  set_tests_properties(${name}.tests PROPERTIES LABELS "engine;rt")
endfunction()

engine_test_program(engine-command-inputs SOURCES tests/test_command_inputs.cpp
                    DEPS supple::engine supple::control-protocol)
engine_test_program(engine-dsp-link SOURCES tests/test_dsp_link.cpp DEPS supple::core-dsp supple::script-runtime)
# No device or plug-in, so it runs whole under RTSan.
engine_test_program(engine-playrate-dsp SOURCES tests/test_playrate_dsp.cpp)
engine_test_program(engine-portaudio FIXTURES SOURCES
  tests/test_hardware_midi.cpp
  tests/test_midi_output.cpp
  tests/test_portaudio.cpp)
target_include_directories(engine-portaudio.tests SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/portaudio-19.7.0/include)

# Long seeded runs, and one test per journal in the corpus (tests/fuzz/README.md).
engine_test_program(engine-plan-soak FIXTURES SOURCES tests/test_plan_soak.cpp tests/plan_dump.cpp)
set(_soak_environment "RTSAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
set_tests_properties(engine-plan-soak.tests PROPERTIES LABELS "engine;rt;gcc-skip" TIMEOUT 1200 COST 90
  ENVIRONMENT "${_soak_environment}")
file(GLOB _soak_replays CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tests/fuzz/plan-soak-corpus/*.jsonl)
foreach(_replay ${_soak_replays})
  get_filename_component(_name ${_replay} NAME_WE)
  add_test(NAME engine-plan-soak.replay.${_name} COMMAND engine-plan-soak.tests)
  set_tests_properties(engine-plan-soak.replay.${_name} PROPERTIES LABELS "engine;rt"
    ENVIRONMENT "SUPPLE_SOAK_REPLAY=${_replay};${_soak_environment}")
endforeach()

# --- Benches: built with the tests so that they keep compiling, run by hand ------
foreach(_bench playrate playrate-project)
  string(REPLACE "-" "_" _source ${_bench})
  add_executable(engine-${_bench}-bench bench/${_source}_bench.cpp)
  target_include_directories(engine-${_bench}-bench PRIVATE src)
  target_link_libraries(engine-${_bench}-bench PRIVATE supple::engine)
  supple_target_defaults(engine-${_bench}-bench)
endforeach()
if(_engine_linux_tests)
  # The capacity benchmark (tools/bench/README.md), with a command-built shared session.
  add_executable(engine-bench bench/engine_bench.cpp bench/session.cpp)
  target_link_libraries(engine-bench PRIVATE supple::engine supple::product-info)
  target_include_directories(engine-bench PRIVATE src)
  supple_target_defaults(engine-bench)
  target_compile_definitions(engine-bench PRIVATE
    BENCH_DRIVER="${PROJECT_SOURCE_DIR}/tools/bench/run.py"
    BENCH_RECIPE="${CMAKE_CURRENT_SOURCE_DIR}/bench/session.json"
    BENCH_PLUGINS="${CMAKE_BINARY_DIR}/plugins/clap")
  target_sources(engine.tests PRIVATE tests/test_bench.cpp bench/session.cpp)
  target_include_directories(engine.tests PRIVATE bench)
  target_compile_definitions(engine.tests PRIVATE BENCH_RECIPE="${CMAKE_CURRENT_SOURCE_DIR}/bench/session.json")
  add_test(NAME engine.tests.test_bench COMMAND engine.tests "-sf=*/test_bench.cpp")
  set_tests_properties(engine.tests.test_bench PROPERTIES LABELS "engine;rt" ENVIRONMENT
    "RTSAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=print_stacktrace=1")
  add_executable(engine-bench-lua-check bench/lua_check.cpp)
  target_link_libraries(engine-bench-lua-check PRIVATE supple::lua)
  supple_target_defaults(engine-bench-lua-check)
  add_dependencies(engine.tests engine-bench-lua-check)
  add_test(NAME engine.bench-tooling COMMAND ${Python3_EXECUTABLE} -m unittest discover
    -s ${PROJECT_SOURCE_DIR}/tools/bench -p "test_*.py")
  set_tests_properties(engine.bench-tooling PROPERTIES ENVIRONMENT
    "SUPPLE_BENCH_LUA_CHECK=$<TARGET_FILE:engine-bench-lua-check>")
endif()

# --- The engine program over its CLI and MCP ---------------------------------------
add_test(NAME engine.registry-drift
  COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:${PRODUCT_SLUG}-engine>
          -DGENERATED=${PROJECT_SOURCE_DIR}/skill/generated -DPREFIX=engine
          -P ${PROJECT_SOURCE_DIR}/host/sandbox/tools/check_generated.cmake)

# engine.<name>: a Python script with the engine as its first argument.
function(engine_script_test name script)
  add_test(NAME engine.${name}
    COMMAND ${Python3_EXECUTABLE} ${script} $<TARGET_FILE:${PRODUCT_SLUG}-engine> ${ARGN})
  set_tests_properties(engine.${name} PROPERTIES LABELS engine)
endfunction()
set(_integration ${PROJECT_SOURCE_DIR}/tests/integration)
engine_script_test(cli-numbers ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.py)
engine_script_test(mcp-stdio ${_integration}/mcp_server.py engine)
engine_script_test(mcp-music ${_integration}/mcp_music.py)
engine_script_test(mcp-proxy ${_integration}/mcp_proxy.py $<TARGET_FILE:${PRODUCT_SLUG}-mcp> --engine)
# Whole songs: composed, reopened, played and rendered.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT SUPPLE_SANITIZE)
  set(_demos ${PROJECT_SOURCE_DIR}/docs/demos)
  set(_songs mcp-music-demo mcp-music-porcelain)
  engine_script_test(mcp-music-demo ${_demos}/house-on-the-water/make_session.py)
  engine_script_test(mcp-music-porcelain ${_demos}/porcelain/make_session.py)
  if(SUPPLE_BUILD_PLUGINS)
    list(APPEND _songs mcp-music-ripple mcp-music-skater)
    engine_script_test(mcp-music-ripple ${_demos}/ripple-loom/make_session.py)
    engine_script_test(mcp-music-skater ${_demos}/house-on-the-water/make_skater.py)
    engine_script_test(mcp-journey ${_integration}/mcp_journey.py ${CMAKE_BINARY_DIR}/plugins/clap
      $<TARGET_FILE:clap-host-fixtures>)
    # COST starts this long one early, before the short checks run out.
    set_tests_properties(engine.mcp-journey PROPERTIES LABELS "engine;slow" TIMEOUT 1800 COST 60)
  endif()
  foreach(_song ${_songs})
    set_tests_properties(engine.${_song} PROPERTIES LABELS "engine;slow" TIMEOUT 300)
  endforeach()
endif()

# The engine refuses a transport request that no device acts on within a second. A starved
# runner can take longer with a healthy dummy device, so every test here waits as long as a
# test may (realtime.h, transportWaitSeconds); a test of the refusal sets its own bound.
get_property(engine_tests DIRECTORY PROPERTY TESTS)
foreach(test ${engine_tests})
  set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "SUPPLE_TEST_TRANSPORT_PATIENT=1")
endforeach()
