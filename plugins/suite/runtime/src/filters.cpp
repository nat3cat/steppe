// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Filters, the envelope follower, the delay line and the oversampler.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "dsp/Dynamics.h"
#include "dsp/Filters.h"
#include "dsp/Math.h"
// core-dsp has a different Oversampler layout. Give this private template
// type its own symbol name while preserving the template's source and the
// file-resource types shared with the player glue.
#define Oversampler ScriptRuntimeOversampler
#include "dsp/Oversampler.h"
#undef Oversampler
#include "runtime.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

namespace {

// What the objects' storage holds (runtime.h's as()).
struct BiquadState {
    dsp::Biquad coefficients;
    dsp::Biquad::State state;
};
struct OnePoleState {
    dsp::OnePole filter;
    dsp::OnePole::State state;
};
struct FollowerState {
    dsp::EnvelopeFollower follower;
    dsp::EnvelopeFollower::State state;
};

}  // namespace

Biquad::Biquad() { new (storage_) BiquadState(); }
void Biquad::lowpass(double hz, double q) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::lowpass(hz, q, detail::rate());
}
void Biquad::highpass(double hz, double q) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::highpass(hz, q, detail::rate());
}
void Biquad::bandpass(double hz, double q) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::bandpass(hz, q, detail::rate());
}
void Biquad::notch(double hz, double q) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::notch(hz, q, detail::rate());
}
void Biquad::allpass(double hz, double q) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::allpass(hz, q, detail::rate());
}
void Biquad::peak(double hz, double q, double gainDb) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::peak(hz, q, gainDb, detail::rate());
}
void Biquad::lowShelf(double hz, double q, double gainDb) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::lowShelf(hz, q, gainDb, detail::rate());
}
void Biquad::highShelf(double hz, double q, double gainDb) {
    as<BiquadState>(storage_).coefficients = dsp::Biquad::highShelf(hz, q, gainDb, detail::rate());
}
double Biquad::process(double x) {
    auto& b = as<BiquadState>(storage_);
    return b.coefficients.tick(b.state, x);
}
void Biquad::clear() { as<BiquadState>(storage_).state = {}; }
double Biquad::responseDb(double hz) const {
    return 20.0 * std::log10(std::abs(
                      as<BiquadState>(storage_).coefficients.response(hz, detail::rate())));
}

int Biquad::tail() const {
    return static_cast<int>(
        std::min(std::ceil(as<BiquadState>(storage_).coefficients.tail()), 2147483647.0));
}

OnePole::OnePole() { new (storage_) OnePoleState(); }
void OnePole::setCutoff(double hz) {
    as<OnePoleState>(storage_).filter.setCutoff(hz, detail::rate());
}
double OnePole::lowpass(double x) {
    auto& f = as<OnePoleState>(storage_);
    return f.filter.lowpass(f.state, x);
}
double OnePole::highpass(double x) {
    auto& f = as<OnePoleState>(storage_);
    return f.filter.highpass(f.state, x);
}
void OnePole::clear() { as<OnePoleState>(storage_).state = {}; }

EnvelopeFollower::EnvelopeFollower() { new (storage_) FollowerState(); }
void EnvelopeFollower::set(double attackMs, double releaseMs) {
    as<FollowerState>(storage_).follower.setTimes(attackMs, releaseMs, detail::rate());
}
double EnvelopeFollower::process(double x) {
    auto& f = as<FollowerState>(storage_);
    return f.follower.tick(f.state, x);
}
double EnvelopeFollower::level() const { return as<FollowerState>(storage_).state.envelope; }
void EnvelopeFollower::clear() { as<FollowerState>(storage_).state = {}; }

// A resource: the line's buffer is allocated, so the object holds it by
// pointer. Constructed with the plugin (main thread); prepare() sizes it.
//
// The line knows how many of its newest samples were pushed since it was last
// cleared (`fresh`), and a tap older than that reads as zero. So clear(), and
// a restart from a line prepare() left empty, are O(1): the ring keeps its
// stale samples, which are never read, and the line plays exactly as one
// whose ring was zeroed.
namespace {
struct LineState {
    std::vector<double> ring = std::vector<double>(4, 0.0);
    std::size_t mask = 3, write = 0;
    std::size_t fresh = 4;  // up to ring.size(): all of it is current
    bool pushed = false;    // since prepare() or clear(): otherwise all zero
    // A prepared state kept without its ring (detail::PristineCopy): zeros
    // of this capacity; a copy from it clears in place.
    bool zeros = false;
    std::size_t size = 4;  // the ring's, for a kept state without one

