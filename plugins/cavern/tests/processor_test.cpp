// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Exercise the product's double-precision path, including samples a WAV
// loader would already have cleaned and bus widths a sandbox render hides.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

#include "Check.h"
#include "core/Catalog.h"
#include "core/Engine.h"

namespace {

using Samples = std::vector<double>;
using Pair = std::array<Samples, 2>;

Pair phrase(int length, int rate, bool mono = false) {
    Pair audio;
    for (auto& channel : audio) channel.resize(length);
    for (int i = 0; i < length; ++i) {
        const double t = static_cast<double>(i) / rate;
        const double a = 6.283185307179586 * 220.0 * t;
        const double attack = std::exp(-26.0 * std::fmod(t, 0.113));
        const double tone = 0.12 * std::sin(a) + 0.08 * std::sin(a * 1.499);
        audio[0][i] = tone + 0.3 * attack * std::cos(2.981 * a);
        audio[1][i] = mono ? audio[0][i] : 0.22 * attack * std::sin(1.26 * a) - tone;
    }
    return audio;
}

struct Room {
    std::unique_ptr<supple::Engine> engine =
        std::make_unique<supple::Engine>(supple::catalog().list().at(0));

    size_t parameter(std::string_view name) const {
        const auto& parameters = engine->definition()->params();
        for (size_t i = 0; i < parameters.count(); ++i)
            if (name == parameters.at(i).name) return i;
        CHECK_MSG(false, "Missing parameter %s", name.data());
        return 0;
    }

    // Plain values, so percentages are fractions.
    void set(std::string_view name, double plain) {
        const auto i = parameter(name);
        engine->store().set(i, supple::toHost(engine->definition()->params().at(i), plain));
    }

    double meter(std::string_view name) const {
        const auto i = parameter(name);
        const auto& p = engine->definition()->params().at(i);
        CHECK(p.isOutput());
        return supple::toPlain(p, engine->store().get(i));
    }

    void start(int channels = 2, int rate = 48000, int frames = 4096) {
        CHECK(engine->activate(rate, frames, channels, channels));
        CHECK(engine->latency() == 0);
    }

    void play(Pair& audio, int from, int end) {
        std::array<double*, 2> data{audio[0].data() + from, audio[1].data() + from};
        engine->process(data.data(), data.data(), end - from);
    }

