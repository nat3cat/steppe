// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a recording will be heard instead of is silent while it runs, as on tape.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "app_rig.h"
#include "supple/audio/audio_file.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kSecond = 48000;  // two beats
constexpr float kOld = 0.25f;            // what the items hold
constexpr std::int64_t kFade = 240;      // around a punch

// An armed track that is played and sung over, stepped by hand from a stopped engine.
struct Over : AppRig {
    DummyBackend backend{
        {.mode = DummyBackend::Mode::Manual,
         .captureFrames = 20 * kSecond,
         .input =
             [this](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t frame) {
                 for (std::uint32_t c = 0; c < channels; ++c)
                     for (std::uint32_t i = 0; i < n; ++i)
                         in[c][i] = quiet ? 0 : static_cast<float>((frame + i) % 1000) / 1e4f;
             },
         .midiPorts = {"Keyboard"}}};
    bool ahead = false, quiet = false;  // no sound at the input
    ~Over() { app->stopEngine(); }      // before its backend goes

    // An item of kOld over [from, to) seconds.
    void add(double from, double to, const std::string& track = "tr_1") {
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels.assign(1, std::vector<float>(std::size_t(8 * kSecond), kOld));
        const auto file = app->mediaDir() / "old.wav";
        if (!std::filesystem::exists(file)) {
            std::filesystem::create_directories(file.parent_path());
            REQUIRE(audio::writeWav(file, data));
        }
        auto args = j(R"({"track": ")" + track + R"(", "position": )" + std::to_string(2 * from) +
                      R"(, "length": )" + std::to_string(2 * (to - from)) + "}");
        args["audio_file"] = file.string();
        run("item.add", args);
    }
    void track(const std::string& records) {
        run("track.add", R"({"name": "Voice"})");
        run("track.set", R"({"track": "tr_1", "armed": true, )" + records + "}");
    }
    void start(const EngineOptions& options) {
        ahead = options.anticipative;
        REQUIRE(app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 1, .midiInputs = true},
            options));
    }
    // Up to `frame` of the device.
    void to(std::int64_t frame) {
        for (auto left = frame / kBlock - backend.cycles(); left > 0;) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            left -= count;
        }
    }
    // Until the plan of the last edit plays, whose take is read from the disk first.
    void settle() {
        for (int i = 0; i < 20000 && app->engineStatus().preparingAudio; ++i) {
            app->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE_FALSE(app->engineStatus().preparingAudio);
        if (ahead) REQUIRE(app->engine()->awaitPlan(10));
    }
    std::vector<float> heard(std::int64_t from, std::int64_t to) const {
        const auto& out = backend.capture().channels[0];
        REQUIRE(out.size() >= std::size_t(to));
        return {out.begin() + from, out.begin() + to};
    }
    float peak(std::int64_t from, std::int64_t to) const {
        float most = 0;
        for (const float x : heard(from, to)) most = std::max(most, std::fabs(x));
        return most;
    }
    bool plays(std::int64_t from, std::int64_t to) const {
        const auto out = heard(from, to);
        return std::all_of(out.begin(), out.end(),
                           [](float x) { return std::fabs(x - kOld) < 1e-6f; });
    }
};
const EngineOptions kExecutors[] = {
    {.anticipative = false, .workers = 0}, {.workers = 0}, {.workers = 2}};
}  // namespace

TEST_CASE("the old take is silent where it is recorded over: the input alone is heard" *
          doctest::description("rt")) {
    bool chain = false;
    SUBCASE("as it is") {}
    SUBCASE("through its own plug-ins") { chain = true; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        std::vector<float> alone;
        for (const bool item : {false, true}) {
            INFO("item " << item);
            Over f;
            f.track(R"("record_input": [1], "monitor": "on")");
            if (item) {
                f.add(0, 4);
                if (chain) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
            }
            f.start(options);
            f.run("transport.seek", R"({"seconds": 1})");
            f.run("transport.record");
            f.to(2 * kSecond);
            f.run("transport.stop");
            CHECK(f.app->engine()->processErrors() == 0);
            // The item is back, with the new take in it.
            if (item) {
                CHECK(f.app->head().items.size() > 1);
                f.run("transport.seek", R"({"seconds": 0.5})");
                f.settle();
                f.run("transport.play");
                f.to(2 * kSecond + kSecond / 4);
            }
            f.app->stopEngine();
            if (!item)
                alone = f.heard(0, 2 * kSecond);
            else
                CHECK((f.heard(0, 2 * kSecond) == alone));  // too long to print
            CHECK(f.peak(kSecond, 2 * kSecond) > 0.09);
            // With the input on top, which goes on.
            if (item) CHECK(f.peak(2 * kSecond + 2400, 2 * kSecond + kSecond / 4) > kOld);
        }
        CHECK_FALSE(alone.empty());
    }
}

