// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The STFT and the prepared FFT.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

#include "dsp/Stft.h"
#include "runtime.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

// A resource, like DelayLine: one lane of the framework's STFT.
namespace {
struct StftState {
    dsp::Stft stft;
    bool prepared = false;
    bool ready = false;  // a spectrum to read and change, until pull()
    double one = 0.0;    // the sample, unprepared
};
StftState& stft(void* p) { return *static_cast<StftState*>(p); }
const StftState& stft(const void* p) { return *static_cast<const StftState*>(p); }
// Bin k of the ready spectrum, or null.
std::complex<double>* binOf(void* p, int k) {
    StftState& s = stft(p);
    if (!s.ready || k < 0 || k >= s.stft.bins()) return nullptr;
    return s.stft.spectrum(0) + k;
}
// What a transform of `size` holds, counted: its rings, window, frame and FFT
// come to less than 64 bytes a sample and a kilobyte.
bool reserveStft(int size) { return detail::reserve(std::int64_t{64} * size + 1024); }
}  // namespace
Stft::Stft() : state_(new StftState()) {}
Stft::Stft(const Stft& other) : state_(new StftState(stft(other.state_))) {}
Stft& Stft::operator=(const Stft& other) {
    // Transforms of one size copy in place, as std::vector does.
    if (this != &other) stft(state_) = stft(other.state_);
    return *this;
}
Stft::~Stft() { delete &stft(state_); }
void Stft::prepare(int size, int overlap) {
    size = std::clamp(size, 16, 32768);
    if (!reserveStft(size)) return;
    StftState& s = stft(state_);
    s.stft.prepare(1, size, overlap);
    s.prepared = true;
    s.ready = false;
}
void Stft::prepareAnalysis(int size, int overlap) {
    size = std::clamp(size, 16, 32768);
    if (!reserveStft(size)) return;
    StftState& s = stft(state_);
    s.stft.prepare(1, size, overlap, dsp::Stft::Mode::Analyse);
    s.prepared = true;
    s.ready = false;
}
int Stft::size() const { return stft(state_).prepared ? stft(state_).stft.size() : 0; }
int Stft::bins() const { return stft(state_).prepared ? stft(state_).stft.bins() : 0; }
int Stft::hop() const { return stft(state_).prepared ? stft(state_).stft.hop() : 0; }
int Stft::latency() const { return stft(state_).prepared ? stft(state_).stft.latency() : 0; }
double Stft::binHz(int k) const {
    const StftState& s = stft(state_);
    return s.prepared ? s.stft.binHz(k, detail::rate()) : 0.0;
}
bool Stft::push(double x) {
    StftState& s = stft(state_);
    if (!(x == x)) x = 0.0;
    if (!s.prepared) {
        s.one = x;
        return false;
    }
    s.ready = s.stft.push(0, x);
    return s.ready;
}
double Stft::pull() {
    StftState& s = stft(state_);
    // Analysing, the bins stay readable until the next push().
    if (s.prepared && s.stft.mode() == dsp::Stft::Mode::Analyse) return s.stft.pull(0);
    s.ready = false;
    if (!s.prepared) {
        const double y = s.one;
        s.one = 0.0;
        return y;
    }
    return s.stft.pull(0);
}
// Bins as scripts see them: a sine of amplitude 1 at a bin's centre reads 1
// there (the transform's own value is size / 4 under a Hann window). Both
// factors are powers of two, so the scaling is exact.
namespace {
double toScript(const void* p) { return 4.0 / stft(p).stft.size(); }
double fromScript(const void* p) { return stft(p).stft.size() / 4.0; }
}  // namespace
double Stft::real(int k) const {
    const auto* b = binOf(state_, k);
    return b ? b->real() * toScript(state_) : 0.0;
}
double Stft::imag(int k) const {
    const auto* b = binOf(state_, k);
    return b ? b->imag() * toScript(state_) : 0.0;
}
double Stft::magnitude(int k) const {
    const auto* b = binOf(state_, k);
    return b ? std::abs(*b) * toScript(state_) : 0.0;
}
double Stft::phase(int k) const {
    const auto* b = binOf(state_, k);
    return b ? std::arg(*b) : 0.0;
}
void Stft::set(int k, double real, double imag) {
    if (auto* b = binOf(state_, k)) *b = std::complex<double>{real, imag} * fromScript(state_);
}
void Stft::setPolar(int k, double magnitude, double phase) {
    if (auto* b = binOf(state_, k))
        *b = std::complex<double>{magnitude * std::cos(phase), magnitude * std::sin(phase)} *
             fromScript(state_);
}
void Stft::scale(int k, double gain) {
    if (auto* b = binOf(state_, k)) *b *= gain;
}
void Stft::clear() {
    StftState& s = stft(state_);
    if (s.prepared) s.stft.reset();
    s.ready = false;
    s.one = 0.0;
}