    void play(Pair& audio) { play(audio, 0, static_cast<int>(audio[0].size())); }
};

bool same(const Samples& a, const Samples& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0;
}

double energy(const Samples& a, int start, int end) {
    double sum = 0.0;
    for (int i = start; i < end; ++i) sum += a[i] * a[i];
    return sum;
}

TEST(dry_is_bit_transparent_and_bad_samples_are_zeros_before_any_history) {
    constexpr int n = 27501;
    for (int channels : {1, 2}) {
        Pair input = phrase(n, 48000);
        input[0][5] = -0.0;
        Pair dry = input;
        Room room;
        room.set("Mix", 0.0);
        room.start(channels);
        room.play(dry);
        for (int c = 0; c < channels; ++c) CHECK(same(input[c], dry[c]));

        Pair damaged = input;
        for (int c = 0; c < channels; ++c) {
            for (int i : {421, 7023, 8191, 15081}) {
                const int k = i + 13 * c;
                damaged[c][k] = std::numeric_limits<double>::infinity();
                damaged[c][k + 1] = -std::numeric_limits<double>::infinity();
                damaged[c][k + 2] = std::numeric_limits<double>::quiet_NaN();
                input[c][k] = input[c][k + 1] = input[c][k + 2] = 0.0;
            }
        }
        room.set("Mix", 0.76);
        room.set("Duck", 9.0);
        room.engine->reset();
        room.play(damaged);
        room.engine->reset();
        room.play(input);
        for (int c = 0; c < channels; ++c) {
            CHECK(same(input[c], damaged[c]));
            CHECK(energy(input[c], n - 4000, n) > 0.1);
        }
    }
}

TEST(mono_is_the_stereo_fold_at_any_width) {
    constexpr int n = 28403;
    auto mono = phrase(n, 44100, true);
    auto narrow = mono;
    auto wide = mono;
    Room a, b, c;
    for (auto* room : {&a, &b, &c}) {
        room->set("Mix", 1.0);
        room->set("Motion", 0.81);
        room->set("Duck", 3.0);
    }
    b.set("Width", 0.0);
    c.set("Width", 1.6);
    a.start(1, 44100, 127);
    b.start(2, 44100, 663);
    c.start(2, 44100, 53);
    a.play(mono);
    b.play(narrow);
    c.play(wide);
    CHECK(same(mono[0], narrow[0]));
    CHECK(same(narrow[0], narrow[1]));
    double difference = 0.0, side = 0.0;
    for (int i = 0; i < n; ++i) {
        difference = std::max(difference, std::abs(mono[0][i] - 0.5 * (wide[0][i] + wide[1][i])));
        side += std::abs(wide[0][i] - wide[1][i]);
    }
    CHECK(difference < 1e-14);
    CHECK(side > 100.0);
}

TEST(inspector_meters_follow_their_own_points_in_the_signal_path) {
    Room wet, dry;
    wet.set("Mix", 1.0);
    dry.set("Mix", 0.0);
    dry.set("Trim", -12.0);
    for (auto* room : {&wet, &dry}) {
        room->set("Duck", 12.0);
        room->set("Width", 0.0);
        room->start();
        auto audio = phrase(33600, 48000);
        room->play(audio);
        // Follow the actual host output, including each ear's peak fall.
        for (int c = 0; c < 2; ++c) {
            double peak = 0.0;
            for (double x : audio[c]) peak = std::max(std::abs(x), peak * std::exp(-2.65 / 48000));
            CHECK_NEAR(room->meter(c ? "Output right" : "Output left"), 20 * std::log10(peak),
                       1e-6);
        }
        CHECK_NEAR(room->meter("Wet left"), room->meter("Wet right"), 1e-6);
        CHECK_NEAR(room->meter("Correlation"), 1.0, 1e-6);
        CHECK_NEAR(room->meter("First arrival"), 17.5625, 1e-6);
        CHECK(room->meter("Ducking") > 9.0);
    }
    CHECK_NEAR(wet.meter("Wet left"), wet.meter("Output left"), 1e-6);
    CHECK_NEAR(wet.meter("Wet left") - dry.meter("Wet left"), 12.0, 1e-6);
    for (const char* stage : {"Early peak", "Late peak"}) {
        CHECK(wet.meter(stage) > -40.0);
        CHECK_NEAR(wet.meter(stage), dry.meter(stage), 1e-6);
    }
}

TEST(either_emitter_reaches_both_ears_in_the_right_order) {
    constexpr int n = 22050;
    Room room;
    room.set("Mix", 1.0);
    room.set("Pre-delay", 0.0);
    room.start(2, 22050);
    for (int c = 0; c < 2; ++c) {
        room.engine->reset();
        Pair hit{Samples(n), Samples(n)};
        hit[c][0] = 1.0;
        room.play(hit);
        auto first = [](const Samples& x) {
            return std::find_if(x.begin(), x.end(), [](double v) { return std::abs(v) > 1e-6; }) -
                   x.begin();
        };
        CHECK(first(hit[c]) < first(hit[1 - c]));
        CHECK(energy(hit[0], 2800, n) > 0.01);
        CHECK(energy(hit[1], 2800, n) > 0.01);
    }
}

Pair moves(int block, bool metering, int channels) {
    Room room;
    room.engine->setMetering(metering);
    room.engine->setOffline(!metering);
    room.start(channels, 48000, block);
    auto audio = phrase(30001, 48000);
    // The next size arrives before the last pair of taps has finished fading.
    int cursor = 0;
    for (int at : {1001, 1729, 2021, 2965, 4191, 7103, 7159, 8912, 12555, 14551, 17209}) {
        room.play(audio, cursor, at);
        cursor = at;
        room.set("Size", 2.0 + (at % 54));
        room.set("Pre-delay", at % 76);
        room.set("Rise", at % 90);
        room.set("Decay", 350 + (at % 4100));
        room.set("Bass time", 0.25 + 0.01 * (at % 166));
        room.set("Air corner", 2000 + (at % 8300));
        room.set("Motion", 0.01 * (at % 98));
        room.set("High cut", 3400 + (at % 10300));
        room.set("Duck", 2 + (at % 10));
        room.set("Hold", (at >= 7103 && at < 8912) ? 1 : 0);
    }
    room.play(audio, cursor, 30001);
    return audio;
}

TEST(repeated_moves_are_identical_in_single_frames_and_blocks_with_the_editor_open) {
    for (int channels : {1, 2}) {
        const Pair a = moves(4096, false, channels);
        const Pair b = moves(1, true, channels);
        const Pair c = moves(191, false, channels);
        for (int i = 0; i < channels; ++i) {
            CHECK(same(a[i], b[i]));
            CHECK(same(b[i], c[i]));
            CHECK(energy(a[i], 3000, 28000) > 5);
        }
    }
}

TEST(hold_announces_an_endless_tail_and_excludes_new_notes_until_released) {
    constexpr int n = 96000;
    Room room;
    room.set("Mix", 1.0);
    room.set("Late", 1.0);
    room.set("Decay", 800);
    room.set("Bass time", 1.25);
    room.set("Motion", 0.86);
    room.start();
    const auto finite = room.engine->tail();
    CHECK(finite >= 2 * 48000);
    CHECK(finite < 4 * 48000);
    Pair reference;
    for (int attempt : {0, 1}) {
        room.engine->reset();
        Pair sound = phrase(n, 48000);
        for (auto& channel : sound) {
            std::fill(channel.begin() + 8000, channel.end(), 0.0);
            if (attempt == 1)
                for (int i = 19000; i < 49000; i += 31) channel[i] = 0.95;
        }
        room.play(sound, 0, 10000);
        room.set("Hold", 1.0);
        room.play(sound, 10000, 49000);
        CHECK(room.engine->tail() == UINT32_MAX);
        const double captured = energy(sound[0], 14000, 26000);
        CHECK(captured > 0.01);
        CHECK_NEAR(energy(sound[0], 35500, 47500) / captured, 1.0, 0.5);
        room.set("Hold", 0.0);
        room.play(sound, 49000, n);
        CHECK(room.engine->tail() == finite);
        CHECK(energy(sound[0], 84000, n) < captured * 1e-4);
        if (attempt == 0) {
            reference = sound;
        } else {
            for (int c = 0; c < 2; ++c) CHECK(same(reference[c], sound[c]));
        }
    }
}

TEST(a_new_size_waits_for_release_and_only_the_last_geometry_takes_effect) {
    constexpr int rate = 44100;
    constexpr int n = 64013;
    Pair reference;
    for (int attempt : {0, 1, 2}) {
        Room room;
        room.set("Mix", 1.0);
        room.set("Late", 1.0);
        room.start(2, rate, 193);
        auto sound = phrase(n, rate);
        for (auto& channel : sound) std::fill(channel.begin() + 9351, channel.end(), 0.0);
        room.play(sound, 0, 10803);
        room.set("Hold", 1.0);
        int cursor = 10803;
        // Try several rooms while holding a chord. The reference chooses
        // the same final settings at release. A third take stays put.
        for (int i : {0, 1, 2}) {
            const int next = 13401 + 6283 * i;
            room.play(sound, cursor, next);
            cursor = next;
            if (attempt == 1) {
                room.set("Size", 53.0 - 19.0 * i);
                room.set("Pre-delay", 33.0 * i);
                room.set("Rise", 124.0 * i);
            }
        }
        room.play(sound, cursor, 34444);
        if (attempt == 0) {
            room.set("Size", 15.0);
            room.set("Pre-delay", 66.0);
            room.set("Rise", 248.0);
        }
        room.set("Hold", 0.0);
        room.play(sound, 34444, n);
        if (attempt == 0) {
            reference = sound;
            CHECK(energy(sound[0], 44300, n) > 0.01);
        } else {
            for (int c = 0; c < 2; ++c) {
                CHECK(std::equal(reference[c].begin(), reference[c].begin() + 34444,
                                 sound[c].begin()));
                CHECK(same(reference[c], sound[c]) == (attempt == 1));
            }
        }
    }
}

TEST(longest_paths_and_largest_bends_fit_at_every_rate) {
    for (int rate : {22050, 48000, 96000, 384000}) {
        Room room;
        room.set("Mix", 1.0);
        room.set("Late", 1.0);
        room.set("Size", 56.0);
        room.set("Decay", 24000.0);
        room.set("Pre-delay", 180.0);
        room.set("Rise", 320.0);
        room.set("Bass time", 2.0);
        room.set("Air time", 0.1);
        room.set("Air corner", 12000.0);
        room.set("High cut", 20000.0);
        room.set("Motion", 1.0);
        room.set("Speed", 1.7);
        room.start(2, rate, 257);
        Pair sound{Samples(rate), Samples(rate)};
        for (auto& channel : sound) channel[0] = 1.0;
        room.play(sound);
        CHECK(room.engine->tail() > 97U * static_cast<unsigned>(rate));
        CHECK(room.engine->tail() < 98U * static_cast<unsigned>(rate));
        for (const auto& channel : sound) {
            CHECK(energy(channel, 0, rate / 5) == 0.0);
            CHECK(energy(channel, 3 * rate / 4, rate) > 0.0001);
            CHECK(std::all_of(channel.begin(), channel.end(),
                              [](double x) { return std::abs(x) < 1.0; }));
        }
    }
}

}  // namespace
SUPPLE_TEST_MAIN
