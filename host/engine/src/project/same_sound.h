// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which files hold the same sound at the same time, as the microphones of one recording do
// (docs/specs/session-model.md#media).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "supple/base/result.h"

namespace supple::engine {

struct SoundFile {
    std::filesystem::path path;
    double sampleRate = 0;
    std::int64_t frames = 0;
    std::optional<std::uint64_t> timeReference = {};  // audio::FileInfo
    bool known = false;                               // two such files are not compared
};

// The pairs of files that hold the same sound, as places in `files`, the lower first. Compared are
// those that can be of one recording by what their headers say: at one rate, they began at the same
// time or, where one doesn't say when, are as long to the frame. A file that can't be read holds no
// sound. Reads some of each, on any thread. `step` hears how far it is, 0 to 1, and stops it by
// returning false ("file.cancelled").
using FilePair = std::pair<std::size_t, std::size_t>;
Result<std::vector<FilePair>> filesOfOneSound(const std::vector<SoundFile>& files,
                                              const std::function<bool(double)>& step);

}  // namespace supple::engine
