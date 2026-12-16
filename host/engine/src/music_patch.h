// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/result.h>
#include <supple/json/value.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace supple::engine::music_code {

struct Replacement {
    std::string before, after;
    std::optional<int> line, column;
};

// All addresses refer to the same version of the source, as read from
// music.get or music.trace. No replacement can match another edit's output.
Result<std::string> patch(std::string_view source, std::span<const Replacement> edits);

// Include each short line visible on this page once. Keep a pathological
// single-line program from overwhelming the measurements.
void explainLines(json::Value& trace, std::string_view source);
}  // namespace supple::engine::music_code
