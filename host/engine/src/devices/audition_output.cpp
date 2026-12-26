// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "devices/audition_output.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

#include "disk/disk_reader.h"

namespace supple::engine::detail {

namespace {
constexpr double kFadeSeconds = 0.005;
constexpr double kAheadSeconds = 3;  // of a file that are read before they play
}  // namespace

std::uint64_t AuditionOutput::play(std::shared_ptr<const AuditionVoice> voice) {
    auto request = std::make_unique<Request>();
    if (voice && voice->start < voice->frames()) request->voice = std::move(voice);
    request->serial = ++serial_;
    const Request* published = request.get();
    owned_.push_back(std::move(request));
    next_.store(published, std::memory_order_release);
    reclaim();
    return published->voice ? published->serial : 0;
}

void AuditionOutput::reclaim() {
    // The newest stays: published, perhaps not yet seen.
    const std::uint64_t keep = keep_.load(std::memory_order_acquire);
    while (owned_.size() > 1 && owned_.front()->serial < keep) owned_.pop_front();
}

AuditionState AuditionOutput::state() const {
    AuditionState s;
    s.serial = playing_.load(std::memory_order_acquire);
    s.position = position_.load(std::memory_order_relaxed);
    s.playing = s.serial != 0;
    s.taken = taken_.load(std::memory_order_acquire);
    return s;
}

void AuditionOutput::clear() {
    next_.store(nullptr);
    seen_ = nullptr;
    voice_ = fading_ = {};
    keep_.store(0);
    playing_.store(0);
    taken_.store(0);
    position_.store(0);
    owned_.clear();
}

std::size_t AuditionOutput::Voice::remaining() const SUPPLE_RT {
    return audio->loop ? std::numeric_limits<std::size_t>::max() : audio->frames() - position;
}

bool AuditionOutput::Voice::prepare(std::uint32_t frames, double rate) const SUPPLE_RT {
    if (!audio->stream) return true;
    const DiskStream& stream = *audio->stream;
    DiskReader& reader = *stream.reader();
    const auto at = static_cast<std::int64_t>(position);
    const auto ask = [&]() SUPPLE_RT {
        const std::int64_t now = reader.now();
        const auto ahead = static_cast<std::int64_t>(rate * kAheadSeconds);
        if (stream.want(at, std::max<std::int64_t>(ahead, frames), {now, now, rate / 1000}))
            reader.wake();
        return stream.ready(at, frames);
    };
    if (!ask() && reader.patient()) {  // tests
        const rt::ScopedSanctionedSyscall waits;
        reader.waitFor(ask, std::chrono::hours(1));
    }
    return stream.holds(at, frames);
}

bool AuditionOutput::Voice::broken(std::uint32_t frames) const SUPPLE_RT {
    const auto at = static_cast<std::int64_t>(position);
    // In this order: one that comes in between is no failure.
    return audio->stream && audio->stream->ready(at, frames) && !audio->stream->holds(at, frames);
}

void AuditionOutput::Voice::play(float* const* out, std::uint32_t frames, bool on,
                                 std::uint32_t fade, bool audible) SUPPLE_RT {
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(
        on ? frames : std::min(frames, fade - std::min(quiet, fade)), remaining()));
    const std::uint32_t from = quiet;
    quiet = on ? from - std::min(from, n) : from + n;
    if (!audible) return skip(n);
    const auto total = static_cast<float>(fade);
    if (on && from == 0)
        add(out, n, [](std::uint32_t) SUPPLE_RT { return 1.0f; });
    else if (on)
        add(out, n, [&](std::uint32_t i) SUPPLE_RT {
            return i + 1 < from ? 1.0f - static_cast<float>(from - i - 1) / total : 1.0f;
        });
    else
        add(out, n, [&](std::uint32_t i) SUPPLE_RT {
            return 1.0f - static_cast<float>(from + i + 1) / total;
        });
}

template <class Gain>
void AuditionOutput::Voice::add(float* const* out, std::uint32_t n, Gain gain) SUPPLE_RT {
    const DiskStream* const stream = audio->stream.get();
    const ReadSection section(stream ? stream->reader().get() : nullptr);
    for (std::uint32_t at = 0; at < n;) {
        const float *left = nullptr, *right = nullptr;  // from `position` on; null: silence
        std::size_t there = audio->frames() - position;
        if (stream) {
            const auto frame = static_cast<std::int64_t>(position);
            const DiskStream::Run first = stream->run(0, frame, Miss::Silence);
            const DiskStream::Run second =
                stream->channels() > 1 ? stream->run(1, frame, Miss::Silence) : first;
            there = static_cast<std::size_t>(first.to - frame);
            if (first.data && second.data) {
                left = first.data + (frame - first.from);
                right = second.data + (frame - second.from);
            }
        } else {
            left = audio->left.data() + position;
            right = (audio->right.empty() ? audio->left : audio->right).data() + position;
        }
        const auto k = static_cast<std::uint32_t>(std::min<std::size_t>(n - at, there));
        for (std::uint32_t i = 0; left && i < k; ++i) {
            const float g = gain(at + i);
            out[0][at + i] += g * left[i];
            out[1][at + i] += g * right[i];
        }
        at += k;
        skip(k);
    }
}

void AuditionOutput::Voice::skip(std::uint32_t n) SUPPLE_RT {
    position += n;
    if (audio->loop) position %= audio->frames();
}

bool AuditionOutput::mix(float* const* out, std::uint32_t frames, double rate,
                         bool audible) SUPPLE_RT {
    const auto fade =
        std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::lround(rate * kFadeSeconds)));
    if (const Request* next = next_.load(std::memory_order_acquire); next != seen_) {
        seen_ = next;
        // What plays fades out (a fade still running is cut: it is older).
        if (voice_.audio) fading_ = voice_;
        voice_ = {};
        if (next && next->voice)
            voice_ = {next->voice.get(), next->voice->start, next->serial,
                      next->voice->start > 0 ? fade : 0};
    }
    if (fading_.audio) {
        fading_.play(out, frames, false, fade, audible);
        if (fading_.quiet >= fade || fading_.remaining() == 0) fading_ = {};
    }
    bool ended = false;
    if (voice_.audio) {
        // The frames of a fade beyond these, so that one can still begin where the
        // audio stops coming.
        const std::uint32_t needed = frames + fade;
        const bool on = voice_.prepare(needed, rate);
        voice_.play(out, frames, on, fade, audible);
        ended = voice_.remaining() == 0 || (!on && voice_.quiet >= fade && voice_.broken(needed));
        if (ended) voice_ = {};
    }
    position_.store(static_cast<std::int64_t>(voice_.position), std::memory_order_relaxed);
    if (playing_.load(std::memory_order_relaxed) != voice_.serial)
        playing_.store(voice_.serial, std::memory_order_release);
    std::uint64_t keep = seen_ ? seen_->serial : 0;
    if (voice_.audio) keep = std::min(keep, voice_.serial);
    if (fading_.audio) keep = std::min(keep, fading_.serial);
    const bool freed = keep != keep_.load(std::memory_order_relaxed);
    keep_.store(keep, std::memory_order_release);
    taken_.store(seen_ ? seen_->serial : 0, std::memory_order_release);
    return ended || freed;
}

}  // namespace supple::engine::detail
