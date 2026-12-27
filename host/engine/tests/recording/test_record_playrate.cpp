// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recording while the master playrate moves the song at another speed: what was played over a beat
// lies at that beat, at every speed.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "app_rig.h"
#include "playback/playback_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/waitable.h"
#include "supple/engine/offline.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;
using model::Id;
using model::Kind;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kSecond = 48000;  // two beats
constexpr std::int64_t kLate = 960;      // the round trip
constexpr double kEvery = .25;           // seconds of the song from click to click
constexpr double kClicks = 12;           // seconds of them
using Samples = std::vector<float>;

double most(const Samples& a, std::size_t from = 0, std::size_t to = SIZE_MAX) {
    double out = 0;
    for (std::size_t n = from; n < std::min(to, a.size()); ++n)
        out = std::max(out, std::fabs(double(a[n])));
    return out;
}
double furthest(const Samples& a, const Samples& b, std::size_t from, std::size_t to) {
    REQUIRE(a.size() >= to);
    REQUIRE(b.size() >= to);
    double out = 0;
    for (std::size_t n = from; n < to; ++n)
        out = std::max(out, std::fabs(double(a[n]) - double(b[n])));
    return out;
}
// Where the clicks lie, in seconds from the first sample of `a`: the middle of each.
std::vector<double> clicks(const Samples& a, double from, double to) {
    std::vector<double> out;
    const double loud = most(a, std::size_t(from * kSecond), std::size_t(to * kSecond)) / 3;
    for (auto n = std::size_t(from * kSecond); n < std::min(a.size(), std::size_t(to * kSecond));) {
        if (loud < .01 || std::fabs(double(a[n])) < loud) {
            ++n;
            continue;
        }
        double sum = 0, moment = 0;
        for (std::size_t k = n - std::min<std::size_t>(n, 960); k < std::min(a.size(), n + 1920);
             ++k) {
            const double power = double(a[k]) * double(a[k]);
            sum += power;
            moment += power * double(k);
        }
        out.push_back(moment / sum / double(kSecond));
        n += 4800;
    }
    return out;
}

// A device with a round trip of kLate frames, at whose input a microphone hears its output. Each
// click of it is answered on a keyboard.
class Loopback : public DummyBackend {
  public:
    using DummyBackend::DummyBackend;
    BackendStatus status() const override {
        auto status = DummyBackend::status();
        status.inputLatency = kLate;
        return status;
    }
    float heard(std::int64_t frame) const {
        const auto& out = capture().channels;
        const auto at = frame - kLate;
        return at < 0 || out.empty() || at >= std::int64_t(out[0].size()) ? 0
                                                                          : out[0][std::size_t(at)];
    }
};

struct Song : AppRig {
    // What the second microphone hears; none: the same as the first, inverted.
    std::function<float(std::int64_t)> other;
    int key = 60;
    Loopback backend{
        {.mode = DummyBackend::Mode::Manual,
         .captureFrames = 60 * kSecond,
         .input =
             [this](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t frame) {
                 for (std::uint32_t i = 0; i < n; ++i) {
                     in[0][i] = backend.heard(frame + i);
                     if (channels > 1) in[1][i] = other ? other(frame + i) : -in[0][i];
                 }
             },
         .midiPorts = {"Keyboard"},
         .midi =
             [this](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
                 const auto play = [&](std::uint32_t at, std::uint8_t status) {
                     MidiInputEvent m;
                     m.frame = at;
                     m.size = 3;
                     m.bytes[0] = status;
                     m.bytes[1] = static_cast<std::uint8_t>(key);
                     m.bytes[2] = 100;
                     out.push_back(m);
                 };
                 for (std::uint32_t i = 0; i < n; ++i) {
                     const std::int64_t at = frame + i;
                     const float before = backend.heard(at - 1), now = backend.heard(at),
                                 after = at + 1 - kLate < std::int64_t(frame)
                                             ? backend.heard(at + 1)
                                             : now;
                     if (now > .3F && now > before && now >= after) {
                         play(i, 0x90);
                         off = at + 2400;
                     }
                     if (at == off) {
                         play(i, 0x80);
                         ++key;
                     }
                 }
             }}};
    std::int64_t off = -1, ran = 0;
    bool ahead = false;
    ~Song() { app->stopEngine(); }  // before its backend goes