TEST_CASE("around a punch the old take plays, and within it is silent" *
          doctest::description("rt")) {
    const char *more = nullptr, *args = "";
    SUBCASE("as it is") {}
    SUBCASE("through its own plug-ins") {
        more = "fx.add";
        args = R"({"take": "tk_1", "plugin": "Test Gain"})";
    }
    SUBCASE("at a playrate of its own") {
        more = "take.set";
        args = R"({"take": "tk_1", "playrate": 0.5, "preserve_pitch": false})";
    }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Over f;
        f.track(R"("record_input": [1], "monitor": "off")");
        f.add(0, 4);
        if (more) f.run(more, args);
        f.run("transport.punch", R"({"start_beat": 2, "end_beat": 4})");
        f.start(options);
        f.run("transport.record");
        f.to(3 * kSecond);
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        CHECK(f.plays(kFade, kSecond - kFade));
        CHECK(f.peak(kSecond - kFade, kSecond) < kOld + 1e-6f);
        CHECK(f.peak(kSecond, 2 * kSecond) == 0);
        CHECK(f.plays(2 * kSecond + kFade, 3 * kSecond - kFade));
        // It fades: no step is larger than the fade's own.
        const auto out = f.heard(kFade, 3 * kSecond - kFade);
        float step = 0;
        for (std::size_t i = 1; i < out.size(); ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 2 * kOld / float(kFade));
    }
}

TEST_CASE("a punch moved while recording moves where the old take is silent" *
          doctest::description("rt")) {
    std::string track = "tr_1";
    SUBCASE("a track") {}
    SUBCASE("a master, which records what it plays") { track = "tr_0"; }
    INFO(track);
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Over f;
        f.quiet = true;
        f.track(R"("record_input": [1], "monitor": "off")");
        if (track == "tr_0") {
            f.run("track.set", R"({"track": "tr_1", "armed": false})");
            f.run("track.set", R"({"track": "tr_0", "armed": true})");
        }
        f.add(0, 5, track);
        f.run("transport.punch", R"({"start_beat": 2, "end_beat": 4})");
        f.start(options);
        f.run("transport.record");
        f.to(kSecond / 2);
        f.run("transport.punch", R"({"start_beat": 4, "end_beat": 6})");
        f.settle();
        f.to(4 * kSecond);
        f.run("transport.punch", R"({"enabled": false})");
        f.settle();
        f.to(5 * kSecond);
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        CHECK(f.plays(kFade, 2 * kSecond - kFade));
        CHECK(f.peak(2 * kSecond, 3 * kSecond) == 0);
        CHECK(f.plays(3 * kSecond + kFade, 4 * kSecond - kFade));
        CHECK(f.peak(5 * kSecond - kSecond / 4, 5 * kSecond) == 0);
    }
}

TEST_CASE("an old MIDI take is silent where it is recorded over, and leaves no note sounding" *
          doctest::description("rt")) {
    bool punch = false;
    enum { Own, Sent, Rack } instrument = Own;
    SUBCASE("from the start on") {}
    SUBCASE("a punch") { punch = true; }
    SUBCASE("a punch, through another track's instrument") {
        punch = true;
        instrument = Sent;
    }
    SUBCASE("a punch, through a rack that hears the track") {
        punch = true;
        instrument = Rack;
    }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Over f;
        f.track(R"("record_midi": "*", "record_mode": "input", "monitor": "off")");
        if (instrument == Rack) {
            f.run("rack.add");
            f.run("module.add", R"({"rack": "rk_1", "type": "notes", "source": "tr_1"})");
            f.run("cable.add", R"({"from": "mo_2.gate", "to": "mo_1.l"})");
        } else if (instrument == Sent) {
            f.run("track.add", R"({"name": "Synth"})");
            f.run("route.add", R"({"from": "tr_1", "to": "tr_2", "midi": {}})");
            f.run("fx.add", R"({"track": "tr_2", "plugin": "com.suppleaudio.test.sine"})");
        } else {
            f.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
        }
        // Held through a bar, so also into a punch and out of it.
        f.run("item.add", R"({"track": "tr_1", "position": 0, "length": 8,
                              "notation": "1: C4:w | r:w"})");
        if (punch) f.run("transport.punch", R"({"start_beat": 1, "end_beat": 3})");
        f.start(options);
        f.run("transport.record");
        f.to(3 * kSecond);
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        constexpr std::int64_t kBeat = kSecond / 2;
        constexpr std::int64_t kRelease = 4800;
        if (punch) {
            CHECK(f.peak(kRelease, kBeat) > 0.05);
            CHECK(f.peak(kBeat + kRelease, 3 * kBeat) == 0);
            CHECK(f.peak(3 * kBeat + kRelease, 4 * kBeat) > 0.05);
            CHECK(f.peak(4 * kBeat + kRelease, 6 * kBeat) == 0);
        } else {
            CHECK(f.peak(0, 3 * kSecond) == 0);
        }
    }
}

