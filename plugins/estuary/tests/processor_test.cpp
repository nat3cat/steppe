// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "../../common/tests/stock_engine.h"

namespace {
using Audio = std::array<std::vector<double>, 2>;
using supple::test::StockEngine;

Audio silence(int frames) {
    Audio io;
    for (auto& c : io) c.resize(frames);
    return io;
}

void render(StockEngine& fx, Audio& io, int begin, int end, int block, double bpm = 120.0) {
    supple::NoEvents empty;
    const supple::Transport clock{.playing = true, .hasTempo = true, .tempo = bpm};
    for (int start = begin; start < end; start += block) {
        double* bus[] = {io[0].data() + start, io[1].data() + start};
        fx.process<double>(bus, bus, std::min(block, end - start), empty, &clock);
    }
    CHECK(fx.safetyResets() == 0);
}

void oneTap(StockEngine& fx, double ms) {
    fx.set("Sync", 0);
    fx.set("Time", ms);
    fx.set("Steps", 1);
    fx.set("Tap 1 Level", 1);
    fx.set("Low Cut", 20);
    fx.set("High Cut", 22000);
    fx.set("Mix", 1);
    fx.set("Duck", 0);
    fx.set("Feedback", 0);
    fx.set("Blur", 0);
    fx.set("Cross", 0);
}

bool same(const Audio& a, const Audio& b) {
    for (int c = 0; c < 2; ++c) {
        if (a[c].size() != b[c].size()) return false;
        if (std::memcmp(a[c].data(), b[c].data(), sizeof(double) * a[c].size())) return false;
    }
    return true;
}

TEST(whole_samples_survive_in_mono_and_stereo_at_every_rate) {
    for (int rate : {8000, 22050, 44100, 48000, 96000, 192000, 384000}) {
        for (int channels : {1, 2}) {
            StockEngine fx;
            oneTap(fx, 20);
            CHECK(fx.activate(rate, 512, channels, channels));
            CHECK(fx.latency() == 0);
            const int period = rate / 50;
            const int frames = 2 * period + 70;
            Audio in = silence(frames), expected = silence(frames);
            for (int c = 0; c < channels; ++c) {
                for (int i = 0; i < period; ++i) {
                    // Unrelated channels expose a hidden mono fold or a panning loss.
                    const double value = 0.25 * std::sin((0.143 + c * 0.077) * (i + 1));
                    in[c][i] = expected[c][i + period] = value;
                }
            }
            render(fx, in, 0, frames, 137);
            CHECK_MSG(same(in, expected), "%d Hz, %d channels", rate, channels);
            CHECK(fx.tail() >= static_cast<unsigned>(period));
            fx.deactivate();
        }
    }
}

TEST(dry_mix_is_exact_while_a_hot_pattern_runs) {
    constexpr int frames = 19000;
    StockEngine fx;
    fx.set("Mix", 0);
    fx.set("Sync", 0);
    fx.set("Time", 11.5);
    fx.set("Depth", 23);
    fx.set("Feedback", 0.94);
    fx.set("Duck", 24);
    CHECK(fx.activate(44100, 512, 2, 2));
    Audio io = silence(frames);
    for (int i = 0; i < frames; ++i) {
        io[0][i] = 2.0 * std::sin(0.19 * i);
        io[1][i] = -2.4 * std::sin(0.07 * i);
    }
    const Audio expected = io;
    render(fx, io, 0, frames, 373);
    CHECK(same(io, expected));
}

TEST(mono_keeps_the_whole_pattern_without_stereo_placement_or_offset) {
    auto play = [](double pan, double cross, double spread) {
        StockEngine fx;
        fx.set("Sync", 0);
        fx.set("Time", 43.8);
        fx.set("Feedback", 0.74);
        fx.set("Blur", 0.61);
        fx.set("Mix", 1);
        fx.set("Tap 3 Pan", pan);
        fx.set("Cross", cross);
        fx.set("Spread", spread);
        CHECK(fx.activate(44100, 256, 1, 1));
        Audio io = silence(24000);
        io[0][0] = 0.5;
        render(fx, io, 0, 24000, 251);
        CHECK(*std::max_element(io[0].begin(), io[0].end()) > 0.05);
        return io;
    };
    CHECK(same(play(-1, 1, 180), play(0, 0, 0)));
}

TEST(the_earliest_moving_echo_always_has_a_complete_read_window) {
    for (int rate : {8000, 22050, 24000}) {
        StockEngine fx;
        oneTap(fx, 1);
        fx.set("Steps", 16);
        for (int k = 2; k <= 16; ++k) fx.set("Tap " + std::to_string(k) + " Level", 0);
        fx.set("Tap 1 Nudge", -0.45);
        fx.set("Tap 1 Motion", -1);
        fx.set("Depth", 24);
        fx.set("Spread", 90);
        CHECK(fx.activate(rate, 128, 2, 2));
        Audio io = silence(256), expected = silence(256);
        io[0][0] = expected[0][16] = 0.5;
        io[1][1] = expected[1][17] = -0.4;
        render(fx, io, 0, 256, 31);
        CHECK(same(io, expected));
    }
}

TEST(painted_levels_glide_in_db_and_fade_to_exact_silence) {
    StockEngine fx;
    oneTap(fx, 10);
    CHECK(fx.activate(48000, 512, 1, 1));
    constexpr int start = 1200, muted = start + 1920, end = muted + 24000;
    Audio io = silence(end);
    std::fill(io[0].begin(), io[0].end(), 0.125);
    render(fx, io, 0, start, 127);
    fx.set("Tap 1 Level", 0.25);
    render(fx, io, start, muted, 127);
    fx.set("Tap 1 Level", 0.0);
    render(fx, io, muted, end, 127);
    for (int i : {1, 180, 960, 1920}) {
        const double left = std::exp(-i / 960.0);
        CHECK_NEAR(io[0][start + i - 1], 0.125 * std::pow(0.25, 1.0 - left), 1e-12);
        CHECK_NEAR(io[0][muted + i - 1], io[0][muted - 1] * left, 1e-12);
    }
    CHECK(io[0].back() == 0.0);
}

TEST(nonfinite_samples_are_zeros_in_the_dry_path_filters_motion_and_feedback) {
    constexpr int frames = 48000;
    for (int channels : {1, 2}) {
        StockEngine fx;
        fx.set("Sync", 0);
        fx.set("Time", 39.314);
        fx.set("Feedback", 0.79);
        fx.set("Blur", 0.82);
        fx.set("Spread", 144);
        CHECK(fx.activate(48000, 4096, channels, channels));
        Audio clean = silence(frames);
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < 8000; ++i) clean[c][i] = 0.22 * std::sin(i * (0.061 + 0.038 * c));
        Audio bad = clean;
        for (int c = 0; c < channels; ++c) {
            for (int at : {0, 309, 4090, 7998, 11037}) {
                const int k = at + 9 * c;
                bad[c][k] = std::numeric_limits<double>::quiet_NaN();
                bad[c][k + 1] = std::numeric_limits<double>::infinity();
                bad[c][k + 2] = -std::numeric_limits<double>::infinity();
                clean[c][k] = clean[c][k + 1] = clean[c][k + 2] = 0.0;
            }
        }
        render(fx, bad, 0, frames, 107);
        fx.reset();
        fx.setMetering(true);
        render(fx, clean, 0, frames, 4096);
        CHECK(same(bad, clean));
        CHECK(std::all_of(bad[0].begin(), bad[0].end(), [](double x) { return std::isfinite(x); }));
        CHECK(*std::max_element(bad[0].begin() + 12000, bad[0].end()) > 0.001);
    }
}