    // Clicks of a millisecond, each quarter of a second, on the first track.
    Song() {
        run("track.add", R"({"name": "Clicks"})");
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels.assign(1, Samples(std::size_t(kClicks * kSecond)));
        for (double at = 0; at < kClicks; at += kEvery)
            for (int n = -240; n < 240; ++n)
                if (const auto frame = std::int64_t(at * kSecond) + n; frame >= 0)
                    data.channels[0][std::size_t(frame)] =
                        static_cast<float>(.5 * std::exp(-std::pow(n / 24., 2)));
        const auto file = app->mediaDir() / "clicks.wav";
        std::filesystem::create_directories(file.parent_path());
        REQUIRE(audio::writeWav(file, data, {.format = audio::SampleFormat::Float32}));
        auto args = j(R"({"track": "tr_1", "position": 0})");
        args["audio_file"] = file.string();
        run("item.add", args);
    }
    void arm(const char* records) {
        run("track.add", R"({"name": "Take"})");
        const auto track = "tr_" + std::to_string(app->head().tracks.size() - 1);
        run("track.set",
            R"({"track": ")" + track + R"(", "armed": true, "monitor": "off", )" + records + "}");
    }
    void playrate(double rate) {
        run("transport.playrate.set", json::Value::object({{"rate", rate}}));
    }
    void start(const EngineOptions& options, std::uint32_t inputs = 1) {
        ahead = options.anticipative;
        REQUIRE(app->startEngine(
            backend,
            {.sampleRate = 48000, .blockSize = kBlock, .inputs = inputs, .midiInputs = true},
            options));
    }
    // `seconds` of the device.
    void play(double seconds) {
        for (auto left = std::int64_t(std::llround(seconds * kSecond / kBlock)); left > 0;) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            ran += count * kBlock;
            left -= count;
        }
    }
    // Has the engine take what was edited.
    void settle() {
        for (int i = 0; i < 20000 && app->engineStatus().preparingAudio; ++i) {
            app->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE_FALSE(app->engineStatus().preparingAudio);
        app->tick();
    }
    // Records the song from `from` to `to` (seconds), at `rate`.
    void record(double from, double to, double rate) {
        run("transport.seek", json::Value::object({{"seconds", from}}));
        run("transport.record");
        play((to - from) / rate + .04);
        run("transport.stop");
    }
    Samples render(Id track, double seconds) const {
        auto pool = engine_fixture::makePool();
        OfflineSettings settings{.endSeconds = seconds, .projectDir = app->projectDir()};
        settings.track = track;
        auto out = requireValue(renderOffline(app->head(), pool, settings));
        CHECK(out.warnings.empty());
        return std::move(out.audio.channels[0]);
    }
    Id itemId(Id track) const {
        std::vector<Id> found;
        for (const auto& e : app->head().items)
            if (e.value->track == track) found.push_back(e.id);
        REQUIRE(found.size() == 1);
        return found[0];
    }
    const model::Item& item(Id track) const { return *app->head().items.find(itemId(track)); }
    const model::Take& take(Id track) const {
        return *app->head().takes.find(*item(track).activeTake);
    }
    // Where the notes of `track` begin, in seconds of the song.
    std::vector<double> notes(Id track) const {
        std::vector<double> out;
        for (const auto& e : app->head().items) {
            if (e.value->track != track) continue;
            const auto& take = *app->head().takes.find(*e.value->activeTake);
            const auto* source = app->head().midi.find(*take.source);
            REQUIRE(source);
            const double begins = model::itemSpan(app->head(), *e.value).startBeat;
            for (const auto& note : source->sequence.notes)
                out.push_back(app->head().timeMap->secondsAt(
                    begins + (double(note.start) / source->sequence.ppq - take.startOffset)));
        }
        std::sort(out.begin(), out.end());
        return out;
    }
};
const EngineOptions kExecutors[] = {
    {.anticipative = false, .workers = 0}, {.workers = 0}, {.workers = 2}};
