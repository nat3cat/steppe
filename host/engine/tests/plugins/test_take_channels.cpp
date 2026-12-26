// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Every channel of a take's file (ADR-0020): the track plays the first two, and the pins of the
// take's plug-ins reach the others, on the timeline and launched, at any playrate, live as offline.
#include <array>
#include <cmath>
#include <memory>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

constexpr const char* kTremolo = "com.suppleaudio.test.tremolo";
constexpr const char* kSurround = "com.suppleaudio.test.surround";

// Six tones, `order[c]` on channel c, two seconds long.
fs::path tones(Project& p, const char* name, const std::array<int, 6>& order) {
    audio::AudioData a;
    a.sampleRate = 48000;
    for (int tone : order) {
        auto& channel = a.channels.emplace_back(96000);
        for (std::size_t k = 0; k < channel.size(); ++k)
            channel[k] = static_cast<float>(
                0.05 * (tone + 1) * std::sin(2 * M_PI * 110.0 * (tone + 1) * double(k) / 48000));
    }
    const auto path = p.root / name;
    REQUIRE(audio::writeWav(path, a));
    return path;
}
constexpr std::array<int, 6> kInOrder{0, 1, 2, 3, 4, 5}, kFurtherFirst{2, 3, 0, 1, 4, 5};

struct Song {
    Project p;
    bool launched;
    std::string take;

    Song(bool asClip, const std::array<int, 6>& order) : launched(asClip) {
        auto args = j(launched ? R"({"track": "tr_1", "scene": "sc_1"})"
                               : R"({"track": "tr_1", "bar": 1})");
        args["audio_file"] = tones(p, "tones.wav", order).string();
        p.runArgs(launched ? "clip.add" : "item.add", args);
        take =
            launched ? takeOf(p, "cl_1") : p.app->head().items.find(id("it_1"))->activeTake->str();
    }
    std::string add(const char* plugin, std::string_view pins = {}) {
        auto args = json::Value::object({{"take", take}, {"plugin", plugin}});
        const std::string fx = p.runArgs("fx.add", args)["fx"].asString();
        if (!pins.empty())
            p.runArgs("fx.set", json::Value::object({{"fx", fx}, {"pins", j(pins)}}));
        return fx;
    }
    // A gain of 0 dB that is 64 samples late: what comes after it runs ahead of the song.
    void addLate() {
        const std::string fx = add("com.suppleaudio.test.gain");
        p.runArgs(
            "fx.patch.merge",
            json::Value::object({{"fx", fx}, {"patch", j(R"({"params": {"latency": "short"}})")}}));
    }
    Live live(const EngineOptions& options, std::int64_t frames) {
        std::vector<Step> steps;
        if (launched)
            steps.push_back({.cycle = 40,
                             .requests = {request("tr_1", "cl_1")},
                             .quantize = model::LaunchQuantize::Beat});
        return playLive(p.app->head(), p.app->projectDir(), options, 256, frames, steps);
    }
    OfflineResult offline(const std::vector<LaunchLogEntry>& log) {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = 2.0;
        settings.projectDir = p.app->projectDir();
        settings.launches = log;
        auto r = renderOffline(p.app->head(), pool, settings);
        REQUIRE(r);
        for (const auto& w : r->warnings) MESSAGE(w);
        CHECK(r->warnings.empty());
        return std::move(*r);
    }
};

using Channels = std::vector<std::vector<float>>;
// How far `a` is from `gain` times `b` at most.
double off(const Channels& a, const Channels& b, double gain = 1) {
    double worst = 0;
    for (std::size_t c : {0u, 1u})
        for (std::size_t i = 0; i < a[c].size(); ++i)
            worst = std::max(worst, std::fabs(double(a[c][i]) - gain * double(b[c][i])));
    return worst;
}
double peak(const Channels& a) { return off(a, a, 0); }

}  // namespace

TEST_CASE("take FX: pins reach every channel of the take's file" * doctest::description("rt")) {
    struct Rate {
        const char* set;
        double tolerance;  // a stretch weighs all channels together, in their order
    };
    for (const bool launched : {false, true})
        for (const Rate& rate : {Rate{nullptr, 0},
                                 {R"({"rate": 0.75, "preserve_pitch": false})", 0},
                                 {R"({"rate": 0.75, "preserve_pitch": true})", 1e-5}}) {
            CAPTURE(launched);
            INFO("rate " << (rate.set ? rate.set : "1"));
            // Two takes that must sound alike: one plug-in works on the file's channels 3 and 4,
            // and the same one on a file that has those two first.
            Song pinned(launched, kInOrder), plain(launched, kFurtherFirst);
            for (Song* s : {&pinned, &plain}) {
                if (rate.set) s->p.run("transport.playrate.set", rate.set);
                s->addLate();
            }
            pinned.add(kTremolo, R"({"in": [3, 4], "out": [1, 2]})");
            plain.add(kTremolo);
            Live live = pinned.live(kInCallback, 96000);
            REQUIRE(live.log.size() == (launched ? 1 : 0));
            const auto heard = pinned.offline(live.log);
            const auto wanted = plain.offline(live.log);
            CHECK(peak(wanted.audio.channels) > 0.05);
            CHECK(off(heard.audio.channels, wanted.audio.channels) <= rate.tolerance);
            CHECK(compare(live.left, live.latency, heard.audio.channels[0], 0, 90000).first == 0.0);
            live = pinned.live({}, 96000);
            CHECK(compare(live.left, live.latency, pinned.offline(live.log).audio.channels[0], 0,
                          90000)
                      .first == 0.0);

            // A surround plug-in has a pin for every channel: its pair plays on 3/4, where the
            // track does not listen, its third and fourth, half as loud, on 1/2.
            Song wide(launched, kInOrder);
            if (rate.set) wide.p.run("transport.playrate.set", rate.set);
            wide.addLate();
            wide.add(kSurround, R"({"in": [1, 2, 3, 4, 5, 6], "out": [3, 4, 1, 2, 0, 0]})");
            CHECK(off(wide.offline(live.log).audio.channels, plain.offline(live.log).audio.channels,
                      0.5) <= rate.tolerance + 1e-7);
        }
}

