// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <numbers>
#include <type_traits>
#include <vector>
#include "reference.h"
#include "supple/base/rng.h"
#include "supple/console9/console9.h"
#include "supple/everyconsole/everyconsole.h"

using namespace supple::everyconsole;
namespace {
constexpr double pi = std::numbers::pi;
constexpr std::array<Algorithm, kAlgorithms> kAll{Algorithm::Original, Algorithm::SinAsin,
                                                  Algorithm::Console6, Algorithm::Console7,
                                                  Algorithm::BShifty,  Algorithm::ConsoleZero};
doctest::String label(Algorithm a) {
    constexpr const char* names[]{"original", "sin_asin", "console6",
                                  "console7", "bshifty",  "console_zero"};
    return names[static_cast<unsigned>(a)];
}
template <class T>
using Bits = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
template <class T>
bool identical(T a, T b) {
    return std::bit_cast<Bits<T>>(a) == std::bit_cast<Bits<T>>(b);
}
template <class T>
struct Audio {
    std::vector<T> l, r;
    explicit Audio(size_t n) : l(n), r(n) {}
    bool operator==(const Audio& o) const {
        return std::equal(l.begin(), l.end(), o.l.begin(), identical<T>) &&
               std::equal(r.begin(), r.end(), o.r.begin(), identical<T>);
    }
};
// Swept sine and noise from −60 to +12 dBFS, hot noise to ±4, digital
// silence, and values on both sides of the double and float denormal guards.
template <class T>
Audio<T> signal(double rate = 48000) {
    Audio<T> a(8192);
    supple::Rng rng(4242);
    double phase = 0;
    for (size_t i = 0; i < a.l.size(); ++i) {
        double l = 0, r = 0;
        if (i < 2048) {
            const double t = double(i) / 2047;
            const double level = std::pow(10., (-60 + 72 * t) / 20);
            phase += 2 * pi * (20 + 19980 * t) / rate;
            l = level * std::sin(phase);
            r = level * std::cos(phase * .731);
        } else if (i < 4096) {
            const double level = std::pow(10., (-60 + 72 * double(i - 2048) / 2047) / 20);
            l = rng.uniform(-1, 1) * level;
            r = rng.uniform(-1, 1) * level;
        } else if (i < 6144) {
            l = rng.uniform(-4, 4);
            r = rng.uniform(-4, 4);
        } else if (i < 7168) {
            constexpr double threshold = 1.18e-23;
            const double tiny[]{std::nextafter(threshold, 0.),
                                threshold,
                                std::nextafter(threshold, 1.),
                                -std::nextafter(threshold, 0.),
                                -threshold,
                                -std::nextafter(threshold, 1.),
                                0.,
                                -0.,
                                1e-30,
                                -1e-30,
                                double(std::nextafter(float(threshold), 0.f)),
                                double(float(threshold)),
                                double(std::nextafter(float(threshold), 1.f)),
                                -double(std::nextafter(float(threshold), 0.f)),
                                -double(float(threshold)),
                                -double(std::nextafter(float(threshold), 1.f))};
            l = tiny[i % std::size(tiny)];
            r = tiny[(i + 3) % std::size(tiny)];
        }  // the rest is digital silence
        a.l[i] = T(l);
        a.r[i] = T(r);
    }
    return a;
}
template <class Stage, class T>
Audio<T> run(Stage& stage, const Audio<T>& input, size_t block, double gain = 1.0) {
    Audio<T> out(input.l.size());
    for (size_t off = 0; off < input.l.size(); off += block) {
        const auto n = uint32_t(std::min(block, input.l.size() - off));
        const T* in[]{input.l.data() + off, input.r.data() + off};
        T* o[]{out.l.data() + off, out.r.data() + off};
        stage.process(in, o, n, gain);
    }
    return out;
}
template <class Stage, class T>
void nativeNull(Algorithm algorithm, const std::function<std::unique_ptr<test::Reference>()>& make,
                const char* name) {
    uint64_t total = 0, compared = 0;
    for (int block : {1, 7, 64, 512, 4096}) {
        for (double rate : {44100., 96000.}) {
            auto input = signal<T>(rate);
            const auto seeds = seedsFor(99, uint64_t(block) * 7 + uint64_t(rate));
            Stage port;
            port.setAlgorithm(algorithm);
            port.setStaging(Staging::Native);
            port.reset(seeds);
            const auto actual = run(port, input, size_t(block));
            auto reference = make();
            reference->reset(seeds);
            Audio<T> expected(input.l.size());
            for (size_t off = 0; off < input.l.size(); off += size_t(block)) {
                const auto n = int32_t(std::min(size_t(block), input.l.size() - off));
                T* in[]{input.l.data() + off, input.r.data() + off};
                T* out[]{expected.l.data() + off, expected.r.data() + off};
                reference->process(in, out, n);
            }
            uint64_t different = 0;
            for (size_t i = 0; i < input.l.size(); ++i) {
                different += !identical(actual.l[i], expected.l[i]);
                different += !identical(actual.r[i], expected.r[i]);
            }
            INFO(name << " bits=" << sizeof(T) * 8 << " block=" << block << " rate=" << rate);
            CHECK(different == 0);
            total += different;
            compared += 2 * input.l.size();
        }
    }
    std::printf("NULL %-27s %2zu-bit blocks 1/7/64/512/4096: %llu/%llu samples differ\n", name,
                sizeof(T) * 8, static_cast<unsigned long long>(total),
                static_cast<unsigned long long>(compared));
}
// Independent statements of each curve (ADR-0106), in plain mathematical form.
double clampTo(double x, double c) { return std::clamp(x, -c, c); }
double expectedEncode(Algorithm a, Staging s, double x) {
    const bool unity = s == Staging::Unity;
    switch (a) {
        case Algorithm::Original:
            if (unity) x = clampTo(x, 1 / std::sqrt(3 * std::pow(0.83, 3)));
            return x - std::pow(0.83 * x, 3);
        case Algorithm::SinAsin:
            return std::sin(clampTo(x, pi / 2));
        case Algorithm::Console6:
            // torridgristle's inverse square, before the Herbie reformulation.
            x = clampTo(unity ? x / 2 : x, 1);
            return x > 0 ? 1 - std::pow(1 - x, 2) : -1 + std::pow(1 + x, 2);
        case Algorithm::Console7:
            x = clampTo(x, 1.097);
            return x == 0
                       ? 0
                       : std::sin(std::copysign(x * x, x)) / std::fabs(x) * .8 + std::sin(x) * .2;
        case Algorithm::BShifty: {
            if (unity) x = clampTo(x, 2.0458081538970943);
            const double x2 = x * x;
            return x *
                   (1 - x2 / 8 + x2 * x2 / 128 - x2 * x2 * x2 / 4096 + x2 * x2 * x2 * x2 / 262144);
        }
        case Algorithm::ConsoleZero:
            x = clampTo(unity ? x / 1.4137166941154 : x, 1.4137166941154);
            return x * (2 * 1.4137166941154 - std::fabs(x)) / 2;
    }
    return 0;
}
double expectedDecode(Algorithm a, Staging s, double x) {
    const bool unity = s == Staging::Unity;
    switch (a) {
        case Algorithm::Original:
            if (unity) x = clampTo(x, 1);
            return x + std::pow(0.885 * x, 3);
        case Algorithm::SinAsin:
            return std::asin(clampTo(x, 1));
        case Algorithm::Console6: {
            x = clampTo(x, 1);
            const double y = x > 0 ? 1 - std::sqrt(1 - x) : -1 + std::sqrt(1 + x);
            return unity ? 2 * y : y;
        }
        case Algorithm::Console7:
            x = clampTo(x, 1);
            return x == 0 ? 0
                          : std::asin(std::copysign(x * x, x)) / std::fabs(x) *
                                    (std::numbers::phi - 1) +
                                std::asin(x) * (2 - std::numbers::phi);
        case Algorithm::BShifty: {
            if (unity) x = clampTo(x, 1);
            const double x2 = x * x;
            return x * (1 + x2 / 4 + x2 * x2 / 8 + x2 * x2 * x2 / 16 + x2 * x2 * x2 * x2 / 32);
        }
        case Algorithm::ConsoleZero: {
            x = clampTo(x, 2.8);
            const double y = 2 * x / (3 - std::fabs(x));
            return unity ? 1.5 * y : y;
        }
    }
    return 0;
}
// One double sample through a fresh stage (double I/O adds no dither).
template <class Stage>
double through(Algorithm a, Staging s, double x, double gain = 1.0) {
    Stage stage;
    stage.setAlgorithm(a);
    stage.setStaging(s);
    stage.reset(seedsFor(7, 7));
    double l = 0, r = 0;
    stage.sample(x, -x, l, r, gain);
    // Odd curves; the denormal guard's per-channel noise replaces tiny or nonfinite input.
    if (std::isfinite(x) && std::fabs(x) >= 1.18e-23) CHECK(-l == r);
    return l;
}
double db(double ratio) { return 20 * std::log10(ratio); }
}  // namespace

