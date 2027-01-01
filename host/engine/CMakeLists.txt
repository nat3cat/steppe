# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
add_subdirectory(model)

supple_add_library(engine
  SOURCES
    src/app/app.cpp
    src/app/app_autosave.cpp
    src/app/app_engine.cpp
    src/app/app_library.cpp
    src/app/app_plugins.cpp
    src/app/app_project.cpp
    src/app/app_recording.cpp
    src/app/app_recovery.cpp
    src/app/app_save_job.cpp
    src/app/audition_player.cpp
    src/app/automation_writer.cpp
    src/app/autosave_recovery.cpp
    src/app/autosaves.cpp
    src/app/crash_report_commands.cpp
    src/app/describe_session.cpp
    src/app/edit_history.cpp
    src/app/engine_host.cpp
    src/app/engine_status_command.cpp
    src/app/fx_queries.cpp
    src/app/launch_captures.cpp
    src/app/left_sessions.cpp
    src/app/log_commands.cpp
    src/app/midi_learn.cpp
    src/app/page_fault_watch.cpp
    src/app/param_links.cpp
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
    src/app/runtime_protection.cpp
    src/app/scratch_session.cpp
    src/app/session_lock.cpp
    src/app/suspects.cpp
    src/app/sync_follower.cpp
    src/app/take_placement.cpp
    src/app/transport_control.cpp
    src/automation/automation_item_commands.cpp
    src/automation/automation_move_commands.cpp
    src/automation/automation_points.cpp
    src/automation/cycle_refusals.cpp
    src/automation/envelope_capture.cpp
    src/automation/envelope_commands.cpp
    src/automation/modulate_command.cpp
    src/automation/modulation_commands.cpp
    src/automation/modulation_target.cpp
    src/commands/command_helpers.cpp
    src/commands/command_validation.cpp
    src/commands/commands.cpp
    src/commands/history_commands.cpp
    src/commands/owner_args.cpp
    src/commands/param_ref.cpp
    src/devices/audition_commands.cpp
    src/devices/audition_output.cpp
    src/devices/backend.cpp
    src/devices/backend_midi.cpp
    src/devices/device_commands.cpp
    src/devices/dummy_backend.cpp
    src/devices/portaudio_backend.cpp
    src/devices/portaudio_native.cpp
    src/disk/audio_files.cpp
    src/disk/disk_reader.cpp
    src/disk/disk_room.cpp
    src/disk/page_sources.cpp
    src/disk/source_audio.cpp
    src/items/audio_args.cpp
    src/items/audio_quantize_command.cpp
    src/items/comp_commands.cpp
    src/items/comp_run.cpp
    src/items/heal_commands.cpp
    src/items/import_links.cpp
    src/items/item_commands.cpp
    src/items/item_import_command.cpp
    src/items/item_paste.cpp
    src/items/recording_link_commands.cpp
    src/items/take_bake_command.cpp
    src/items/take_commands.cpp
    src/items/take_curves.cpp
    src/items/take_hits_commands.cpp
    src/items/take_stretch_commands.cpp
    src/items/transients.cpp
    src/items/zero_crossing.cpp
    src/launcher/clip_checks.cpp
    src/launcher/clip_commands.cpp
    src/launcher/clip_context.cpp
    src/launcher/clip_controls.cpp
    src/launcher/clip_conversion.cpp
    src/launcher/clip_follow.cpp
    src/launcher/clip_player.cpp
    src/launcher/clip_player_audio.cpp
    src/launcher/clip_player_carry.cpp
    src/launcher/clip_player_midi.cpp
    src/launcher/follow_tables.cpp
    src/launcher/laid_fades.cpp
    src/launcher/capture_tempo.cpp
    src/launcher/launch_capture.cpp
    src/launcher/launch_commands.cpp
    src/launcher/launch_commit.cpp
    src/launcher/launch_control.cpp
    src/launcher/launch_log.cpp
    src/launcher/launch_place.cpp
    src/launcher/launch_queue.cpp
    src/launcher/launch_retime.cpp
    src/launcher/launch_refusals.cpp
    src/launcher/launcher_args.cpp
    src/launcher/performance_controls.cpp
    src/launcher/performance_layout.cpp
    src/launcher/scene_capture_command.cpp
    src/launcher/scene_commands.cpp
    src/launcher/scene_launch.cpp
    src/launcher/scene_section_commands.cpp
    src/launcher/section_items.cpp
    src/launcher/section_context.cpp
    src/midi/hardware_midi.cpp
    src/midi/learn_commands.cpp
    src/midi/item_controls.cpp
    src/midi/midi_bus.cpp
    src/midi/midi_commands.cpp
    src/midi/midi_context.cpp
    src/midi/midi_control.cpp
    src/midi/midi_edit.cpp
    src/midi/midi_file_query.cpp
    src/midi/midi_input.cpp
    src/midi/midi_merge.cpp
    src/midi/midi_output.cpp
    src/midi/midi_port_commands.cpp
    src/midi/midi_ports.cpp
    src/midi/midi_preview.cpp
    src/midi/midi_target.cpp
    src/midi/midi_text_commands.cpp
    src/midi/midi_turns.cpp
    src/midi/midi_ump.cpp
    src/midi/midi_words.cpp
    src/music/music_args.cpp
    src/music/music_automation.cpp
    src/music/music_commands.cpp
    src/music/music_describe.cpp
    src/music/music_examples.cpp
    src/music/music_input.cpp
    src/music/music_installed.cpp
    src/music/music_instrument.cpp
    src/music/music_library.cpp
    src/music/music_list.cpp
    src/music/music_material.cpp
    src/music/music_midi.cpp
    src/music/music_mix.cpp
    src/music/music_module.cpp
    src/music/music_part.cpp
    src/music/music_patch.cpp
    src/music/music_publish.cpp
    src/music/music_rack.cpp
    src/music/music_rack_destination.cpp
    src/music/music_request.cpp
    src/music/music_results.cpp
    src/music/music_revise.cpp
    src/music/music_revision.cpp
    src/music/music_timing.cpp
    src/music/music_trace.cpp
    src/music/music_transfer.cpp
    src/music/music_voice_file.cpp
    src/playback/buffer_pool.cpp
    src/playback/chase.cpp
    src/playback/engine.cpp
    src/playback/reads_on.cpp
    src/playback/route_change.cpp
    src/playback/meters.cpp
    src/playback/metronome.cpp
    src/playback/mix_runtime.cpp
    src/playback/offline.cpp
    src/playback/continuity.cpp
    src/playback/plan.cpp
    src/playback/plan_compile.cpp
    src/playback/plan_events.cpp
    src/playback/plan_match.cpp
    src/playback/plan_modulation.cpp
    src/playback/plan_notes.cpp
    src/playback/plan_prepare.cpp
    src/playback/plan_process.cpp
    src/playback/plan_stage.cpp
    src/playback/plan_streams.cpp
    src/playback/plan_takes.cpp
    src/playback/playback_view.cpp
    src/playback/workers.cpp
    src/playrate/playrate_commands.cpp
    src/playrate/playrate_dsp.cpp
    src/playrate/playrate_timeline.cpp
    src/playrate/rate_runtime.cpp
    src/playrate/rate_sources.cpp
    src/playrate/clip_pass.cpp
    src/playrate/seams.cpp
    src/playrate/stretch.cpp
    src/playrate/stretch_join.cpp
    src/plugins/fx_chain_commands.cpp
    src/plugins/fx_commands.cpp
    src/plugins/fx_describe_command.cpp
    src/plugins/fx_preset_commands.cpp
    src/plugins/fx_presets.cpp
    src/plugins/fx_value_commands.cpp
    src/plugins/instance_pool.cpp
    src/plugins/plugin_commands.cpp
    src/plugins/plugin_inspect.cpp
    src/plugins/plugin_output_queue.cpp
    src/project/branch_commands.cpp
    src/project/importable.cpp
    src/project/known_hashes.cpp
    src/project/media_cache.cpp
    src/project/spliced_takes.cpp
    src/project/media_collect_commands.cpp
    src/project/media_collect_plan.cpp
    src/project/media_locate_command.cpp
    src/project/media_files.cpp
    src/project/media_import.cpp
    src/project/media_stage.cpp
    src/project/new_media.cpp
    src/project/pending_folder.cpp
    src/project/preset_store.cpp
    src/project/project_collect.cpp
    src/project/project_commands.cpp
    src/project/project_plugins_command.cpp
    src/project/project_recover_commands.cpp
    src/project/project_set_command.cpp
    src/project/project_template_commands.cpp
    src/project/same_sound.cpp
    src/project/staged_file.cpp
    src/project/track_template_commands.cpp
    src/rack/cable_commands.cpp
    src/rack/module_catalog.cpp
    src/rack/module_commands.cpp
    src/rack/module_edit_commands.cpp
    src/rack/module_library.cpp
    src/rack/module_params.cpp
    src/rack/module_reference.cpp
    src/rack/plugin_cables.cpp
    src/rack/plugin_module.cpp
    src/rack/rack_capture.cpp
    src/rack/rack_capture_commands.cpp
    src/rack/rack_clip_commands.cpp
    src/rack/rack_commands.cpp
    src/rack/rack_compile.cpp
    src/rack/rack_align.cpp
    src/rack/rack_graph.cpp
    src/rack/rack_latency.cpp
    src/rack/rack_layout.cpp
    src/rack/rack_level_commands.cpp
    src/rack/rack_links.cpp
    src/rack/rack_listeners.cpp
    src/rack/rack_midi.cpp
    src/rack/rack_modules.cpp
    src/rack/rack_patch_commands.cpp
    src/rack/rack_pool.cpp
    src/rack/rack_preset.cpp
    src/rack/rack_preset_commands.cpp
    src/rack/rack_preset_load.cpp
    src/rack/rack_probe.cpp
    src/rack/rack_process.cpp
    src/realtime/audio_lead.cpp
    src/realtime/live_workers.cpp
    src/realtime/realtime.cpp
    src/realtime/realtime_adoption.cpp
    src/realtime/realtime_callback.cpp
    src/realtime/realtime_load.cpp
    src/realtime/realtime_loop.cpp
    src/realtime/realtime_renderer.cpp
    src/realtime/realtime_start.cpp
    src/realtime/realtime_sync.cpp
    src/realtime/realtime_transport.cpp
    src/recording/held_midi.cpp
    src/recording/realtime_recording.cpp
    src/recording/record_commands.cpp
    src/recording/recorder.cpp
    src/recording/recording_files.cpp
    src/recording/recorded_together.cpp
    src/recording/song_map.cpp
    src/render/analysis_commands.cpp
    src/render/consolidate_commands.cpp
    src/render/export_commands.cpp
    src/render/freeze_commands.cpp
    src/render/item_apply_fx_command.cpp
    src/render/mix_commands.cpp
    src/render/preview_file.cpp
    src/render/render_args.cpp
    src/render/render_audition_command.cpp
    src/render/render_chain.cpp
    src/render/render_commands.cpp
    src/render/render_host.cpp
    src/render/render_metadata.cpp
    src/render/render_names.cpp
    src/render/render_performance.cpp
    src/render/render_plan.cpp
    src/render/render_queue_commands.cpp
    src/render/render_run.cpp
    src/render/render_settings.cpp
    src/render/render_settings_commands.cpp
    src/render/heard_alone.cpp
    src/render/render_view.cpp
    src/sync/midi_clock_outputs.cpp
    src/sync/sync_commands.cpp
    src/sync/sync_runtime.cpp
    src/sync/sync_settings.cpp
    src/timeline/audio_at_tempo.cpp
    src/timeline/context_commands.cpp
    src/timeline/lead_sheet.cpp
    src/timeline/ruler_commands.cpp
    src/timeline/tempo_commands.cpp
    src/timeline/transport_commands.cpp
    src/tracks/group_commands.cpp
    src/tracks/route_commands.cpp
    src/tracks/route_matrix_command.cpp
    src/tracks/track_commands.cpp
    src/tracks/track_duplicate_command.cpp
    src/tracks/track_set_command.cpp
  DEPS supple::model supple::clap-host supple::diagnostics-context supple::audio-file supple::timeline supple::semantic-params-abi
       supple::command-bus supple::lua-bus supple::notation supple::core-params supple::core-analysis
       supple::core-dsp supple::signalsmith-stretch supple::console supple::rack
  PRIVATE_DEPS supple::music-code supple::lua-source supple::diagnostics supple::image-identity supple::rack-stock supple::product-info supple::script-compiler supple::host-commands supple::audio-codecs ${CMAKE_DL_LIBS})

