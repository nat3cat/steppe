// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <random>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::cornice {
#include "../script/crest.h"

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
    const double theta = std::atan((std::abs(x) - joint) / (1.5 * (cap - joint)));
    return std::copysign(
        joint + (cap - joint) * (std::sin(theta) * (1. + .5 * std::cos(theta) * std::cos(theta))),
        x);
}

TEST(the_bend_meets_the_diagonal_then_approaches_the_ceiling_from_below) {
    for (double ceiling : {-12., -1., 0.})
        for (double width : {.25, 1.8, 6., 8., 16.}) {
            const double cap = dbToGain(ceiling);
            const double joint = cap * dbToGain(-width);
            const C::Petal arc{cap, joint};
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
    const C::Petal arc{1., .8};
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
    for (const double width : {.25, 1.8, 6., 8., 16.}) {
        const C::Petal arc{1., dbToGain(-width)};
        for (const double k : {-1.98, -.72, 0., 1.27, 1.65, 1.85, 1.91, 1.96}) {
            for (const double amplitude : {1., 1.06, 2., 11., 1e120}) {
                tone.fit(amplitude, .5 * k * amplitude, .5 * k * amplitude, k, 0., arc);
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
            tone.fit(4., 2. * k, 2. * k, k, .1, arc);
            CHECK(tone.mix == 0.);
            CHECK(tone.project(.125) == .125);
        }
    }
}

constexpr int delay = 1;

TEST(a_centre_uses_both_chords_but_a_future_hit_cannot_precede_silence) {
    C::Bloom bloom;
    bloom.prepare(48000.);
    CHECK(bloom.process(0., 0., 20., 1., .4) == 0.);
    const double rising = bloom.process(0., 2., 3., 1., .4);
    C::Bloom mirror;
    mirror.prepare(48000.);
    CHECK_NEAR(mirror.process(3., 2., 0., 1., .4), rising, 1.e-15);
    C::Bloom isolated;
    isolated.prepare(48000.);
    CHECK(0. < isolated.process(0., 2., 0., 1., .4));
    CHECK(isolated.process(0., 2., 0., 1., .4) < rising);
}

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
    // Every possible cut followed by silence, including the longest
    // filter on a signal alternating with the signs of its taps.
    constexpr int n = C::shelterTaps / 16;
    for (int phase = 0; phase < 16; ++phase)
        for (int start = 0; start < n; ++start) {
            double magnitude = 0.;
            for (int i = start; i < n; ++i) magnitude += std::abs(bank.taps[16 * i + phase]);
            CHECK(magnitude * C::quietPeak < C::shelterLimit);
            if (start == 25) CHECK(magnitude < .71);
        }
}

TEST(resuming_the_guard_matches_accumulating_every_filter_in_order) {
    C::ShelterBank bank{};
    bank.prepare();
    C::Shelter running{}, resumed{};
    std::array<double, C::shelterTaps> reference{};
    bool identical = true;
    for (int frame = 0; frame < 150; ++frame) {
        const double x = std::cos(.163 * frame) * std::sin(1.94 * frame);
        running.advance(x, bank);
        resumed.remember(x);
        for (int i = 0; i < C::shelterTaps - 16; ++i)
            reference[i] = reference[i + 16] + x * bank.taps[i + 16];
        if (frame % 11 != 0) continue;
        resumed.rebuild(bank);
        // The running path retires older rows as they fall out of reach.
        // Both paths must still have every sum from the active centre on.
        for (int i = C::shelterStart; i < C::shelterTaps; ++i)
            identical &= reference[i] == running.past[i] && reference[i] == resumed.past[i];
    }
    CHECK(identical);
}

TEST(the_curvature_bound_covers_every_phase_and_every_end_of_the_fade) {
    C::ShelterBank bank{};
    bank.prepare();
    C::Shelter guard{};
    guard.defer(1., true);
    guard.resume();
    CHECK(guard.safe[11] == 0.);
    using Bound = C::Curvature;
    constexpr int n = C::shelterTaps / 16;
    for (int phase = 0; phase < 16; ++phase) {
        for (int end = 0; end < n + 11; ++end) {
            // Fold the fade into the weight on the newest sample. Index i
            // means i samples old. The row may extend into the past only.
            std::array<double, n> h{};
            for (int j = 0; j < n; ++j) {
                const double tap = bank.taps[16 * j + phase];
                if (j >= end)
                    h[j - end] += tap;
                else if (end - j <= 11)
                    h[0] += tap * guard.safe[end - j - 1];
            }
            double total = 0., moment = 0.;
            int k = 0;
            for (int i = 0; i < n; ++i) {
                total += h[i];
                moment += i * h[i];
                if (std::abs(h[i]) > std::abs(h[k])) k = i;
            }
            // Two weights at k and k+1 reproduce the row on every
            // straight line. Near the end the pair can extrapolate.
            if (std::abs(total) > .25) k = std::clamp(static_cast<int>(moment / total), 0, n - 2);
            CHECK(k <= Bound::lastPair);
            const double b = moment - k * total, a = total - b;
            if (k == 0) {
                CHECK(std::abs(total) <= Bound::pair);
                CHECK(std::abs(b) <= Bound::older || std::abs(a) + std::abs(b) <= Bound::pair);
            } else {
                CHECK(std::abs(a) + std::abs(b) <= Bound::pair);
            }
            h[k] -= a;
            h[k + 1] -= b;
            // Remove a multiple of (1, -2, 1) at each step. The remainder
            // must fit the decaying budgets on both sides of the pair.
            for (int i = 1; i < n - 1; ++i) {
                const double c = h[i - 1];
                const double first = i <= k ? Bound::newer : Bound::older;
                const int distance = i <= k ? k - i : i - k - 1;
                CHECK(std::abs(c) <= first * std::pow(Bound::decay, distance));
                h[i] += 2. * c;
                h[i + 1] -= c;
            }
            CHECK(std::abs(h[n - 2]) + std::abs(h[n - 1]) < 1e-11);
            CHECK(Bound::limit + 1e-11 < C::shelterLimit);
        }
    }
}

TEST(the_cycle_bound_covers_every_pitch_phase_and_position_of_the_cut) {
    using Run = C::Cycle;
    using Wave = std::complex<double>;
    using Spectrum = std::array<Wave, 3>;
    C::ShelterBank bank{};
    bank.prepare();
    C::Taper taper;
    constexpr int n = Run::history;
    static_assert(n * 16 == C::shelterTaps);
    CHECK(taper.weight[11] == 0.);
    for (double w : taper.weight) CHECK(std::abs(w) <= 1.);
    for (int p = 0; p < 16; ++p) {
        double sum = 0., second = 0.;
        for (int j = 0; j < n; ++j) {
            const double tap = std::abs(bank.taps[16 * j + p]);
            sum += tap;
            second += tap * (j - 24) * (j - 24);
        }
        CHECK(sum < 2.65);
        CHECK(second < 44.);
    }

    // A recurrence error contributes at most error / sin(w) to each
    // earlier sample. The last pair fixes the radius. The slope of
    // the polynomial is below 1.6 throughout this enlarged interval.
    const double sine = std::sqrt(1. - .25 * Run::maxStep * Run::maxStep);
    const double drift = (n - 2) * Run::residual / sine + 1. - std::sqrt(1. - Run::radiusError);
    CHECK(drift < .001);
    const double error = 2.65 * (Run::mismatch + 1.6 * drift);
    // For any extra margin d, (1.014 + d) (0.984 - d) is largest at d = 0.
    CHECK(1.014 * .984 + error + 1e-9 < C::shelterLimit);

    // Vary pitch and starting phase independently. A linear interpolant
    // misses by at most max |f''| times grid spacing squared over eight.
    // The three partials weighted by harmonic number squared sum to at
    // most 1.13 + 9 * .1375 + 25 * .0075. In pitch, include the second
    // derivative of the extra margin as well.
    constexpr int pitches = 512, phases = 96;
    constexpr double dw = kPi / pitches, dt = kPi / phases;
    constexpr double interpolate = ((2.56 * 44. + .46) * dw * dw + 2.56 * 2.65 * dt * dt) / 8.;
    const auto wave = [](double a) {
        return Spectrum{std::polar(1., a), std::polar(1., 3. * a), std::polar(1., 5. * a)};
    };
    std::array<Spectrum, phases> turns{};
    for (int i = 0; i < phases; ++i) turns[i] = wave(i * dt);
    // Below the first split the full range of both coefficients fits.
    // Past it only the third needs checking, then only the fundamental.
    // Overlap by a grid point so each interval uses a smooth bound.
    constexpr int split = 132, end = 151;
    CHECK(2. * std::cos(split * dw) <= 1.38);
    CHECK(2. * std::cos(end * dw) <= 1.21);
    double worst = 0.;
    for (int i = 0; i <= pitches; ++i) {
        const double k = 2. * std::cos(i * dw);
        std::array<Spectrum, n> basis{};
        for (int j = 0; j < n; ++j) basis[j] = wave((j - 24) * (i * dw));
        for (int p = 0; p < 16; ++p) {
            for (int cut = 0; cut < n + 11; ++cut) {
                Spectrum z{};
                for (int j = std::max(0, cut - 11); j < n; ++j) {
                    const double fade = j < cut ? taper.weight[cut - j - 1] : 1.;
                    const double tap = bank.taps[16 * j + p] * fade;
                    z[0] += tap * basis[j][0];
                    if (i <= end) {
                        z[1] += tap * basis[j][1];
                        z[2] += tap * basis[j][2];
                    }
                }
                worst = std::max(worst, std::abs(z[0]) - C::Partials{}.margin(k));
                if (i > end) continue;
                const double extra = i <= split ? 0. : C::Partials{.46, 0.}.margin(k);
                // Expand the polynomial on a cosine. Its response is
                // affine in both coefficients, so the corners suffice.
                for (const auto& turn : turns) {
                    const double a = (z[0] * turn[0]).real();
                    const double b = (z[1] * turn[1]).real();
                    const double third = .46 * (a - b) / 4.;
                    worst = std::max(worst, std::abs(a + third) - extra);
                    if (i > split) continue;
                    const double c = (z[2] * turn[2]).real();
                    const double fifth = .12 * (2. * a - 3. * b + c) / 16.;
                    worst = std::max(worst, std::abs(a + fifth));
                    worst = std::max(worst, std::abs(a + third + fifth));
                }
            }
        }
    }
    CHECK(worst + interpolate < 1.014);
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
            room.room(i & 1 ? level : -level, 2., 1. - level, -2., i % 5 * .25, .01 * level, .97);
        CHECK(margin <= before * 1.1 && before <= margin * 1.1);
        CHECK(margin >= C::baseRoom && margin <= C::baseRoom + .215);
        before = margin;
    }
}

