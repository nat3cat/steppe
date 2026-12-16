// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/analysis/analysis.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <random>

using namespace supple;
using namespace supple::analysis;

namespace {
struct Window {
    std::vector<float> l, r;
    std::array<const float*, 2> data;
    double rate;
    explicit Window(double sampleRate = 48000)
        : l(static_cast<std::size_t>(sampleRate / 4)),
          r(l.size()),
          data{l.data(), r.data()},
          rate(sampleRate) {}
    Signal signal(bool stereo = false) const {
        return {std::span(data).first(stereo ? 2 : 1), static_cast<std::int64_t>(l.size()), rate,
                stereo ? Layout::Stereo : Layout::Mono};
    }
    void add(double hz, double gain, double phase = 0, bool right = false) {
        auto& channel = right ? r : l;
        for (std::size_t i = 0; i < channel.size(); ++i)
            channel[i] +=
                static_cast<float>(gain * std::sin(2 * std::numbers::pi * hz * i / rate + phase));
    }
};

TEST_CASE("window spectrum: off-bin tuning and level survive stereo cancellation") {
    for (const double rate : {8000., 22050., 44100., 48000., 96000., 192000., 384000.}) {
        CAPTURE(rate);
        Window w(rate);
        w.add(443.765, .61, .61);
        w.add(443.765, -.61, .61, true);
        const auto spectrum = requireValue(windowSpectrum(w.signal(true)));
        REQUIRE(spectrum.partials.size() == 1);
        REQUIRE(spectrum.pitches.size() == 1);
        CHECK(spectrum.pitches[0].hz == doctest::Approx(443.765).epsilon(.0001));
        CHECK(spectrum.partials[0].amplitude == doctest::Approx(.61).epsilon(.001));
        CHECK(spectrum.pitches.front().amplitude == spectrum.partials.front().amplitude);
    }
}

TEST_CASE("window spectrum: pitches group harmonics but leave a minor triad intact") {
    Window w;
    w.add(220, .35);
    w.add(440, .3);
    w.add(660.6, .12);
    w.add(880.4, .065);
    w.add(261.63, .27);
    w.add(329.63, .15, 0, true);
    auto a = requireValue(windowSpectrum(w.signal(true)));
    REQUIRE(a.partials.size() == 6);
    REQUIRE(a.pitches.size() == 3);
    CHECK(a.pitches[0].hz == doctest::Approx(220).epsilon(.0001));
    CHECK(a.pitches[1].hz == doctest::Approx(261.63).epsilon(.0001));
    CHECK(a.pitches[2].hz == doctest::Approx(329.63).epsilon(.0001));
    CHECK(a.pitches[0].amplitude == doctest::Approx(.35 / std::sqrt(2.)).epsilon(.001));
    Window bass;
    bass.add(55, .25);
    bass.add(110, .61);
    bass.add(165, .35);
    auto b = requireValue(windowSpectrum(bass.signal()));
    REQUIRE(b.pitches.size() == 1);
    CHECK(b.pitches[0].hz == doctest::Approx(55).epsilon(.0001));
    CHECK(b.partials[0].hz == doctest::Approx(110).epsilon(.0001));
}

TEST_CASE("window spectrum: a high note can coincide with a low note's harmonic") {
    Window piano;
    piano.add(55, .4);
    piano.add(110, .31);
    piano.add(165, .22);
    piano.add(220, .20);
    piano.add(275, .12);
    piano.add(330, .095);
    piano.add(1318.5, .1);
    piano.add(2638.4, .04);
    const auto s = requireValue(windowSpectrum(piano.signal()));
    REQUIRE(s.pitches.size() == 2);
    CHECK(s.pitches[0].hz == doctest::Approx(55).epsilon(.0001));
    CHECK(s.pitches[1].hz == doctest::Approx(1318.5).epsilon(.0001));
}

TEST_CASE("window spectrum: no chord in silence, a DC offset or broadband noise") {
    Window w;
    CHECK(requireValue(windowSpectrum(w.signal())).partials.empty());
    std::fill(w.l.begin(), w.l.end(), .43f);
    CHECK(requireValue(windowSpectrum(w.signal())).pitches.empty());
    std::mt19937 random(2345);
    for (auto& x : w.l) x += static_cast<float>(random() / 4294967296. - .5);
    CHECK(requireValue(windowSpectrum(w.signal())).pitches.empty());
    w.add(466.16, .2);
    auto a = requireValue(windowSpectrum(w.signal()));
    REQUIRE(a.pitches.size() == 1);
    CHECK(a.pitches[0].hz == doctest::Approx(466.16).epsilon(.001));
}

TEST_CASE("window spectrum: a bright chord stays distinct above a lower open string") {
    for (auto root : {65.406, 87.307}) {
        Window w;
        const bool f = root > 80;
        const auto gain = f ? .3 : .1;
        w.add(root, .1);
        for (double key : {261.626, f ? 349.23 : 329.628, f ? 440. : 391.995}) w.add(key, gain);
        auto s = requireValue(windowSpectrum(w.signal()));
        REQUIRE(s.pitches.size() == 4);
        for (double hz : {root, 261.626, f ? 349.23 : 329.628, f ? 440. : 391.995}) {
            CHECK(std::any_of(s.pitches.begin(), s.pitches.end(),
                              [=](Tone t) { return std::abs(t.hz - hz) < .1; }));
        }
    }
}

TEST_CASE("window spectrum: reject filtered noise, group close vibrato sidebands") {
    std::mt19937 g(5);
    for (double cutoff : {100., 1000., 4000.}) {
        Window w;
        const double a = 1 - std::exp(-2 * std::numbers::pi * cutoff / w.rate);
        double x = 0, y = 0;
        for (auto& sample : w.l) {
            const auto u = g() / 4294967296. - .5;
            x += a * (u - x);
            y += a * (x - y);
            sample = static_cast<float>(y);
        }
        CHECK(requireValue(windowSpectrum(w.signal())).pitches.empty());
        w.add(440, .3);
        const auto s = requireValue(windowSpectrum(w.signal()));
        REQUIRE(!s.pitches.empty());
        CHECK(s.pitches.front().hz == doctest::Approx(440).epsilon(.001));
    }
    Window w;
    for (std::size_t i = 0; i < w.l.size(); ++i) {
        double t = 2 * std::numbers::pi * i / w.rate;
        w.l[i] = static_cast<float>(.5 * std::sin(440 * t + 1.8 * std::sin(6 * t)));
    }
    const auto s = requireValue(windowSpectrum(w.signal()));
    REQUIRE(s.pitches.size() == 1);
    CHECK(s.pitches.front().hz == doctest::Approx(440).epsilon(.002));
}

TEST_CASE("window spectrum: bounds and bad samples") {
    Window w;
    auto s = w.signal();
    s.frames = kSpectrumFrames + 1;
    CHECK(requireError(windowSpectrum(s)).code == "analysis.window");
    s.frames = 0;
    CHECK(requireValue(windowSpectrum(s)).partials.empty());
    s.frames = 20;
    CHECK(requireValue(windowSpectrum(s)).partials.empty());
    s.sampleRate = 0;
    CHECK(requireError(windowSpectrum(s)).code == "analysis.sample_rate");
    w.l[2] = std::numeric_limits<float>::infinity();
    CHECK(requireError(windowSpectrum(w.signal())).code == "analysis.samples");
    s = w.signal();
    s.layout = Layout::Stereo;
    CHECK(requireError(windowSpectrum(s)).code == "analysis.layout");
}

}  // namespace
