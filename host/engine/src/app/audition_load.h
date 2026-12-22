// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include "app/latest_job.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/audition.h"

namespace supple::engine {
// `data`'s first two channels at the device's `rate`, as the engine plays
// them, once or looping. Off the audio thread.
Result<std::shared_ptr<const AuditionVoice>> auditionVoice(audio::AudioData data, double rate,
                                                           bool loop = false);

struct AuditionFile {
    std::filesystem::path path;
    std::int64_t maxFrames = 0;  // at the file's rate
    double rate = 48000;         // the device's
};
// The file's start, its first two channels. `stop` is asked between chunks, with the file open.
Result<std::shared_ptr<const AuditionVoice>> loadAudition(const AuditionFile& file,
                                                          const std::function<bool()>& stop);
using AuditionLoadJob = LatestJob<AuditionFile, Result<std::shared_ptr<const AuditionVoice>>>;
}  // namespace supple::engine
