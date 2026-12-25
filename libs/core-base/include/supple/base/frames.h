// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Sound of any length, held or not: where it is read from and where it goes, a
// run of frames at a time. Planar float, one pointer per channel. Main and
// worker threads only; one thread at a time.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "supple/base/result.h"

namespace supple {

class FrameSource {
  public:
    virtual ~FrameSource() = default;
    virtual double sampleRate() const = 0;
    virtual std::size_t channels() const = 0;
    virtual std::int64_t frames() const = 0;
    // Frames [first, first + count), which lie within frames(). The same frames
    // are the same samples at every read.
    virtual Status read(std::int64_t first, std::size_t count, float* const* out) = 0;

    double seconds() const {
        return sampleRate() > 0 ? static_cast<double>(frames()) / sampleRate() : 0.0;
    }
};

class FrameSink {
  public:
    virtual ~FrameSink() = default;
    // Once, before the first frame: what comes, and at most how many frames of it.
    virtual Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) = 0;
    virtual Status write(const float* const* in, std::size_t count) = 0;
};

// Room for a run of frames.
class FrameBlock {
  public:
    static constexpr std::size_t kRun = 16384;
    explicit FrameBlock(std::size_t channels, std::size_t frames = kRun)
        : frames_(frames), samples_(channels * frames) {
        for (std::size_t c = 0; c < channels; ++c)
            channels_.push_back(samples_.data() + c * frames);
    }
    FrameBlock(const FrameBlock&) = delete;
    FrameBlock& operator=(const FrameBlock&) = delete;
    std::size_t frames() const { return frames_; }
    std::size_t channels() const { return channels_.size(); }
    float* const* data() { return channels_.data(); }
    float* channel(std::size_t c) { return channels_[c]; }

  private:
    std::size_t frames_;
    std::vector<float> samples_;
    std::vector<float*> channels_;
};

// Calls `use(float* const* channels, std::size_t count)`, a Status, with every
// frame of the source in order. The samples are its own to change.
template <class Use>
Status forEachRun(FrameSource& source, Use use, std::size_t run = FrameBlock::kRun) {
    FrameBlock block(source.channels(), run);
    for (std::int64_t at = 0; at < source.frames();) {
        const auto count = static_cast<std::size_t>(
            std::min<std::int64_t>(static_cast<std::int64_t>(run), source.frames() - at));
        if (auto got = source.read(at, count, block.data()); !got) return got;
        if (auto used = use(block.data(), count); !used) return used;
        at += static_cast<std::int64_t>(count);
    }
    return {};
}

// All of a source into a sink.
inline Status copyFrames(FrameSource& from, FrameSink& to) {
    if (auto begun = to.begin(from.sampleRate(), from.channels(), from.frames()); !begun)
        return begun;
    return forEachRun(from,
                      [&](float* const* in, std::size_t count) { return to.write(in, count); });
}

}  // namespace supple
