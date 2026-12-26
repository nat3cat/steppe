// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: a sound file decoded a run of frames at a time, without holding it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>

#include "supple/audio/audio_file.h"

namespace supple::audio::detail {

// One decoder behind one signature. Read in order, it gives readAudio's frames,
// sample for sample, in every format.
class Decoder {
  public:
    // Errors as readAudioHead's, without the file's name. Once `stop` is set the file
    // seems to end wherever it is read next.
    static Result<std::unique_ptr<Decoder>> open(const std::filesystem::path& path,
                                                 const std::atomic<bool>* stop = nullptr);
    // It borrows `bytes`.
    static Result<std::unique_ptr<Decoder>> open(std::span<const std::uint8_t> bytes);
    virtual ~Decoder() = default;

    Container container = Container::Unknown;
    unsigned channels = 0;
    double rate = 0;
    // The frames the header gives (0: it does not say, as in MP3). Only a fixed
    // frame size makes it more than a claim.
    std::uint64_t declared = 0;
    // Frames to make room for: the claim, as far as the size of the file makes it
    // likely.
    std::uint64_t likely() const { return std::min(declared, 2 * bytes); }
    std::uint64_t bytes = 0;  // of the file
    // A WAV or AIFF whose header declares more than the file holds.
    bool truncated = false;
    int bitsPerSample = 0;  // WAV and AIFF
    bool floatSamples = false;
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
    // The same in any format, by the format's own index. The samples from there on
    // are those of reading in order, except in a damaged file, where the two count
    // differently. False where that is not possible, which it always is for 0: the
    // decoder is then at no defined frame until the next jump.
    virtual bool jump(std::uint64_t frame) = 0;
    // The open file, to tell whether it was changed meanwhile; null for bytes.
    virtual std::FILE* file() const = 0;
    // Whether the end of its frames was an error of the disk.
    bool failed() const { return file() && std::ferror(file()); }
};

}  // namespace supple::audio::detail
