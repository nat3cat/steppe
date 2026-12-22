// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A compiled score as music.check, music.preview and music.trace report it.
#pragma once
#include <supple/engine/music_results.h>

#include "music/music_request.h"

namespace supple::engine::music_code {
music_results::Turns describeTurns(const music::Score& score,
                                   const std::vector<music::Turn>& turns);
music_results::Event describeEvent(const music::Score& score, size_t index);
music_results::Keyboard describeKeyboard(const music::Keyboard& keys);
// What a Check or Preview says of the score. `at` and `outline` add a
// check's strikes at a beat and its list of events.
template <class Report>
Status describe(Report& out, const Request& work, const music::Score& score,
                std::optional<double> at = {}, bool outline = false);
// The key a Preview or Trace struck.
template <class Report>
void describeKey(Report& report, const music::Score& score, const music::KeyPress& key);
}  // namespace supple::engine::music_code