supple_precompile(engine supple/engine/app.h)
supple_hot_sources(src/playrate/playrate_dsp.cpp src/playrate/stretch.cpp src/playback/plan_process.cpp src/playback/plan_stage.cpp src/playback/plan_events.cpp src/playback/plan_takes.cpp)
target_include_directories(engine SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/portaudio-19.7.0/include)
if(APPLE)
  target_sources(engine PRIVATE src/midi/midi_mac.mm)
  set(_midi_objcxx_options -fobjc-arc -std=c++20)
  if(SUPPLE_APPLE_RT_NOEXCEPT_WARNING)
    list(APPEND _midi_objcxx_options -Wno-perf-constraint-implies-noexcept)
  endif()
  set_source_files_properties(src/midi/midi_mac.mm PROPERTIES COMPILE_OPTIONS "${_midi_objcxx_options}")
  target_link_libraries(engine PRIVATE "-framework CoreMIDI" "-framework CoreFoundation")
elseif(WIN32)
  target_sources(engine PRIVATE src/midi/midi_windows.cpp)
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
  target_sources(engine PRIVATE src/devices/jack_backend.cpp src/devices/jack_placement.cpp)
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
  tests/app/test_app.cpp
  tests/app/test_commands.cpp
  tests/app/test_crash_commands.cpp
  tests/app/test_engine_host.cpp
  tests/app/test_latest_job.cpp
  tests/app/test_tempo_places.cpp
  tests/automation/test_app_modulation.cpp
  tests/automation/test_automation_effects.cpp
  tests/automation/test_automation_knobs.cpp
  tests/automation/test_automation_levels.cpp
  tests/automation/test_automation_items.cpp
  tests/automation/test_automation_move.cpp
  tests/automation/test_automation_passes.cpp
  tests/automation/test_automation_write.cpp
  tests/automation/test_modulation_engine.cpp
  tests/devices/test_armed_transitions.cpp
  tests/devices/test_device_transitions.cpp
  tests/devices/test_signal_safety.cpp
  tests/devices/test_sync.cpp
  tests/disk/test_audio_files.cpp
  tests/disk/test_disk_playback.cpp
  tests/disk/test_disk_reader.cpp
  tests/disk/test_media_streams.cpp
  tests/disk/test_plan_media.cpp
  tests/edits/test_audio_warp.cpp
  tests/edits/test_context_commands.cpp
  tests/edits/test_groups.cpp
  tests/edits/test_item_edits.cpp
  tests/edits/test_merged_imports.cpp
  tests/edits/test_merged_steps.cpp
  tests/edits/test_merged_copies.cpp
  tests/edits/test_merged_removals.cpp
  tests/edits/test_merged_values.cpp
  tests/edits/test_quantize_hits.cpp
  tests/edits/test_take_copy.cpp
  tests/edits/test_take_lanes.cpp
  tests/edits/test_taken_steps.cpp
  tests/edits/test_tempo_follow.cpp
  tests/edits/test_track_commands.cpp
  tests/edits/test_track_duplicate.cpp
  tests/edits/test_warped_loops.cpp
  tests/launcher/test_clip_launcher.cpp
  tests/launcher/test_clip_of_item.cpp
  tests/launcher/test_clip_player.cpp
  tests/launcher/test_clip_player_fade_out.cpp
  tests/launcher/test_clip_player_first_note.cpp
  tests/launcher/test_clip_player_follow.cpp
  tests/launcher/test_clip_player_live.cpp
  tests/launcher/test_clip_player_modulation.cpp
  tests/launcher/test_clip_player_rack.cpp
  tests/launcher/test_clip_player_rate.cpp
  tests/launcher/test_clip_player_rate_armed.cpp
  tests/launcher/test_clip_player_rate_chain.cpp
  tests/launcher/test_clip_player_rate_commit.cpp
  tests/launcher/test_clip_player_rate_fades.cpp
  tests/launcher/test_clip_player_rate_held.cpp
  tests/launcher/test_clip_player_rate_live.cpp
  tests/launcher/test_clip_player_rate_presses.cpp
  tests/launcher/test_clip_player_rate_retry.cpp
  tests/launcher/test_clip_player_rate_start.cpp
  tests/launcher/test_clip_player_rate_stretch.cpp
  tests/launcher/test_clip_player_rate_stretch_chain.cpp
  tests/launcher/test_clip_player_rate_trajectory.cpp
  tests/launcher/test_clip_player_rate_trajectory_queued.cpp
  tests/launcher/test_clip_player_rate_wrap.cpp
  tests/launcher/test_clip_player_start.cpp
  tests/launcher/test_clip_player_window.cpp
  tests/launcher/test_clip_switch_seam.cpp
  tests/launcher/test_clip_switches_close.cpp
  tests/launcher/test_clip_windows.cpp
  tests/launcher/test_launch_access.cpp
  tests/launcher/test_launch_capture_kept.cpp
  tests/launcher/test_launch_capture_stretch.cpp
  tests/launcher/test_launch_commit_controls.cpp
  tests/launcher/test_launch_sequence.cpp
  tests/launcher/test_launch_sequence_live.cpp
  tests/launcher/test_launch_sequence_repeat.cpp
  tests/launcher/test_launch_tempo.cpp
  tests/launcher/test_launch_unheard.cpp
  tests/launcher/test_launch_unheard_f6.cpp
  tests/launcher/test_launch_unheard_rate.cpp
  tests/launcher/test_scene_capture.cpp
  tests/launcher/test_warped_clips.cpp
  tests/launcher/test_scene_passes.cpp
  tests/launcher/test_scene_section.cpp
  tests/midi/test_key_pressure.cpp
  tests/midi/test_learn.cpp
  tests/midi/test_midi_bus.cpp
  tests/midi/test_midi_files.cpp
  tests/midi/test_midi_gain.cpp
  tests/midi/test_midi_preview.cpp
  tests/midi/test_midi_turns.cpp
  tests/midi/test_midi_word_routes.cpp
  tests/midi/test_midi_words.cpp
  tests/midi/test_take_instrument.cpp
  tests/midi/test_turn_playback.cpp
  tests/midi/test_turn_routes.cpp
  tests/music/test_music_answers.cpp
  tests/music/test_music_automation_history.cpp
  tests/music/test_music_commands.cpp
  tests/music/test_music_component.cpp
  tests/music/test_music_controllers.cpp
  tests/music/test_music_edits.cpp
  tests/music/test_music_history.cpp
  tests/music/test_music_instrument.cpp
  tests/music/test_music_instrument_words.cpp
  tests/music/test_music_library.cpp
  tests/music/test_music_list.cpp
  tests/music/test_music_module.cpp
  tests/music/test_music_part.cpp
  tests/music/test_music_part_history.cpp
  tests/music/test_music_playing.cpp
  tests/music/test_music_processing.cpp
  tests/music/test_music_rack.cpp
  tests/music/test_music_rack_instrument.cpp
  tests/music/test_music_results.cpp
  tests/music/test_music_revise.cpp
  tests/music/test_music_sampler.cpp
  tests/music/test_music_saved.cpp
  tests/music/test_music_stage_edit.cpp
  tests/music/test_music_transfer.cpp
  tests/music/test_music_travel.cpp
  tests/music/test_music_voice_file.cpp
  tests/music/test_music_voice_revision.cpp
  tests/music/test_music_word_edit.cpp
  tests/playback/test_channel_links.cpp
  tests/playback/test_chase.cpp
  tests/playback/test_compensated_loop.cpp
  tests/playback/test_continuity.cpp
  tests/playback/test_dsp.cpp
  tests/playback/test_edited_controllers.cpp
  tests/playback/test_instrument_joins.cpp
  tests/playback/test_item_change.cpp
  tests/playback/test_item_edges.cpp
  tests/playback/test_loop_seam.cpp
  tests/playback/test_file_joins.cpp
  tests/playback/test_recorded_joins.cpp
  tests/playback/test_warped_joins.cpp
  tests/playback/test_random_rows.cpp
  tests/playback/test_source_key.cpp
  tests/playback/test_meters.cpp
  tests/playback/test_muted_sends.cpp
  tests/playback/test_native_engine.cpp
  tests/playback/test_pdc.cpp
  tests/playback/test_plan_dump.cpp
  tests/playback/test_playrate.cpp
  tests/playback/test_routing_change.cpp
  tests/playback/test_short_loop.cpp
  tests/playback/test_stage_levels.cpp
  tests/playback/test_strips.cpp
  tests/playback/test_take_change.cpp
  tests/playback/test_take_onset.cpp
  tests/playback/test_taps.cpp
  tests/plugins/bridge_patience.cpp
  tests/plugins/test_app_plugin_edits.cpp
  tests/plugins/test_bridge_engine.cpp
  tests/plugins/test_fx_commands.cpp
  tests/plugins/test_instance_pool.cpp
  tests/plugins/test_editor_edits.cpp
    tests/plugins/test_kept_settings.cpp
  tests/plugins/test_key_channels.cpp
    tests/plugins/test_own_values.cpp
  tests/plugins/test_load_overrides.cpp
  tests/plugins/test_mono_plugins.cpp
  tests/plugins/test_plugin_describe.cpp
  tests/plugins/test_plugin_failures.cpp
  tests/plugins/test_plugin_outputs.cpp
  tests/plugins/test_plugin_presets.cpp
  tests/plugins/test_preset_store.cpp
  tests/plugins/test_resting_plugins.cpp
  tests/plugins/test_suspects.cpp
  tests/plugins/test_take_channels.cpp
  tests/plugins/test_wide_oversampling.cpp
  tests/plugins/test_wide_parallel.cpp
  tests/project/test_autosave.cpp
  tests/project/test_autosave_jobs.cpp
  tests/project/test_edit_history.cpp
  tests/project/test_first_save.cpp
  tests/project/test_item_import.cpp
  tests/project/test_media_files.cpp
  tests/project/test_media_stage.cpp
  tests/project/test_merge_names.cpp
  tests/project/test_new_media.cpp
  tests/project/test_paste_history.cpp
  tests/project/test_project_collect.cpp
  tests/project/test_project_media_collect.cpp
  tests/project/test_project_media_locate.cpp
  tests/project/test_project_scripts.cpp
  tests/project/test_recovery.cpp
  tests/project/test_save_job.cpp
  tests/project/test_scratch_session.cpp
  tests/project/test_scripts.cpp
  tests/rack/test_module_library.cpp
  tests/rack/test_patch_edits.cpp
  tests/rack/test_rack_apart.cpp
  tests/rack/test_rack_capture_signal.cpp
  tests/rack/test_rack_clip.cpp
  tests/rack/test_rack_levels.cpp
  tests/rack/test_rack_limits.cpp
  tests/rack/test_rack_links.cpp
  tests/rack/test_rack_patches.cpp
  tests/rack/test_rack_patches_play.cpp
  tests/rack/test_rack_plugin_cables.cpp
  tests/rack/test_rack_plugin_channels.cpp
  tests/rack/test_rack_plugin_key.cpp
  tests/rack/test_rack_recipes.cpp
  tests/rack/test_rack_start.cpp
  tests/rack/test_rack_voices.cpp
  tests/rack/test_racks.cpp
  tests/realtime/test_boundary_pairs.cpp
  tests/realtime/test_idle_hold.cpp
  tests/realtime/test_live_workers.cpp
  tests/realtime/test_page_faults.cpp
  tests/realtime/test_realtime_arming.cpp
  tests/realtime/test_realtime_bridge.cpp
  tests/realtime/test_realtime_device.cpp
  tests/realtime/test_realtime_lookahead.cpp
  tests/realtime/test_realtime_loop.cpp
  tests/realtime/test_realtime_midi.cpp
  tests/realtime/test_realtime_mix.cpp
  tests/realtime/test_realtime_monitoring.cpp
  tests/realtime/test_realtime_plans.cpp
  tests/realtime/test_realtime_played.cpp
  tests/realtime/test_realtime_played_racks.cpp
  tests/realtime/test_realtime_playrate.cpp
  tests/realtime/test_realtime_plugins.cpp
  tests/realtime/test_realtime_start.cpp
  tests/realtime/test_realtime_threaded.cpp
  tests/realtime/test_realtime_threads.cpp
  tests/realtime/test_realtime_told.cpp
  tests/realtime/test_realtime_transport.cpp
  tests/realtime/test_realtime_wakes.cpp
  tests/recording/test_heard_passes.cpp
  tests/recording/test_linked_files.cpp
  tests/recording/test_overdub_controllers.cpp
  tests/recording/test_realtime_recording.cpp
  tests/recording/test_record_playrate.cpp
  tests/recording/test_record_start.cpp
  tests/recording/test_record_targets.cpp
  tests/recording/test_recorded_over.cpp
  tests/recording/test_punch_by_hand.cpp
  tests/recording/test_recorded_through_merges.cpp
  tests/recording/test_recorded_together.cpp
  tests/recording/test_recording_commit.cpp
  tests/recording/test_recording_edits.cpp
  tests/recording/test_recording_shutdown.cpp
  tests/recording/test_recording_takes.cpp
  tests/recording/test_song_map.cpp
  tests/recording/test_take_comp.cpp
  tests/recording/test_take_stack.cpp
  tests/render/test_audition.cpp
  tests/render/test_freeze.cpp
  tests/render/test_mix_edits.cpp
  tests/render/test_offline.cpp
  tests/render/test_offline_bridge.cpp
  tests/render/test_plugin_quality.cpp
  tests/render/test_print_row.cpp
  tests/render/test_prints_together.cpp
  tests/render/test_render.cpp
  tests/render/test_render_audition.cpp
  tests/render/test_render_commands.cpp
  tests/render/test_render_chain.cpp
  tests/render/test_render_performance.cpp
  tests/render/test_render_registry.cpp
  tests/realtime/test_workers.cpp)