// A resource, like Stft: the framework's FFT kernel with a frame, its
// spectrum and a work array, all sized in prepare(). Nothing after prepare()
// allocates; same-sized copies (a reset image restored) copy in place.
namespace {
struct FftState {
    dsp::Fft fft{16};
    int size = 0;                                // 0: unprepared
    std::vector<double> frame;                   // size
    std::vector<std::complex<double>> spectrum;  // size / 2 + 1
    std::vector<std::complex<double>> work;      // size, the kernel's in-place array
};
FftState& fftOf(void* p) { return *static_cast<FftState*>(p); }
constexpr int kFftMin = 16, kFftMax = 65536;
// A whole-frame operation spends size() / 16 of the hook's budget, as that
// many loop turns would: a hook cannot hide unbounded work in calls.
bool wholeFrame(const FftState& s) {
    if (s.size == 0) {
        detail::outOfRange(0);
        return false;
    }
    if (detail::Instance* in = detail::current()) in->budget -= s.size / 16;
    return true;
}
std::complex<double>* binAt(void* p, int k) {
    FftState& s = fftOf(p);
    if (s.size == 0 || k < 0 || k > s.size / 2) {
        detail::outOfRange(0);
        return nullptr;
    }
    return &s.spectrum[static_cast<size_t>(k)];
}
// Two transforms a binary operation may combine: both prepared, one size.
bool matched(const FftState& a, const FftState& b) {
    if (a.size == 0 || a.size != b.size) {
        detail::outOfRange(0);
        return false;
    }
    return wholeFrame(a);
}
}  // namespace
Fft::Fft() : state_(new FftState()) {}
Fft::Fft(const Fft& other) : state_(new FftState(fftOf(other.state_))) {}
Fft& Fft::operator=(const Fft& other) {
    // Transforms of one size copy in place, as std::vector does.
    if (this != &other) fftOf(state_) = fftOf(other.state_);
    return *this;
}
Fft::~Fft() { delete &fftOf(state_); }
void Fft::prepare(int size) {
    FftState& s = fftOf(state_);
    const bool power = size > 0 && (size & (size - 1)) == 0;
    if (!power || size < kFftMin || size > kFftMax) {
        // Refused, not rounded: a script that asks for a size gets it or
        // hears nothing from this transform, and the problem says so.
        s.size = 0;
        detail::outOfRange(0);
        return;
    }
    // Frame, spectrum, work array and the kernel's tables: under 64 bytes a
    // sample and a kilobyte.
    if (!detail::reserve(std::int64_t{64} * size + 1024)) {
        s.size = 0;
        return;
    }
    const auto n = static_cast<size_t>(size);
    if (s.fft.size() != n) s.fft.resize(n);
    s.frame.assign(n, 0.0);
    s.spectrum.assign(n / 2 + 1, {});
    s.work.assign(n, {});
    s.size = size;
}
int Fft::size() const { return fftOf(state_).size; }
int Fft::bins() const {
    const int n = fftOf(state_).size;
    return n > 0 ? n / 2 + 1 : 0;
}
double Fft::binHz(int k) const {
    const FftState& s = fftOf(state_);
    return s.size > 0 ? k * detail::rate() / s.size : 0.0;
}
double Fft::sample(int n) const {
    const FftState& s = fftOf(state_);
    if (static_cast<unsigned>(n) >= static_cast<unsigned>(s.size)) {
        detail::outOfRange(0);
        return 0.0;
    }
    return s.frame[static_cast<size_t>(n)];
}
void Fft::setSample(int n, double x) {
    FftState& s = fftOf(state_);
    if (static_cast<unsigned>(n) >= static_cast<unsigned>(s.size)) {
        detail::outOfRange(0);
        return;
    }
    s.frame[static_cast<size_t>(n)] = x;
}
double Fft::real(int k) const {
    const auto* b = binAt(state_, k);
    return b ? b->real() : 0.0;
}
double Fft::imag(int k) const {
    const auto* b = binAt(state_, k);
    return b ? b->imag() : 0.0;
}
double Fft::magnitude(int k) const {
    const auto* b = binAt(state_, k);
    return b ? std::abs(*b) : 0.0;
}
double Fft::phase(int k) const {
    const auto* b = binAt(state_, k);
    return b ? std::arg(*b) : 0.0;
}
void Fft::set(int k, double real, double imag) {
    if (auto* b = binAt(state_, k)) *b = {real, imag};
}
void Fft::setPolar(int k, double magnitude, double phase) {
    if (auto* b = binAt(state_, k)) *b = {magnitude * std::cos(phase), magnitude * std::sin(phase)};
}
void Fft::scale(int k, double gain) {
    if (auto* b = binAt(state_, k)) *b *= gain;
}
void Fft::forward() {
    FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return;
    const auto n = static_cast<size_t>(s.size);
    for (size_t i = 0; i < n; ++i) s.work[i] = s.frame[i];
    s.fft.forward(s.work.data());
    for (size_t k = 0; k <= n / 2; ++k) s.spectrum[k] = s.work[k];
}
void Fft::inverse() {
    FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return;
    const auto n = static_cast<size_t>(s.size);
    // A real signal's spectrum: the upper half mirrors the lower, and the
    // two bins with no partner are real.
    s.work[0] = s.spectrum[0].real();
    s.work[n / 2] = s.spectrum[n / 2].real();
    for (size_t k = 1; k < n / 2; ++k) {
        s.work[k] = s.spectrum[k];
        s.work[n - k] = std::conj(s.spectrum[k]);
    }
    s.fft.inverse(s.work.data());
    for (size_t i = 0; i < n; ++i) s.frame[i] = s.work[i].real();
}
void Fft::applyWindow(Window window) {
    FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return;
    const double step = twoPi / s.size;
    for (int i = 0; i < s.size; ++i) {
        const double t = step * i;
        double w = 1.0;
        switch (window) {
            case Window::Hann:
                w = 0.5 - 0.5 * std::cos(t);
                break;
            case Window::Hamming:
                w = 0.54 - 0.46 * std::cos(t);
                break;
            case Window::Blackman:
                w = 0.42 - 0.5 * std::cos(t) + 0.08 * std::cos(2.0 * t);
                break;
        }
        s.frame[static_cast<size_t>(i)] *= w;
    }
}
void Fft::scaleAll(double gain) {
    FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return;
    for (auto& b : s.spectrum) b *= gain;
}
void Fft::multiply(const Fft& other) {
    FftState& s = fftOf(state_);
    const FftState& o = fftOf(other.state_);
    if (!matched(s, o)) return;
    for (size_t k = 0; k < s.spectrum.size(); ++k) s.spectrum[k] *= o.spectrum[k];
}
void Fft::multiplyConjugate(const Fft& other) {
    FftState& s = fftOf(state_);
    const FftState& o = fftOf(other.state_);
    if (!matched(s, o)) return;
    for (size_t k = 0; k < s.spectrum.size(); ++k) s.spectrum[k] *= std::conj(o.spectrum[k]);
}
void Fft::copyFrom(const Fft& other) {
    FftState& s = fftOf(state_);
    const FftState& o = fftOf(other.state_);
    if (!matched(s, o) || &s == &o) return;
    // Same sizes: element copies, never a reallocation.
    std::copy(o.frame.begin(), o.frame.end(), s.frame.begin());
    std::copy(o.spectrum.begin(), o.spectrum.end(), s.spectrum.begin());
}
int Fft::peakBin() const {
    const FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return -1;
    int best = 0;
    double most = std::norm(s.spectrum[0]);
    for (size_t k = 1; k < s.spectrum.size(); ++k) {
        const double m = std::norm(s.spectrum[k]);
        if (m > most) {
            most = m;
            best = static_cast<int>(k);
        }
    }
    return best;
}
double Fft::energy() const {
    const FftState& s = fftOf(state_);
    if (!wholeFrame(s)) return 0.0;
    double sum = 0.0;
    for (double x : s.frame) sum += x * x;
    return sum;
}
void Fft::clear() {
    FftState& s = fftOf(state_);
    std::fill(s.frame.begin(), s.frame.end(), 0.0);
    std::fill(s.spectrum.begin(), s.spectrum.end(), std::complex<double>{});
    std::fill(s.work.begin(), s.work.end(), std::complex<double>{});
}

}  // namespace supple::script
