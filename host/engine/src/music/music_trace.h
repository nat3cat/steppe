// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/engine/music_results.h>
#include <supple/music/trace.h>

namespace supple::engine::music_code {
music_results::Turn describeTurn(const music::Turn& turn);

// A page of stages with one shared time axis. The caller adds event or key
// metadata in exactly the form used by the solo or key preview. Pass
// the score for an annotated page with both ends of each connection.
music_results::Trace describePath(const music::Trace& trace, bool detail, int first, int limit,
                                  const music::Score* connections, std::string_view source);
}  // namespace supple::engine::music_code
