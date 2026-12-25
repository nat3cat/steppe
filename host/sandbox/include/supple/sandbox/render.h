// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Offline rendering through a chain of CLAP instances (spec:
// docs/specs/sandbox.md). Deterministic: the same instances in the same state, the
// same request and the same settings produce bit-identical audio.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/host/instance.h"

namespace supple::sandbox {

struct RenderSettings {
    double sampleRate = 48000.0;
    std::uint32_t blockSize = 256;
    double tempo = 120.0;  // BPM, constant (the sandbox has no tempo map)
    std::uint16_t numerator = 4, denominator = 4;
    double tailLimitSeconds = 5.0;    // hard cap on the tail after the input ends
    double silenceDb = -120.0;        // the tail ends after this much silence…
    double silenceHoldSeconds = 0.2;  // …held this long
    bool resetBeforeRender = true;    // clap reset() on every instance first
};

// An event at an absolute sample position, for one instance of the chain
// (index into the chain; notes normally target the first, an instrument).
struct TimedEvent {
    std::int64_t sample = 0;
    std::size_t target = 0;
    host::Event event;  // event.time is ignored
};

struct RenderRequest {
    std::vector<TimedEvent> events;  // any order; sorted internally (stable)
    const audio::AudioData* input =
        nullptr;  // for effect chains; resampled beforehand to the session rate
    // The musical length (the tail follows). 0 = the input length or the last
    // event + 1, whichever is later.
    std::int64_t lengthSamples = 0;
    // Optional key for the first stage, at the input's sample origin/rate.
    // Mono is duplicated; shorter keys are zero-padded, including the tail.
    const audio::AudioData* sidechain = nullptr;
};

// A read-only parameter's (a meter's) value, as the plugin at chain index
// `stage` last reported it by the musical end: the tail does not move it.
struct ReportedValue {
    std::size_t stage = 0;
    std::uint32_t paramId = 0;
    double value = 0.0;
};

struct RenderResult {
    audio::AudioData audio;        // stereo, latency-compensated
    std::uint32_t latency = 0;     // total chain latency that was compensated (samples)
    std::int64_t tailSamples = 0;  // samples rendered after lengthSamples
    bool tailCapped = false;       // the tail hit tailLimitSeconds
    double peakDbfs = -1000.0;
    std::vector<std::string> log;       // plugin log lines
    std::vector<ReportedValue> meters;  // every stage's read-only parameters
};

// Activates inactive instances (at the settings' rate and block size),
// renders on a dedicated audio thread, and leaves the instances active.
// The chain is stereo: a mono main port meets it in the host, a wider one gives and takes its
// first two channels, and a plug-in without an output passes on what it hears. Every stage after
// the first takes audio.
Result<RenderResult> render(std::span<host::Instance* const> chain, const RenderSettings& settings,
                            const RenderRequest& request);

// Beat/bar transport for a block starting at `sample` (constant tempo/meter).
host::Transport transportAt(const RenderSettings& settings, std::int64_t sample);

}  // namespace supple::sandbox
