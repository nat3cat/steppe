// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// travel(rate) on the real Script Player. Most voices here play the distance
// itself, so each sample can be held against the rule: hear the sum, then step.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>
#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
using Channels = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
constexpr double kRate = 48000;
constexpr std::size_t kBeat = 24000;  // frames, 120 BPM at 48 kHz
constexpr double kGain = .5;          // of every voice here

// The largest error against a strike at `start`, over its first `frames`.
// `speed(n)` is the rate at the strike's own frame n.
template <class Speed>
double astray(const std::vector<float>& sound, std::size_t start, std::size_t frames, Speed speed) {
    REQUIRE(sound.size() >= start + frames);
    double sum = 0, error = 0;
    for (std::size_t n = 0; n < frames; ++n) {
        error = std::max(error, std::abs(double(sound[start + n]) - kGain * sum / kRate));
        sum += speed(n);
    }
    return error;
}

double loudest(const std::vector<float>& sound, std::size_t from, std::size_t to) {
    REQUIRE(sound.size() >= to);
    double peak = 0;
    for (auto i = from; i < to; ++i) peak = std::max(peak, std::abs(double(sound[i])));
    return peak;
}

struct Reel {
    ProcessTempDir dir{"supple-music-travel-"};
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 64000}};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    std::string source;
    Value made;

    explicit Reel(std::string voice, bool copyNotes = true) : source(std::move(voice)) {
        AppOptions options;
        options.workdir = dir.path;
        options.pluginPath = {kPlayer};
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        made = run(
            "music.instrument",
            {{"source", source}, {"target", "track"}, {"length", 4}, {"copy_notes", copyNotes}});
    }
    Value run(const std::string& name, std::initializer_list<std::pair<std::string, Value>> args) {
        auto object = Value::object();
        for (const auto& [key, value] : args) object[key] = value;
        return requireValue(
            bus->execute({name, std::move(object), {cmd::Origin::Type::Test, "travel", {}}}));
    }
    void write(const char* notes) {
        run("music.write", {{"track", made["track"]}, {"length", 4}, {"source", notes}});
    }
    Channels render() {
        auto sound = requireValue(app->renderSession(app->head(), {.endSeconds = 2})).audio;
        REQUIRE(sound.channels.size() == 2);
        return std::move(sound.channels);
    }
};

TEST_CASE("music travel: a held note keeps its place as its speed is cut, stopped and reversed") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Reel r(R"lua(
local speed = knob("Speed", 1, -2, 2)
local tape = instrument("Tape", travel(stereo(speed, speed*-.5)))
play(tape, 0, 69, 4, {gain=.5})
)lua");
    const std::pair<double, double> turns[] = {{0, 1}, {1, .25}, {2, 0}, {2.5, -2}, {3.5, 1}};
    auto points = json::Array{};
    for (const auto& [beat, speed] : turns)
        points.push_back(Value::object({{"beat", beat}, {"value", speed}, {"shape", "square"}}));
    // The semantic key takes values in the knob's units.
    r.run("env.add", {{"fx", r.made["fx"]}, {"param", "speed"}, {"points", std::move(points)}});
    const auto speed = [&](std::size_t n) {
        double now = 0;
        for (const auto& [beat, value] : turns)
            if (n >= static_cast<std::size_t>(beat * kBeat)) now = value;
        return now;
    };
    const auto sound = r.render();
    // The end of the item has its own short taper.
    constexpr std::size_t held = 4 * kBeat - 200;
    CHECK(astray(sound[0], 0, held, speed) < 1e-6);
    CHECK(astray(sound[1], 0, held, [&](std::size_t n) { return -.5 * speed(n); }) < 1e-6);
    // Stopped is a held place, not silence. Reverse then runs back past zero.
    CHECK(sound[0][2 * kBeat + 100] == doctest::Approx(.625 * kGain));
    CHECK(sound[0][2 * kBeat + 100] == sound[0][2 * kBeat + 11000]);
    CHECK(sound[0][3 * kBeat + 12000] == doctest::Approx(-.375 * kGain));
}

