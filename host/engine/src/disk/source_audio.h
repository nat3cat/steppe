// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio an item, a clip or a frozen track plays: held in memory, or read
// from the disk a page at a time (docs/specs/disk-audio.md). Immutable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "disk/disk_reader.h"
#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

class SourceAudio {
  public:
    // `content` names the samples (contentId): two sources of one content play
    // alike, held or not. 0: nothing else has them.
    explicit SourceAudio(std::shared_ptr<const audio::AudioData> held, std::uint64_t content = 0);
    SourceAudio(std::shared_ptr<DiskStream> stream, double sampleRate, bool truncated,
                std::uint64_t content = 0);

    double sampleRate() const { return sampleRate_; }
    std::size_t channels() const SUPPLE_RT { return channels_; }
    std::int64_t frames() const SUPPLE_RT { return frames_; }
    bool empty() const SUPPLE_RT { return channels_ == 0 || frames_ == 0; }
    bool truncated() const { return truncated_; }
    std::uint64_t content() const SUPPLE_RT { return content_; }

    // One of the two.
    const std::shared_ptr<const audio::AudioData>& held() const { return held_; }
    const std::shared_ptr<DiskStream>& stream() const { return stream_; }

    using Run = DiskStream::Run;
    // The samples together around a frame that lies in the audio.
    Run run(std::size_t channel, std::int64_t frame, Miss miss) const SUPPLE_RT {
        if (held_) return {held_->channels[channel].data(), 0, frames_};
        return stream_->run(channel, frame, miss);
    }
    float sample(std::size_t channel, std::int64_t frame, Miss miss) const SUPPLE_RT {
        const Run run = this->run(channel, frame, miss);
        return run.data ? run.data[frame - run.from] : 0.f;
    }
    // Copies frames [first, first + count), silent outside the audio. Not for
    // audio threads: it may wait for the disk.
    Status read(std::int64_t first, std::size_t count, float* const* out) const;

  private:
    std::shared_ptr<const audio::AudioData> held_;
    std::shared_ptr<DiskStream> stream_;
    double sampleRate_ = 0;
    std::size_t channels_ = 0;
    std::int64_t frames_ = 0;
    bool truncated_ = false;
    std::uint64_t content_ = 0;
};

// Whether both play the same samples.
inline bool sameAudio(const std::shared_ptr<const SourceAudio>& a,
                      const std::shared_ptr<const SourceAudio>& b) SUPPLE_RT {
    return a == b || (a && b && a->content() != 0 && a->content() == b->content());
}

// A number that stands for `name`, never 0.
std::uint64_t contentId(std::string_view name);

}  // namespace supple::engine::detail