TEST_CASE("what a recording adds to or lies beside goes on playing") {
    Over f;
    SUBCASE("a midi_overdub hears what it plays along with") {
        f.track(R"("record_midi": "*", "record_mode": "midi_overdub")");
        f.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
        f.run("item.add", R"({"track": "tr_1", "position": 0, "notation": "1: C4:w | C4:w"})");
    }
    SUBCASE("a pass that is laid beside the item") {
        f.track(R"("record_input": [1], "monitor": "off")");
        f.add(0, 4);
        f.run("record.set", R"({"stack_takes": false})");
    }
    SUBCASE("a locked item") {
        f.track(R"("record_input": [1], "monitor": "off")");
        f.add(0, 4);
        f.run("item.set", R"({"item": "it_1", "locked": true})");
    }
    f.start(kExecutors[0]);
    f.run("transport.record");
    f.to(kSecond);
    f.app->stopEngine();
    CHECK(f.peak(4800, kSecond / 2) > 0.05);
    CHECK(f.peak(kSecond / 2, kSecond) > 0.05);
}

TEST_CASE("the item that a recording comes to is silent, the one it left plays again") {
    Over f;
    f.track(R"("record_input": [1], "monitor": "off")");
    f.add(0, 1);
    f.add(2, 3);
    f.run("transport.loop", R"({"start_beat": 0, "end_beat": 2})");
    f.start(kExecutors[0]);
    f.run("transport.record");
    f.to(2 * kSecond + kSecond / 2);
    f.app->tick();
    f.run("transport.loop", R"({"start_beat": 4, "end_beat": 6})");
    f.run("transport.seek", R"({"seconds": 2})");
    f.to(4 * kSecond + kSecond / 2);
    f.app->tick();
    f.run("record.set", R"({"stack_takes": false})");
    f.app->tick();
    f.to(5 * kSecond);
    f.run("transport.stop");
    f.app->stopEngine();
    CHECK(f.peak(0, 4 * kSecond + kSecond / 2) == 0);
    CHECK(f.plays(4 * kSecond + kSecond / 2 + 2 * kBlock, 5 * kSecond));
}

TEST_CASE("a recording that begins and ends while the song plays silences the item meanwhile" *
          doctest::description("rt")) {
    bool monitor = false;
    SUBCASE("heard by itself") {}
    SUBCASE("with the input") { monitor = true; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Over f;
        f.quiet = true;
        f.track(monitor ? R"("record_input": [1], "monitor": "on")"
                        : R"("record_input": [1], "monitor": "off")");
        f.add(0, 8);
        f.start(options);
        f.run("transport.play");
        f.to(kSecond);
        f.run("transport.record");
        f.to(3 * kSecond);
        f.run("transport.record.stop");
        f.settle();
        f.to(5 * kSecond);
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        // An edit is heard behind what is rendered already, 200 ms and a few blocks.
        const std::int64_t late = options.anticipative ? kSecond * 3 / 10 : kFade;
        CHECK(f.plays(kFade, kSecond));
        CHECK(f.peak(kSecond + late, 3 * kSecond) == 0);
        CHECK(f.plays(3 * kSecond + late, 5 * kSecond));
        // It goes and comes back in 3 ms, not at once.
        const auto out = f.heard(kFade, 5 * kSecond);
        float step = 0;
        for (std::size_t i = 1; i < out.size(); ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 2 * kOld / 144);
    }
}