TEST_CASE("EveryConsole native stages null against the unmodified references") {
    nativeNull<Encode, float>(Algorithm::Console6, test::console6Channel, "Console6Channel");
    nativeNull<Encode, double>(Algorithm::Console6, test::console6Channel, "Console6Channel");
    nativeNull<Decode, float>(Algorithm::Console6, test::console6Buss, "Console6Buss");
    nativeNull<Decode, double>(Algorithm::Console6, test::console6Buss, "Console6Buss");
    nativeNull<Encode, float>(Algorithm::BShifty, test::purestConsole3Channel,
                              "PurestConsole3Channel");
    nativeNull<Encode, double>(Algorithm::BShifty, test::purestConsole3Channel,
                               "PurestConsole3Channel");
    nativeNull<Decode, float>(Algorithm::BShifty, test::purestConsole3Buss, "PurestConsole3Buss");
    nativeNull<Decode, double>(Algorithm::BShifty, test::purestConsole3Buss, "PurestConsole3Buss");
    const auto retro = [] { return test::everyConsole(0.f); };
    const auto zero = [] { return test::everyConsole(1.f); };
    nativeNull<Encode, float>(Algorithm::Original, retro, "EveryConsole A=0 (Retro Ch)");
    nativeNull<Encode, double>(Algorithm::Original, retro, "EveryConsole A=0 (Retro Ch)");
    nativeNull<Decode, float>(Algorithm::ConsoleZero, zero, "EveryConsole A=1 (CZero Bs)");
    nativeNull<Decode, double>(Algorithm::ConsoleZero, zero, "EveryConsole A=1 (CZero Bs)");
}

