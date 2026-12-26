// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: pitch-preserving time-stretch of a whole media file (main
// thread). Used by the media cache for takes with `preserve_pitch` and the
// stretch pitch mode (playrate.md); not a public interface.
#pragma once
#include <functional>

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/model/audio_warp.h"

namespace supple::engine {

// `in` stretched to `in.frames() / playrate` frames at its own rate, with the
// pitch preserved and transposed by `pitchSemitones`. Deterministic: the same
// input and parameters always give the same samples (the stretch's phase
// randomization is seeded), so a media variant is identical in every cache.
Result<audio::AudioData> stretchAudio(const audio::AudioData& in, double playrate,
                                      double pitchSemitones);

// Audio too long to hold, read and written a run at a time. `read` gives silence
// outside [0, frames), or goes round them if the audio `loops`.
struct FrameInput {
    double sampleRate = 0;
    std::size_t channels = 0;
    std::int64_t frames = 0;
    std::function<Status(std::int64_t first, std::size_t count, float* const* out)> read;
    bool loops = false;
};
// Takes the next frames, one pointer per channel.
using FrameOutput = std::function<Status(const float* const* channels, std::size_t count)>;

// How many frames stretchAudio gives.
std::int64_t stretchedFrames(std::int64_t frames, double playrate);
// The same for a source stretchAudio cannot take, of any length. Its samples are
// its own: the two place their blocks differently.
Status stretchLong(const FrameInput& in, double playrate, double pitchSemitones,
                   const FrameOutput& out, const std::function<bool()>& cancelled = {});

// Offline preparation only. All bundle channels share one synthesis state. A loop
// is stretched on over its seam, so no pass begins with a phase of its own. A take that
// doesn't keep its pitch is read as a tape.
Status warpFrames(const FrameInput& in, const model::Take& mapping, std::int64_t frames,
                  const FrameOutput& out, const std::function<bool()>& cancelled = {});
// The same with both held.
Result<audio::AudioData> warpAudio(const audio::AudioData& in, const model::Take& mapping,
                                   std::size_t frames, const std::function<bool()>& cancelled = {});

}  // namespace supple::engine
