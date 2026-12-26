// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio that had to be converted before it can be read from the middle: decoded
// FLAC and MP3, stretches, warps. It is written once, as float WAV, into a folder
// of the user's cache, which keeps what was used last and may be deleted at any
// time (docs/specs/disk-audio.md).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "supple/audio/wav_stream.h"
#include "supple/base/result.h"

namespace supple::engine::detail {

struct AudioFileLimits {
    // What the folder may hold, never more than half of what the disk could
    // give it, and what the disk keeps free.
    std::uint64_t bytes = std::uint64_t{16} << 30;
    std::uint64_t spare = std::uint64_t{1} << 30;
};

// One converted file in use. While any copy lives, no process removes it.
using AudioFile = std::shared_ptr<const std::filesystem::path>;

class AudioFiles {
  public:
    // An empty folder makes nothing: "media.cache".
    explicit AudioFiles(std::filesystem::path folder, AudioFileLimits limits = {});
    // The user's.
    static std::filesystem::path userFolder();
    // Where the file for a name is kept.
    std::filesystem::path pathOf(const std::string& name) const;

    struct Output {
        audio::WavStreamWriter writer;
        std::filesystem::path path;
        Status open(double sampleRate, std::size_t channels);
    };
    // Opens and writes every output, one for each name from the first on.
    using Make = std::function<Status(std::span<Output> outputs)>;
    // The files for these names, made if one is missing; they hold about `bytes`
    // together. A name says everything the samples depend on. "media.cache" when
    // they cannot be written, else `make`'s own error. Those after the first `needed` are
    // made along with these if there is room, and are not returned.
    Result<std::vector<AudioFile>> files(std::span<const std::string> names, std::uint64_t bytes,
                                         const Make& make, std::size_t needed = SIZE_MAX);
    // `file` turned out not to hold what it was written with.
    void discard(const AudioFile& file);

  private:
    void prune(std::uint64_t incoming);

    std::filesystem::path folder_;
    AudioFileLimits limits_;
};

}  // namespace supple::engine::detail
