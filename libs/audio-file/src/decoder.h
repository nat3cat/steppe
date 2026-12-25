// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: a sound file decoded a run of frames at a time, without holding it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>

#include "supple/audio/audio_file.h"

namespace supple::audio::detail {

// One decoder behind one signature. Read in order, it gives readAudio's frames,
// sample for sample, in every format.
class Decoder {
  public:
    // Errors as readAudioHead's, without the file's name.
    static Result<std::unique_ptr<Decoder>> open(const std::filesystem::path& path);
    virtual ~Decoder() = default;

    Container container = Container::Unknown;
    unsigned channels = 0;
    double rate = 0;
    // The frames the header gives, but no more than two a byte, the most any
    // encoding stores (0: it does not say, MP3).
    std::uint64_t declared = 0;
    // A WAV whose data chunk declares more than the file holds.
    bool truncated = false;
    // Every frame has the same size in the file, so that seek() works and
    // `declared` is exact.
    bool fixedFrames = false;

    // The frames a caller asks for at a time where that matters: dr_flac's
    // answer after a damaged frame depends on where its reads fall, and these are
    // readAudio's. 0: any number.
    std::uint64_t step() const {
        return container == Container::Flac ? std::max<std::uint64_t>(1, 4096 / channels) : 0;
    }
    // Up to `frames` interleaved frames into `out`; how many there were.
    virtual std::uint64_t read(std::uint64_t frames, float* out) = 0;
    // The next frame to read. Only with fixedFrames, and at most `declared`.
    virtual bool seek(std::uint64_t) { return false; }
    // The open file, to tell whether it was changed meanwhile.
    virtual std::FILE* file() const = 0;
};

}  // namespace supple::audio::detail