TEST_CASE("the EveryConsole VST reaches only cases 0 and 11 ((int) A*11.999)") {
    const auto input = signal<double>();
    const auto seeds = seedsFor(3, 4);
    Encode retro;
    retro.reset(seeds);
    const auto expected = run(retro, input, 512);
    // A display of "Sin() Ch", "C6 Bs" or "CZero Ch" still runs the original ConsoleChannel.
    for (float a : {0.f, .1f, .25f, .5f, .9f, std::nextafter(1.f, 0.f)}) {
        auto reference = test::everyConsole(a);
        reference->reset(seeds);
        Audio<double> out(input.l.size());
        auto in = input;
        double* i[]{in.l.data(), in.r.data()};
        double* o[]{out.l.data(), out.r.data()};
        reference->process(i, o, int32_t(in.l.size()));
        INFO("A=" << a);
        CHECK(out == expected);
    }
}

TEST_CASE("every stage matches its independent reference equation in both stagings") {
    std::vector<double> xs;
    for (int k = -3000; k <= 3000; ++k)
        if (k != 0) xs.push_back(double(k) * .001 + 1e-7);
    for (double x : {10., -10., 100., -100., 1e-6, -1e-6, 1e-12, -1e-12}) xs.push_back(x);
    for (auto s : {Staging::Native, Staging::Unity})
        for (auto a : kAll) {
            double worstE = 0, worstD = 0;
            for (double x : xs) {
                const double e = expectedEncode(a, s, x), d = expectedDecode(a, s, x);
                const double ge = through<Encode>(a, s, x), gd = through<Decode>(a, s, x);
                CHECK(identical(ge, encodeCurve(a, s, x)));
                CHECK(identical(gd, decodeCurve(a, s, x)));
                worstE = std::max(worstE, std::fabs(ge - e) / std::max(1., std::fabs(e)));
                worstD = std::max(worstD, std::fabs(gd - d) / std::max(1., std::fabs(d)));
            }
            INFO(label(a) << (s == Staging::Unity ? " unity" : " native"));
            CHECK(worstE < 1e-13);
            CHECK(worstD < 1e-13);
        }
}

TEST_CASE("Unity: every encode and every decode has unity small-signal gain") {
    for (auto a : kAll)
        for (double x : {1e-4, -1e-4, 1e-6, -1e-6}) {
            const double e = db(through<Encode>(a, Staging::Unity, x) / x);
            const double d = db(through<Decode>(a, Staging::Unity, x) / x);
            INFO(label(a) << " x=" << x << " encode=" << e << " dB decode=" << d << " dB");
            CHECK(std::fabs(e) < 0.001);
            CHECK(std::fabs(d) < 0.001);
        }
}