if(_engine_linux_tests)
  list(APPEND _engine_test_sources
    tests/devices/test_jack.cpp tests/devices/test_jack_placement.cpp tests/realtime/test_runtime_protection.cpp)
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
  tests/app/command_fixtures.cpp
  tests/disk/disk_audio.cpp
  ${PROJECT_SOURCE_DIR}/host/clap-host/tests/shared_page.cpp
  tests/playback/native_cpus.cpp
  tests/playback/native_files.cpp
  tests/playback/native_threads.cpp
  tests/playback/plan_dump.cpp)
target_include_directories(engine.tests PRIVATE src tests ${PROJECT_SOURCE_DIR}/tests/fuzz)
# The crash.* commands' tests write sample reports with the diagnostics library.
target_link_libraries(engine.tests PRIVATE supple::diagnostics supple::host-commands supple::image-identity)
supple_precompile(engine.tests doctest/doctest.h supple/engine/app.h)
add_dependencies(engine.tests clap-host-fixtures clap-host-preset-fixture clap-host-vst3-fixtures clap-scan-hang
                 ${PRODUCT_SLUG}-bridge)
if(SUPPLE_BUILD_PLUGINS)
  add_dependencies(engine.tests plugin-player plugin-cirrus plugin-cairn plugin-rill plugin-linden plugin-sundog
                   plugin-eddy plugin-estuary plugin-scree plugin-cornice script-export-kit)
