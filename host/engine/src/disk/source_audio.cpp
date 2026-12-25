// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/source_audio.h"

#include <algorithm>

#include "supple/base/sha256.h"

namespace supple::engine::detail {

SourceAudio::SourceAudio(std::shared_ptr<const audio::AudioData> held, std::uint64_t content)
    : held_(std::move(held)),
      sampleRate_(held_->sampleRate),
      channels_(held_->channelCount()),
      frames_(static_cast<std::int64_t>(held_->frames())),
      truncated_(held_->truncated),
      content_(content) {}

SourceAudio::SourceAudio(std::shared_ptr<DiskStream> stream, double sampleRate, bool truncated,
                         std::uint64_t content)
    : stream_(std::move(stream)),
      sampleRate_(sampleRate),
      channels_(stream_->channels()),
      frames_(stream_->frames()),
      truncated_(truncated),
      content_(content) {}

Status SourceAudio::read(std::int64_t first, std::size_t count, float* const* out) const {
    if (stream_) return stream_->read(first, count, out);
    const std::int64_t end = first + static_cast<std::int64_t>(count);
    const std::int64_t from = std::clamp<std::int64_t>(first, 0, frames_);
    const std::int64_t to = std::clamp<std::int64_t>(end, from, frames_);
    for (std::size_t c = 0; c < channels_; ++c) {
        std::fill_n(out[c], count, 0.f);
        if (from < to)
            std::copy(held_->channels[c].begin() + from, held_->channels[c].begin() + to,
                      out[c] + (from - first));
    }
    return okStatus();
}

std::uint64_t contentId(std::string_view name) {
    Sha256 hash;
    hash.update(name);
    const auto digest = hash.finish();
    std::uint64_t id = 0;
    for (std::size_t i = 0; i < 8; ++i) id = id << 8 | digest[i];
    return id | 1;
}

}  // namespace supple::engine::detail
