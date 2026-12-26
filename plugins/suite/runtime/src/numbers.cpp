// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Numbers, and time in the song.
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>

#include "dsp/Dynamics.h"
#include "dsp/Math.h"
#include "runtime.h"
#include "supple/script.h"
#include "supple/script_runtime.h"
#include "supple/script_scalar.h"

namespace supple::script {

double sin(double x) { return std::sin(x); }
double cos(double x) { return std::cos(x); }
double tan(double x) { return std::tan(x); }
double asin(double x) { return std::asin(x); }
double acos(double x) { return std::acos(x); }
double atan(double x) { return std::atan(x); }
double atan2(double y, double x) { return std::atan2(y, x); }
double sinh(double x) { return std::sinh(x); }
double cosh(double x) { return std::cosh(x); }
double tanh(double x) { return std::tanh(x); }
double exp(double x) { return std::exp(x); }
double exp2(double x) { return std::exp2(x); }
double log(double x) { return std::log(x); }
double log2(double x) { return std::log2(x); }
double log10(double x) { return std::log10(x); }
double pow(double x, double y) { return std::pow(x, y); }
double sqrt(double x) { return std::sqrt(x); }
double cbrt(double x) { return std::cbrt(x); }
double floor(double x) { return std::floor(x); }
double ceil(double x) { return std::ceil(x); }
double trunc(double x) { return std::trunc(x); }
double round(double x) { return std::round(x); }
double fmod(double x, double y) { return std::fmod(x, y); }
double hypot(double x, double y) { return std::hypot(x, y); }

double dbToGain(double db) { return dsp::dbToGain(db); }
double gainToDb(double gain) { return dsp::gainToDb(gain); }
double mtof(double note) {
    return ::supple::scalar::mtof(note, [](double x) { return std::exp2(x); });
}
double ftom(double hz) {
    return ::supple::scalar::ftom(hz, [](double x) { return std::log2(x); });
}
double compressorGainDb(double levelDb, double thresholdDb, double ratio, double kneeDb) {
    const dsp::GainComputer curve{thresholdDb, ratio, kneeDb};
    return curve.gainDb(levelDb);
}

namespace {
int saturate(double x) {
    if (!(x == x)) return 0;
    if (x >= 2147483647.0) return INT_MAX;
    if (x <= -2147483648.0) return INT_MIN;
    return static_cast<int>(x);
}
}  // namespace

int shl(int x, int n) {
    return static_cast<unsigned>(n) < 32 ? std::bit_cast<int>(std::bit_cast<std::uint32_t>(x) << n)
                                         : 0;
}
int shr(int x, int n) {
    return static_cast<unsigned>(n) < 32 ? std::bit_cast<int>(std::bit_cast<std::uint32_t>(x) >> n)
                                         : 0;
}
int bit(int x, int n) { return shr(x, n) & 1; }
int popcount(int x) { return std::popcount(std::bit_cast<std::uint32_t>(x)); }

int toInt(double x) { return saturate(x); }
int floorToInt(double x) {
    // A normal positive value truncates to its floor without a libm call.
    // Keep libm for the other cases, including subnormals under FTZ/DAZ.
    if (x >= 1.0 && x <= 2147483647.0) return static_cast<int>(x);
    return saturate(std::floor(x));
}
int ceilToInt(double x) { return saturate(std::ceil(x)); }
int roundToInt(double x) { return saturate(std::round(x)); }
int idiv(int a, int b) {
    if (b == 0) return 0;
    if (b == -1) return static_cast<int>(0u - static_cast<unsigned>(a));
    return a / b;
}
int imod(int a, int b) {
    if (b == 0 || b == -1) return 0;
    return a % b;
}
int wrap(int i, int n) {
    if (n <= 0) return 0;
    const int r = i % n;
    return r < 0 ? r + n : r;
}

namespace {
double position(const Transport& song, int i, double rate) {
    return song.beats + (song.offset + i) * song.tempo / 60.0 / rate;
}
}  // namespace

double Transport::at(int i) const { return position(*this, i, detail::rate()); }

void StepClock::clear() { *this = {}; }

bool StepClock::starts(const Transport& song, int i, double beats) {
    if (detail::Instance* const in = detail::current()) in->countsSong = true;
    if (!song.playing || !(beats > 0.0)) {
        playing_ = false;
        return false;
    }
    // Positions are sums and products of rounded numbers: one that is
    // mathematically on a step can come out just before it.
    constexpr double kRounding = 1.0e-9;
    const double rate = detail::rate();
    if (tempo_ != song.tempo || beats_ != beats || rate_ != rate) {
        tempo_ = song.tempo;
        beats_ = beats;
        rate_ = rate;
        frame_ = song.tempo / 60.0 / rate / beats;
    }
    const double at = position(song, i, rate) / beats;
    // The step of the frame before, as it was asked for unless playback jumped
    // since: a new tempo moves that frame, and a step could fall between the
    // two or in both.
    const bool follows = playing_ && at_ <= at && at - at_ < 2.0 * frame_;
    const double before = follows ? step_ : floor(at - frame_ + kRounding);
    playing_ = true;
    at_ = at;
    step_ = floor(at + kRounding);
    phase_ = max(0.0, at - step_);
    return before != step_;
}

void Pulse::fire() { fire(max(1, ceilToInt(detail::rate() * 0.001))); }

}  // namespace supple::script
