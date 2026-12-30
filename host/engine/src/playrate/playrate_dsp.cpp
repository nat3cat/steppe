// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playrate/playrate_dsp.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "signalsmith-stretch/signalsmith-stretch.h"
#include "supple/dsp/kernels.h"

namespace supple::engine::detail {

namespace {
double boundedRate(double rate) SUPPLE_RT {
    return std::isfinite(rate) ? std::clamp(rate, .25, 4.) : 1.;
}
constexpr long kSeed = 20261016;
}  // namespace

void PlayrateClock::reset(double timeline, double rate) SUPPLE_RT {
    timeline_ = timeline;
    scalar_ = from_ = target_ = boundedRate(rate);
    rampFrames_ = rampAt_ = waitFrames_ = smoothing_ = 0;
}
double PlayrateClock::ramped() const SUPPLE_RT {
    return rampAt_ >= rampFrames_ ? target_
                                  : from_ + (target_ - from_) * (double(rampAt_) / rampFrames_);
}
void PlayrateClock::setRate(double rate, std::uint32_t frames, std::uint32_t smoothing) SUPPLE_RT {
    rate = boundedRate(rate);
    if (target_ == rate) return;
    // A smoothed scalar lags its ramp: the next ramp starts where the ramp is,
    // and the filter carries on from where the scalar is.
    from_ = smoothing_ > 0 && smoothing > 0 ? ramped() : scalar_;
    target_ = rate;
    rampFrames_ = frames;
    rampAt_ = 0;
    smoothing_ = smoothing;
    if (frames == 0 && smoothing == 0) scalar_ = target_;
}
void PlayrateClock::transition(double rate, double from, std::uint32_t frames, std::uint32_t wait,
                               std::uint32_t smoothing) SUPPLE_RT {
    scalar_ = from_ = boundedRate(from);
    target_ = boundedRate(rate);
    rampFrames_ = frames;
    rampAt_ = 0;
    waitFrames_ = wait;
    smoothing_ = smoothing;
    if (frames == 0 && wait == 0) scalar_ = target_;
}
void PlayrateClock::setEnvelope(Envelope envelope, const void* context) SUPPLE_RT {
    envelope_ = envelope;
    context_ = context;
}
double PlayrateClock::rate() const SUPPLE_RT {
    const double value = envelope_ ? envelope_(context_, timeline_) : scalar_;
    return std::isnan(value) ? scalar_ : boundedRate(value);
}
void PlayrateClock::advance(std::span<double> boundaries) SUPPLE_RT {
    if (boundaries.empty()) return;
    for (std::size_t i = 0; i + 1 < boundaries.size(); ++i) {
        boundaries[i] = timeline_;
        timeline_ += rate();
        if (smoothing_ > 0 && waitFrames_ > 0) {
            --waitFrames_;  // holding `from` until the ramp starts
        } else if (smoothing_ > 0) {
            if (rampAt_ < rampFrames_) ++rampAt_;
            const double ramp = ramped();
            scalar_ += (ramp - scalar_) / smoothing_;
            // Settled within 1e-5 (a fiftieth of a cent): the scalar is exact again.
            if (rampAt_ >= rampFrames_ && std::abs(ramp - scalar_) < 1e-5) scalar_ = ramp;
        } else if (waitFrames_ > 0) {
            if (--waitFrames_ == 0 && rampFrames_ == 0) scalar_ = target_;
        } else if (rampAt_ < rampFrames_) {
            ++rampAt_;
            scalar_ = rampAt_ == rampFrames_
                          ? target_
                          : from_ + (target_ - from_) * (double(rampAt_) / rampFrames_);
        }
    }
    boundaries.back() = timeline_;
}
std::size_t PlayrateClock::crossing(std::span<const double> boundaries, double timeline) SUPPLE_RT {
    return static_cast<std::size_t>(
        std::lower_bound(boundaries.begin(), boundaries.end(), timeline) - boundaries.begin());
}

namespace {
constexpr int kTaps = 2 * kTapeReach, kPhases = 1024, kBanks = 13;
constexpr int kLeft = kTaps / 2 - 1;
constexpr std::size_t kWindow = kTaps + kRateQuantum * 4;
// Under a frame a quantum: reads stay within kWindow and 257 stretch frames.
static_assert(kRateSlack * kPhases * 16 == 1 && kRateSlack * kRateQuantum < 1);

// `steps` frames' worth of legal increments, give or take rounding; the bounds
// fold to constants. NaN and infinities fail, so check before index conversion.
bool legalAdvance(double advance, int steps) SUPPLE_RT {
    return advance >= steps * (.25 - kRateSlack) && advance <= steps * (4. + kRateSlack);
}

std::vector<float> makeTapeTable() {
    std::vector<float> coefficients(kTaps * kPhases * kBanks);
    for (int bank = 0; bank < kBanks; ++bank) {
        // Guard band for the finite window, also at rate <= 1. Unity's exact
        // integer path below bypasses filtering entirely.
        const double cutoff = .94 / (1. + bank * .25);
        for (int phase = 0; phase < kPhases; ++phase) {
            const double frac = double(phase) / kPhases;
            double sum = 0;
            const auto base = static_cast<std::size_t>((bank * kPhases + phase) * kTaps);
            for (int tap = 0; tap < kTaps; ++tap) {
                const double x = double(tap - (kTaps / 2 - 1)) - frac;
                const double a = std::numbers::pi * x * cutoff;
                const double sinc = std::abs(a) < 1e-12 ? 1. : std::sin(a) / a;
                const double w = dsp::kernel::blackmanCentred(x, kTaps);
                coefficients[base + static_cast<std::size_t>(tap)] =
                    static_cast<float>(cutoff * sinc * w);
                sum += cutoff * sinc * w;
            }
            for (int tap = 0; tap < kTaps; ++tap)
                coefficients[base + static_cast<std::size_t>(tap)] /= static_cast<float>(sum);
        }
    }
    return coefficients;
}

struct Phase {
    const float* coefficients;
    std::size_t first;
};

// Filter independent frames together to hide the add latency. The four
// lanes within a frame still sum exactly the same taps in the same order.
// memcpy permits any source alignment without aliasing the sample buffer.
using Four = float __attribute__((vector_size(16)));
template <std::size_t N>
void convolve(const Phase* phases, const float* input, float* output) SUPPLE_RT {
    Four sum[N]{};
    for (int tap = 0; tap < kTaps; tap += 4) {
        for (std::size_t i = 0; i < N; ++i) {
            Four weights, samples;
            std::memcpy(&weights, phases[i].coefficients + tap, sizeof(Four));
            std::memcpy(&samples, input + phases[i].first + tap, sizeof(Four));
            sum[i] += weights * samples;
        }
    }
    for (std::size_t i = 0; i < N; ++i)
        output[i] = (sum[i][0] + sum[i][1]) + (sum[i][2] + sum[i][3]);
}
}  // namespace

TapeReader::TapeReader(std::size_t channels) : channels_(channels), scratch_(channels * kWindow) {
    static const auto table = makeTapeTable();
    coefficients_ = table.data();
}

bool TapeReader::process(RateSource source, std::span<const double, kRateQuantum + 1> positions,
                         std::span<float* const> output) SUPPLE_RT {
    if (source.channels != channels_ || output.size() != channels_) return false;
    std::array<Phase, kRateQuantum> phases;
    bool allFiltered = true;
    const double origin = std::floor(positions.front());
    for (std::size_t i = 0; i < phases.size(); ++i) {
        const double position = positions[i];
        const double rate = positions[i + 1] - position;
        // Validate before converting any position to an integer. Non-finite
        // and unrepresentably large positions cannot give a legal increment.
        if (!legalAdvance(rate, 1)) return false;
        const double whole = std::floor(position);
        const auto first = static_cast<std::size_t>(whole - origin);
        if (rate == 1. && position == whole) {
            allFiltered = false;
            phases[i] = {nullptr, first};
            continue;
        }
        const int phase = std::min(kPhases - 1, static_cast<int>((position - whole) * kPhases));
        // Rounding just past 4x keeps 4x's bank.
        const int bank = std::clamp(static_cast<int>(std::ceil((rate - 1.) * 4)), 0, kBanks - 1);
        phases[i] = {coefficients_ + (bank * kPhases + phase) * kTaps, first};
    }
    const auto begin = static_cast<std::int64_t>(origin) - kLeft;
    const auto count = phases.back().first + kTaps;
    for (std::size_t c = 0; c < channels_; ++c) {
        const float* input =
            source.fetch(source.context, c, begin, std::span(scratch_).subspan(c * kWindow, count));
        float* out = output[c];
        if (allFiltered) {
            static_assert(kRateQuantum % 4 == 0);
            for (std::size_t i = 0; i < phases.size(); i += 4)
                convolve<4>(phases.data() + i, input, out + i);
        } else {
            for (const auto& phase : phases) {
                if (phase.coefficients)
                    convolve<1>(&phase, input, out);
                else
                    *out = input[phase.first + kLeft];
                ++out;
            }
        }
    }
    return true;
}

struct StretchReader::State {
    signalsmith::stretch::SignalsmithStretch<float> stretch{kSeed};
    std::vector<float> history, input, discard;
    std::vector<const float*> inputs;
    std::vector<float*> outputs;
    std::size_t channels;
    double cursor = 0, primeRate = 1;
    std::uint32_t remaining = 0;
    bool positioned = false;
    State(double sampleRate, std::size_t channelCount) : channels(channelCount) {
        // Spread each hop's FFT work over 10 ms of whole calls (512 frames at 48 kHz, 448 at
        // 44.1 kHz) so no callback computes a whole hop; lookahead() grows by as much.
        const auto preset = [&](int spread) {
            stretch.presetStreaming(static_cast<int>(channels), static_cast<float>(sampleRate),
                                    spread);
        };
        const int spread = static_cast<int>(std::ceil(sampleRate * .010 / kRateQuantum));
        preset(spread * kRateQuantum);
        // The hop's whole calls bound it, which matters only below about 2.2 kHz.
        const int hop = stretch.intervalSamples() / kRateQuantum;
        if (hop < spread) preset(hop * kRateQuantum);
        history.resize(channels * static_cast<std::size_t>(stretch.inputLatency()));
        input.resize(channels * (kRateQuantum * 4 + 1));
        discard.resize(channels * kRateQuantum);
        inputs.resize(channels);
        outputs.resize(channels);
    }
    void run(RateSource source, double end, std::span<float* const> out) SUPPLE_RT {
        const auto from = static_cast<std::int64_t>(std::floor(cursor));
        const auto to = static_cast<std::int64_t>(std::floor(end));
        const auto n = static_cast<std::size_t>(to - from);
        for (std::size_t c = 0; c < channels; ++c)
            inputs[c] = source.fetch(source.context, c, from,
                                     std::span(input).subspan(c * (kRateQuantum * 4 + 1), n));
        stretch.process(inputs, static_cast<int>(n), out, kRateQuantum);
        cursor = end;
    }
};

StretchReader::StretchReader(double sampleRate, std::size_t channels)
    : state_(std::make_unique<State>(sampleRate, channels)) {}
StretchReader::~StretchReader() = default;
StretchReader::StretchReader(StretchReader&&) noexcept = default;
StretchReader& StretchReader::operator=(StretchReader&&) noexcept = default;
void StretchReader::seek(RateSource source, double position, double rate) SUPPLE_RT {
    auto& s = *state_;
    s.positioned = true;
    s.stretch.reset(kSeed);
    s.primeRate = boundedRate(rate);
    const int latency = s.stretch.outputLatency();
    s.remaining = static_cast<std::uint32_t>((latency + kRateQuantum - 1) / kRateQuantum);
    // Round priming UP to canonical calls; shift the initial source location
    // back by the surplus so the first retained output still aligns to pos.
    s.cursor =
        position + s.stretch.inputLatency() - (s.remaining * kRateQuantum - latency) * s.primeRate;
    const auto first = static_cast<std::int64_t>(std::floor(s.cursor));
    const int history = s.stretch.inputLatency();
    for (std::size_t c = 0; c < s.channels; ++c)
        s.inputs[c] =
            source.fetch(source.context, c, first - history,
                         std::span(s.history).subspan(c * static_cast<std::size_t>(history),
                                                      static_cast<std::size_t>(history)));
    s.stretch.seek(s.inputs, history, s.primeRate);
}
void StretchReader::prime(RateSource source, std::uint32_t quanta) SUPPLE_RT {
    auto& s = *state_;
    if (!s.positioned) return;
    while (quanta-- > 0 && s.remaining > 0) {
        for (std::size_t c = 0; c < s.channels; ++c)
            s.outputs[c] = s.discard.data() + c * kRateQuantum;
        s.run(source, s.cursor + kRateQuantum * s.primeRate, s.outputs);
        --s.remaining;
    }
}
bool StretchReader::primeTo(RateSource source, double end) SUPPLE_RT {
    auto& s = *state_;
    const double advance = end - s.cursor;
    if (!s.positioned || s.remaining == 0 || !legalAdvance(advance, kRateQuantum)) return false;
    for (std::size_t c = 0; c < s.channels; ++c) s.outputs[c] = s.discard.data() + c * kRateQuantum;
    s.run(source, end, s.outputs);
    --s.remaining;
    return true;
}
bool StretchReader::ready() const SUPPLE_RT { return state_->positioned && state_->remaining == 0; }
int StretchReader::lookahead() const SUPPLE_RT { return state_->stretch.outputLatency(); }
int StretchReader::analysisLookahead() const SUPPLE_RT { return state_->stretch.inputLatency(); }
double StretchReader::inputPosition() const SUPPLE_RT { return state_->cursor; }
void StretchReader::moveInput(std::int64_t by) SUPPLE_RT {
    state_->cursor += static_cast<double>(by);
}
bool StretchReader::process(RateSource source, double end,
                            std::span<float* const> output) SUPPLE_RT {
    const double advance = end - state_->cursor;
    if (!ready() || source.channels != state_->channels || output.size() != state_->channels ||
        !legalAdvance(advance, kRateQuantum))
        return false;
    state_->run(source, end, output);
    return true;
}

}  // namespace supple::engine::detail