TEST_CASE("Unity: all 36 encode x decode pairs and the Console 9 crossings are level-matched") {
    double worst = 0;
    for (auto ea : kAll)
        for (auto da : kAll)
            // Small signal: Console6 and ConsoleZero are quadratic, so their level
            // deviation is first order in |x| (−0.0065 dB at 3e-3, 2e-4 dB at 1e-4).
            for (double x : {1e-4, -1e-4, 1e-6, -1e-6}) {
                const double y =
                    through<Decode>(da, Staging::Unity, through<Encode>(ea, Staging::Unity, x));
                const double g = db(y / x);
                worst = std::max(worst, std::fabs(g));
                INFO(label(ea) << " -> " << label(da) << " x=" << x << " gain=" << g << " dB");
                CHECK(std::fabs(g) < 0.002);
            }
    // Console 9 (libs/console9, Unity staging) on either side of each curve.
    for (auto a : kAll)
        for (double x : {1e-4, -1e-4}) {
            namespace c9 = supple::console9;
            c9::Channel channel;
            c9::Buss buss;
            channel.setStaging(c9::Staging::Unity);
            buss.setStaging(c9::Staging::Unity);
            channel.set(1);
            buss.set(1);
            const auto pass = [](auto& stage, double v) {
                double l = v, r = v;
                double* io[]{&l, &r};
                stage.process(io, io, 1);
                return l;
            };
            const double toC9 = db(pass(buss, through<Encode>(a, Staging::Unity, x)) / x);
            const double fromC9 = db(through<Decode>(a, Staging::Unity, pass(channel, x)) / x);
            INFO(label(a) << " x=" << x << " ->c9 " << toC9 << " dB, c9-> " << fromC9 << " dB");
            CHECK(std::fabs(toC9) < 0.002);
            CHECK(std::fabs(fromC9) < 0.002);
        }
    std::printf("UNITY 36 pairs worst |gain| = %.3g dB\n", worst);
}

TEST_CASE("Unity: matched SinAsin and Console6 null a single track in double") {
    supple::Rng rng(77);
    std::vector<double> xs;
    for (int i = 0; i < 20000; ++i) xs.push_back(rng.uniform(-1, 1));
    for (int i = 0; i < 2000; ++i) xs.push_back(std::sin(double(i) * .0031));
    for (auto a : {Algorithm::SinAsin, Algorithm::Console6}) {
        Encode encode;
        Decode decode;
        encode.setAlgorithm(a);
        decode.setAlgorithm(a);
        encode.setStaging(Staging::Unity);
        decode.setStaging(Staging::Unity);
        double worst = 0;
        for (double x : xs) {
            if (std::fabs(x) < 1e-20) continue;  // the denormal guard replaces these
            double l = 0, r = 0;
            encode.sample(x, x, l, r);
            decode.sample(l, r, l, r);
            worst = std::max(worst, std::fabs(l - x));
        }
        INFO(label(a) << " worst=" << worst);
        CHECK(worst < 1e-14);
        std::printf("NULL unity %-8s encode->decode max |error| = %.3g\n", label(a).c_str(), worst);
    }
}

TEST_CASE("Unity: hot and nonfinite inputs stay finite and bounded on all twelve stages") {
    constexpr double inf = std::numeric_limits<double>::infinity();
    const double hot[]{
        10., -10., 100., -100., 1e300, -1e300, inf, -inf, std::numeric_limits<double>::quiet_NaN()};
    for (auto a : kAll)
        for (double gain : {1., 4.})
            for (double x : hot) {
                const double e = through<Encode>(a, Staging::Unity, x, gain);
                const double d = through<Decode>(a, Staging::Unity, x, gain);
                Encode fe;
                fe.setAlgorithm(a);
                fe.setStaging(Staging::Unity);
                float fl = 0, fr = 0;
                fe.sample(float(x), float(-x), fl, fr, gain);
                INFO(label(a) << " x=" << x << " gain=" << gain << " encode=" << e
                              << " decode=" << d);
                CHECK(std::isfinite(e));
                CHECK(std::isfinite(d));
                CHECK(std::isfinite(fl));
                CHECK(std::isfinite(fr));
                CHECK(std::fabs(e) <= 1.25);         // BShifty's crest, 1.2213
                CHECK(std::fabs(d) <= 42.0 * gain);  // ConsoleZero at its ±2.8 clamp
                if (!std::isfinite(x)) {
                    // Nonfinite input is digital silence (then the denormal guard).
                    CHECK(identical(e, through<Encode>(a, Staging::Unity, 0., gain)));
                    CHECK(identical(d, through<Decode>(a, Staging::Unity, 0., gain)));
                }
            }
}

