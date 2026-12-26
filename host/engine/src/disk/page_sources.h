// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where a stream's pages come from: a file, and a file at another rate.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "disk/disk_reader.h"
#include "supple/audio/audio_file.h"
#include "supple/dsp/dsp.h"

namespace supple::engine::detail {

// Whether `path` was under `from`; then it is under `to`.
bool follow(std::filesystem::path& path, const std::filesystem::path& from,
            const std::filesystem::path& to);

// A file as readAudio decodes it. It has to hold the audio it was opened for: a
// file that changed fails ("engine.media_changed"), unless its content is
// `trusted` to be the same (its hash names it), when only its shape is compared.
class FilePages final : public PageSource {
  public:
    // Looks at what it holds, and leaves it closed until the first read();
    // "audio.sequential" for a format that cannot be read from the middle.
    static Result<std::unique_ptr<FilePages>> open(std::filesystem::path path, bool trusted);

    double sampleRate() const { return sampleRate_; }
    std::size_t channels() const { return channels_; }
    std::int64_t frames() const { return frames_; }
    bool truncated() const { return truncated_; }
    const std::string& identity() const { return identity_; }
    bool holdsFile() const { return file_.has_value(); }

    Status read(std::int64_t first, std::size_t count, float* const* out) override;
    void close() override { file_.reset(); }
    void moved(const std::filesystem::path& from, const std::filesystem::path& to) override;

  private:
    FilePages(std::filesystem::path path, bool trusted)
        : path_(std::move(path)), trusted_(trusted) {}
    Status reopen();

    std::filesystem::path path_;
    bool trusted_;
    std::string identity_;
    double sampleRate_ = 0;
    std::size_t channels_ = 0;
    std::int64_t frames_ = 0;
    bool truncated_ = false;
    std::optional<audio::FrameReader> file_;
};

// The first two channels of a file of any format, for listening to it: FLAC, MP3 and Ogg
// Vorbis are read as they are. Its length is the caller's to know (audio::inspect).
class ListenPages final : public PageSource {
  public:
    static constexpr int kChannels = 2;
    // Leaves it closed until the first read(). "audio.open", "audio.format".
    static Result<std::unique_ptr<ListenPages>> open(std::filesystem::path path);

    double sampleRate() const { return sampleRate_; }
    std::size_t channels() const { return channels_; }
    // How long it says it is. If it ends well before that it was cut off, and reading
    // on fails: "audio.truncated".
    void lasts(std::int64_t frames) { frames_ = frames; }

    Status read(std::int64_t first, std::size_t count, float* const* out) override;
    void stop(bool now) override { stop_.store(now, std::memory_order_relaxed); }
    void close() override { file_.reset(); }
    void moved(const std::filesystem::path& from, const std::filesystem::path& to) override;

  private:
    explicit ListenPages(std::filesystem::path path) : path_(std::move(path)) {}

    std::filesystem::path path_;
    double sampleRate_ = 0;
    std::size_t channels_ = 0;
    std::int64_t frames_ = 0;
    std::atomic<bool> stop_{false};
    std::optional<audio::SeekReader> file_;
};

// Another source at `targetRate`, as audio::resample gives it, sample for sample.
class ResampledPages final : public PageSource {
  public:
    ResampledPages(std::unique_ptr<PageSource> input, std::size_t channels, std::int64_t frames,
                   double sourceRate, double targetRate);
    std::int64_t frames() const { return resampler_.frames(); }

    Status read(std::int64_t first, std::size_t count, float* const* out) override;
    void stop(bool now) override { input_->stop(now); }
    void close() override { input_->close(); }
    void moved(const std::filesystem::path& from, const std::filesystem::path& to) override {
        input_->moved(from, to);
    }

  private:
    std::unique_ptr<PageSource> input_;
    dsp::WindowedResampler resampler_;
    std::vector<std::vector<float>> scratch_;
    std::vector<float*> pointers_;
};

}  // namespace supple::engine::detail