endif()
target_compile_definitions(engine.tests PRIVATE FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>"
                           FIXTURE_PRESETS_PATH="$<TARGET_FILE:clap-host-preset-fixture>"
                           FIXTURE_VST3_PATH="${CMAKE_BINARY_DIR}/host/clap-host/test-vst3.vst3"
                           SCAN_HANG_PATH="$<TARGET_FILE:clap-scan-hang>"
                           BRIDGE_PATH="$<TARGET_FILE:${PRODUCT_SLUG}-bridge>"
                           STOCK_CLAP_DIR="${CMAKE_BINARY_DIR}/plugins/clap"
                           SUPPLE_SCRIPT_EXAMPLES="${PROJECT_SOURCE_DIR}/plugins/suite/examples"
                           SUPPLE_RACK_RECIPES="${PROJECT_SOURCE_DIR}/docs/guides/rack-recipes.md"
                           SAVED_MUSIC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/saved_music"
                           REPOSITORY_DIR="${PROJECT_SOURCE_DIR}"
                           SUPPLE_EDITORS=$<BOOL:${SUPPLE_BUILD_GUI}>)
# These take minutes under TSan or on a Windows runner, past the presets' 600 s on a busy
# machine. Clang's presets run them; the GCC preset need only compile them.
foreach(_long armed_transitions boundary_pairs clip_player_rate clip_player_rate_chain clip_player_rate_fades
        clip_player_rate_presses clip_player_rate_retry clip_player_rate_stretch clip_player_rate_stretch_chain
        clip_player_rate_trajectory clip_player_rate_trajectory_queued clip_player_rate_wrap compensated_loop
        device_transitions edited_controllers item_change launch_capture_stretch launch_sequence
        launch_sequence_live launch_sequence_repeat module_library realtime_playrate record_playrate
        resting_plugins take_change take_onset)
  set_tests_properties(engine.tests.test_${_long} PROPERTIES TIMEOUT 1200 LABELS "engine;rt;gcc-skip")
