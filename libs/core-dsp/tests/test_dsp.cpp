// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <complex>
#include <iostream>
#include <limits>
#include <numbers>
#include <vector>

#include "supple/dsp/dsp.h"

using namespace supple::dsp;
// The tables BS.1770-5 publishes for its two filters (Annex 1, tables 1 and 2).
TEST_CASE("BS.1770 coefficients at 48 kHz") {
    auto s = kShelf(48000);
    CHECK(s.b0 == doctest::Approx(1.53512485958697).epsilon(1e-12));
    CHECK(s.b1 == doctest::Approx(-2.69169618940638).epsilon(1e-12));
    CHECK(s.b2 == doctest::Approx(1.19839281085285).epsilon(1e-12));
    CHECK(s.a1 == doctest::Approx(-1.69065929318241).epsilon(1e-12));
    CHECK(s.a2 == doctest::Approx(0.73248077421585).epsilon(1e-12));
    auto h = kHighpass(48000);
    CHECK(h.b0 == 1.0);
    CHECK(h.b1 == -2.0);
    CHECK(h.b2 == 1.0);
    CHECK(h.a1 == doctest::Approx(-1.99004745483398).epsilon(1e-12));
    CHECK(h.a2 == doctest::Approx(0.99007225036621).epsilon(1e-12));
}
TEST_CASE("DSP processing can run on RT thread") {
    DenormalGuard denormals;
    BiquadFilter f;
    f.set(kShelf(48000));
    PolyphaseUpsampler up;
    up.prepare(4);
    double output[4];
    for (int i = 0; i < 1000; ++i) {
        const double v = f.process(i == 0 ? 1 : 0);
        up.process(static_cast<float>(v), output);
    }
    CHECK(std::isfinite(output[0]));
}
TEST_CASE("FFT bin and resampler sine") {
    RealFft fft;
    fft.prepare(1024);
    std::vector<double> input(1024);
    for (int i = 0; i < 1024; ++i) input[i] = std::sin(2 * std::numbers::pi * 32 * i / 1024);
    std::vector<std::complex<double>> output(513);
    CHECK(fft.forward(input, output));
    CHECK(std::abs(output[32]) == doctest::Approx(512).epsilon(1e-10));
    std::vector<float> src(48000);
    for (int i = 0; i < 48000; ++i)
        src[i] = static_cast<float>(std::sin(2 * std::numbers::pi * 1000 * i / 48000));
    auto dst = resample(src, 48000, 44100);
    CHECK(dst.size() == 44100);
    double error = 0;
    for (int i = 100; i < 44000; ++i)
        error = std::max(error, std::abs(static_cast<double>(dst[static_cast<std::size_t>(i)]) -
                                         std::sin(2 * std::numbers::pi * 1000 * i / 44100)));
    CHECK(error < 0.002);
}
TEST_CASE("resampler passband and stopband quality") {
    auto measure = [](double hz) {
        std::vector<float> src(48000);
        for (int i = 0; i < 48000; ++i)
            src[static_cast<std::size_t>(i)] =
                static_cast<float>(std::sin(2 * std::numbers::pi * hz * i / 48000));
        auto dst = resample(src, 48000, 24000);
        double power = 0;
        for (std::size_t i = 100; i < dst.size() - 100; ++i)
            power += static_cast<double>(dst[i]) * static_cast<double>(dst[i]);
        return 10 * std::log10(power / (dst.size() - 200) * 2);
    };
    double ripple = 0;
    for (double hz : {100.0, 1000.0, 2000.0, 4000.0, 6000.0, 8000.0})
        ripple = std::max(ripple, std::abs(measure(hz)));
    const double stop = measure(18000);
    std::cout << "resampler peak ripple 100 Hz-8 kHz=" << ripple << " dB, 18 kHz=" << stop
              << " dB\n";
    CHECK(ripple < 0.02);
    CHECK(stop < -60);
    auto highRatio = [](double hz) {
        std::vector<float> src(192000);
        for (int i = 0; i < 192000; ++i)
            src[static_cast<std::size_t>(i)] =
                static_cast<float>(std::sin(2 * std::numbers::pi * hz * i / 192000));
        const auto dst = resample(src, 192000, 24000);
        double power = 0;
        for (std::size_t i = 100; i < dst.size() - 100; ++i)
            power += static_cast<double>(dst[i]) * static_cast<double>(dst[i]);
        return 10 * std::log10(power / (dst.size() - 200) * 2);
    };
    const double highPass = highRatio(8000), highStop = highRatio(40000);
    std::cout << "resampler 192k->24k 8k=" << highPass << " dB, 40k=" << highStop << " dB\n";
    CHECK(std::abs(highPass) < 0.02);
    CHECK(highStop < -70);
}
TEST_CASE("resampler rejects nonfinite and unrepresentable rate ratios") {
    const std::array<float, 4> input{1, 0, 0, 0};
    for (double invalid : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity()}) {
        CHECK(resample(input, invalid, 48000).empty());
        CHECK(resample(input, 48000, invalid).empty());
    }
    CHECK(resample(input, 1e-300, 1e300).empty());
    CHECK(resample(input, 1e300, 1e-300).empty());
    CHECK(resample(input, 48000, 1e-20).empty());
}

