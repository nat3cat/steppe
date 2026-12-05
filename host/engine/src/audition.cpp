// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A file audition in the device callback (ADR-0094, engine.md "File
// audition"): decoded audio at the device's rate, added to outputs 1/2 after
// the project's output, outside the plan. Renders, recordings and meters
// never see it.
#include <algorithm>
#include <cmath>

#include "supple/engine/realtime.h"

namespace supple::engine {

std::uint64_t Engine::audition(std::shared_ptr<const AuditionVoice> voice) {
    auto request = std::make_unique<AuditionRequest>();
    if (voice && voice->frames() > 0) request->voice = std::move(voice);
    request->serial = ++control().auditionSerial_;
    const AuditionRequest* published = request.get();
    control().auditionOwned_.push_back(std::move(request));
    shared_.audition.auditionNext_.store(published, std::memory_order_release);
    reclaimAuditions();
    return published->voice ? published->serial : 0;
}

AuditionState Engine::auditionState() const {
    AuditionState s;
    s.serial = shared_.audition.auditionPlaying_.load(std::memory_order_acquire);
    s.position = shared_.audition.auditionPosition_.load(std::memory_order_relaxed);
    s.playing = s.serial != 0;
    s.taken = shared_.audition.auditionTaken_.load(std::memory_order_acquire);
    return s;
}

void Engine::reclaimAuditions() {
    // Every request below the smallest serial the callback may still read,
    // except the newest (published, perhaps not yet seen).
    const std::uint64_t keep = shared_.audition.auditionKeep_.load(std::memory_order_acquire);
    while (control().auditionOwned_.size() > 1 && control().auditionOwned_.front()->serial < keep)
        control().auditionOwned_.pop_front();
}

void Engine::resetAuditions() {
    // No callback runs (before start, after stop): what was published goes.
    shared_.audition.auditionNext_.store(nullptr, std::memory_order_release);
    callback().auditionSeen_ = nullptr;
    callback().auditionPlay_ = {};
    callback().auditionFade_ = {};
    callback().auditionFadeLeft_ = 0;
    shared_.audition.auditionKeep_.store(0, std::memory_order_release);
    shared_.audition.auditionPlaying_.store(0, std::memory_order_release);
    shared_.audition.auditionTaken_.store(0, std::memory_order_release);
    shared_.audition.auditionPosition_.store(0, std::memory_order_relaxed);
    control().auditionOwned_.clear();
}

void Engine::mixAudition(float* const* out, std::uint32_t frames) SUPPLE_RT {
    if (const AuditionRequest* next =
            shared_.audition.auditionNext_.load(std::memory_order_acquire);
        next != callback().auditionSeen_) {
        callback().auditionSeen_ = next;
        // What plays fades out (a fade still running is cut: it is older).
        if (callback().auditionPlay_.voice) {
            callback().auditionFade_ = callback().auditionPlay_;
            const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
            callback().auditionFadeLeft_ = std::max<std::uint32_t>(
                1, static_cast<std::uint32_t>(std::lround(rate * kAuditionFadeSeconds)));
            callback().auditionFadeFrames_ = callback().auditionFadeLeft_;
        }
        callback().auditionPlay_ = {};
        if (next && next->voice) callback().auditionPlay_ = {next->voice.get(), 0, next->serial};
    }
    // The engine has fewer than two outputs only if it never started
    // (Engine::start refuses); a stopping engine is silent from here.
    const bool audible = start_.deviceOutputs_ >= 2 &&
                         !shared_.shutdown.shutdownRequested_.load(std::memory_order_acquire);
    auto add = [&](AuditionPlay& p, std::uint32_t n, auto gain) {
        const AuditionVoice& v = *p.voice;
        const std::vector<float>& r = v.right.empty() ? v.left : v.right;
        for (std::uint32_t i = 0; i < n; ++i) {
            const float g = gain(i);
            out[0][i] += g * v.left[p.position + i];
            out[1][i] += g * r[p.position + i];
        }
        p.position += n;
    };
    if (callback().auditionFade_.voice) {
        const std::size_t left =
            callback().auditionFade_.voice->frames() - callback().auditionFade_.position;
        const auto n = static_cast<std::uint32_t>(
            std::min<std::size_t>({frames, left, callback().auditionFadeLeft_}));
        if (audible) {
            const auto total = static_cast<float>(callback().auditionFadeFrames_);
            const std::uint32_t done =
                callback().auditionFadeFrames_ - callback().auditionFadeLeft_;
            add(callback().auditionFade_, n,
                [&](std::uint32_t i) { return 1.0f - static_cast<float>(done + i + 1) / total; });
        }
        callback().auditionFadeLeft_ -= n;
        if (callback().auditionFadeLeft_ == 0 || n == left) callback().auditionFade_ = {};
    }
    bool ended = false;
    if (callback().auditionPlay_.voice) {
        const std::size_t left =
            callback().auditionPlay_.voice->frames() - callback().auditionPlay_.position;
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(frames, left));
        if (audible)
            add(callback().auditionPlay_, n, [](std::uint32_t) { return 1.0f; });
        else
            callback().auditionPlay_.position += n;
        if (n == left) {
            callback().auditionPlay_ = {};
            ended = true;
        }
    }
    shared_.audition.auditionPosition_.store(
        static_cast<std::int64_t>(callback().auditionPlay_.position), std::memory_order_relaxed);
    const std::uint64_t playing =
        callback().auditionPlay_.voice ? callback().auditionPlay_.serial : 0;
    if (shared_.audition.auditionPlaying_.load(std::memory_order_relaxed) != playing) {
        shared_.audition.auditionPlaying_.store(playing, std::memory_order_release);
        if (ended) notifyMain();
    }
    std::uint64_t keep = callback().auditionSeen_ ? callback().auditionSeen_->serial : 0;
    if (callback().auditionPlay_.voice) keep = std::min(keep, callback().auditionPlay_.serial);
    if (callback().auditionFade_.voice) keep = std::min(keep, callback().auditionFade_.serial);
    shared_.audition.auditionKeep_.store(keep, std::memory_order_release);
    shared_.audition.auditionTaken_.store(
        callback().auditionSeen_ ? callback().auditionSeen_->serial : 0, std::memory_order_release);
}

}  // namespace supple::engine
