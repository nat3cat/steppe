// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/trace.h>

namespace supple::engine::music_code {
json::Value describeTurn(const music::Turn& turn);

// A page of stages with one shared time axis. The caller adds event or key
// metadata in exactly the form used by the solo or key preview.
json::Value describePath(const music::Trace& trace, bool detail, int first, int limit);
}  // namespace supple::engine::music_code
