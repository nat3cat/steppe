// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::cornice {
#include "../script/ridge.h"
}  // namespace supple::script::cornice

namespace {
namespace C = supple::script::cornice;
using supple::dsp::dbToGain;
using supple::dsp::kPi;
using supple::test::StockEngine;

double reference(double x, double cap, double joint) {
    if (std::abs(x) <= joint) return x;
    const double z = (std::abs(x) - joint) / (cap - joint);
    return std::copysign(joint + (cap - joint) * (z / std::hypot(1.0, z)), x);
}

TEST(the_bend_meets_the_diagonal_then_approaches_the_ceiling_from_below) {
    for (double ceiling : {-12., -1., 0.})
        for (double width : {.25, 1.8, 6.}) {
            const double cap = dbToGain(ceiling);
            const double joint = cap * dbToGain(-width);
            const C::Shoulder arc{cap, joint};
            const double h = (cap - joint) * 1e-5;
            CHECK(arc.project(joint) == joint);
            CHECK_NEAR((arc.project(joint + h) - joint) / h, 1., 1e-8);
            double last = 0.;
            for (int i = 0; i <= 4096; ++i) {
                const double x = i * cap / 1024.;
                const double y = arc.project(x);
                CHECK(y >= last && y < cap);
                if (x <= joint) CHECK(y == x);
                CHECK_NEAR(y, reference(x, cap, joint), 1e-15);
                CHECK(arc.project(-x) == -y);
                last = y;
            }
            CHECK(arc.project(1e40) == cap);
        }
}

TEST(chord_area_includes_only_the_part_beyond_the_joint_even_on_a_zero_crossing) {
    const C::Shoulder arc{1., .8};
    for (double x : {-4., -.801, -.8, .0, .7, .83, 1., 3.}) {
        CHECK_NEAR(arc.mean(x, x), arc.project(x), 1e-15);
        CHECK_NEAR(arc.mean(x, std::nextafter(x, 5.)), arc.project(x), 1e-15);
        for (double y : {-2.1, -.78, .1, .8, .95, 2.}) {
            constexpr int n = 4096;
            double sum = 0.;
            for (int i = 0; i <= n; ++i) {
                const double v = x + (y - x) * i / n;
                const int weight = (i == 0 || i == n) ? 1 : ((i & 1) ? 4 : 2);
                sum += weight * reference(v, 1., .8);
            }
            CHECK_NEAR(arc.mean(x, y), sum / (3. * n), 1e-10);
            CHECK(arc.mean(x, y) == arc.mean(y, x));
        }
    }
    CHECK(arc.mean(1e40, -1e40) == 0.);
    CHECK_NEAR(arc.mean(-2e40, 1e40), -1. / 3., 1e-15);
}

TEST(the_lobe_meets_both_samples_with_their_slopes_and_curvatures) {
    C::Lobe arc;
    const C::Tangent l{1.7, -1.1}, r{-.4, -2.3};
    arc.fit(.45, .94, l, r);
    CHECK(arc.value(0.) == .45);
    CHECK(arc.slope(0.) == l.slope);
    CHECK(arc.bend(0.) == l.bend);
    CHECK_NEAR(arc.value(1.), .94, 1e-14);
    CHECK_NEAR(arc.slope(1.), r.slope, 1e-14);
    CHECK_NEAR(arc.bend(1.), r.bend, 1e-13);
    const double t = arc.top(1., 0.);
    CHECK(t > 0.5 && t < 1.);
    CHECK_NEAR(arc.slope(t), 0., 1e-8);
    CHECK(arc.value(t) > .94);
}

TEST(distant_groups_sum_signed_alternation_under_a_triangle_without_drift) {
    C::Flank flank{};
    std::mt19937 noise(773);
    std::array<double, 4096> wave{};
    for (int i = 0; i < 4096; ++i) {
        if (i < 3072) wave[i] = noise() / 2147483648. - 1.;
        flank.push(i & 255, wave[i]);
        double direct = 0., half = 0.;
        for (int k = 0; k <= std::min(i, 30); ++k) {
            const double weight = 1. - std::abs(k - 15) / 16.;
            direct += ((k & 1) ? weight : -weight) * wave[i - k];
            if (k <= 14) {
                const double shortWeight = 1. - std::abs(k - 7) / 8.;
                half += ((k & 1) ? shortWeight : -shortWeight) * wave[i - k];
            }
        }
        CHECK_NEAR(flank.groups[(i - 15) & 255], direct, 1e-14);
        CHECK_NEAR(flank.halves[(i - 7) & 255], half, 1e-14);
    }
    for (int i = 0; i < 256; ++i) {
        CHECK(flank.groups[i] == 0.);
        CHECK(flank.halves[i] == 0.);
    }
}

TEST(the_short_window_tap_bound_covers_all_six_control_points) {
    C::Stencil stencil{};
    stencil.prepare();
    // The offset window gives the two ends different weights. Sum
    // absolute contributions to cover any combination of polarities.
    double slopes = 0.;
    for (int i = 0; i < 30; ++i)
        slopes += std::abs(stencil.leftProfile[i].slope) + std::abs(stencil.rightProfile[i].slope);
    for (int control = 0; control < 6; ++control) {
        const int k = control < 3 ? control : 5 - control;
        std::array<double, 15> pairs{};
        for (int i = 0; i < 30; ++i) {
            const auto& p = control < 3 ? stencil.leftProfile[i] : stencil.rightProfile[i];
            const double slope = control < 3 ? p.slope : -p.slope;
            pairs[i < 15 ? 14 - i : i - 15] +=
                std::abs(p.height + .2 * k * slope + (k == 2 ? .05 * p.bend : 0.));
        }
        CHECK(pairs[0] < 1.32);
        CHECK(pairs[1] < .48);
        CHECK(pairs[2] < .26);
        CHECK(pairs[3] < .15);
        double rest = 0.;
        for (int i = 4; i < 15; ++i) rest += pairs[i];
        CHECK(rest + .0015 * slopes + 1.2 * .015 < .33);
    }
}

TEST(crest_corrections_taper_continuously_at_zero_and_at_the_ceiling) {
    C::Stencil stencil{};
    stencil.prepare();
    C::Ridge line{};
    line.limits[0] = 1.;
    for (double x : {-1., -.87, -.001, -1e-15, 0., 1e-15, .001, .87, 1.})
        for (double step : {-4., -1., -.01, 0., .01, 1., 4.}) {
            line.samples[0] = x;
            line.move(0, step, 0, stencil, false);
            const double y = line.samples[0];
            CHECK(std::abs(y) <= 1.);
            CHECK(std::abs(y - x) <= std::abs(x) + 1e-16);
            CHECK((y - x) * step >= 0.);
            line.samples[0] = x;
            line.move(0, step, 0, stencil, true);
            CHECK(line.samples[0] == (x * step > 0. ? x : y));
        }
}

constexpr int delay = 200;

TEST(quiet_treble_survives_in_both_channels_and_beside_a_full_scale_transient) {
    for (double rate : {8000., 44100., 48000., 96000., 384000.}) {
        StockEngine engine;
        CHECK(engine.activate(rate, 257, 2, 2));
        CHECK(engine.latency() == delay);
        std::array<double, 257> left{}, right{};
        double* io[] = {left.data(), right.data()};
        const auto quiet = [](int i) { return .33 * std::sin(2.91 * i + .43); };
        bool identical = true;
        for (int n = 0; n < 12; ++n) {
            for (int i = 0; i < 257; ++i) {
                const int at = n * 257 + i;
                left[i] = at == 1500 ? 10. : quiet(at);
                right[i] = quiet(at) * 1e-20;
            }
            engine.process(io, io, 257);
            for (int i = 0; i < 257; ++i) {
                const int at = n * 257 + i - delay;
                const double x = at < 0 ? 0. : quiet(at);
                if (std::abs(at - 1500) > 5) identical &= left[i] == x;
                identical &= right[i] == x * 1e-20;
            }
        }
        CHECK(identical);
        engine.deactivate();
    }
}

TEST(quiet_tones_close_to_nyquist_keep_their_waveform_and_phase) {
    StockEngine engine;
    CHECK(engine.activate(44100, 2048, 1, 1));
    const double amp = .81 * dbToGain(-1.);
    std::array<double, 2048> block{};
    double* io[] = {block.data()};
    for (double phase : {1.8, .8})
        for (double f : {.49988, .39, .43, .465, .48, .487, .49, .495, .497, .499, .4995, .49986}) {
            for (int i = 0; i < 2048; ++i) block[i] = amp * std::sin(2. * kPi * f * i + phase);
            const auto input = block;
            engine.process(io, io, 2048);
            // A frequency change can make a genuine crest at either end.
            CHECK(std::equal(block.begin() + 384, block.end(), input.begin() + 384 - delay));
        }
}

TEST(a_sudden_start_cannot_sustain_its_own_corrections) {
    const double level = .94 * dbToGain(-1.);
    StockEngine engine;
    engine.set("Shoulder", .25);
    CHECK(engine.activate(48000, 4096, 1, 1));
    std::array<double, 4096> block{};
    double* io[] = {block.data()};
    for (double f : {.5, .499995, .49988, .498, .497}) {
        for (int i = 0; i < 4096; ++i) block[i] = level * std::cos(2. * kPi * f * i);
        const auto input = block;
        engine.process(io, io, 4096);
        CHECK(std::equal(block.begin() + delay + 384, block.end(), input.begin() + 384));
    }
}

TEST(the_reported_tail_covers_the_complete_response_to_an_overload) {
    StockEngine engine;
    CHECK(engine.activate(44100, 1024, 1, 1));
    CHECK(engine.tail() == 5);
    std::array<double, 1024> block{};
    double* io[] = {block.data()};
    std::fill_n(block.begin(), 225, 12.);
    engine.process(io, io, 1024);
    const int end = 225 + engine.latency() + static_cast<int>(engine.tail());
    CHECK(block[end - 1] != 0.);
    CHECK(std::all_of(block.begin() + end, block.end(), [](double x) { return x == 0.; }));
}

TEST(nonfinite_samples_are_silence_and_do_not_reset_the_other_channel) {
    StockEngine engine;
    CHECK(engine.activate(48000, 256, 2, 2));
    std::array<double, 256> left{}, right{};
    double* io[] = {left.data(), right.data()};
    right.fill(.25);
    left[3] = std::numeric_limits<double>::quiet_NaN();
    left[7] = std::numeric_limits<double>::infinity();
    left[8] = -std::numeric_limits<double>::infinity();
    engine.process(io, io, 256);
    CHECK(engine.safetyResets() == 0);
    CHECK(std::all_of(left.begin(), left.end(), [](double x) { return x == 0.; }));
    CHECK(std::all_of(right.begin() + delay, right.end(), [](double x) { return x == .25; }));
}

TEST(steady_levels_follow_the_projection_without_a_gain_envelope) {
    StockEngine engine;
    CHECK(engine.activate(48000, 1024, 1, 1));
    std::array<double, 1024> block{};
    double* io[] = {block.data()};
    for (double x : {.25, .72, .75, .8, .85, 1., 2., 10., 50., -.7, -1., -3., 0.}) {
        block.fill(x);
        engine.process(io, io, 1024);
        const double cap = dbToGain(-1.);
        const double want = reference(x, cap, cap * dbToGain(-1.8));
        for (int i = 256; i < 1024; ++i) CHECK_NEAR(block[i], want, 1e-14);
    }
}

TEST(quarter_rate_peaks_are_caught_when_no_sample_even_reaches_the_shoulder) {
    const double cap = dbToGain(-1.);
    StockEngine engine;
    CHECK(engine.activate(48000, 4096, 2, 2));
    std::array<double, 4096> left{}, right{};
    double* io[] = {left.data(), right.data()};
    for (int i = 0; i < 4096; ++i) {
        left[i] = ((i & 2) ? -1. : 1.) * .78 * cap;
        right[i] = -left[i];
    }
    engine.process(io, io, 4096);
    bool mirrored = true;
    double peak = 0.;
    for (int i = 512; i < 4096; ++i) {
        mirrored &= left[i] == -right[i];
        // At a quarter of the sample rate adjacent samples are in quadrature.
        peak = std::max(peak, std::hypot(left[i], left[i - 1]));
    }
    CHECK(mirrored);
    CHECK(peak > .96 * cap);
    CHECK(peak <= cap);
}

// I0(beta sqrt(1 - x^2)) for the Kaiser window. Its constant scale factor
// cancels when each phase is normalised for unity DC gain.
double kaiser(double x, double beta) {
    const double a = .25 * beta * beta * (1. - x * x);
    double term = 1., sum = 1.;
    for (int i = 1; i <= 24; ++i) {
        term *= a / (i * i);
        sum += term;
    }
    return sum;
}

// Independent of the detector. Convolve the padded output with a
// normalised windowed sinc at each phase, including integer positions.
template <int count>
double reconstructed(const std::vector<double>& samples, int phases, auto kernel,
                     bool normalize = true) {
    std::array<double, count> taps{};
    double peak = 0.;
    for (int phase = 0; phase < phases; ++phase) {
        double total = 0.;
        for (int j = 0; j < count; ++j) {
            taps[j] = kernel(j, phase / static_cast<double>(phases));
            total += taps[j];
        }
        if (!normalize) total = 1.;
        for (size_t i = 0; i + taps.size() <= samples.size(); ++i) {
            double value = 0.;
            for (size_t j = 0; j < taps.size(); ++j) value += taps[j] * samples[i + j];
            peak = std::max(peak, std::abs(value / total));
        }
    }
    return peak;
}

template <int radius>
double fullBand(const std::vector<double>& samples) {
    return reconstructed<2 * radius>(samples, 16, [](int j, double phase) {
        const double x = j - radius + 1 - phase;
        if (phase == 0.) return x == 0. ? 1. : 0.;
        const double a = kPi * x / radius;
        const double w = radius == 128 ? .42 + .5 * std::cos(a) + .08 * std::cos(2. * a)
                                       : kaiser(x / radius, 10.);
        return w * std::sin(kPi * x) / (kPi * x);
    });
}

double deliveryPeak(const std::vector<double>& samples) {
    // The meter's four phases start at 15.5 and advance through 16.25.
    // Keep the earlier quarter position too.
    return reconstructed<32>(samples, 5, [](int j, double phase) {
        const double a = kPi * .94 * (j - 15.25 - 1.25 * phase);
        return kaiser((j - 15.5) / 15.5, 8.6) * (a == 0. ? 1. : std::sin(a) / a);
    });
}

double shortPeak(const std::vector<double>& samples) {
    // The raw twelve-tap window has a small ripple even on DC.
    return reconstructed<12>(
        samples, 4,
        [](int j, double phase) {
            const double a = kPi * (j - 5. - phase);
            return a == 0. ? 1. : (.5 + .5 * std::cos(a / 6.)) * std::sin(a) / a;
        },
        false);
}

double steepPeak(const std::vector<double>& samples) {
    return reconstructed<208>(samples, 8, [](int j, double phase) {
        const double x = j - 103. - phase;
        const double a = kPi * .956 * x;
        return kaiser(x / 104., 13.) * (a == 0. ? 1. : std::sin(a) / a);
    });
}

TEST(hann_ripple_is_reduced_on_moving_crests_while_dc_stays_exact) {
    StockEngine engine;
    CHECK(engine.activate(48000, 1024, 2, 2));
    std::vector<double> flat(1024, 8.), moving(1024);
    for (int i = 0; i < 1024; ++i) moving[i] = 8. + .5 * std::sin(.04 * i);
    double* io[] = {flat.data(), moving.data()};
    engine.process(io, io, 1024);
    flat.erase(flat.begin(), flat.begin() + 512);
    moving.erase(moving.begin(), moving.begin() + 512);
    const double cap = dbToGain(-1.);
    for (double x : flat) CHECK_NEAR(x, reference(8., cap, cap * dbToGain(-1.8)), 1e-14);
    // The raw reconstruction reads high even on this constant.
    CHECK(shortPeak(flat) > cap * dbToGain(.007));
    CHECK(shortPeak(moving) < cap * dbToGain(.002));
}

TEST(reconstructed_crests_on_attacks_sweeps_tones_and_overload) {
    constexpr int length = 4096;
    const double cap = dbToGain(-1.);
    const auto check = [cap](const char* name, auto signal, double width = 1.8,
                             bool longTail = false) {
        StockEngine engine;
        engine.set("Shoulder", width);
        CHECK(engine.activate(48000, 257, 1, 1));
        std::vector<double> block(length + 1536);
        for (int i = 0; i < length; ++i) block[512 + i] = cap * signal(i);
        for (size_t i = 0; i < block.size(); i += 257) {
            double* io[] = {block.data() + i};
            const int frames = std::min(257, static_cast<int>(block.size() - i));
            engine.process(io, io, frames);
        }
        double samplePeak = 0.;
        for (double x : block) samplePeak = std::max(samplePeak, std::abs(x));
        CHECK(samplePeak <= cap + 1e-15);
        CHECK(engine.safetyResets() == 0);
        const double blackman = fullBand<128>(block) / cap;
        const double kaiserPeak = fullBand<256>(block) / cap;
        const double delivery = deliveryPeak(block) / cap;
        const double hann = shortPeak(block) / cap;
        const double steep = steepPeak(block) / cap;
        CHECK_MSG(blackman > .75 && blackman < dbToGain(.03), "%s Blackman %+.4f dB from ceiling",
                  name, 20. * std::log10(blackman));
        CHECK_MSG(kaiserPeak > .75 && kaiserPeak < dbToGain(.03), "%s Kaiser %+.4f dB from ceiling",
                  name, 20. * std::log10(kaiserPeak));
        CHECK_MSG(delivery < dbToGain(.03), "%s short Kaiser %+.4f dB from ceiling", name,
                  20. * std::log10(delivery));
        CHECK_MSG(hann < dbToGain(.03), "%s short Hann %+.4f dB from ceiling", name,
                  20. * std::log10(hann));
        CHECK_MSG(steep < dbToGain(.03), "%s steep Kaiser %+.4f dB from ceiling", name,
                  20. * std::log10(steep));
        if (longTail) {
            const double extended = fullBand<512>(block) / cap;
            CHECK_MSG(extended < dbToGain(.03), "%s extended Kaiser %+.4f dB from ceiling", name,
                      20. * std::log10(extended));
        }
    };
    check("impulses", [](int i) { return i % 509 <= i / 509 ? 15. : 0.; });
    check("sweep", [](int i) { return 3. * std::sin(kPi * .48 * i * i / length); });
    // Even low-level samples can add up at a reversal when alternating
    // sidelobes reinforce the crest over hundreds of samples.
    check("Nyquist reversals", [](int i) { return ((i + i / 157) & 1) ? -.65 : .65; });
    check("long reversal", [](int i) { return ((i + i / 1021) & 1) ? -.6 : .6; }, 1.8, true);
    check("medium reversal", [](int i) { return ((i + i / 517) & 1) ? -.46 : .46; });
    check("quiet reversal", [](int i) { return ((i + i / 343) & 1) ? -.29 : .29; });
    const auto carrier = [](int i) { return ((i + i / 1021) & 1) ? -1. : 1.; };
    const auto dip = [carrier](int i) {
        return carrier(i) * (1. - std::exp(-std::abs(i - 2042) / 8.));
    };
    // The largest crest can fall more than a hundred samples before
    // the phase change, or on a flank of the dip through zero.
    check("narrow reversal", [carrier](int i) { return .975 * carrier(i); }, .25);
    check("narrow dip", [dip](int i) { return .98 * dip(i); }, .25);
    check("medium dip", [dip](int i) { return .94 * dip(i); }, .6);
    check("soft dip", [dip](int i) { return .62 * dip(i); }, 1.8, true);
    check("return from reversal", [carrier](int i) { return .685 * carrier(i); }, .25, true);
    check("bursts", [](int i) { return (i / 29) % 2 ? 0. : ((i & 1) ? -.8 : .8); });
    for (double f : {.4995, .49986})
        check("gated tone",
              [f](int i) { return (i / 421) % 2 ? 0. : .78 * std::sin(2. * kPi * i * f + .83); });
    // At the narrowest shoulder almost the whole alternating waveform
    // stays on the diagonal, even on the final samples of the ramp.
    check(
        "alternating ramp",
        [](int i) { return i < 1024 ? ((i & 1) ? -1. : 1.) * (.79 + .133 * i / 1023.) : 0.; }, .25);
    check(
        "five-sample burst",
        [](int i) { return i < 5 ? ((i & 1) ? 1. : -1.) * (.812 + .04 * i) : 0.; }, .25);
    // Rounding one crest here can push its neighbour back out even
    // with silence on both sides of the burst.
    check(
        "neighbouring crests",
        [](int i) {
            constexpr int signs[] = {-1, -1, -1, 1, 1, 1, -1, 1, 1, -1, 1};
            return i < 11 ? .94 * signs[i] : 0.;
        },
        .25);
    check(
        "alternating pairs",
        [](int i) {
            constexpr int signs[] = {-1, 1, -1, -1, 1, -1, -1, 1, -1, -1, -1};
            return i < 11 ? .94 * signs[i] : 0.;
        },
        .25);
    check("two tones", [](int i) { return 1.8 * std::cos(.33 * i) + 1.4 * std::sin(.57 * i); });
    // In this mixture the bandlimited peak falls on an integer sample.
    check("short window", [](int i) {
        const double phase = 2. * kPi * i / 31.;
        return 10. * std::sin(11. * phase + .3) + 9. * std::cos(15. * phase + .6);
    });
    // The forward quarter position (16.25) exposes the short
    // bandlimited crest in this burst.
    check("forward quarter", [](int i) {
        constexpr int levels[] = {-1, 2, 2, 2, -2, 3, 1, 1, 0, 0, 3, 2, 0, -1, -2, -3, -2, -3};
        return i < 18 ? levels[i] / 3. : 0.;
    });
    // The raw Hann and the steep low-pass both reveal crests that
    // disappear under the full-band and gentler low-pass windows.
    check("different bandwidths", [](int i) {
        const double phase = 2. * kPi * i / 31.;
        return 6. * (std::sin(5. * phase) + .2 * std::cos(14. * phase + .35));
    });
    check("attacks", [](int i) {
        const double age = i % 353;
        return 4. * std::exp(-.023 * age) * (std::sin(.071 * age) + .5 * std::cos(1.34 * age));
    });
    std::mt19937 noise(751);
    check("noise", [&noise](int) { return 12. * (noise() / 2147483648. - 1.); });
    for (double phase : {.01, .36, .78, 1.44})
        check("tone", [phase](int i) { return 2. * std::sin(.463 * kPi * i + phase); });
}

TEST(full_float_range_and_descending_ceiling_are_safe_even_with_peaks_in_flight) {
    for (double width : {.25, 6.}) {
        StockEngine engine;
        engine.set("Drive", 30.);
        engine.set("Shoulder", width);
        engine.set("Ceiling", 0.);
        CHECK(engine.activate(44100, 257, 1, 1));
        std::array<double, 257> block{};
        double* io[] = {block.data()};
        constexpr double big = std::numeric_limits<float>::max();
        constexpr double huge = std::numeric_limits<double>::max();
        constexpr std::array<double, 12> levels{big,   big, -big, 0.,   -1.,  huge,
                                                -huge, 1.,  0.,   -big, .003, 1e-20};
        for (double db : {0., -12., -2.75, -8., -.1, -10.5, -12.}) {
            engine.set("Ceiling", db);
            for (size_t i = 0; i < block.size(); ++i) block[i] = levels[i % levels.size()];
            engine.process(io, io, 257);
            double peak = 0.;
            for (const double x : block) {
                CHECK(std::isfinite(x));
                peak = std::max(peak, std::abs(x));
            }
            CHECK(peak > .1);
            CHECK(peak <= dbToGain(db) + 1e-15);
            CHECK(engine.safetyResets() == 0);
        }
    }
}
}  // namespace

SUPPLE_TEST_MAIN