TEST_CASE("music travel: a knob turned by hand during playback changes speed without a jump") {
    if (!fs::exists(kPlayer)) return;
    Reel r(R"lua(
local speed = knob("Speed", 1, -2, 2)
local tape = instrument("Tape", travel(speed))
play(tape, 0, 69, 4, {gain=.5})
)lua");
    const auto key = r.made["parameters"]["Speed"].asString();
    const auto turn = [&](double value) {
        r.run("fx.param.set",
              {{"fx", r.made["fx"]}, {"values", Value::object({{key, Value(value)}})}});
    };
    REQUIRE(r.app->startEngine(r.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 0}));
    r.run("transport.play", {});
    r.backend.run(120);
    turn(-1.5);
    r.backend.run(120);
    turn(0);
    r.backend.run(140);
    const std::size_t offset = r.app->engine()->outputLatency();
    r.app->stopEngine();
    const auto& live = r.backend.capture().channels[0];
    constexpr std::size_t frames = 45000;
    REQUIRE(live.size() >= offset + frames);

    // Find each change by ear, to leave the engine free to choose its frame.
    // The crest is the reversal. The first repeated place after it is the stop.
    const auto begin = live.begin() + static_cast<std::ptrdiff_t>(offset);
    const auto crest = std::max_element(begin, begin + frames);
    const auto stop = std::adjacent_find(crest, begin + frames);
    const auto reversed = static_cast<std::size_t>(crest - begin);
    const auto stopped = static_cast<std::size_t>(stop - begin);
    REQUIRE(reversed > 10000);
    REQUIRE(stopped > reversed + 10000);
    REQUIRE(stopped < frames - 10000);
    CHECK(astray(live, offset, frames, [&](std::size_t n) {
              return n < reversed ? 1. : n < stopped ? -1.5 : 0.;
          }) < 1e-6);
}

TEST_CASE("music travel: a bent note stays in tune and in phase with an oscillator") {
    if (!fs::exists(kPlayer)) return;
    // sine() keeps its own wrapped phase. An unwrapped distance in cycles
    // must sound the same through both bends. pitch*t would click and drift.
    Reel r(R"lua(
instrument("Reed", stereo(sin(tau*travel(pitch)), sine(pitch)), {gain=.5})
)lua",
           false);
    r.write(R"lua(
note(0, 69, 3.9, 127)
midi_control({{kind="bend", beat=1, value=8191}, {kind="bend", beat=2, value=-8192},
              {kind="bend", beat=3, value=0}})
)lua");
    const auto sound = r.render();
    constexpr auto held = static_cast<std::size_t>(3.9 * kBeat) - 200;
    double error = 0;
    for (std::size_t i = 0; i < held; ++i)
        error = std::max(error, std::abs(double(sound[0][i]) - double(sound[1][i])));
    CHECK(error < 1e-6);
    // Two semitones each way, heard as cycles in .4 s.
    const double semitones[] = {0, 2, -2, 0};
    for (std::size_t beat = 0; beat < 4; ++beat) {
        CAPTURE(beat);
        int cycles = 0;
        for (auto i = beat * kBeat + 1; i <= beat * kBeat + 19200; ++i)
            cycles += sound[0][i - 1] < 0 && sound[0][i] >= 0;
        CHECK(std::abs(cycles - .4 * 440 * std::exp2(semitones[beat] / 12)) <= 1.);
    }
}