const Id kFirst{Kind::Track, 1}, kSecondTrack{Kind::Track, 2}, kThird{Kind::Track, 3};
}  // namespace

TEST_CASE("what is played along with a click lies on the click, at every playrate" *
          doctest::description("rt")) {
    double rate = .5;
    SUBCASE("half") {}
    SUBCASE("three quarters") { rate = .75; }
    SUBCASE("one and a half") { rate = 1.5; }
    SUBCASE("double") { rate = 2; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.arm(R"("record_input": [1])");
        f.arm(R"("record_midi": "*")");
        f.playrate(rate);
        f.start(options);
        f.record(.6, 2.9, rate);
        CHECK(f.app->engine()->processErrors() == 0);
        const auto& item = f.item(kSecondTrack);
        CHECK(model::itemSpan(f.app->head(), item).startSec == doctest::Approx(.6).epsilon(1e-6));
        const auto notes = f.notes(kThird);
        REQUIRE(notes.size() == 9);
        for (std::size_t k = 0; k < notes.size(); ++k) {
            INFO("note " << k);
            CHECK(std::fabs(notes[k] - (.75 + double(k) * kEvery)) < .001);
        }
        f.app->stopEngine();
        f.playrate(1);
        const auto played = f.render(kFirst, 3), recorded = f.render(kSecondTrack, 3);
        CHECK(most(recorded) > .4);
        // As from tape: the clicks at the speed they were played at, turned back.
        CHECK(furthest(recorded, played, std::size_t(.62 * kSecond), std::size_t(2.88 * kSecond)) <
              1e-3);
    }
}

TEST_CASE("a take keeps its pitch if the playrate does") {
    for (const double rate : {.75, 1.5}) {
        INFO("rate " << rate);
        Song f;
        f.arm(R"("record_input": [1])");
        f.playrate(rate);
        f.run("transport.playrate.set", R"({"preserve_pitch": true})");
        f.start(kExecutors[0]);
        f.record(.6, 2.9, rate);
        f.app->stopEngine();
        const auto& take = f.take(kSecondTrack);
        CHECK(take.preservePitch);
        CHECK(take.playrate == doctest::Approx(1 / rate).epsilon(1e-9));
        CHECK(take.stretchMarkers.empty());
        f.playrate(1);
        const auto played = clicks(f.render(kFirst, 3), .63, 2.88);
        const auto recorded = clicks(f.render(kSecondTrack, 3), .63, 2.88);
        REQUIRE(played.size() == 9);
        REQUIRE(recorded.size() == 9);
        for (std::size_t k = 0; k < played.size(); ++k)
            CHECK(std::fabs(recorded[k] - played[k]) < .012);  // a stretcher's hop
    }
}

TEST_CASE("notes lie on their beats where the playrate changes while they are recorded" *
          doctest::description("rt")) {
    bool knob = false;
    SUBCASE("by an envelope") {}
    SUBCASE("by hand") { knob = true; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.arm(R"("record_midi": "*")");
        if (!knob)
            f.run("env.add", R"({"track": "tr_0", "param": "playrate", "points":
                [{"beat": 2, "value": 0.5}, {"beat": 6, "value": 2}]})");
        f.start(options);
        f.run("transport.seek", R"({"seconds": 0.6})");
        f.run("transport.record");
        f.play(1);
        if (knob) f.playrate(2);
        f.play(1);
        if (knob) f.playrate(.5);
        f.play(1.5);
        const auto stopped = f.app->engine()->transport().seconds;
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        const auto notes = f.notes(kSecondTrack);
        CHECK(notes.size() >= std::size_t((stopped - .6) / kEvery) - 1);
        CHECK(notes.size() > 7);
        for (std::size_t k = 0; k < notes.size(); ++k) {
            INFO("note " << k);
            CHECK(std::fabs(notes[k] - (.75 + double(k) * kEvery)) < .001);
        }
    }
}