endforeach()
# Again with every source of audio read from the disk, a few hundred frames at a
# time (tests/disk/disk_audio.cpp): what these expect holds however audio is played,
# and no page may be missing when it is.
foreach(_audio armed_transitions audio_warp clip_player clip_player_fade_out clip_player_live clip_player_rate
        clip_player_rate_stretch device_transitions file_joins freeze launch_unheard_f6 loop_seam offline playrate
        realtime_mix realtime_plans recorded_together take_comp warped_clips warped_loops)
  add_test(NAME engine.disk-audio.${_audio}
    COMMAND engine.tests "-sf=*/test_${_audio}.cpp,*\\test_${_audio}.cpp")
  set_tests_properties(engine.disk-audio.${_audio} PROPERTIES LABELS "engine;rt;gcc-skip" TIMEOUT 1200
    ENVIRONMENT "SUPPLE_TEST_DISK_AUDIO=1;RTSAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=print_stacktrace=1"
    FAIL_REGULAR_EXPRESSION "test cases: +0 [|];disk-audio: a gap;disk-audio: 0 pages")
endforeach()
# Only Linux builds locally: this catches a POSIX-only header or call, or the
# JACK fixtures, outside a conditional in the portable list before native CI.
add_test(NAME engine.portable-sources
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/portable_sources.py ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(engine.portable-sources PROPERTIES LABELS engine)

if(_engine_linux_tests)
  # A stand-in libjack: the JACK backend is tested without a server or device.
  add_library(engine-fake-jack MODULE tests/devices/fake_jack.cpp)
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
  target_include_directories(${name}.tests PRIVATE src tests)
  if(ARG_FIXTURES)
    target_compile_definitions(${name}.tests PRIVATE FIXTURE_CLAP_PATH="$<TARGET_FILE:clap-host-fixtures>")
    add_dependencies(${name}.tests clap-host-fixtures)
  endif()
  supple_target_defaults(${name}.tests)
  add_test(NAME ${name}.tests COMMAND ${name}.tests)
  set_tests_properties(${name}.tests PROPERTIES LABELS "engine;rt")
endfunction()

engine_test_program(engine-command-inputs SOURCES tests/app/test_command_inputs.cpp
                    DEPS supple::engine supple::control-protocol)
engine_test_program(engine-dsp-link SOURCES tests/playback/test_dsp_link.cpp DEPS supple::core-dsp supple::script-runtime)
# No device or plug-in, so it runs whole under RTSan.
engine_test_program(engine-playrate-dsp SOURCES tests/playback/test_playrate_dsp.cpp)
engine_test_program(engine-portaudio FIXTURES SOURCES
  tests/devices/test_hardware_midi.cpp
  tests/midi/test_midi_output.cpp
  tests/devices/test_portaudio.cpp)
target_include_directories(engine-portaudio.tests SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/portaudio-19.7.0/include)

# Long seeded runs, and one test per journal in the corpus (tests/fuzz/README.md).
engine_test_program(engine-plan-soak FIXTURES SOURCES tests/playback/test_plan_soak.cpp tests/playback/plan_dump.cpp
  tests/playback/test_random_songs.cpp tests/playback/random_song.cpp)
set(_soak_environment "RTSAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
set_tests_properties(engine-plan-soak.tests PROPERTIES LABELS "engine;rt;gcc-skip" TIMEOUT 1200 COST 90
  ENVIRONMENT "${_soak_environment}")
file(GLOB _soak_replays CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tests/fuzz/plan-soak-corpus/*.jsonl)
foreach(_replay ${_soak_replays})
  get_filename_component(_name ${_replay} NAME_WE)
  # The other tests of the program don't read the journal.
  add_test(NAME engine-plan-soak.replay.${_name} COMMAND engine-plan-soak.tests "-tc=seeded plan-swap soak*")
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
  target_sources(engine.tests PRIVATE tests/playback/test_bench.cpp bench/session.cpp)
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
