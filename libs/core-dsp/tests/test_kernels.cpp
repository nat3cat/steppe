// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Shared numerical kernels (docs/specs/numerical-kernels.md). Parity cases
// keep a verbatim copy of each formula as its caller wrote it before moving
// to supple::dsp::kernel, and require bit-identical results on this platform.
// Contract cases check the measurable properties the spec promises.
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

#include "supple/dsp/dsp.h"
#include "supple/dsp/kernels.h"

namespace kernel = supple::dsp::kernel;

namespace {
constexpr double pi = std::numbers::pi;

// Former core-dsp private helpers (libs/core-dsp/src/dsp.cpp).
double oldSinc(double x) { return std::abs(x) < 1e-12 ? 1.0 : std::sin(pi * x) / (pi * x); }
double oldBessel0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 30; ++k) {
        term *= x * x / (4.0 * k * k);
        sum += term;
        if (term < sum * 1e-15) break;
    }
    return sum;
}
double oldKaiser(std::size_t i, std::size_t n, double beta) {
    if (n <= 1) return 1;
    const double t = 2.0 * i / (n - 1) - 1;
    return oldBessel0(beta * std::sqrt(std::max(0.0, 1 - t * t))) / oldBessel0(beta);
}
// Former inline window of analysis::windowSpectrum (libs/core-analysis).
double oldSpectrumBlackman(std::size_t i, std::size_t n) {
    const double c = std::cos(2 * std::numbers::pi * i / (n - 1));
    return .34 - .5 * c + .16 * c * c;
}
// Former inline window of the engine's tape table (host/engine/src/playrate_dsp.cpp).
double oldTapeWindow(double x, int kTaps) {
    return .42 + .5 * std::cos(2 * std::numbers::pi * x / kTaps) +
           .08 * std::cos(4 * std::numbers::pi * x / kTaps);
}
// libs/music render.cpp readMaterial's cubic, as written there.
double musicCubic(double a, double b, double c, double d, double t) {
    const double start = .5 * (c - a), end = .5 * (d - b);
    return b + t * (start + t * (3 * (c - b) - 2 * start - end + t * (start + end - 2 * (c - b))));
}
// plugins/template/framework/dsp/Interpolation.h hermite (Horner order).
double frameworkHermite(double xm1, double x0, double x1, double x2, double t) {
    const double c1 = 0.5 * (x1 - xm1);
    const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
    const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}
}  // namespace

TEST_CASE("kernel windows and Bessel match their former private copies bit for bit") {
    for (double x : {0.0, 1e-13, 0.25, 0.5, 1.0, 3.7, -2.25, 15.5, 31.0})
        CHECK(kernel::sinc(x) == oldSinc(x));
    for (double x : {0.0, 0.5, 4.3, 8.6, 10.5, 11.0, 20.0})
        CHECK(kernel::besselI0(x) == oldBessel0(x));
    for (std::size_t n : {1u, 2u, 32u, 33u, 145u, 4096u})
        for (std::size_t i = 0; i < n; i += 1 + n / 17) {
            CHECK(kernel::kaiser(i, n, 8.6) == oldKaiser(i, n, 8.6));
            CHECK(supple::dsp::kaiser(i, n, 10.5) == oldKaiser(i, n, 10.5));
            if (n > 1) CHECK(kernel::blackman(i, n) == oldSpectrumBlackman(i, n));
            CHECK(supple::dsp::hann(i, n) == kernel::hann(i, n));
            CHECK(supple::dsp::blackmanHarris(i, n) == kernel::blackmanHarris(i, n));
        }
    for (int tap = 0; tap < 256; tap += 7)
        for (double frac : {0.0, 0.125, 1023.0 / 1024}) {
            const double x = double(tap - 127) - frac;
            CHECK(kernel::blackmanCentred(x, 256) == oldTapeWindow(x, 256));
        }
}

TEST_CASE("windowed-sinc phases reproduce the upsampler and resampler designs") {
    // PolyphaseUpsampler: 32 taps, centre 15.5, +phase/factor, cutoff 0.94, Kaiser 8.6.
    std::array<double, 32> window{}, taps{};
    for (std::size_t t = 0; t < window.size(); ++t) window[t] = oldKaiser(t, 32, 8.6);
    for (int factor : {2, 3, 4})
        for (int phase = 0; phase < factor; ++phase) {
            std::array<double, 32> expected{};
            double sum = 0;
            for (std::size_t tap = 0; tap < 32; ++tap) {
                const double x = tap - 15.5 + static_cast<double>(phase) / factor;
                expected[tap] = 0.94 * oldSinc(0.94 * x) * oldKaiser(tap, 32, 8.6);
                sum += expected[tap];
            }
            for (auto& h : expected) h /= sum;
            kernel::windowedSinc(taps, window, 15.5, static_cast<double>(phase) / factor, 0.94);
            CHECK(taps == expected);
        }
    // resample(): int centre, -p/phases, cutoff 0.90 * ratio, Kaiser 10.5.
    for (int n : {64, 146}) {
        const int center = n / 2 - 1;
        const double cutoff = 0.90 * (n == 64 ? 1.0 : 48000.0 / 44100 * 0.5);
        std::vector<double> w(static_cast<std::size_t>(n)), got(w.size()), want(w.size());
        for (int t = 0; t < n; ++t) w[static_cast<std::size_t>(t)] = oldKaiser(t, n, 10.5);
        for (int p : {0, 1, 1000, 2047}) {
            double sum = 0;
            for (int t = 0; t < n; ++t) {
                const double x = t - center - static_cast<double>(p) / 2048;
                const double h = cutoff * oldSinc(cutoff * x) * w[static_cast<std::size_t>(t)];
                want[static_cast<std::size_t>(t)] = h;
                sum += h;
            }
            for (auto& h : want) h /= sum;
            kernel::windowedSinc(got, w, center, -(static_cast<double>(p) / 2048), cutoff);
            CHECK(got == want);
        }
    }
}