TEST_CASE("audio follows the playrate that changed while it was recorded" *
          doctest::description("rt")) {
    bool knob = false, keeps = false;
    SUBCASE("by an envelope") {}
    SUBCASE("by hand") { knob = true; }
    SUBCASE("at its pitch") { keeps = true; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.arm(R"("record_input": [1])");
        if (keeps) f.run("transport.playrate.set", R"({"preserve_pitch": true})");
        if (!knob)
            f.run("env.add", R"({"track": "tr_0", "param": "playrate", "points":
                [{"beat": 2, "value": 0.6}, {"beat": 6, "value": 1.8}]})");
        f.start(options);
        f.run("transport.seek", R"({"seconds": 0.6})");
        f.run("transport.record");
        f.play(1);
        if (knob) f.playrate(1.8);
        f.play(1);
        if (knob) f.playrate(.6);
        f.play(1.5);
        const auto stopped = f.app->engine()->transport().seconds;
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
        CHECK(f.take(kSecondTrack).preservePitch == keeps);
        CHECK(!f.take(kSecondTrack).stretchMarkers.empty());
        if (knob)
            f.playrate(1);
        else
            f.run("env.remove", R"({"env": "en_1"})");
        const auto played = f.render(kFirst, stopped), recorded = f.render(kSecondTrack, stopped);
        if (!keeps) {
            // Two samples of the song: a click rises by .0125 in one.
            CHECK(furthest(recorded, played, std::size_t(.62 * kSecond),
                           std::size_t((stopped - .06) * kSecond)) < .025);
            continue;
        }
        const auto was = clicks(played, .63, stopped - .1),
                   is = clicks(recorded, .63, stopped - .1);
        REQUIRE(was.size() == is.size());
        for (std::size_t k = 0; k < was.size(); ++k) CHECK(std::fabs(is[k] - was[k]) < .015);
    }
}

TEST_CASE("each pass of a loop lies on the clicks, at every playrate" *
          doctest::description("rt")) {
    double rate = .5;
    SUBCASE("half") {}
    SUBCASE("one and a half") { rate = 1.5; }
    SUBCASE("double") { rate = 2; }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.arm(R"("record_input": [1])");
        f.arm(R"("record_midi": "*")");
        f.playrate(rate);
        // A second and a sample: at a playrate it ends between two of the device's.
        f.run("transport.loop",
              R"({"start_seconds": 1.1, "end_seconds": 2.10002083333333, "enabled": true})");
        f.start(options);
        f.record(1.1, 4.12, rate);
        f.app->stopEngine();
        f.playrate(1);
        const auto played = f.render(kFirst, 3);
        const auto& item = f.item(kSecondTrack);
        const auto span = model::itemSpan(f.app->head(), item);
        CHECK(span.startSec == doctest::Approx(1.1).epsilon(1e-6));
        CHECK(span.endSec == doctest::Approx(2.10002083333333).epsilon(1e-6));
        REQUIRE(item.takes.size() >= 3);
        for (std::size_t pass = 0; pass < 3; ++pass) {
            INFO("pass " << pass);
            f.run("take.activate", json::Value::object({{"item", f.itemId(kSecondTrack).str()},
                                                        {"index", std::int64_t(pass)}}));
            const auto recorded = f.render(kSecondTrack, 3);
            CHECK(most(recorded) > .4);
            CHECK(furthest(recorded, played, std::size_t(1.13 * kSecond),
                           std::size_t(2.08 * kSecond)) < 1e-3);
        }
        const auto& keys = f.item(kThird);
        REQUIRE(keys.takes.size() >= 3);
        for (std::size_t pass = 0; pass < 3; ++pass) {
            INFO("pass " << pass);
            f.run("take.activate", json::Value::object({{"item", f.itemId(kThird).str()},
                                                        {"index", std::int64_t(pass)}}));
            const auto notes = f.notes(kThird);
            REQUIRE(notes.size() == 4);
            for (std::size_t k = 0; k < notes.size(); ++k)
                CHECK(std::fabs(notes[k] - (1.25 + double(k) * kEvery)) < .001);
        }
    }
}