TEST_CASE("a windowed resampler gives resample()'s frames from any window, in any order") {
    // Noise, so that a tap or phase off by one shows in every frame.
    std::vector<float> input(5000);
    std::uint32_t seed = 7;
    for (float& x : input) {
        seed = seed * 1664525u + 1013904223u;
        x = static_cast<float>(static_cast<double>(seed) / 4294967296.0 - 0.5);
    }
    struct Rates {
        double from, to;
    };
    for (const Rates& r : {Rates{44100, 48000}, Rates{48000, 44100}, Rates{192000, 24000},
                           Rates{48000, 48000 / 1.7}, Rates{8000, 192000}, Rates{48000, 48000}}) {
        CAPTURE(r.from);
        CAPTURE(r.to);
        const auto whole = resample(input, r.from, r.to);
        const WindowedResampler windowed(static_cast<std::int64_t>(input.size()), r.from, r.to);
        REQUIRE(windowed.frames() == static_cast<std::int64_t>(whole.size()));
        std::vector<float> got(whole.size(), 99.f);
        // Uneven windows, the last first; each gets only the input it names.
        for (std::int64_t end = windowed.frames(), size = 1; end > 0; size = size * 3 % 997 + 1) {
            const std::int64_t first = std::max<std::int64_t>(0, end - size);
            const auto reads = windowed.reads(first, end - first);
            REQUIRE(reads.first >= 0);
            REQUIRE(reads.first + reads.count <= static_cast<std::int64_t>(input.size()));
            const std::vector<float> only(input.begin() + reads.first,
                                          input.begin() + reads.first + reads.count);
            windowed.process(first, only,
                             std::span(got).subspan(static_cast<std::size_t>(first),
                                                    static_cast<std::size_t>(end - first)));
            end = first;
        }
        CHECK(got == whole);
    }
    CHECK(WindowedResampler(0, 48000, 44100).frames() == 0);
    CHECK(WindowedResampler(100, 48000, 0).frames() == 0);
    CHECK(WindowedResampler(100, 48000, 1).frames() == 0);
}

TEST_CASE("polyphase upsampler ignores short output spans without advancing history") {
    PolyphaseUpsampler tested, reference;
    tested.prepare(4);
    reference.prepare(4);
    std::array<double, 3> shortOutput{123, 123, 123};
    tested.process(1, shortOutput);
    CHECK(shortOutput == std::array<double, 3>{123, 123, 123});
    std::array<double, 4> actual{}, expected{};
    tested.process(0.5f, actual);
    reference.process(0.5f, expected);
    CHECK(actual == expected);
}

TEST_CASE("polyphase interpolation agrees at shared phases across ring wraps") {
    PolyphaseUpsampler coarse, fine;
    // Seven phases exercise a group of four, a pair and a single tail.
    coarse.prepare(7);
    fine.prepare(14);
    std::array<double, 7> a{};
    std::array<double, 14> b{};
    for (int i = 0; i < 96; ++i) {
        const float x = static_cast<float>(std::sin(0.123 * i));
        coarse.process(x, a);
        fine.process(x, b);
        for (std::size_t p = 0; p < a.size(); ++p) REQUIRE(a[p] == b[2 * p]);
    }
}

#if defined(__aarch64__)
namespace {
std::uint64_t fpcr() {
    std::uint64_t value;
    asm volatile("mrs %0, fpcr" : "=r"(value));
    return value;
}
void setFpcr(std::uint64_t value) { asm volatile("msr fpcr, %0" : : "r"(value)); }
}  // namespace
TEST_CASE("arm64 denormal guard sets FZ and restores the entire FPCR across nesting") {
    const auto saved = fpcr();
    constexpr std::uint64_t fz = std::uint64_t{1} << 24;
    const auto original = saved & ~fz;
    setFpcr(original);
    {
        DenormalGuard outer;
        CHECK(fpcr() == (original | fz));
        {
            DenormalGuard inner;
            setFpcr(original);  // a plug-in leaks its mode: inner restores outer
        }
        CHECK(fpcr() == (original | fz));
    }
    const auto restored = fpcr();
    setFpcr(saved);
    CHECK(restored == original);
}
#endif
