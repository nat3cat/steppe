# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
supple_add_library(model
  SOURCES
    src/audio_warp.cpp
    src/automation.cpp
    src/comp.cpp
    src/context.cpp
    src/follow.cpp
    src/freeze.cpp
    src/groups.cpp
    src/heal.cpp
    src/ids.cpp
    src/item_edits.cpp
    src/item_time.cpp
    src/launcher.cpp
    src/migration.cpp
    src/music_recipe.cpp
    src/note_turns.cpp
    src/project_file.cpp
    src/project_json.cpp
    src/project_repair.cpp
    src/render_settings.cpp
    src/schemas.cpp
    src/session.cpp
    src/session_check.cpp
    src/session_diff.cpp
    src/session_edits.cpp
    src/session_queries.cpp
    src/strips.cpp
    src/take_copy.cpp
    src/take_owner.cpp
    src/version_objects.cpp
    src/versions.cpp
    src/versions_budget.cpp
    src/versions_merge.cpp
    src/versions_saved.cpp
  DEPS supple::core-base supple::core-json supple::core-schema supple::midi supple::harmony supple::timeline supple::sync)
supple_precompile(model supple/model/session.h)
if(SUPPLE_BUILD_TESTS)
  supple_add_tests(model SOURCES
    tests/test_audio_warp.cpp
    tests/test_context.cpp
    tests/test_follow.cpp
    tests/test_freeze.cpp
    tests/test_groups.cpp
    tests/test_launcher.cpp
    tests/test_migration.cpp
    tests/test_model.cpp
    tests/test_modulation.cpp
    tests/test_music_recipe.cpp
    tests/test_note_turns.cpp
    tests/test_racks.cpp
    tests/test_session_edits.cpp
    tests/test_take_owner.cpp
    tests/test_versions.cpp)
endif()