TEST_CASE("a punched take holds the range of the song, at every playrate") {
    for (const double rate : {.75, 2.}) {
        INFO("rate " << rate);
        Song f;
        f.arm(R"("record_input": [1])");
        f.arm(R"("record_midi": "*")");
        f.playrate(rate);
        f.run("transport.punch", R"({"start_seconds": 1.1, "end_seconds": 2.35})");
        f.start(kExecutors[2]);
        f.record(.6, 2.9, rate);
        f.app->stopEngine();
        for (const Id track : {kSecondTrack, kThird}) {
            const auto span = model::itemSpan(f.app->head(), f.item(track));
            CHECK(span.startSec == doctest::Approx(1.1).epsilon(1e-6));
            CHECK(span.endSec == doctest::Approx(2.35).epsilon(1e-6));
        }
        const auto notes = f.notes(kThird);
        REQUIRE(notes.size() == 5);
        for (std::size_t k = 0; k < notes.size(); ++k)
            CHECK(std::fabs(notes[k] - (1.25 + double(k) * kEvery)) < .001);
        f.playrate(1);
        CHECK(furthest(f.render(kSecondTrack, 3), f.render(kFirst, 3), std::size_t(1.12 * kSecond),
                       std::size_t(2.33 * kSecond)) < 1e-3);
    }
}

TEST_CASE("the record button punches in and out while the song plays at a playrate") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.arm(R"("record_input": [1])");
        f.playrate(.75);
        f.start(options);
        f.run("transport.play");
        f.play(1.5);
        f.run("transport.record");
        f.play(2);
        f.run("transport.record.stop");
        f.play(.5);
        f.run("transport.stop");
        f.app->stopEngine();
        const auto span = model::itemSpan(f.app->head(), f.item(kSecondTrack));
        CHECK(span.endSec - span.startSec == doctest::Approx(1.5).epsilon(.02));
        f.playrate(1);
        CHECK(furthest(f.render(kSecondTrack, 4), f.render(kFirst, 4),
                       std::size_t((span.startSec + .03) * kSecond),
                       std::size_t((span.endSec - .03) * kSecond)) < 1e-3);
    }
}

TEST_CASE("microphones recorded together at a playrate stay in phase") {
    for (const bool keeps : {false, true}) {
        INFO("pitch kept " << keeps);
        Song f;
        f.arm(R"("record_input": [1])");
        f.arm(R"("record_input": [2])");  // the inverse of what the first hears
        f.playrate(.75);
        if (keeps) f.run("transport.playrate.set", R"({"preserve_pitch": true})");
        f.start(kExecutors[2], 2);
        f.record(.6, 2.9, .75);
        f.app->stopEngine();
        for (const double heardAt : {1., .75, 1.5}) {
            INFO("heard at " << heardAt);
            f.playrate(heardAt);
            auto both = f.render(kSecondTrack, 3);
            const auto other = f.render(kThird, 3);
            CHECK(most(both) > .1);
            REQUIRE(other.size() == both.size());
            for (std::size_t n = 0; n < both.size(); ++n) both[n] += other[n];
            CHECK(most(both) < 1e-6);
        }
    }
}

