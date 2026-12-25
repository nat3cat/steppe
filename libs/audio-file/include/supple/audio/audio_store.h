// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio that is made before it is read: a short sound is held, a longer one
// goes to a scratch file (docs/specs/disk-audio.md). Main and worker threads,
// one at a time.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <system_error>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/frames.h"

namespace supple::audio {

// Audio that is held, as a source. It borrows `data`.
class HeldAudio final : public FrameSource {
  public:
    explicit HeldAudio(const AudioData& data) : data_(data) {}
    double sampleRate() const override { return data_.sampleRate; }
    std::size_t channels() const override { return data_.channelCount(); }
    std::int64_t frames() const override { return static_cast<std::int64_t>(data_.frames()); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override;

  private:
    const AudioData& data_;
};

// Appends to audio that is held.
class AudioDataSink final : public FrameSink {
  public:
    explicit AudioDataSink(AudioData& data) : data_(data) {}
    Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) override;
    Status write(const float* const* in, std::size_t count) override;

  private:
    AudioData& data_;
};

class AudioStore final : public FrameSource, public FrameSink {
  public:
    // Up to this many samples, all channels together, are held (64 MiB).
    static constexpr std::int64_t kHeld = std::int64_t{1} << 24;

    // `folder` is where a scratch file would go; it is made when it is needed.
    explicit AudioStore(std::filesystem::path folder, std::int64_t held = kHeld);
    AudioStore(AudioStore&&) noexcept = default;
    AudioStore& operator=(AudioStore&&) noexcept = default;

    double sampleRate() const override { return held_.sampleRate; }
    std::size_t channels() const override { return held_.channels.size(); }
    std::int64_t frames() const override { return frames_; }
    Status read(std::int64_t first, std::size_t count, float* const* out) override;

    Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) override;
    // "file.write" when the disk has no room for it.
    Status write(const float* const* in, std::size_t count) override;
    // All of `more` after its own frames. It has as many channels.
    Status append(FrameSource& more);

    bool onDisk() const { return file_ != nullptr; }

  private:
    struct Close {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };
    Status spill();
    Status put(const float* const* in, std::size_t count);
    Status failed(std::error_code why) const;

    std::filesystem::path folder_;
    std::int64_t most_;
    AudioData held_;  // its samples until they are on the disk
    std::int64_t frames_ = 0;
    std::unique_ptr<std::FILE, Close> file_;
    std::int64_t at_ = -1;  // the frame the stream stands before; -1: unknown
    std::vector<float> run_;
};

// A whole file into a sink, as readAudio decodes it.
Result<DecodedAudio> decodeTo(FrameSink& to, const std::filesystem::path& path,
                              std::function<bool()> stop = {});

// A file as a source, as readAudio decodes it: read where it is, or, where the
// format has to be decoded from its start, decoded into `room` first.
Result<std::unique_ptr<FrameSource>> openAudio(const std::filesystem::path& path, AudioStore room,
                                               std::function<bool()> stop = {});

// All of a source, held.
Result<AudioData> readAll(FrameSource& source);

}  // namespace supple::audio
