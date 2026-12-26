// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>

#include "decoder.h"
#include "supple/audio/audio_file.h"

namespace supple::audio {
namespace {

// A frame no further ahead than this is decoded up to.
constexpr std::int64_t kNear = 1 << 16;
// What stays of the frames before a read. A resampler goes back by the length of
// its filter from one read to the next.
constexpr std::int64_t kBehind = 1 << 12;
constexpr std::uint64_t kChunk = 1 << 12;

}  // namespace

SeekReader::SeekReader(std::unique_ptr<detail::Decoder> decoder, int channels,
                       const std::atomic<bool>* stop)
    : decoder_(std::move(decoder)), channels_(channels), stop_(stop) {}
SeekReader::SeekReader(SeekReader&&) noexcept = default;
SeekReader& SeekReader::operator=(SeekReader&&) noexcept = default;
SeekReader::~SeekReader() = default;

Result<SeekReader> SeekReader::open(const std::filesystem::path& path, int maxChannels,
                                    const std::atomic<bool>* stop) {
    auto opened = detail::Decoder::open(path, stop);
    if (!opened) {
        Error error = std::move(opened).error();
        if (error.code != "audio.open") error.message = path.string() + ": " + error.message;
        return error;
    }
    const int channels = std::min(static_cast<int>((*opened)->channels), std::max(1, maxChannels));
    return SeekReader(std::move(*opened), channels, stop);
}

double SeekReader::sampleRate() const { return decoder_->rate; }

std::int64_t SeekReader::heldTo() const {
    return from_ + static_cast<std::int64_t>(held_.size() / decoder_->channels);
}

std::optional<std::int64_t> SeekReader::end() const {
    return ended_ ? std::optional(heldTo()) : std::nullopt;
}

// Decodes on up to `end`, keeping what is not long before `from`.
Status SeekReader::decodeTo(std::int64_t end, std::int64_t from) {
    const std::size_t channels = decoder_->channels;
    const std::uint64_t step = decoder_->step() ? decoder_->step() : kChunk;
    while (!ended_ && heldTo() < end) {
        // Now and then rather than for every chunk, unless all of it can go.
        const std::int64_t old = std::min(from - kBehind, heldTo()) - from_;
        if (old >= kNear || (old > 0 && from_ + old == heldTo())) {
            held_.erase(held_.begin(), held_.begin() + old * static_cast<std::int64_t>(channels));
            from_ += old;
        }
        const std::size_t size = held_.size();
        held_.resize(size + step * channels);
        const std::uint64_t got = decoder_->read(step, held_.data() + size);
        held_.resize(size + got * channels);
        // dr_flac ends a read early at a damaged frame, and goes on with the next.
        ended_ = decoder_->step() ? got == 0 : got < step;
        if (ended_ && decoder_->failed())
            return Error("audio.read", "the file could not be read", {}, "check the disk it is on");
    }
    return okStatus();
}

Status SeekReader::read(std::int64_t first, std::size_t count, float* const* out) {
    const std::int64_t end = first + static_cast<std::int64_t>(count);
    if (first < 0) return Error("audio.range", "the first frame to read must not be negative");
    const auto stopped = [&] { return stop_ && stop_->load(std::memory_order_relaxed); };
    const auto cancelled = [] { return Error("audio.cancelled", "the read was cancelled"); };
    if (first < from_ || (first > heldTo() + kNear && !ended_)) {
        const std::int64_t to = std::max<std::int64_t>(0, first - kBehind);
        const bool there = decoder_->jump(static_cast<std::uint64_t>(to));
        if (stopped()) return cancelled();
        // Without an index it is decoded from the start.
        if (!there && !decoder_->jump(0))
            return Error("audio.read", "the file could not be read from its start again", {},
                         "it was changed or its disk was removed");
        held_.clear();
        from_ = there ? to : 0;
        ended_ = false;
    }
    SUPPLE_TRY(decodeTo(end, first));
    if (stopped()) return cancelled();
    const std::size_t channels = decoder_->channels;
    const std::int64_t have = std::clamp<std::int64_t>(heldTo() - first, 0, end - first);
    for (int c = 0; c < channels_; ++c) {
        std::size_t at = static_cast<std::size_t>(first - from_) * channels;
        for (std::int64_t i = 0; i < have; ++i, at += channels)
            out[c][i] = held_[at + static_cast<std::size_t>(c)];
        std::fill(out[c] + have, out[c] + count, 0.0f);
    }
    return okStatus();
}

}  // namespace supple::audio
