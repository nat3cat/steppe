// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Delays the audio output so that MIDI which must leave before it still can (hardwareMidiLead).
// A plan without a lead costs neither memory nor work.
class AudioLead {
  public:
    static constexpr double kMaxSeconds = 1.0;

    // Control thread.
    void prepare(double rate, std::uint32_t channels);
    void allocate();  // before the first plan with a lead is published
    // Once no plan kept has a lead, or the backend has stopped. False while the audio thread still
    // fades one out.
    bool free(bool stopped);
    std::size_t samples() const;

    // Any thread: the lead in frames of the plan that runs.
    std::uint32_t frames() const { return reported_.load(std::memory_order_relaxed); }

    // Audio thread. A new lead is faded to, one fade at a time.
    void follow(std::uint32_t lead) SUPPLE_RT;
    void process(float* const* out, std::uint32_t channels, std::uint32_t frames) SUPPLE_RT;

  private:
    float at(const std::vector<float>& history, std::uint32_t delay) const SUPPLE_RT;

    double rate_ = 0;
    std::uint32_t channels_ = 0, fadeFrames_ = 1;
    std::vector<std::vector<float>> history_;
    std::atomic<bool> ready_{false};  // allocated
    std::atomic<bool> busy_{false};   // the audio thread uses it
    std::atomic<std::uint32_t> reported_{0};

    // The audio thread's.
    bool started_ = false;
    std::uint32_t lead_ = 0, from_ = 0, to_ = 0, fadeLeft_ = 0;
    std::size_t cursor_ = 0;
    std::uint32_t filled_ = 0;
};

}  // namespace supple::engine::detail