    double capacity() const { return static_cast<double>(mask - 3); }
    void prepare(int maxDelay) {
        std::size_t n = 4;
        while (n < static_cast<std::size_t>(std::max(0, maxDelay)) + 4) n <<= 1;
        ring.assign(n, 0.0);
        mask = n - 1;
        write = 0;
        fresh = n;
        size = n;
    }
    void clear() { fresh = 0; }
    void push(double x) {
        write = (write + 1) & mask;
        ring[write] = x;
        if (fresh <= mask) ++fresh;
    }
    // `age` samples before the newest; zero once older than the last clear.
    double tap(std::size_t age) const { return age < fresh ? ring[(write - age) & mask] : 0.0; }
    double read(double delay) const {
        delay = std::clamp(delay, 0.0, capacity());
        const double whole = std::floor(delay);
        const double t = delay - whole;
        const auto w = static_cast<std::size_t>(whole);
        double x0, x1, xm1, x2;
        if (fresh > mask) {  // nothing stale
            const std::size_t i = (write - w) & mask;
            x0 = ring[i];
            x1 = ring[(i - 1) & mask];
            xm1 = ring[(i + 1) & mask];
            x2 = ring[(i - 2) & mask];
        } else {
            x0 = tap(w);
            x1 = tap(w + 1);
            xm1 = w >= 1 ? tap(w - 1) : 0.0;  // unused below 1
            x2 = tap(w + 2);
        }
        // At delay < 1 the "newer" neighbour is not yet written; use x0.
        const double newer = whole < 1.0 ? x0 : xm1;
        return dsp::hermite(newer, x0, x1, x2, t);
    }
};
LineState& state(void* p) { return *static_cast<LineState*>(p); }
}  // namespace
DelayLine::DelayLine() : line_(new LineState()) {}
DelayLine::DelayLine(const DelayLine& other) : line_(new LineState()) { *this = other; }
DelayLine& DelayLine::operator=(const DelayLine& other) {
    if (this == &other) return *this;
    LineState& to = state(line_);
    const LineState& from = state(other.line_);
    if (!to.zeros && to.ring.size() == from.size) {
        // In place, as restoring a plugin's state or a restart copies: lines
        // of equal size, which std::vector copies without allocating. From
        // an empty kept state, a clear: O(1).
        if (from.zeros) {
            to.clear();
            to.pushed = false;
        } else {
            to.ring = from.ring;
            to.write = from.write;
            to.fresh = from.fresh;
            to.pushed = from.pushed;
        }
        return *this;
    }
    // A different size: this allocates (off the audio thread).
    if (auto* kept = detail::pristineCopy(); kept && (from.zeros || !from.pushed)) {
        kept->longest = std::max(kept->longest, static_cast<int>(from.size));
        to.ring = std::vector<double>();
        to.mask = from.size - 1;
        to.write = 0;
        to.fresh = 0;
        to.size = from.size;
        to.zeros = true;
        to.pushed = false;
        return *this;
    }
    to.zeros = false;
    if (from.zeros) {
        to.prepare(static_cast<int>(from.size) - 4);  // a ring of that size, all zero
        to.pushed = false;
    } else {
        to.ring = from.ring;
        to.mask = from.mask;
        to.write = from.write;
        to.fresh = from.fresh;
        to.size = from.size;
        to.pushed = from.pushed;
    }
    return *this;
}
DelayLine::~DelayLine() { delete &state(line_); }
void DelayLine::prepare(int maxDelaySamples) {
    if (maxDelaySamples < 0) maxDelaySamples = 0;
    // The framework's ring: a power of two, four samples longer than the delay.
    std::int64_t ring = 4;
    while (ring < std::int64_t{maxDelaySamples} + 4) ring <<= 1;
    if (!detail::reserve(ring * static_cast<std::int64_t>(sizeof(double)))) return;
    state(line_).prepare(maxDelaySamples);
    state(line_).pushed = false;
    state(line_).zeros = false;
}
void DelayLine::push(double x) {
    LineState& s = state(line_);
    s.pushed = true;
    s.push(x);
}
double DelayLine::read(double delaySamples) const {
    // The delay becomes an index: NaN must not reach it.
    if (!(delaySamples == delaySamples)) delaySamples = 0.0;
    return state(line_).read(delaySamples);
}
void DelayLine::clear() {
    state(line_).clear();
    state(line_).pushed = false;
}