TEST(every_rate_has_one_sample_of_latency_even_in_one_frame_blocks) {
    for (double rate : {8000., 44100., 48000., 96000., 384000.}) {
        StockEngine engine;
        CHECK(engine.activate(rate, 1, 2, 2));
        CHECK(engine.latency() == delay);
        CHECK(engine.tail() == C::crestTail);
        const double cap = dbToGain(-1.);
        double a = 20., b = -.125;
        double* io[] = {&a, &b};
        engine.process(io, io, 1);
        CHECK(a == 0. && b == 0.);
        a = b = 0.;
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

TEST(a_long_rest_restores_the_attack_even_after_extreme_overload) {
    C::ShelterBank bank{};
    bank.prepare();
    C::Crest used{}, fresh{};
    used.bloom.prepare(48000.);
    fresh.bloom.prepare(48000.);
    const C::Petal arc{1., dbToGain(-1.8)};
    for (int i = 0; i < 127; ++i) used.process(i & 1 ? -1e120 : 1e120, arc, bank);
    for (int i = 0; i < C::atRest + 1; ++i) {
        const double y = used.process(0., arc, bank);
        if (i >= C::crestTail + delay) CHECK(y == 0.);
    }
    for (int i = 0; i < 512; ++i) {
        const double x = 3. * std::sin(i * .35 + .83) + std::cos(i * 2.31);
        CHECK(used.process(x, arc, bank) == fresh.process(x, arc, bank));
    }
}

TEST(a_floating_point_overload_cannot_swallow_the_following_note) {
    // No silence between the burst and the note, so the rest reset
    // cannot rescue a detector with an unbounded release time.
    for (double rate : {44100., 96000.}) {
        StockEngine engine;
        CHECK(engine.activate(rate, 256, 2, 2));
        std::array<double, 256> left{}, right{};
        double* io[] = {left.data(), right.data()};
        const auto note = [rate](int i) { return .11 * std::cos(2. * kPi * 440. * i / rate); };
        double error = 0.;
        for (int start = 0; start < rate * .13; start += 256) {
            for (int i = 0; i < 256; ++i) {
                const int n = i + start;
                left[i] = n < 90 ? std::numeric_limits<float>::max() : note(n);
                right[i] =
                    n < 90 ? std::numeric_limits<double>::max() * std::cos(.3 * n) : -note(n);
            }
            engine.process(io, io, 256);
            for (int i = 0; i < 256; ++i) {
                const int n = i + start - delay;
                if (n < 90 + .1 * rate) continue;
                error =
                    std::max({error, std::abs(left[i] - note(n)), std::abs(right[i] + note(n))});
            }
        }
        CHECK(error < 2e-7);
        CHECK(engine.safetyResets() == 0);
    }
}

TEST(near_nyquist_reversals_cannot_sustain_their_own_corrections) {
    StockEngine engine;
    engine.set("Shoulder", .25);
    CHECK(engine.activate(48000, 4096, 1, 1));
    std::array<double, 4096> block{};
    double* io[] = {block.data()};
    for (double f : {.5, .499995, .49988, .498, .497, .43, .465, .48, .487, .49, .495}) {
        for (int i = 0; i < 4096; ++i) block[i] = .94 * dbToGain(-1.) * std::cos(2. * kPi * f * i);
        engine.process(io, io, 4096);
        for (double y : block) CHECK(std::abs(y) <= dbToGain(-1.));
        block.fill(0.);
        engine.process(io, io, 4096);
        for (size_t i = delay + engine.tail(); i < block.size(); ++i) CHECK(block[i] == 0.);
    }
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

TEST(no_memory_or_level_change_below_the_joint) {
    StockEngine engine;
    CHECK(engine.activate(48000, 1024, 1, 1));
    std::array<double, 1024> block{};
    double* io[] = {block.data()};
    double previous = 0.;
    for (double x : {.25, -.05, .30, -.1, .03, -.16, 0.}) {
        block.fill(x);
        engine.process(io, io, 1024);
        CHECK(block.front() == previous);
        for (int i = 1; i < 1024; ++i) CHECK(block[i] == x);
        previous = x;
    }
}

TEST(quarter_rate_peaks_are_caught_when_no_sample_even_reaches_the_shoulder) {
    const double cap = dbToGain(-1.);
    StockEngine engine;

    engine.set("Shoulder", 1.8);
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

TEST(a_narrow_shoulder_keeps_subthreshold_treble_on_the_diagonal_once_resolved) {
    C::ShelterBank bank{};
    bank.prepare();
    const C::Petal arc{1., dbToGain(-.25)};
    const auto check = [&](double hz, double level) {
        C::Crest live{};
        live.bloom.prepare(48000.);
        double error = 0.;
        for (int i = 0; i < 3000; ++i) {
            const double x = level * std::sin(2. * kPi * hz * i / 48000. + kPi / 4.);
            const double y = live.process(x, arc, bank);
            if (i >= 1500)
                error = std::max(
                    error, std::abs(y - level * std::sin(2. * kPi * hz * (i - delay) / 48000. +
                                                         kPi / 4.)));
        }
        CHECK_MSG(error < 1e-12, "%.0f Hz: %.9f", hz, error);
    };
    check(12440., .94);
    check(18680., .84);
    check(9400., .84);
}

TEST(a_driven_high_note_settles_without_turning_down_as_drive_rises) {
    // Change level and restart the phase without clearing the continuation.
    // Above a sixth of the sample rate no odd partial above the fundamental
    // fits. A lingering correction can then be heard as unrelated tones.
    C::ShelterBank bank{};
    bank.prepare();
    constexpr int settle = 1050, n = 1200;
    for (double width : {.25, 1.8, 6., 8., 16.}) {
        const C::Petal arc{1., dbToGain(-width)};
        for (int bin : {85, 118, 165, 205, 235, 300, 447, 464, 517}) {
            C::Crest live{};
            live.bloom.prepare(48000.);
            double last = 0.;
            for (double level : {.78, .84, .9, .94, .98, 1., 1.09, 1.2, 1.4, 1.55, 1.7, 1.9, 2.2,
                                 3., 5., 10., 100.}) {
                double real = 0., imag = 0., power = 0.;
                for (int i = 0; i < settle + n + delay; ++i) {
                    const double phase = 2. * kPi * bin * i / n + .25 * kPi;
                    const double x = level * std::sin(phase);
                    const double y = live.process(x, arc, bank);
                    if (i < settle + delay) continue;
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

TEST(the_last_part_of_the_band_rolls_off_without_splitting_a_note) {
    // The alternating sum can build up even on a quiet carrier this
    // close to Nyquist. Keep the gain steady around the whole cycle.
    C::ShelterBank bank{};
    bank.prepare();
    const C::Petal arc{1., dbToGain(-8.)};
    constexpr int settle = 2000, n = 2400;
    for (int bin : {1130, 1160, 1180, 1195, 1198}) {
        C::Crest live{};
        live.bloom.prepare(48000.);
        double last = 0.;
        for (double level : {.025, .05, .08, .125, .3, .75, 1., 5.}) {
            double real = 0., imag = 0., power = 0.;
            for (int i = 0; i < settle + n; ++i) {
                const double phase = 2. * kPi * bin * i / n + .48;
                const float x = static_cast<float>(level * std::cos(phase));
                const double y = live.process(x, arc, bank);
                if (i < settle) continue;
                real += y * std::cos(phase);
                imag += y * std::sin(phase);
                power += y * y;
            }
            const double amplitude = 2. * std::hypot(real, imag) / n;
            CHECK(amplitude > .024);
            CHECK(amplitude >= last - 1e-5);
            CHECK(2. * power / n < (1. + 1e-7) * amplitude * amplitude);
            last = amplitude;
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

TEST(any_prefix_can_finish_within_the_declared_tail) {
    // Freeze the state just before an unpredictable stop, then complete it
    // with zero input. Probe short bursts, sustained overload and recovery
    // from the cheap path, including the quiet threshold.
    C::ShelterBank bank{};
    bank.prepare();
    std::mt19937 random(3327);
    for (double width : {.25, 1.8, 6., 8., 16.}) {
        const C::Petal arc{1., dbToGain(-width)};
        C::Crest live{};
        live.bloom.prepare(48000.);
        std::vector<double> past(64);
        // Finish with a fitted tone so the stop also exercises the
        // transition from a polynomial continuation to silence.
        int settledStops = 0;
        for (int i = 0; i < 4096 + 1024; ++i) {
            const double noise = random() / 2147483648. - 1.;
            const int k = i % 503;
            const double x = i >= 4096 ? 1.3 * std::sin(1.07 * i)
                             : k < 71  ? C::quietPeak * noise
                             : k < 126 ? .59 * std::sin(i * .57)
                             : k < 184 ? .78 * std::sin(i * .2)
                             : k < 213 ? (i % 4 < 2 ? .78 : -.78)
                             : k < 251 ? 50. * noise
                             : k < 364 ? 20.
                             : k < 475 ? -1.5 + .3 * std::sin(i * .01)
                                       : 50. * noise;
            past.push_back(live.process(x, arc, bank));
            if (i % 11 != 0) continue;
            if (i >= 4096 && live.guard.cycle.span == C::Cycle::history && live.guard.deferred > 0)
                ++settledStops;
            auto stop = live;
            std::vector<double> block(past.end() - 64, past.end());
            for (int j = 0; j < C::crestTail + delay + 64; ++j) {
                const double sample = stop.process(0., arc, bank);
                if (j >= C::crestTail + delay) CHECK(sample == 0.);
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
        CHECK(settledStops > 0);
    }
}

TEST(overlapping_bass_notes_can_drive_the_default_shoulder_close_to_the_ceiling) {
    StockEngine engine;
    CHECK(engine.activate(48000, 257, 1, 1));
    const double cap = dbToGain(-1.);
    std::array<double, 257> block{};
    double* io[] = {block.data()};
    double peak = 0.;
    for (int start = 0; start < 12000; start += 257) {
        for (int i = 0; i < 257; ++i) {
            const double t = 2. * kPi * (start + i) / 48000.;
            block[i] = cap * (10. * std::sin(45. * t) + 4.8 * std::sin(65. * t));
        }
        engine.process(io, io, 257);
        if (start >= 3000)
            for (double y : block) peak = std::max(peak, std::abs(y));
    }
    CHECK(peak > cap * dbToGain(-.23));
    CHECK(peak <= cap);
}

TEST(a_new_carrier_cannot_lift_the_last_crest_on_these_abrupt_changes) {
    C::ShelterBank bank{};
    bank.prepare();
    const auto check = [&](double width, auto input, double rate = 48000.) {
        C::Crest live{};
        live.bloom.prepare(rate);
        const C::Petal arc{1., dbToGain(-width)};
        constexpr int length = 1050;
        std::vector<double> block(512 + length + delay + C::crestTail + 512);
        for (int i = 0; i < length + delay + C::crestTail; ++i)
            block[512 + i] = live.process(i < length ? input(i) : 0., arc, bank);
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
    // A complete change from bass to a slowly beating carrier, then
    // back again. The remote lobes extend across the change of pitch.
    check(.25, [](int i) {
        return 1.15 * (i % 227 < 114 ? std::sin(.06856231 * i + 1.82136376)
                                     : std::cos(3.11724375 * i - 1.82136376));
    });
    check(1.8, [](int i) {
        return 13.4 * (i % 613 < 102 ? .35 : .87 * std::cos(3.14116984 * i + 2.30020173));
    });
    check(.25, [](int i) {
        return 1.13 * (i % 613 < 72 ? .35 : .87 * std::cos(2.87196415 * i - 1.06243497));
    });
    check(.25,
          [](int i) { return i % 420 < 174 ? 1.15 * std::sin(2.61827784 * i + .89333536) : 0.; });
    // As the fit changes from one pitch to another the proposed
    // continuation can swing much farther than the audio does.
    check(4.3792, [](int i) {
        const int n = i - 107;
        return n < 0 ? 3.0159 * std::cos(1.0876 * n - 1.6914)
                     : .8244 * std::cos(2.4738 * n - 3.0755);
    });
    // A nearly alternating tail can lift a slow peak more than sixty
    // samples earlier on the 1024-tap reconstruction.
    check(
        .25,
        [](int i) {
            const int n = i - 248;
            return n < 0 ? 1.0209 * std::cos(.0232 * n + 1.7229)
                         : .6626 * std::cos(3.1415 * n - 1.4688);
        },
        192000.);
    // A quieter alternating component can hide under another low note.
    // The wide shoulder leaves less space at the preceding bass crest.
    check(
        6.62,
        [](int i) {
            const int t = i - 228;
            return t < 0 ? 42.36 * std::cos(.008418 * t - 1.02196)
                         : 1.8028 * std::cos(3.135788 * t + .07155) +
                               11.2955 * std::sin(.002935 * t + 2.57923);
        },
        8000.);
    // A short bass note between carriers of opposite polarity. The
    // long filter sees both carriers at its last crest.
    check(
        7.587,
        [](int i) {
            const int t = i - 553;
            if (t >= 0 && t < 29) return 17.5512 * std::cos(.00362174 * t - 1.566498);
            return (t < 0 ? .217474 : -1.81813) * std::cos(3.05031344 * t - 1.78856);
        },
        192000.);
    // Even a crest below 0.86 can need protection when the carriers
    // are close enough to Nyquist to reinforce many successive lobes.
    check(
        11.033,
        [](int i) {
            const int t = i - 636;
            if (t >= 0 && t < 41) return 1.84465 * std::cos(.00932157 * t - 1.183485);
            return (t < 0 ? .121375 : -.348576) * std::cos(3.1357651 * t - .12488);
        },
        384000.);
}

TEST(a_quiet_alternating_tail_under_another_note_cannot_lift_the_last_bass_crest) {
    // The alternation stays below the short detector's threshold. The
    // second note prevents it from being treated as a single pure tone.
    C::ShelterBank bank{};
    bank.prepare();
    C::Crest live{};
    live.bloom.prepare(96000.);
    const C::Petal arc{1., dbToGain(-.25)};
    constexpr int cut = 141, radius = 4096;
    // Centre the long convolution on the turn, with twelve positions
    // on either side. Include the entire following signal and its tail.
    std::vector<double> block(2 * radius + 24);
    for (int i = 0; i < cut + 2432 + delay + C::crestTail; ++i) {
        const int t = i - cut;
        const double x = t < 0 ? 1.2942 * std::cos(.01201 * t + 2.67894)
                               : .25 * std::sin(.005 * i) + ((t & 1) ? .07 : -.07);
        block[radius + 12 + t] = live.process(t < 2432 ? x : 0., arc, bank);
    }
    CHECK(fullBand<radius>(block) <= 1.);
    CHECK(fullBand<256>(block) <= 1.);
}

TEST(the_first_cycles_of_a_high_note_keep_their_pitch_and_phase) {
    // An unsuitable continuation can reverse samples even when the
    // steady portion is clean. Check just the attack, including the
    // handover from the two chords to the fitted sinusoid.
    C::ShelterBank bank{};
    bank.prepare();
    const auto check = [&](double width, double level, double speed, double phase) {
        C::Crest line{};
        line.bloom.prepare(48000.);
        const C::Petal arc{1., dbToGain(-width)};
        const auto input = [&](int i) { return level * std::cos(speed * i + phase); };
        std::vector<double> block(512 + 440 + 512);
        double xx = 0., yy = 0., xy = 0.;
        for (int i = 0; i < 440; ++i) {
            const double y = line.process(i < 320 ? input(i) : 0., arc, bank);
            block[512 + i] = y;
            if (i >= delay + 16 && i < delay + 96) {
                const double x = input(i - delay);
                xx += x * x;
                yy += y * y;
                xy += x * y;
            }
        }
        CHECK(xy > .96 * std::sqrt(xx * yy));
        CHECK(deliveryPeak(block) <= 1.);
        CHECK(meterPeak(block) <= 1.);
        CHECK(steepPeak(block) <= 1.);
        CHECK(fullBand<512>(block) <= 1.);
    };
    check(1.8, 1.191358059057, 1.560992380258, -1.751762045469);
    check(.25, 1.458940370259, 2.385175253553, 2.260717617558);
}

TEST(raw_hann_reconstruction_is_bounded_on_both_dc_and_moving_crests) {
    StockEngine engine;
    CHECK(engine.activate(48000, 1024, 2, 2));
    std::vector<double> flat(1024, 8.), moving(1024);
    for (int i = 0; i < 1024; ++i) moving[i] = 8. + .5 * std::sin(.04 * i);
    double* io[] = {flat.data(), moving.data()};
    engine.process(io, io, 1024);
    flat.erase(flat.begin(), flat.begin() + 512);
    moving.erase(moving.begin(), moving.begin() + 512);
    const double cap = dbToGain(-1.);
    CHECK(shortPeak(flat) <= cap);
    CHECK(shortPeak(moving) <= cap);
}

TEST(reconstructed_crests_on_attacks_sweeps_tones_and_overload) {
    constexpr int length = 4096;
    const double cap = dbToGain(-1.);
    const auto check = [cap](const char* name, auto signal, double width = 1.8,
                             bool longTail = false) {
        std::vector<double> source(length + 1536);
        for (int i = 0; i < length; ++i) source[512 + i] = cap * signal(i);
        StockEngine engine;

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
        const double meter = meterPeak(block) / cap;
        CHECK_MSG(meter <= 1., "%s Meridian %+.5f dB from ceiling", name, 20. * std::log10(meter));
        CHECK_MSG(delivery <= 1., "%s delivery", name);
        CHECK_MSG(hann <= 1., "%s Hann", name);
        CHECK_MSG(blackman <= 1., "%s Blackman %+.4f dB from ceiling", name,
                  20. * std::log10(blackman));
        CHECK_MSG(kaiserPeak <= 1., "%s Kaiser %+.4f dB from ceiling", name,
                  20. * std::log10(kaiserPeak));
        CHECK_MSG(steep <= 1., "%s steep Kaiser %+.4f dB from ceiling", name,
                  20. * std::log10(steep));
        if (longTail) {
            const double extended = fullBand<512>(block) / cap;
            CHECK_MSG(extended <= 1., "%s extended Kaiser %+.4f dB from ceiling", name,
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
    // With the wider bend, repeated peaks move the joint and change
    // how much of each adjacent chord enters the output.
    for (double width : {8., 16.}) {
        check(
            "overlapping decays",
            [](int i) {
                const double t = i % 487;
                return 5. * std::cos(.014 * i) + 12. * std::exp(-.015 * t) * std::sin(2.13 * t);
            },
            width);
        check(
            "stepped drive",
            [](int i) {
                return (i % 343 < 240 ? 9. : .2) * std::sin(.047 * i) + .4 * std::cos(.85 * i);
            },
            width);
    }
    std::mt19937 noise(751);
    check("noise", [&noise](int) { return 12. * (noise() / 2147483648. - 1.); });
    for (double phase : {.01, .36, .78, 1.44})
        check("tone", [phase](int i) { return 2. * std::sin(.463 * kPi * i + phase); });
}

TEST(full_float_range_and_descending_ceiling_are_safe_even_with_peaks_in_flight) {
    for (double width : {.25, 6., 8., 16.}) {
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