TEST_CASE("a take sounds as it was played at the playrate it was recorded at" *
          doctest::description("rt")) {
    double rate = .5;
    bool keeps = false;
    SUBCASE("half") {}
    SUBCASE("three quarters") { rate = .75; }
    SUBCASE("one and a half") { rate = 1.5; }
    SUBCASE("half, at its pitch") { keeps = true; }
    SUBCASE("one and a half, at its pitch") {
        rate = 1.5;
        keeps = true;
    }
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Song f;
        f.other = [](std::int64_t frame) {  // up to the highest frequency there is
            const auto noise = static_cast<std::uint32_t>(frame) * 2654435761U;
            return static_cast<float>(noise >> 8) / 0x1p24F - .5F;
        };
        f.arm(R"("record_input": [2])");
        f.run("track.set", R"({"track": "tr_1", "mute": true})");
        f.playrate(rate);
        if (keeps) f.run("transport.playrate.set", R"({"preserve_pitch": true})");
        f.start(options, 2);
        f.record(.6, 6.6, rate);
        const auto& take = f.take(kSecondTrack);
        CHECK(take.preservePitch == keeps);
        const auto& source = *f.app->head().media.find(*take.source);
        const auto came =
            requireValue(audio::readAudio(f.app->mediaDir() / std::filesystem::path(source.path)));
        // Where in the file `heard` lies, sample for sample; -1 if it does nowhere.
        const auto place = [&](const Samples& heard, std::size_t from, std::size_t count) {
            const auto& file = came.channels[0];
            for (std::size_t at = 0; at + count <= file.size(); ++at)
                if (std::equal(file.begin() + std::ptrdiff_t(at),
                               file.begin() + std::ptrdiff_t(at + count),
                               heard.begin() + std::ptrdiff_t(from)))
                    return double(at);
            return -1.;
        };
        const auto belongs = [&](double song) {  // the frame of the file that is played there
            return (take.startOffset + (song - .6) * take.playrate) * double(kSecond);
        };
        const auto rendered = f.render(kSecondTrack, 3);
        const auto at = std::size_t(1. / rate * double(kSecond));
        CHECK(std::fabs(place(rendered, at, 40000) - belongs(1)) <= .51);

        // The same as it plays, and again once the knob has come back.
        const auto own = [&](double seconds) {  // whether the last ones were
            const auto& out = f.backend.capture().channels[0];
            const auto count = std::size_t(seconds * kSecond);
            const auto end = out.begin() + std::ptrdiff_t(f.ran);
            return place(Samples(end - std::ptrdiff_t(count), end), 0, count) >= 0;
        };
        f.settle();
        f.run("transport.seek", R"({"seconds": 0.6})");
        f.run("transport.play");
        f.play(.6);
        CHECK(own(.4));
        f.playrate(1);
        f.settle();
        f.play(.5);
        CHECK_FALSE(own(.05));
        f.playrate(rate);
        // The app ticks when it is woken, as it does without a window.
        std::array woken{WaitItem{f.app->serviceWaitable(), kWaitRead}};
        for (int n = 0; n < 60 && !own(.05); ++n) {
            f.play(.05);
            while (waitFor(woken, f.app->preparingAudio() ? 60'000 : 10) > 0) f.app->tick();
        }
        CHECK(own(.05));
        CHECK(f.app->engine()->transport().seconds < 6.6);
        f.run("transport.stop");
        CHECK(f.app->engine()->processErrors() == 0);
        f.app->stopEngine();
    }
}

TEST_CASE("a crash keeps where a take at a playrate belongs") {
    Song f;
    f.arm(R"("record_input": [1])");
    f.arm(R"("record_midi": "*")");
    f.playrate(.75);
    const auto project = f.root.path / "song" / "song.json";
    REQUIRE(f.app->save(project));
    f.start(kExecutors[0]);
    f.run("transport.seek", R"({"seconds": 0.6})");
    f.run("transport.record");
    f.play(2);
    // The journals as they were then: a stop would write more.
    std::map<std::filesystem::path, std::string> journals;
    for (int tries = 0; journals.size() < 2 && tries < 20000; ++tries) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        for (const auto& e : std::filesystem::directory_iterator(f.app->recordDir())) {
            if (e.path().extension() != ".jsonl") continue;
            const auto text = requireValue(readTextFile(e.path()));
            if (text.find("\"captured\":96000") != std::string::npos) journals[e.path()] = text;
        }
    }
    REQUIRE(journals.size() == 2);
    f.run("transport.stop");
    const auto take = f.take(kSecondTrack);
    const auto notes = f.notes(kThird);
    f.app->stopEngine();
    REQUIRE(f.app->open(project));  // as the next run opens it
    REQUIRE(f.app->head().items.size() == 1);
    for (const auto& [file, text] : journals) REQUIRE(writeFileAtomic(file, text));
    f.run("project.recover");
    CHECK(f.take(kSecondTrack).playrate == doctest::Approx(take.playrate).epsilon(1e-8));
    CHECK(f.take(kSecondTrack).preservePitch == take.preservePitch);
    CHECK(f.take(kSecondTrack).startOffset == doctest::Approx(take.startOffset).epsilon(1e-6));
    CHECK(f.notes(kThird) == notes);
    f.playrate(1);
    CHECK(furthest(f.render(kSecondTrack, 2.2), f.render(kFirst, 2.2), std::size_t(.63 * kSecond),
                   std::size_t(2.05 * kSecond)) < 1e-3);
}

