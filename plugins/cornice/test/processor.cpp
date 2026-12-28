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
#include "../script/shoulder.h"

#include "../script/live.h"
#include "../script/ridge.h"

constexpr int kTaps = 48, kHalf = 24;
#include "../../common/script/loudness.h"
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

TEST(the_fitted_shoulder_is_odd_and_monotone_even_beyond_the_estimated_cycle) {
    C::Harmonic tone;
    for (const double width : {.25, 1.8, 6.}) {
        const C::Shoulder arc{1., dbToGain(-width)};
        for (const double k : {-1.98, -.72, 0., 1.27, 1.65, 1.85, 1.91, 1.96}) {
            for (const double amplitude : {1., 1.06, 2., 11., 1e120}) {
                tone.fit(amplitude, .5 * k * amplitude, k, 0., arc);
                CHECK(tone.mix > 0.);
                double previous = 0.;
                for (int i = 0; i <= 160; ++i) {
                    const double x = amplitude * (i / 128.);
                    const double y = tone.project(x);
                    CHECK(y >= previous && y <= arc.cap);
                    CHECK(tone.project(-x) == -y);
                    previous = y;
                }
            }
            tone.fit(4., 2. * k, k, .1, arc);
            CHECK(tone.mix == 0.);
            CHECK(tone.project(.125) == .125);
        }
    }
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

constexpr int lookahead = 200;

TEST(the_float_screen_leaves_room_for_the_whole_bend_and_a_small_projection) {
    C::ShelterBank bank{};
    bank.prepare();
    for (const auto& point : bank.points) {
        double power = 0.;
        for (double x : point.normal) power += x * x;
        const double travel = C::smallProjection * std::sqrt(power);
        // The screen only selects rows. Allow a quarter of a thousandth
        // for float conversion and summation before the double check.
        CHECK(C::shelterScreen + .00025 + travel + point.width < C::shelterLimit);
        // Older rows are checked in double with two widths to spare.
        CHECK(travel <= point.width);
    }
}

TEST(the_quiet_path_covers_every_filter_even_if_the_signal_stops_now) {
    C::ShelterBank bank{};
    bank.prepare();
    // Check the newest nonzero sample in every position of the filter.
    // Pair opposite weights on adjacent samples. A pair costs at most
    // its common weight times the step, the residual times the peak.
    constexpr int n = C::shelterTaps / 16;
    for (int phase = 0; phase < 16; ++phase)
        for (int start = 0; start < n; ++start) {
            std::array<double, n> taps{};
            double magnitude = 0.;
            for (int i = start; i < n; ++i) {
                taps[i] = bank.taps[16 * i + phase];
                magnitude += std::abs(taps[i]);
            }
            CHECK(magnitude * C::quietPeak < C::shelterLimit);
            if (start == 25) CHECK(magnitude < .71);
            double paired = 0.;
            const auto pair = [&](int i, int j) {
                if (taps[i] * taps[j] < 0.) {
                    const double joint = std::min(std::abs(taps[i]), std::abs(taps[j]));
                    paired += joint;
                    taps[i] -= std::copysign(joint, taps[i]);
                    taps[j] -= std::copysign(joint, taps[j]);
                }
            };
            int centre = start;
            for (int i = start + 1; i < n; ++i)
                if (std::abs(taps[i]) > std::abs(taps[centre])) centre = i;
            for (int i = start; i < centre; ++i) pair(i, i + 1);
            for (int i = n - 1; i > centre; --i) pair(i, i - 1);
            const double rest = magnitude - 2. * paired;
            CHECK(rest * C::lightPeak + paired * C::lightStep < C::shelterLimit);
            CHECK(rest * C::gentlePeak + paired * C::gentleStep < C::shelterLimit);
        }
}

TEST(a_smooth_crest_always_has_room_for_its_fade) {
    C::ShelterBank bank{};
    bank.prepare();
    C::Shelter guard{};
    guard.defer(1., true);
    guard.resume();
    CHECK(guard.safe[11] == 0.);
    constexpr int n = C::shelterTaps / 16;
    for (int phase = 0; phase < 16; ++phase) {
        for (int end = 0; end < n + 11; ++end) {
            // Fold the fade into the weight on the present sample.
            std::array<double, n> taps{};
            for (int j = 0; j < n; ++j) {
                const double h = bank.taps[16 * j + phase];
                if (j >= end)
                    taps[j - end] += h;
                else if (end - j <= 11)
                    taps[0] += h * guard.safe[end - j - 1];
            }
            double total = 0.;
            int centre = 0;
            for (int i = 0; i < n; ++i) {
                total += taps[i];
                if (std::abs(taps[i]) > std::abs(taps[centre])) centre = i;
            }
            // Expand each sample as the centre plus the steps to reach
            // it. With m slack at the centre the first step costs at most
            // m*r, the next m*r*(1+r), and so on in both directions.
            double cost = 0., prefix = 0.;
            for (int j = 1; j < n; ++j) {
                prefix += taps[j - 1];
                const int distance = j <= centre ? centre - j : j - centre - 1;
                const double weight = j <= centre ? prefix : total - prefix;
                cost += std::abs(weight) * C::smoothStep * std::pow(1. + C::smoothStep, distance);
            }
            // The bound is linear in m. Check both ends of the interval.
            CHECK(C::smoothPeak * std::max(std::abs(total), cost) < C::shelterLimit);
        }
    }
}

TEST(the_reserve_covers_changes_of_scale_within_each_reconstruction) {
    // If the centre has reserve m and the neighbours differ by at most
    // a factor r per sample, de-normalising a filtered result adds at most
    // m sum |h[i]| (r^|i-centre| - 1). The normalised signal costs 1-m.
    C::ShelterBank bank{};
    bank.prepare();
    for (int phase = 0; phase < 16; ++phase) {
        double cost = 0.;
        for (int i = 0; i < C::shelterTaps / 16; ++i)
            cost += std::abs(bank.taps[16 * i + phase]) * (std::pow(1.1, std::abs(i - 24)) - 1.);
        CHECK(cost < 1.);
    }
    C::Reserve room;
    double before = room.fraction;
    for (int i = 0; i < 4096; ++i) {
        const double level = (i % 447) < 131 ? 1. : 0.;
        const double margin =
            room.room(i & 1 ? level : -level, 2., 1. - level, -2., i % 5 * .25, .01 * level);
        CHECK(margin <= before * 1.1 && before <= margin * 1.1);
        CHECK(margin >= C::baseRoom && margin <= C::baseRoom + .215);
        before = margin;
    }
}

TEST(the_default_responds_now_even_to_a_one_sample_block) {
    for (double rate : {8000., 44100., 48000., 96000., 384000.}) {
        StockEngine engine;
        CHECK(engine.activate(rate, 1, 2, 2));
        CHECK(engine.latency() == 0);
        CHECK(engine.tail() == 14);
        const double cap = dbToGain(-1.);
        double a = 20., b = -.125;
        double* io[] = {&a, &b};
        engine.process(io, io, 1);
        CHECK(a > .7 * cap && a < cap);
        CHECK(b == -.125);
        for (int i = 0; i < 64; ++i) {
            a = b = 0.;
            engine.process(io, io, 1);
            if (i >= static_cast<int>(engine.tail())) CHECK(a == 0.);
            CHECK(b == 0.);
        }
    }
}

TEST(quiet_treble_survives_in_both_channels_and_beside_a_full_scale_transient) {
    for (const int delay : {0, lookahead}) {
        for (double rate : {8000., 44100., 48000., 96000., 384000.}) {
            StockEngine engine;
            if (delay) engine.set("Lookahead", 1.);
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
}

TEST(a_long_rest_restores_the_live_attack_even_after_extreme_overload) {
    C::ShelterBank bank{};
    bank.prepare();
    C::Live used{}, fresh{};
    const C::Shoulder arc{1., dbToGain(-1.8)};
    for (int i = 0; i < 127; ++i) used.process(i & 1 ? -1e120 : 1e120, arc, arc, bank);
    for (int i = 0; i < C::atRest + 1; ++i) {
        const double y = used.process(0., arc, arc, bank);
        if (i >= C::liveTail) CHECK(y == 0.);
    }
    for (int i = 0; i < 512; ++i) {
        const double x = 3. * std::sin(i * .35 + .83) + std::cos(i * 2.31);
        CHECK(used.process(x, arc, arc, bank) == fresh.process(x, arc, arc, bank));
    }
}

TEST(quiet_tones_close_to_nyquist_keep_their_waveform_and_phase) {
    StockEngine engine;
    engine.set("Lookahead", 1.);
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
            CHECK(std::equal(block.begin() + 384, block.end(), input.begin() + 384 - lookahead));
        }
}

TEST(a_sudden_start_cannot_sustain_its_own_corrections) {
    const double level = .94 * dbToGain(-1.);
    StockEngine engine;
    engine.set("Lookahead", 1.);
    engine.set("Shoulder", .25);
    CHECK(engine.activate(48000, 4096, 1, 1));
    std::array<double, 4096> block{};
    double* io[] = {block.data()};
    for (double f : {.5, .499995, .49988, .498, .497}) {
        for (int i = 0; i < 4096; ++i) block[i] = level * std::cos(2. * kPi * f * i);
        const auto input = block;
        engine.process(io, io, 4096);
        CHECK(std::equal(block.begin() + lookahead + 384, block.end(), input.begin() + 384));
    }
}

TEST(the_reported_tail_covers_the_complete_response_to_an_overload) {
    StockEngine engine;
    engine.set("Lookahead", 1.);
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
    for (const int delay : {0, lookahead}) {
        StockEngine engine;
        if (delay) engine.set("Lookahead", 1.);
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
}

TEST(steady_levels_follow_the_projection_without_a_gain_envelope) {
    StockEngine engine;
    engine.set("Lookahead", 1.);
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
    for (const int delay : {0, lookahead}) {
        const double cap = dbToGain(-1.);
        StockEngine engine;
        if (delay) engine.set("Lookahead", 1.);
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
}

TEST(a_narrow_shoulder_keeps_subthreshold_treble_on_the_diagonal_once_resolved) {
    C::ShelterBank bank{};
    bank.prepare();
    const C::Shoulder arc{1., dbToGain(-.25)};
    const auto check = [&](double hz, double level) {
        C::Live live{};
        double error = 0.;
        for (int i = 0; i < 3000; ++i) {
            const double x = level * std::sin(2. * kPi * hz * i / 48000. + kPi / 4.);
            const double y = live.process(x, arc, arc, bank);
            if (i >= 1500) error = std::max(error, std::abs(y - x));
        }
        CHECK_MSG(error < 1e-12, "%.0f Hz: %.9f", hz, error);
    };
    check(12440., .94);
    check(18680., .84);
}

TEST(a_driven_high_note_settles_without_turning_down_as_drive_rises) {
    // Change level and restart the phase without clearing the continuation.
    // Above a sixth of the sample rate no odd partial above the fundamental
    // fits. A lingering correction can then be heard as unrelated tones.
    C::ShelterBank bank{};
    bank.prepare();
    constexpr int settle = 1050, n = 1200;
    for (double width : {.25, 1.8, 6.}) {
        const C::Shoulder arc{1., dbToGain(-width)};
        for (int bin : {85, 118, 165, 205, 235, 300, 447, 464, 517}) {
            C::Live live{};
            double last = 0.;
            for (double level : {.78, .84, .9, .94, .98, 1., 1.09, 1.2, 1.4, 1.55, 1.7, 1.9, 2.2,
                                 3., 5., 10., 100.}) {
                double real = 0., imag = 0., power = 0.;
                for (int i = 0; i < settle + n; ++i) {
                    const double phase = 2. * kPi * bin * i / n + .25 * kPi;
                    const double x = level * std::sin(phase);
                    const double y = live.process(x, arc, arc, bank);
                    if (i < settle) continue;
                    real += y * std::cos(phase);
                    imag += y * std::sin(phase);
                    power += y * y;
                }
                const double amplitude = 2. * std::hypot(real, imag) / n;
                CHECK_MSG(amplitude >= last - 1e-6, "%d Hz, %.2f dB shoulder, level %.3g", bin * 40,
                          width, level);
                if (bin > n / 6 && level >= 1.2) {
                    CHECK(amplitude > .8);
                    CHECK(2. * power / n - amplitude * amplitude < 1e-8);
                }
                last = amplitude;
            }
        }
    }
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

// Run the same interpolator and parabolic vertex as the stock meter.
double meterPeak(const std::vector<double>& samples) {
    supple::script::Array<supple::script::Array<double, 4>, 48> taps;
    C::designTruePeak(taps);
    C::TruePeak meter{};
    double peak = 0.;
    for (const auto x : samples) peak = std::max(peak, meter.push(x, taps));
    return peak;
}

TEST(any_live_prefix_can_finish_within_the_declared_tail) {
    // Freeze the state just before an unpredictable stop, then complete it
    // with zero input. Probe short bursts, sustained overload and recovery
    // from the cheap path, including at the exact amplitude thresholds.
    C::ShelterBank bank{};
    bank.prepare();
    std::mt19937 random(3327);
    for (double width : {.25, 1.8, 6.}) {
        const C::Shoulder arc{1., dbToGain(-width)};
        C::Live live{};
        std::vector<double> past(64);
        // Finish with a fitted tone so the stop also exercises the
        // transition from a polynomial continuation to silence.
        for (int i = 0; i < 4096 + 512; ++i) {
            const double noise = random() / 2147483648. - 1.;
            const int k = i % 503;
            const double x = i >= 4096 ? 1.3 * std::sin(1.07 * i)
                             : k < 71  ? C::quietPeak * noise
                             : k < 126 ? C::lightPeak * std::sin(i * .57)
                             : k < 184 ? C::gentlePeak * std::sin(i * .2)
                             : k < 213 ? (i % 4 < 2 ? .78 : -.78)
                             : k < 251 ? 50. * noise
                             : k < 364 ? 20.
                             : k < 475 ? -1.5 + .3 * std::sin(i * .01)
                                       : 50. * noise;
            past.push_back(live.process(x, arc, arc, bank));
            if (i % 11 != 0) continue;
            auto stop = live;
            std::vector<double> block(past.end() - 64, past.end());
            for (int j = 0; j < C::liveTail + 64; ++j) {
                const double sample = stop.process(0., arc, arc, bank);
                if (j >= C::liveTail) CHECK(sample == 0.);
                block.push_back(sample);
            }
            CHECK(deliveryPeak(block) <= 1.);
            CHECK(shortPeak(block) <= 1.);
            // The first samples of the replay have no supplied history.
            // Check the meter from the first complete window onwards.
            supple::script::Array<supple::script::Array<double, 4>, 48> taps;
            C::designTruePeak(taps);
            C::TruePeak meter{};
            for (size_t j = 0; j < block.size(); ++j) {
                const double level = meter.push(block[j], taps);
                if (j >= 49) CHECK(level <= 1.);
            }
        }
    }
}

TEST(a_new_carrier_cannot_lift_the_last_crest_on_these_abrupt_changes) {
    C::ShelterBank bank{};
    bank.prepare();
    const auto check = [&](double width, auto input) {
        C::Live live{};
        const C::Shoulder arc{1., dbToGain(-width)};
        constexpr int length = 1050;
        std::vector<double> block(512 + length + C::liveTail + 512);
        for (int i = 0; i < length + C::liveTail; ++i)
            block[512 + i] = live.process(i < length ? input(i) : 0., arc, arc, bank);
        CHECK(deliveryPeak(block) <= 1.);
        CHECK(shortPeak(block) <= 1.);
        CHECK(meterPeak(block) <= 1.);
        CHECK(steepPeak(block) <= 1.);
        CHECK(fullBand<256>(block) <= 1.);
        CHECK(fullBand<512>(block) <= 1.);
    };
    // A carrier that starts near a zero crossing only begins to register
    // on the short filters well after the last high sample has gone out.
    check(.25, [](int i) {
        return i < 90 ? 1.015 : ((i & 1) ? -2.52 : 2.52) * std::sin(.0039 * (i - 99));
    });
    check(1.8, [](int i) { return i < 60 ? .4375 : ((i & 1) ? -.671 : .671); });
    // The first new sample almost agrees with the preceding sinusoid.
    check(.95, [](int i) {
        return .955 * std::sin(i < 139 ? 1.18115 * i - 1.5943 : 3.07892 * (i - 139) - 2.40465);
    });
    // A low note followed by one whose third partial nearly coincides
    // with Nyquist. That partial can reinforce a much earlier peak.
    check(.25, [](int i) {
        return 1.25 * std::sin(i < 415 ? .047986 * i + 3.05192 : 1.044897 * (i - 415) - 1.38854);
    });
    check(.32, [](int i) {
        return std::sin(i < 331 ? .145523 * i + 2.678898 : 2.980286 * (i - 331) - 1.09346);
    });
}

TEST(hann_ripple_is_reduced_on_moving_crests_while_dc_stays_exact) {
    StockEngine engine;
    engine.set("Lookahead", 1.);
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
        std::vector<double> source(length + 1536);
        for (int i = 0; i < length; ++i) source[512 + i] = cap * signal(i);
        for (const int delay : {0, lookahead}) {
            StockEngine engine;
            if (delay) engine.set("Lookahead", 1.);
            engine.set("Shoulder", width);
            CHECK(engine.activate(48000, 257, 1, 1));
            auto block = source;
            for (size_t i = 0; i < block.size(); i += 257) {
                double* io[] = {block.data() + i};
                const int frames = std::min(257, static_cast<int>(block.size() - i));
                engine.process(io, io, frames);
            }
            double samplePeak = 0.;
            for (double x : block) samplePeak = std::max(samplePeak, std::abs(x));
            CHECK(samplePeak <= cap + 1e-15);
            CHECK(engine.safetyResets() == 0);
            const auto end = block.begin() + length + 512 + delay + engine.tail();
            CHECK(std::all_of(end, block.end(), [](double x) { return x == 0.; }));
            const double blackman = fullBand<128>(block) / cap;
            const double kaiserPeak = fullBand<256>(block) / cap;
            const double delivery = deliveryPeak(block) / cap;
            const double hann = shortPeak(block) / cap;
            const double steep = steepPeak(block) / cap;
            if (delay == 0) {
                const double meter = meterPeak(block) / cap;
                CHECK_MSG(meter <= 1., "%s Meridian %+.5f dB from ceiling", name,
                          20. * std::log10(meter));
                CHECK_MSG(delivery <= 1., "%s delivery", name);
                CHECK_MSG(hann <= 1., "%s Hann", name);
            } else {
                // The two-sided detector also tries to keep more energy
                // in alternating carriers near Nyquist.
                CHECK_MSG(blackman > .75, "%s Blackman", name);
                CHECK_MSG(kaiserPeak > .75, "%s Kaiser", name);
            }
            CHECK_MSG(blackman < dbToGain(.03), "%s Blackman %+.4f dB from ceiling", name,
                      20. * std::log10(blackman));
            CHECK_MSG(kaiserPeak < dbToGain(.03), "%s Kaiser %+.4f dB from ceiling", name,
                      20. * std::log10(kaiserPeak));
            CHECK_MSG(delivery < dbToGain(.03), "%s short Kaiser %+.4f dB from ceiling", name,
                      20. * std::log10(delivery));
            CHECK_MSG(hann < dbToGain(.03), "%s short Hann %+.4f dB from ceiling", name,
                      20. * std::log10(hann));
            CHECK_MSG(steep < dbToGain(.03), "%s steep Kaiser %+.4f dB from ceiling", name,
                      20. * std::log10(steep));
            if (longTail) {
                const double extended = fullBand<512>(block) / cap;
                CHECK_MSG(extended < dbToGain(.03), "%s extended Kaiser %+.4f dB from ceiling",
                          name, 20. * std::log10(extended));
            }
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
    for (const int delay : {0, lookahead}) {
        for (double width : {.25, 6.}) {
            StockEngine engine;
            if (delay) engine.set("Lookahead", 1.);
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
}
}  // namespace

SUPPLE_TEST_MAIN
