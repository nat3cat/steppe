// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "devices/audition_output.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace supple::engine::detail {

namespace {
constexpr double kFadeSeconds = 0.005;
}

std::uint64_t AuditionOutput::play(std::shared_ptr<const AuditionVoice> voice) {
    auto request = std::make_unique<Request>();
    if (voice && voice->frames() > 0) request->voice = std::move(voice);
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

template <class Gain>
void AuditionOutput::Voice::add(float* const* out, std::uint32_t n, Gain gain) SUPPLE_RT {
    const std::vector<float>& left = audio->left;
    const std::vector<float>& right = audio->right.empty() ? left : audio->right;
    for (std::uint32_t at = 0; at < n;) {
        const auto k =
            static_cast<std::uint32_t>(std::min<std::size_t>(n - at, audio->frames() - position));
        for (std::uint32_t i = 0; i < k; ++i) {
            const float g = gain(at + i);
            out[0][at + i] += g * left[position + i];
            out[1][at + i] += g * right[position + i];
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
    if (const Request* next = next_.load(std::memory_order_acquire); next != seen_) {
        seen_ = next;
        // What plays fades out (a fade still running is cut: it is older).
        if (voice_.audio) {
            fading_ = voice_;
            fadeFrames_ = std::max<std::uint32_t>(
                1, static_cast<std::uint32_t>(std::lround(rate * kFadeSeconds)));
            fadeLeft_ = fadeFrames_;
        }
        voice_ = {};
        if (next && next->voice) voice_ = {next->voice.get(), 0, next->serial};
    }
    if (fading_.audio) {
        const std::size_t left = fading_.remaining();
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>({frames, left, fadeLeft_}));
        if (audible) {
            const auto total = static_cast<float>(fadeFrames_);
            const std::uint32_t done = fadeFrames_ - fadeLeft_;
            fading_.add(out, n, [&](std::uint32_t i) {
                return 1.0f - static_cast<float>(done + i + 1) / total;
            });
        }
        fadeLeft_ -= n;
        if (fadeLeft_ == 0 || n == left) fading_ = {};
    }
    bool ended = false;
    if (voice_.audio) {
        const std::size_t left = voice_.remaining();
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(frames, left));
        if (audible)
            voice_.add(out, n, [](std::uint32_t) { return 1.0f; });
        else
            voice_.skip(n);
        ended = n == left;
        if (ended) voice_ = {};
    }
    position_.store(static_cast<std::int64_t>(voice_.position), std::memory_order_relaxed);
    if (playing_.load(std::memory_order_relaxed) != voice_.serial)
        playing_.store(voice_.serial, std::memory_order_release);
    std::uint64_t keep = seen_ ? seen_->serial : 0;
    if (voice_.audio) keep = std::min(keep, voice_.serial);
    if (fading_.audio) keep = std::min(keep, fading_.serial);
    keep_.store(keep, std::memory_order_release);
    taken_.store(seen_ ? seen_->serial : 0, std::memory_order_release);
    return ended;
}

}  // namespace supple::engine::detail