TEST_CASE("another branch gets the take of a playrate from what the step says") {
    Song f;
    f.arm(R"("record_input": [1])");
    f.playrate(.75);
    f.start(kExecutors[0]);
    f.record(.6, 2.9, .75);
    f.app->stopEngine();
    const auto* step = f.app->versions().version(f.app->head().version);
    REQUIRE(step);
    const auto invocations = step->txn.invocations;
    const auto recorded = f.app->head();
    const auto& take = f.take(kSecondTrack);
    f.run("history.undo");
    f.playrate(1);
    f.run("transport.playrate.set", R"({"preserve_pitch": true})");
    const auto replayed = requireValue(
        f.app->history().replay(f.registry, f.app->head(), invocations, recorded.version + 9));
    std::vector<model::Take> takes;
    for (const auto& e : replayed.session.takes) takes.push_back(*e.value);
    REQUIRE(takes.size() == 2);
    CHECK(takes[1].playrate == take.playrate);
    CHECK(takes[1].startOffset == take.startOffset);
    CHECK_FALSE(takes[1].preservePitch);
}

TEST_CASE("at a playrate of 1 a take is what it is without one") {
    // An envelope that stays at 1 has the song's clock run as at a playrate.
    std::vector<json::Value> takes;
    for (const bool envelope : {false, true}) {
        INFO("envelope " << envelope);
        Song f;
        f.arm(R"("record_input": [1])");
        f.arm(R"("record_midi": "*")");
        if (envelope)
            f.run("env.add", R"({"track": "tr_0", "param": "playrate", "points":
                [{"beat": 0, "value": 1}]})");
        f.start(kExecutors[0]);
        f.record(.6, 2.9, 1);
        const auto& take = f.take(kSecondTrack);
        CHECK(take.playrate == 1);
        CHECK(take.preservePitch);
        CHECK(take.startOffset == doctest::Approx(double(kLate) / kSecond));
        CHECK(take.stretchMarkers.empty());
        const auto* step = f.app->versions().version(f.app->head().version);
        REQUIRE(step);
        REQUIRE(step->txn.invocations.size() == 1);
        takes.push_back(step->txn.invocations[0].args);
        for (const char* added : {"anchors", "at_playrate", "tape"})
            CHECK(json::writeCompact(takes.back()).find(added) == std::string::npos);
    }
    CHECK(takes[0] == takes[1]);
}