TEST_CASE("take FX: parallel effects share the channels of the file" * doctest::description("rt")) {
    for (const bool launched : {false, true}) {
        CAPTURE(launched);
        // One works on the pair, the other plays channels 3 and 4 beside it.
        const auto song = [&](bool pair, bool further) {
            auto s = std::make_unique<Song>(launched, kInOrder);
            if (pair) s->add(kTremolo);
            if (further) s->add(kTremolo, R"({"in": [3, 4], "out": [1, 2]})");
            if (pair && further) s->p.run("fx.set", R"({"fx": "fx_2", "parallel": true})");
            return s;
        };
        const auto both = song(true, true);
        for (const EngineOptions& options : {kInCallback, EngineOptions{}}) {
            CAPTURE(options.anticipative);
            const Live live = both->live(options, 96000);
            const auto heard = both->offline(live.log).audio.channels;
            CHECK(compare(live.left, live.latency, heard[0], 0, 90000).first == 0.0);
            Channels sum = song(true, false)->offline(live.log).audio.channels;
            const Channels further = song(false, true)->offline(live.log).audio.channels;
            CHECK(off(sum, further) > 0.05);
            for (std::size_t c : {0u, 1u})
                for (std::size_t i = 0; i < sum[c].size(); ++i) sum[c][i] += further[c][i];
            CHECK(off(heard, sum) < 1e-6);
        }
    }
}

TEST_CASE("take FX: a key on the file's channels 3 and 4") {
    for (const bool launched : {false, true}) {
        CAPTURE(launched);
        const std::vector<LaunchLogEntry> log =
            launched ? std::vector{launch(24000, "cl_1")} : std::vector<LaunchLogEntry>{};
        Song first(launched, kInOrder), further(launched, kFurtherFirst), keyed(launched, kInOrder);
        keyed.add("com.suppleaudio.test.keymix", R"({"key": [3, 4]})");  // the sum of both
        const auto a = first.offline(log), b = further.offline(log), sum = keyed.offline(log);
        double worst = 0;
        for (std::size_t c : {0u, 1u})
            for (std::size_t i = 0; i < 90000; ++i)
                worst = std::max(worst, std::fabs(double(sum.audio.channels[c][i]) -
                                                  double(a.audio.channels[c][i]) -
                                                  double(b.audio.channels[c][i])));
        CHECK(peak(b.audio.channels) > 0.05);
        CHECK(worst < 1e-6);
    }
}

TEST_CASE("fx.set refuses pins past the channels of a take, an input and a strip") {
    Song s(false, kInOrder);
    const auto set = [&](const std::string& fx, const char* pins) {
        return s.p.bus->execute(
            {"fx.set", json::Value::object({{"fx", fx}, {"pins", j(pins)}}), kOrigin});
    };
    const auto refused = [&](const std::string& fx, const char* pins, const std::string& why) {
        const auto r = set(fx, pins);
        REQUIRE_FALSE(r);
        CHECK(r.error().code == "fx.pins");
        CHECK(r.error().message == why);
        CHECK_FALSE(r.error().hint.empty());
    };
    const auto add = [&](const char* args) { return s.p.run("fx.add", args)["fx"].asString(); };
    const std::string onTake = s.add(kTremolo);
    CHECK(set(onTake, R"({"in": [5, 6]})"));
    refused(onTake, R"({"in": [6, 7]})", "the take has 6 channels");

    const std::string onInput =
        add(R"({"track": "tr_1", "chain": "input", "plugin": "com.suppleaudio.test.tremolo"})");
    refused(onInput, R"({"in": [3, 4]})", "the input has 2 channels");
    s.p.run("track.set", R"({"track": "tr_1", "record_input": [1, 2, 5, 6]})");
    CHECK(set(onInput, R"({"in": [3, 4], "out": [3, 4]})"));
    refused(onInput, R"({"out": [1, 5]})", "the input has 4 channels");

    const std::string onStrip =
        add(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.tremolo"})");
    refused(onStrip, R"({"in": [3, 4]})", "the track has 2 channels");
}