TEST(tempo_and_edits_do_not_depend_on_host_or_metering_block_boundaries) {
    constexpr int frames = 51019;
    auto performance = [](int block, bool metering) {
        StockEngine fx;
        fx.set("Cycle", 5);
        fx.set("Feedback", 0.66);
        fx.set("Depth", 9);
        CHECK(fx.activate(48000, 4096, 2, 2));
        fx.setMetering(metering);
        fx.setOffline(!metering);
        Audio io = silence(frames);
        for (int i = 0; i < 22000; ++i) {
            io[0][i] = 0.19 * std::sin(i * 0.15);
            io[1][i] = 0.16 * std::cos(i * 0.181);
        }
        render(fx, io, 0, 10901, block, 93);
        fx.set("Swing", 0.32);
        fx.set("Tap 3 Motion", -1);
        render(fx, io, 10901, 11072, block, 170);
        fx.set("Steps", 2);
        fx.set("Spread", 0);
        render(fx, io, 11072, 11285, block, 111);
        fx.set("Steps", 13);
        fx.set("Tap 12 Level", 0.79);
        fx.set("High Cut", 22000);
        render(fx, io, 11285, frames, block, 105);
        return io;
    };
    CHECK(same(performance(1, false), performance(4096, true)));
}

TEST(tempo_is_applied_before_the_first_sample_and_sets_a_finite_tail) {
    StockEngine fx;
    oneTap(fx, 20);
    fx.set("Sync", 1);
    fx.set("Cycle", 11);  // Quarter note.
    fx.set("Feedback", 0.5);
    fx.set("Cross", 1);
    CHECK(fx.activate(48000, 512, 2, 2));
    const auto initial = fx.tail();
    constexpr int beat = 19200;  // 150 beats per minute.
    Audio io = silence(beat * 4 + 1);
    io[0][0] = 0.25;
    render(fx, io, 0, beat * 4 + 1, 367, 150);
    CHECK(fx.tail() < initial);
    CHECK(fx.tail() >= 20 * beat);
    CHECK(fx.tail() < 23 * beat);
    for (int turn = 0; turn < 4; ++turn) {
        CHECK_NEAR(io[turn % 2][(turn + 1) * beat], std::ldexp(0.25, -turn), 1e-13);
        CHECK_NEAR(io[1 - turn % 2][(turn + 1) * beat], 0.0, 1e-13);
    }
}

