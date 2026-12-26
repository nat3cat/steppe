// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include "app/latest_job.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/audition.h"

namespace supple::engine {
namespace detail {
class DiskReader;
}

// `data`'s first two channels at the device's `rate`, as the engine plays
// them, once or looping. Off the audio thread.
Result<std::shared_ptr<const AuditionVoice>> auditionVoice(audio::AudioData data, double rate,
                                                           bool loop = false);

struct AuditionFile {
    std::filesystem::path path;
    std::int64_t frames = 0;  // as inspect() says; 0: it does not know
    double start = 0;         // where it begins, in seconds
    double rate = 48000;      // the device's
    std::shared_ptr<detail::DiskReader> reader;
    // The file at that rate, when it is open already: a place in what plays.
    std::shared_ptr<detail::DiskStream> stream = {};
};
// The file as the engine plays it, once its first seconds are in memory. `stop` is
// asked while it waits for them: "audio.cancelled".
Result<std::shared_ptr<const AuditionVoice>> loadAudition(const AuditionFile& file,
                                                          const std::function<bool()>& stop);
using AuditionLoadJob = LatestJob<AuditionFile, Result<std::shared_ptr<const AuditionVoice>>>;
}  // namespace supple::engine