TEST_CASE("gain: before the encode curve, after the decode curve, clamped to 0..4") {
    for (auto a : kAll)
        for (auto s : {Staging::Native, Staging::Unity})
            for (double x : {.3, -.7, .05})
                for (double g : {0., .5, 1., 2., 4.}) {
                    INFO(label(a) << " x=" << x << " g=" << g);
                    const double ge = through<Encode>(a, s, x, g);
                    if (g > 0) CHECK(identical(ge, encodeCurve(a, s, x * g)));
                    CHECK(identical(through<Decode>(a, s, x, g), decodeCurve(a, s, x) * g));
                }
    for (auto a : kAll) {
        CHECK(identical(through<Encode>(a, Staging::Unity, .2, 9.),
                        through<Encode>(a, Staging::Unity, .2, 4.)));
        CHECK(identical(through<Decode>(a, Staging::Unity, .2, -1.),
                        through<Decode>(a, Staging::Unity, .2, 0.)));
        CHECK(identical(
            through<Decode>(a, Staging::Unity, .2, std::numeric_limits<double>::quiet_NaN()),
            through<Decode>(a, Staging::Unity, .2, 0.)));
    }
}

template <class Stage, class T>
void determinism() {
    const auto input = signal<T>();
    for (auto s : {Staging::Native, Staging::Unity})
        for (auto a : kAll) {
            Stage stage;
            stage.setAlgorithm(a);
            stage.setStaging(s);
            stage.reset(seedsFor(11, 12));
            const auto whole = run(stage, input, 512, .8);
            const auto after = stage.streams();
            INFO(label(a) << " bits=" << sizeof(T) * 8);
            for (size_t block : {1u, 32u, 512u}) {
                stage.reset(seedsFor(11, 12));
                CHECK(run(stage, input, block, .8) == whole);
                CHECK(stage.streams() == after);
            }
            // carry() continues the replaced stage's streams.
            Stage first, second, replacement;
            for (Stage* p : {&first, &second, &replacement}) {
                p->setAlgorithm(a);
                p->setStaging(s);
            }
            first.reset(seedsFor(5, 6));
            second.reset(seedsFor(5, 6));
            run(first, input, 64);
            run(second, input, 64);
            replacement.carry(first);
            CHECK(replacement.streams() == first.streams());
            CHECK(run(replacement, input, 64) == run(second, input, 64));
        }
}

TEST_CASE("reset, carry and block size never change the output") {
    determinism<Encode, float>();
    determinism<Encode, double>();
    determinism<Decode, float>();
    determinism<Decode, double>();
}

TEST_CASE("float output is dithered and double output only advances the streams") {
    for (auto a : kAll) {
        Encode fe, de;
        fe.setAlgorithm(a);
        de.setAlgorithm(a);
        fe.reset(seedsFor(1, 1));
        de.reset(seedsFor(1, 1));
        const double x = .25;
        float fl = 0, fr = 0;
        double dl = 0, dr = 0;
        fe.sample(float(x), float(x), fl, fr);
        de.sample(x, x, dl, dr);
        CHECK(fe.streams() == de.streams());
        CHECK(identical(dl, encodeCurve(a, Staging::Native, x)));
        CHECK(std::fabs(double(fl) - dl) < 1e-6);
    }
}

TEST_CASE("seeds: console9's derivation, clamped to the reference lower bound") {
    for (uint64_t project : {0ull, 1ull, 0xdeadbeefull})
        for (uint64_t salt : {0ull, 1ull, 2ull, 99ull}) {
            const auto ours = seedsFor(project, salt);
            const auto c9 = supple::console9::seedsFor(project, salt);
            CHECK(ours.left == c9.left);
            CHECK(ours.right == c9.right);
            CHECK(ours.left >= 16386);
            CHECK(ours.right >= 16386);
        }
    Encode stage;
    stage.reset({0, 3});
    CHECK(stage.streams() == Seeds{16386, 16386});
    // Out-of-range enumerators fall back to the defaults rather than reading past a table.
    stage.setAlgorithm(static_cast<Algorithm>(200));
    stage.setStaging(static_cast<Staging>(9));
    CHECK(stage.algorithm() == Algorithm::Original);
    CHECK(stage.staging() == Staging::Native);
    CHECK(identical(encodeCurve(static_cast<Algorithm>(200), Staging::Native, .5),
                    encodeCurve(Algorithm::Original, Staging::Native, .5)));
}
