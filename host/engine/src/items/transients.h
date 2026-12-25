// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <vector>

#include "supple/audio/audio_file.h"
namespace supple::engine {
// Where notes and hits begin, in seconds. `cancelled`, asked throughout, ends it with
// "job.cancelled".
Result<std::vector<double>> detectTransients(const audio::AudioData&, double sensitivity,
                                             const std::function<bool()>& cancelled = {});
// The same of a file's audio, which is never held: it may be of any length.
Result<std::vector<double>> detectFileTransients(const std::filesystem::path& file,
                                                 double sensitivity,
                                                 const std::function<bool()>& cancelled = {});
}  // namespace supple::engine