TEST(a_late_last_echo_survives_both_ring_wraps) {
    StockEngine fx;
    oneTap(fx, 8000);
    fx.set("Tap 1 Nudge", 0.45);
    fx.set("Feedback", 0.5);
    CHECK(fx.activate(22050, 1024, 1, 1));
    constexpr int delay = 255780;  // 11.6 seconds.
    constexpr int cycle = 8 * 22050;
    constexpr int frames = 2 * delay + 3600;
    Audio io = silence(frames), expected = silence(frames);
    for (int start : {0, 119, 1610, delay + 2320}) {
        io[0][start] = 0.2;
        for (int i = start + delay, turn = 0; i < frames; i += cycle, ++turn)
            expected[0][i] = std::ldexp(0.2, -turn);
    }
    render(fx, io, 0, frames, 1024);
    CHECK(fx.tail() >= delay);
    CHECK(same(io, expected));
}

TEST(full_feedback_releases_after_a_hot_input) {
    StockEngine fx;
    oneTap(fx, 10);
    fx.set("Feedback", 0.94);
    CHECK(fx.activate(48000, 256, 1, 1));
    const int tail = static_cast<int>(fx.tail());
    CHECK(tail > 2 * 48000 && tail < 3 * 48000);
    if (tail <= 0 || tail >= 3 * 48000) return;
    constexpr int hot = 9600;
    Audio io = silence(hot + tail + 480);
    std::fill_n(io[0].begin(), hot, 2.0);
    render(fx, io, 0, hot + tail + 480, 199);
    CHECK_NEAR(io[0][480], 2.0, 1e-14);
    CHECK(io[0][hot - 1] > 2.8 && io[0][hot - 1] < 2.94);
    CHECK(io[0][hot + 480] <= 0.94);
    CHECK(std::all_of(io[0].begin() + hot + tail, io[0].end(),
                      [](double x) { return std::abs(x) < 1e-6; }));
}

TEST(a_diffused_fractional_loop_has_died_away_by_its_reported_tail) {
    constexpr int rate = 22050;
    for (double blend : {0.01, 1.0}) {
        StockEngine fx;
        oneTap(fx, 6.125);
        fx.set("Feedback", 0.94);
        fx.set("Cross", 0.83);
        fx.set("Blur", blend);
        CHECK(fx.activate(rate, 1024, 2, 2));
        const int tail = static_cast<int>(fx.tail());
        CHECK(tail > rate && tail < 40 * rate);
        if (tail <= rate || tail >= 40 * rate) continue;
        if (blend < 0.1) CHECK(tail < 4 * rate);
        Audio io = silence(tail + rate);
        io[0][0] = 0.5;
        io[1][17] = -0.25;
        render(fx, io, 0, tail + rate, 763);
        for (const auto& c : io) {
            CHECK(std::all_of(c.begin(), c.end(), [](double x) { return std::isfinite(x); }));
            CHECK(std::any_of(c.begin() + rate / 2, c.begin() + rate,
                              [](double x) { return std::abs(x) > 1e-5; }));
            CHECK(std::all_of(c.begin() + tail, c.end(),
                              [](double x) { return std::abs(x) < 1e-6; }));
        }
    }
}

}  // namespace

SUPPLE_TEST_MAIN