TEST_CASE("Catmull-Rom matches music's cubic exactly and the framework's to rounding") {
    const std::array<double, 4> a{0.3, -1.25, 0.75, 2.0};
    for (double t = 0; t <= 1.0; t += 1.0 / 64) {
        const double k = kernel::catmullRom(a[0], a[1], a[2], a[3], t);
        CHECK(k == musicCubic(a[0], a[1], a[2], a[3], t));
        CHECK(std::abs(k - frameworkHermite(a[0], a[1], a[2], a[3], t)) < 1e-14);
    }
    // Interpolating: passes through both inner points, reproduces lines and
    // quadratics (third-order accurate on smooth signals).
    CHECK(kernel::catmullRom(9, 1, 2, -4, 0) == 1);
    CHECK(kernel::catmullRom(9, 1, 2, -4, 1) == doctest::Approx(2).epsilon(1e-15));
    for (double t : {0.1, 0.5, 0.9}) {
        CHECK(kernel::catmullRom(-1, 0, 1, 2, t) == doctest::Approx(t).epsilon(1e-15));
        CHECK(kernel::catmullRom(1, 0, 1, 4, t) == doctest::Approx(t * t).epsilon(1e-14));
        CHECK(kernel::linear(2, 4, t) == doctest::Approx(2 + 2 * t));
    }
}

TEST_CASE("window contracts: symmetric, unit peak, documented end values") {
    for (std::size_t n : {33u, 1025u}) {
        const auto mid = n / 2;
        CHECK(kernel::hann(mid, n) == doctest::Approx(1));
        CHECK(kernel::blackman(mid, n) == doctest::Approx(1));
        CHECK(kernel::blackmanHarris(mid, n) == doctest::Approx(1));
        CHECK(kernel::kaiser(mid, n, 8.6) == doctest::Approx(1));
        CHECK(std::abs(kernel::hann(0, n)) < 1e-15);
        CHECK(std::abs(kernel::blackman(0, n)) < 1e-15);
        CHECK(kernel::blackmanHarris(0, n) == doctest::Approx(6e-5).epsilon(1e-2));
        CHECK(kernel::kaiser(0, n, 8.6) == doctest::Approx(1 / kernel::besselI0(8.6)));
        for (std::size_t i = 0; i < n; ++i) {
            CHECK(kernel::hann(i, n) == doctest::Approx(kernel::hann(n - 1 - i, n)));
            CHECK(kernel::blackman(i, n) == doctest::Approx(kernel::blackman(n - 1 - i, n)));
            CHECK(kernel::blackman(i, n) >= -1e-15);
        }
    }
    CHECK(kernel::blackmanCentred(0, 256) == doctest::Approx(1));
    CHECK(std::abs(kernel::blackmanCentred(128, 256)) < 1e-15);
    // Bessel I0 against tabulated values (Abramowitz and Stegun table 9.8).
    CHECK(kernel::besselI0(1) == doctest::Approx(1.266065877752008).epsilon(1e-14));
    CHECK(kernel::besselI0(5) == doctest::Approx(27.23987182360445).epsilon(1e-13));
}

TEST_CASE("windowed-sinc design has unity DC gain and rejects its stopband") {
    std::vector<double> window(64), h(64);
    for (std::size_t t = 0; t < 64; ++t) window[t] = kernel::kaiser(t, 64, 10.5);
    kernel::windowedSinc(h, window, 31.5, 0, 0.5);
    double dc = 0;
    for (double v : h) dc += v;
    CHECK(dc == doctest::Approx(1).epsilon(1e-14));
    auto gainDb = [&](double cyclesPerSample) {
        std::complex<double> acc = 0;
        for (std::size_t t = 0; t < h.size(); ++t)
            acc += h[t] * std::polar(1.0, -2 * pi * cyclesPerSample * double(t));
        return 20 * std::log10(std::abs(acc));
    };
    CHECK(std::abs(gainDb(0.05)) < 0.01);  // passband, well below 0.25 cycles/sample
    CHECK(gainDb(0.35) < -90);             // stopband past the transition
}

TEST_CASE("RT radix-2 and offline FFT agree; offline inverse round-trips") {
    for (std::size_t n : {8u, 256u, 4096u}) {
        supple::dsp::RealFft fft;
        fft.prepare(n);
        std::vector<double> x(n), back(n);
        for (std::size_t i = 0; i < n; ++i)
            x[i] =
                std::sin(0.37 * double(i)) + 0.25 * std::cos(2.1 * double(i)) * kernel::hann(i, n);
        std::vector<std::complex<double>> offline(n / 2 + 1), rt(n / 2 + 1);
        REQUIRE(fft.forward(x, offline));
        REQUIRE(fft.forwardRt(x, rt));
        for (std::size_t k = 0; k <= n / 2; ++k)
            CHECK(std::abs(offline[k] - rt[k]) < 1e-9 * double(n));
        REQUIRE(fft.inverse(offline, back));
        for (std::size_t i = 0; i < n; ++i) CHECK(back[i] == doctest::Approx(x[i]).epsilon(1e-12));
    }
    supple::dsp::RealFft odd;
    odd.prepare(1000);
    std::vector<double> x(1000, 1.0);
    std::vector<std::complex<double>> out(501);
    CHECK(odd.forward(x, out));          // PocketFFT handles any size offline
    CHECK_FALSE(odd.forwardRt(x, out));  // the RT path is power-of-two only
    CHECK(out[0].real() == doctest::Approx(1000));
}