// A resource, as a DelayLine is: its filters' buffers are allocated in
// prepare(). Unprepared, it passes samples through.
namespace {
struct OversamplerState {
    dsp::ScriptRuntimeOversampler over;
    bool prepared = false;
    double one = 0.0;      // the sample, unprepared
    double* hi = nullptr;  // up()'s factor() samples, until down()
};
OversamplerState& over(void* p) { return *static_cast<OversamplerState*>(p); }
}  // namespace
Oversampler::Oversampler() : state_(new OversamplerState()) {}
Oversampler::Oversampler(const Oversampler& other)
    : state_(new OversamplerState(over(other.state_))) {
    over(state_).hi = nullptr;
}
Oversampler& Oversampler::operator=(const Oversampler& other) {
    // Filters of the same factor copy in place, as std::vector does.
    if (this != &other) {
        over(state_) = over(other.state_);
        over(state_).hi = nullptr;
    }
    return *this;
}
Oversampler::~Oversampler() { delete &over(state_); }
void Oversampler::prepare(int factor) { prepare(factor, Phase::Minimum); }
void Oversampler::prepare(int factor, Phase phase) {
    // Its filters, at any factor, hold less than this.
    if (!detail::reserve(std::int64_t{16} << 10)) return;
    OversamplerState& o = over(state_);
    // 1 passes samples through: a restart to 1x needs no code of its own.
    o.over.prepare(1, 1, std::clamp(factor, 1, 16),
                   phase == Phase::Linear ? dsp::ScriptRuntimeOversampler::Phase::Linear
                                          : dsp::ScriptRuntimeOversampler::Phase::Minimum);
    o.prepared = true;
    o.hi = nullptr;
}
int Oversampler::factor() const {
    const OversamplerState& o = over(state_);
    return o.prepared ? o.over.factor() : 1;
}
int Oversampler::latency() const {
    const OversamplerState& o = over(state_);
    return o.prepared ? o.over.latency() : 0;
}
int Oversampler::tail() const {
    const OversamplerState& o = over(state_);
    return o.prepared ? o.over.tail() : 0;
}
void Oversampler::up(double x) {
    OversamplerState& o = over(state_);
    if (!(x == x)) x = 0.0;
    if (!o.prepared) {
        o.one = x;
        o.hi = &o.one;
        return;
    }
    o.hi = o.over.up(0, &x, 1);
}
double Oversampler::sample(int k) const {
    const OversamplerState& o = over(state_);
    if (!o.hi || k < 0 || k >= factor()) {
        detail::outOfRange(0);
        return 0.0;
    }
    return o.hi[k];
}
void Oversampler::set(int k, double value) {
    OversamplerState& o = over(state_);
    if (!o.hi || k < 0 || k >= factor()) {
        detail::outOfRange(0);
        return;
    }
    o.hi[k] = value;
}
double Oversampler::down() {
    OversamplerState& o = over(state_);
    if (!o.prepared) {
        const double y = o.hi ? o.one : 0.0;
        o.hi = nullptr;
        return y;
    }
    double y = 0.0;
    if (o.hi) o.over.down(0, &y, 1);
    o.hi = nullptr;
    return y;
}
void Oversampler::clear() {
    OversamplerState& o = over(state_);
    if (o.prepared) o.over.reset();
    o.one = 0.0;
    o.hi = nullptr;
}

}  // namespace supple::script
