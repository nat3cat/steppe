// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "realtime/audio_lead.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace supple::engine::detail {

void AudioLead::prepare(double rate, std::uint32_t channels) {
    rate_ = rate;
    channels_ = channels;
    fadeFrames_ = static_cast<std::uint32_t>(std::max(1., std::round(rate * .005)));
}

void AudioLead::allocate() {
    if (ready_.load(std::memory_order_acquire)) return;
    const auto frames = static_cast<std::size_t>(std::ceil(rate_ * kMaxSeconds)) + 1;
    history_.assign(channels_, std::vector<float>(frames));
    ready_.store(true, std::memory_order_release);
}

bool AudioLead::free(bool stopped) {
    if (!stopped && busy_.load(std::memory_order_acquire)) return false;
    ready_.store(false, std::memory_order_release);
    std::vector<std::vector<float>>().swap(history_);
    return true;
}

std::size_t AudioLead::samples() const {
    return history_.empty() ? 0 : history_.size() * history_.front().size();
}

void AudioLead::follow(std::uint32_t lead) SUPPLE_RT {
    if (!std::exchange(started_, true) || (!lead_ && lead && !fadeLeft_)) {
        from_ = lead;  // nothing to fade from: the history starts empty
        cursor_ = 0;
        filled_ = 0;
    } else if (from_ != lead && !fadeLeft_) {
        to_ = lead;
        fadeLeft_ = fadeFrames_;
    }
    lead_ = lead;
    reported_.store(lead_, std::memory_order_relaxed);
    busy_.store(lead_ || fadeLeft_, std::memory_order_release);
}

float AudioLead::at(const std::vector<float>& history, std::uint32_t delay) const SUPPLE_RT {
    const auto capacity = history.size();
    return delay <= filled_ ? history[(cursor_ + capacity - delay) % capacity] : 0.0f;
}

void AudioLead::process(float* const* out, std::uint32_t channels, std::uint32_t frames) SUPPLE_RT {
    if ((lead_ || fadeLeft_) && ready_.load(std::memory_order_acquire) && out &&
        !history_.empty()) {
        const auto capacity = history_.front().size();
        for (std::uint32_t f = 0; f < frames; ++f) {
            const double mix = fadeLeft_ ? double(fadeFrames_ - fadeLeft_ + 1) / fadeFrames_ : 0;
            for (std::uint32_t c = 0; c < channels && c < history_.size(); ++c) {
                auto& history = history_[c];
                history[cursor_] = out[c][f];
                const float a = at(history, from_);
                const float b = fadeLeft_ ? at(history, to_) : a;
                out[c][f] = mix == 0 ? a
                            : mix == 1
                                ? b
                                : static_cast<float>((1 - mix) * double(a) + mix * double(b));
            }
            cursor_ = (cursor_ + 1) % capacity;
            if (filled_ < capacity - 1) ++filled_;
            if (fadeLeft_ && !--fadeLeft_) {
                from_ = to_;
                // The latest lead only now: quick edits neither move a tap nor cut a fade short.
                if (from_ != lead_) {
                    to_ = lead_;
                    fadeLeft_ = fadeFrames_;
                }
            }
        }
    }
    busy_.store(lead_ || fadeLeft_, std::memory_order_release);
}

}  // namespace supple::engine::detail