TEST_CASE("music travel: modulated speed keeps moving after release and each strike restarts") {
    if (!fs::exists(kPlayer)) return;
    Reel r(R"lua(
local spin = instrument("Spin", travel(stereo(3*adsr(.05,.1,.5,.25) - 1, 2*sine(3) - .5)))
play(spin, 0, 69, 1, {gain=.5})
play(spin, 2, 69, 1, {gain=.5})
)lua");
    constexpr std::size_t gate = kBeat, end = gate + 12000;
    const auto envelope = [&](std::size_t n) {
        const double at = double(std::min(n, gate)) / kRate;
        const double level = at < .05 ? at / .05 : at < .15 ? 1 - .5 * (at - .05) / .1 : .5;
        return n < gate ? level : level * (1 - double(n - gate) / 12000);
    };
    const auto sound = r.render();
    const auto job =
        r.run("music.preview",
              {{"source", r.source}, {"length", 4}, {"preview", false}, {"include_audio", false}});
    const auto score = requireValue(audio::readAudio(job.find("path")->asString())).channels;
    for (const bool live : {true, false}) {
        CAPTURE(live);
        const auto& heard = live ? sound : score;
        REQUIRE(heard.size() == 2);
        for (const std::size_t start : {std::size_t{0}, 2 * kBeat}) {
            CAPTURE(start);
            // Everything up to the 2 ms taper that ends the release.
            constexpr std::size_t frames = end - 100;
            CHECK(astray(heard[0], start, frames,
                         [&](std::size_t n) { return 3 * envelope(n) - 1; }) < 1e-6);
            CHECK(astray(heard[1], start, frames, [](std::size_t n) {
                      return 2 * std::sin(2 * std::numbers::pi * 3 * double(n) / kRate) - .5;
                  }) < 1e-6);
            CHECK(loudest(heard[0], start + end + 2, start + 2 * kBeat) == 0);
        }
    }
    // The envelope falls through a third of its peak during the release, so
    // the tape slows, turns round and comes back while the key is up.
    const auto tail = sound[0].begin() + gate;
    const auto crest = std::max_element(tail, sound[0].begin() + end - 100);
    CHECK(crest - tail > 1000);
    CHECK(*crest > *tail + .005f);
    CHECK(*crest > sound[0][end - 100] + .02f);
}

TEST_CASE("music travel: overlapping strikes keep their own turned speeds and places") {
    if (!fs::exists(kPlayer)) return;
    // Each key has a side to itself, so the overlap can be heard apart.
    Reel r(R"lua(
local speed = knob("Speed", .5, -2, 2)
local place = travel(speed)
local reels = instrument("Reels", stereo(place*by_key({[60]=1}, 0), place*by_key({[67]=1}, 0)))
play(reels, 0, 60, 2, {gain=.5, turn={Speed=1}})
play(reels, .5, 67, 2, {gain=.5, turn={Speed=-1.5}})
play(reels, 3, 60, .9, {gain=.5})
)lua");
    const auto sound = r.render();
    CHECK(astray(sound[0], 0, 2 * kBeat, [](std::size_t) { return 1.5; }) < 1e-6);
    CHECK(astray(sound[1], kBeat / 2, 2 * kBeat, [](std::size_t) { return -1.; }) < 1e-6);
    CHECK(astray(sound[0], 3 * kBeat, 21000, [](std::size_t) { return .5; }) < 1e-6);
}

TEST_CASE("music travel: a strike that steals a moving voice starts from zero") {
    if (!fs::exists(kPlayer)) return;
    // Notes go in separately: copying this overlap would raise the voice limit.
    Reel r(R"lua(
instrument("Solo", travel(by_key({[60]=1.5, [67]=-1}, 0)), {gain=.5, voices=1})
)lua",
           false);
    r.write("note(0,60,3,127) note(1,67,2.5,127)");
    const auto sound = r.render()[0];
    CHECK(astray(sound, 0, kBeat, [](std::size_t) { return 1.5; }) < 1e-6);
    // The first key comes up at beat 3 and must leave its thief alone.
    CHECK(astray(sound, kBeat, 5 * kBeat / 2, [](std::size_t) { return -1.; }) < 1e-6);
}

TEST_CASE("music travel: two looping positions on a keyboard match the score, even in reverse") {
    if (!fs::exists(kPlayer)) return;
    Reel r(R"lua(
local phase = travel(8)
local v = instrument("Tape",wrap(stereo(phase,.5-phase)))
play(v,0,69,4,{gain=.5})
)lua");
    const auto played = r.render();
    const auto job =
        r.run("music.preview",
              {{"source", r.source}, {"length", 4}, {"preview", false}, {"include_audio", false}});
    const auto written = requireValue(audio::readAudio(job.find("path")->asString())).channels;
    const int period = 6000;
    for (const auto* sound : {&played, &written}) {
        REQUIRE(sound->size() == 2);
        double error = 0;
        for (int ch : {0, 1}) {
            const auto& channel = sound->at(ch);
            REQUIRE(channel.size() >= 4 * kBeat);
            for (int i = 0; i < static_cast<int>(4 * kBeat) - 128; ++i) {
                const int position =
                    ch == 0 ? i % period : (period + period / 2 - i % period) % period;
                error = std::max(error, std::abs(double(channel[i]) - kGain * position / period));
            }
        }
        CHECK(error < 1.e-6);
    }
}
}  // namespace
