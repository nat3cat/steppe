// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What was played into the start of a recording: a note a hair before the first beat, a pedal that
// is down, and what the device was still on its way with.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../../../../tests/file_platform.h"
#include "app_rig.h"
#include "playback/chase_fixture.h"
#include "recording/recording_files.h"
#include "supple/audio/audio_file.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kBar = 96000;  // at 120 BPM

struct Played {
    std::int64_t frame;  // of the device
    std::uint8_t status, key, value = 100;
};
using Notes = std::vector<std::tuple<int, std::int64_t, std::int64_t>>;  // key, start, length
using Controls = std::vector<std::tuple<int, std::int64_t, int>>;        // number, tick, value

// A device that is a round trip of `latency` frames away.
class LateBackend : public DummyBackend {
  public:
    using DummyBackend::DummyBackend;
    std::int64_t latency = 0;
    BackendStatus status() const override {
        auto status = DummyBackend::status();
        status.inputLatency = latency;
        return status;
    }
};

// An armed track, played by hand. The device's frames count from the engine's start.
struct Rig : AppRig {
    std::vector<Played> played;
    LateBackend backend{
        {.mode = DummyBackend::Mode::Manual,
         .input =
             [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t frame) {
                 for (std::uint32_t c = 0; c < channels; ++c)
                     for (std::uint32_t i = 0; i < n; ++i)
                         in[c][i] = static_cast<float>(frame + i) / 1e6f;
             },
         .midiPorts = {"Keyboard"},
         .midi =
             [this](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
                 for (const Played& p : played) {
                     if (p.frame < frame || p.frame >= frame + n) continue;
                     MidiInputEvent m;
                     m.frame = static_cast<std::uint32_t>(p.frame - frame);
                     m.size = 3;
                     m.bytes[0] = p.status;
                     m.bytes[1] = p.key;
                     m.bytes[2] = p.value;
                     out.push_back(m);
                 }
             }}};
    bool ahead = false;
    ~Rig() { app->stopEngine(); }  // before its backend goes

    void start(const EngineOptions& options, const std::string& records) {
        ahead = options.anticipative;
        run("batch", R"({"steps": [
            {"command": "track.add", "args": {"name": "Keys"}, "as": "k"},
            {"command": "track.set", "args": {"track": "${k.track}", "armed": true, )" +
                         records + R"(}}]})");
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
    const midi::Sequence& sequence(std::size_t item = 0, std::size_t take = 0) const {
        const auto& s = app->head();
        REQUIRE(s.items.size() > item);
        const auto& it = *std::next(s.items.begin(), static_cast<std::ptrdiff_t>(item))->value;
        REQUIRE(it.takes.size() > take);
        return s.midi.find(*s.takes.find(it.takes[take])->source)->sequence;
    }
    Notes notes(std::size_t item = 0, std::size_t take = 0) const {
        Notes out;
        for (const auto& n : sequence(item, take).notes)
            out.emplace_back(n.pitch, n.start, n.length);
        return out;
    }
    Controls controls(std::size_t item = 0, std::size_t take = 0) const {
        Controls out;
        for (const auto& c : sequence(item, take).controls)
            out.emplace_back(c.kind == midi::ControlKind::CC ? c.number : -1, c.tick, c.value);
        return out;
    }
    double itemStart(std::size_t item = 0) const {
        const auto& s = app->head();
        return model::itemSpan(
                   s, *std::next(s.items.begin(), static_cast<std::ptrdiff_t>(item))->value)
            .startSec;
    }
};
const std::string kKeys = R"("record_midi": "*", "record_mode": "input")";
const std::string kMic = R"("record_input": [1])";
}  // namespace

TEST_CASE("a note struck a hair before the count-in ends is in the take" *
          doctest::description("rt")) {
    for (const auto& options : {EngineOptions{.anticipative = false, .workers = 0},
                                EngineOptions{.workers = 0}, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Rig f;
        constexpr std::int64_t kStart = 2400;  // of the count-in
        constexpr std::int64_t kBeat = kStart + kBar;
        f.played = {
            // Tried out in the count, and let go.
            {kStart + 24000, 0x90, 60},
            {kStart + 30000, 0x80, 60},
            // Held into the first beat, 20 ms early.
            {kBeat - 960, 0x90, 64},
            {kBeat + 24000, 0x80, 64},
            // A pad's note is over before the beat it is meant for.
            {kBeat - 720, 0x90, 36},
            {kBeat - 480, 0x80, 36},
            // Struck twice, the last one counts.
            {kBeat - 1200, 0x90, 38},
            {kBeat - 1100, 0x80, 38},
            {kBeat - 240, 0x90, 38},
            {kBeat - 100, 0x80, 38},
            // And one in the song.
            {kBeat + 24000, 0x90, 67},
            {kBeat + 48000, 0x80, 67},
        };
        std::stable_sort(f.played.begin(), f.played.end(),
                         [](const Played& a, const Played& b) { return a.frame < b.frame; });
        f.start(options, kKeys);
        f.run("transport.metronome", R"({"count_in_bars": 1})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kBeat + 60000);
        f.run("transport.stop");
        // A tick is 25 frames.
        CHECK(f.notes() == Notes{{36, 0, 10}, {38, 0, 6}, {64, 0, 960}, {67, 960, 960}});
        CHECK(f.itemStart() == 0);
    }
}

TEST_CASE("a pedal that is down as the recording begins is down in the take") {
    Rig f;
    constexpr std::int64_t kStart = 24000, kBeat = kStart + kBar;
    f.played = {
        {2400, 0xb0, 64, 127},  // the sustain, long before
        {2400, 0xb0, 7, 90},    // a volume then too, which is the instrument's own by now
        {2400, 0xb0, 67, 127},  // and the soft pedal, which comes up in time
        {4800, 0xb0, 67, 0},
        {kStart + 4800, 0xb0, 74, 30},  // a cutoff turned in the
                                        // count
        {kStart + 4800, 0xb0, 1, 40},   // the wheel up and back down
        {kStart + 9600, 0xb0, 1, 0},
        {kBeat + 24000, 0x90, 60},
        {kBeat + 36000, 0x80, 60},
        {kBeat + 48000, 0xb0, 64, 0},
    };
    f.start({.anticipative = false, .workers = 0}, kKeys);
    f.run("transport.metronome", R"({"count_in_bars": 1})");
    f.to(kStart);
    f.run("transport.record");
    f.to(kBeat + 60000);
    f.run("transport.stop");
    CHECK(f.controls() == Controls{{64, 0, 127}, {74, 0, 30}, {64, 1920, 0}});
    CHECK(f.notes() == Notes{{60, 960, 480}});
}

TEST_CASE("a recording in which nothing is played makes no item of a pedal that is down") {
    Rig f;
    f.played = {{2400, 0xb0, 64, 127}, {2400, 0xb0, 1, 3}};
    f.start({.anticipative = false, .workers = 0}, kKeys);
    f.to(24000);
    f.run("transport.record");
    f.to(72000);
    f.run("transport.stop");
    CHECK(f.app->head().items.empty());
}

TEST_CASE("what was held on a keyboard that is gone is in no later take" *
          doctest::description("rt")) {
    // Its port is switched off, or its device or connection leaves, with a key and a pedal down
    // that come up while nobody hears it.
    for (const bool off : {true, false})
        for (const auto& options :
             {EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 0}}) {
            INFO("switched off " << off << ", anticipative " << options.anticipative);
            Rig f;
            constexpr std::int64_t kStart = 48000;
            f.played = {{2400, 0x90, 60},
                        {2400, 0xb0, 64, 127},
                        {2400, 0xe0, 0, 20},
                        {kStart + 24000, 0x90, 62},
                        {kStart + 36000, 0x80, 62}};
            if (off) {  // (one that is gone says no more)
                f.played.insert(f.played.begin() + 3, {24000, 0x80, 60});
                f.played.insert(f.played.begin() + 4, {24000, 0xb0, 64, 0});
            }
            f.start(options, kKeys);
            f.to(12000);
            if (off)
                f.run("midi.inputs.set", R"({"port": "Keyboard", "enabled": false})");
            else
                f.backend.midi().inputGone(0);
            f.to(36000);
            if (off) f.run("midi.inputs.set", R"({"port": "Keyboard", "enabled": true})");
            f.to(kStart);
            f.run("transport.record");
            f.to(kStart + 48000);
            f.run("transport.stop");
            CHECK(f.notes() == Notes{{62, 960, 480}});
            CHECK(f.controls() == Controls{});
        }
}

TEST_CASE("a take lets go of what is held on a keyboard where that is gone" *
          doctest::description("rt")) {
    for (const bool off : {true, false})
        for (const auto& options :
             {EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 0}}) {
            INFO("switched off " << off << ", anticipative " << options.anticipative);
            Rig f;
            constexpr std::int64_t kStart = 24000;
            f.played = {{kStart + 12000, 0xb0, 64, 127}, {kStart + 12000, 0x90, 60}};
            f.start(options, kKeys);
            f.to(kStart);
            f.run("transport.record");
            f.to(kStart + 24000);
            if (off)
                f.run("midi.inputs.set", R"({"port": "Keyboard", "enabled": false})");
            else
                f.backend.midi().inputGone(0);
            f.to(kStart + 48000);
            f.run("transport.stop");
            // At the first frame of a block, or behind the last message of one.
            const std::int64_t end = off ? 960 : 960 + (kBlock - 1 + 12) / 25;
            CHECK(f.notes() == Notes{{60, 480, end - 480}});
            CHECK(f.controls() == Controls{{64, 480, 127}, {64, end, 0}});
        }
}

TEST_CASE("each pass of a loop begins with the pedal that is down, and so does a punch") {
    constexpr std::int64_t kStart = 24000, kLoop = 48000;
    const bool punch = [] {
        bool in = false;
        SUBCASE("loop") {}
        SUBCASE("punch") { in = true; }
        return in;
    }();
    Rig f;
    f.played = {{kStart + 12000, 0xb0, 64, 127},    {kStart + 24000, 0x90, 60},
                {kStart + 36000, 0x80, 60},         {kStart + kLoop + 12000, 0x90, 62},
                {kStart + kLoop + 24000, 0x80, 62}, {kStart + kLoop + 36000, 0xb0, 64, 0}};
    f.start({.anticipative = false, .workers = 0}, kKeys);
    if (punch)
        f.run("transport.punch", R"({"start_beat": 2, "end_beat": 4})");
    else
        f.run("transport.loop", R"({"start_beat": 0, "end_beat": 2})");
    f.to(kStart);
    f.run("transport.record");
    f.to(kStart + 2 * kLoop);
    f.run("transport.stop");
    const std::size_t last = punch ? 0 : 1;
    if (!punch) CHECK(f.controls(0, 0) == Controls{{64, 480, 127}, {64, 1920, 0}});
    CHECK(f.controls(0, last) == Controls{{64, 0, 127}, {64, 1440, 0}});
    CHECK(f.notes(0, last) == Notes{{62, 480, 480}});
}

TEST_CASE("what is still held as a recording ends is let go of there") {
    constexpr std::int64_t kStart = 24000, kBeat = 24000;
    Rig f;
    f.played = {{kStart + kBeat / 2, 0xb0, 64, 127},
                {kStart + kBeat, 0x90, 60},
                {kStart + 3 * kBeat, 0x80, 60}};
    SUBCASE("at a punch") {
        f.start({.anticipative = false, .workers = 0}, kKeys);
        f.run("transport.punch", R"({"start_beat": 0, "end_beat": 2})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kStart + 4 * kBeat);
        f.run("transport.stop");
        CHECK(f.controls() == Controls{{64, 480, 127}, {64, 1920, 0}});
        CHECK(f.notes() == Notes{{60, 960, 960}});
    }
    SUBCASE("in a loop that is added to, at its end") {
        f.start({.anticipative = false, .workers = 0},
                R"("record_midi": "*", "record_mode": "midi_overdub")");
        f.run("item.add",
              R"({"track": "tr_1", "position": 0, "length": 4, "notation": "1: C3:w"})");
        f.run("item.set", R"({"item": "it_1", "loop": true})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kStart + 4 * kBeat);
        f.run("transport.stop");
        CHECK(f.sequence(0, 1).length == 3840);
        CHECK(f.controls(0, 1) == Controls{{64, 480, 127}, {64, 3840, 0}});
    }
}

TEST_CASE("a parameter that a keyboard sets in one packet is recorded with its number first") {
    constexpr std::int64_t kStart = 24000;
    Rig f;
    f.played = {{kStart + 24000, 0xb0, 101, 0},  // the bend range: an octave
                {kStart + 24000, 0xb0, 100, 0},
                {kStart + 24000, 0xb0, 6, 12},
                {kStart + 24000, 0x90, 60},
                {kStart + 36000, 0x80, 60}};
    f.start({.anticipative = false, .workers = 0}, kKeys);
    f.to(kStart);
    f.run("transport.record");
    f.to(kStart + 48000);
    f.run("transport.stop");
    CHECK(f.controls() == Controls{{100, 960, 0}, {101, 960, 0}, {6, 961, 12}});
}

TEST_CASE("the old take's pedal doesn't hold what is recorded into it, and comes back after it") {
    constexpr std::int64_t kStart = 24000, kBeat = 24000;
    Rig f;
    f.played = {{kStart + kBeat, 0x90, 60}, {kStart + 5 * kBeat / 2, 0x80, 60}};
    f.start({.anticipative = false, .workers = 0}, kKeys);
    f.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
    f.run("item.add", R"({"track": "tr_1", "position": 0, "length": 8,
        "notation": "voice a; 1: C4:w | r:w\nlane cc sustain ch 1\n1.1 127; 2.2 0"})");
    f.run("transport.punch", R"({"start_beat": 1, "end_beat": 3})");
    f.to(kStart);
    f.run("transport.record");
    f.to(kStart + 4 * kBeat);
    f.run("transport.stop");
    // The instrument sounds its controllers on the right.
    const auto audio = chase_fixture::rendered(f.app->head(), 0, 4).audio.channels[1];
    const auto down = [&](double beat) {
        return audio[static_cast<std::size_t>(beat * double(kBeat))] != 0;
    };
    CHECK(down(.5));
    CHECK_FALSE(down(1.5));
    CHECK_FALSE(down(2.9));
    CHECK(down(3.5));
    CHECK(down(4.5));
    CHECK_FALSE(down(5.5));
}

TEST_CASE("a pass that begins with an item is its take, however late the device is" *
          doctest::description("rt")) {
    constexpr std::int64_t kStart = 24000, kLate = 960;
    for (const bool midi : {true, false}) {
        INFO("midi " << midi);
        Rig f;
        f.backend.latency = kLate;
        // Answers to what is heard at the song's position arrive that much later.
        f.played = {{kStart + kLate - 240, 0x90, 60},
                    {kStart + kLate + 12000, 0x80, 60},
                    {kStart + kLate + 24000, 0x90, 62},
                    {kStart + kLate + 36000, 0x80, 62}};
        f.start({.anticipative = false, .workers = 0}, midi ? kKeys : kMic);
        // One item of two seconds from the second bar on.
        if (midi) {
            f.run("item.add",
                  R"({"track": "tr_1", "position": 4, "length": 4, "notation": "1: C3:w"})");
        } else {
            audio::AudioData data;
            data.sampleRate = 48000;
            data.channels.assign(1, std::vector<float>(kBar));
            const auto file = f.app->mediaDir() / "base.wav";
            std::filesystem::create_directories(file.parent_path());
            REQUIRE(audio::writeWav(file, data));
            auto add = j(R"({"track": "tr_1", "position": 4})");
            add["audio_file"] = file.string();
            f.run("item.add", add);
        }
        f.run("transport.seek", R"({"beat": 4})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kStart + kBar + 2 * kLate);
        const auto stopped = f.run("transport.stop");
        INFO(json::writeCompact(stopped));
        REQUIRE(f.app->head().items.size() == 1);
        const auto& item = *f.app->head().items.begin()->value;
        REQUIRE(item.takes.size() == 2);
        CHECK(item.activeTake == item.takes[1]);  // it covers all of it
        CHECK(f.itemStart() == 2);
        if (midi)
            CHECK(f.notes(0, 1) == Notes{{60, 0, 480}, {62, 960, 480}});
        else
            CHECK(f.app->head().takes.find(item.takes[1])->startOffset ==
                  doctest::Approx(double(kLate) / 48000));
    }
}

TEST_CASE("a recording begins on the beat, not a round trip before it") {
    constexpr std::int64_t kStart = 24000, kLate = 960;
    for (const bool midi : {true, false}) {
        INFO("midi " << midi);
        Rig f;
        f.backend.latency = kLate;
        f.played = {{kStart + kLate + 12000, 0x90, 60}, {kStart + kLate + 24000, 0x80, 60}};
        f.start({.anticipative = false, .workers = 0}, midi ? kKeys : kMic);
        f.run("transport.seek", R"({"beat": 4})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kStart + 48000);
        f.run("transport.stop");
        REQUIRE(f.app->head().items.size() == 1);
        CHECK(f.itemStart() == 2);
        if (midi) CHECK(f.notes() == Notes{{60, 480, 480}});
        // Another branch gets the same from what the step says.
        const auto* step = f.app->versions().version(f.app->head().version);
        REQUIRE(step);
        const auto invocations = step->txn.invocations;
        const auto recorded = f.app->head();
        const auto& original = *recorded.takes.find(recorded.items.begin()->value->takes.front());
        const auto start = f.itemStart();
        f.run("history.undo");
        const auto replayed = requireValue(
            f.app->history().replay(f.registry, f.app->head(), invocations, recorded.version + 1));
        REQUIRE(replayed.session.items.size() == 1);
        const auto& item = *replayed.session.items.begin()->value;
        CHECK(model::itemSpan(replayed.session, item).startSec == start);
        const auto& take = *replayed.session.takes.find(item.takes[0]);
        CHECK(take.startOffset == original.startOffset);
        if (midi)
            CHECK(replayed.session.midi.find(*take.source)->sequence ==
                  recorded.midi.find(*original.source)->sequence);
    }
}

TEST_CASE("a crash keeps what was held as the recording began") {
    Rig f;
    constexpr std::int64_t kStart = 24000;
    f.played = {{2400, 0xb0, 64, 127}, {kStart - 960, 0x90, 60}, {kStart + 24000, 0x80, 60}};
    f.start({.anticipative = false, .workers = 0}, kKeys);
    f.to(kStart);
    f.run("transport.record");
    f.to(kStart + 36000);
    f.run("transport.stop");
    CHECK(f.notes() == Notes{{60, 0, 960}});
    CHECK(f.controls() == Controls{{64, 0, 127}, {64, 1440, 0}});
    // The journal alone, as it is before a save retires it.
    std::vector<std::filesystem::path> journals;
    for (const auto& e : std::filesystem::directory_iterator(f.app->mediaDir() / "rec"))
        if (engine::detail::isMidiJournal(e.path())) journals.push_back(e.path());
    REQUIRE(journals.size() == 1);
    const auto capture =
        requireValue(engine::detail::readMidiJournal(journals[0], journals[0].parent_path()));
    const RecordedTake take = engine::detail::placeMidi(capture);
    CHECK(take.begins == 0);
    REQUIRE(take.midi.size() == 3);
    CHECK(take.midi[0].timeline == 2400 - kStart);
    CHECK(take.midi[1].timeline == 0);
    CHECK(take.midi[2].timeline == 24000);
    // One of an older version doesn't say how it began, and is placed as it was then.
    auto old = capture;
    old.stood.reset();
    old.events.erase(old.events.begin(), old.events.begin() + 2);
    CHECK_FALSE(engine::detail::placeMidi(old).begins);
}

TEST_CASE("a track armed in a count-in that is stopped is in the next recording as it is heard" *
          doctest::description("rt")) {
    // Neither the device's input nor what a rack or another track plays reaches it by itself: the
    // plan that was loaded under the first recording knows only of the tracks of that one.
    constexpr std::int64_t kStart = 24000, kAgain = 48000, kBeat = kAgain + kBar;
    for (const auto& options : {EngineOptions{.anticipative = false, .workers = 0},
                                EngineOptions{.workers = 0}, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Rig f;
        f.start(options, kMic);
        for (const char* name : {"Effect", "Rack", "Notes", "Synth"})
            f.run("track.add", std::string(R"({"name": ")") + name + "\"}");
        f.run("fx.add",
              R"({"track": "tr_2", "chain": "input", "plugin": "com.suppleaudio.test.gain"})");
        f.run("fx.param.set", R"({"fx": "fx_1", "values": {"gain": -20}})");
        f.run("rack.add", R"({"track": "tr_3"})");
        const auto lfo = f.run("module.add", R"({"rack": "rk_1", "type": "lfo"})");
        f.run("cable.add",
              R"({"to": "mo_1.l", "from": ")" + lfo.find("module")->asString() + R"(.out"})");
        f.run("item.add", R"({"track": "tr_4", "notation": "1: C4:q r:*"})");
        f.run("route.add", R"({"from": "tr_4", "to": "tr_5", "midi": {}})");
        f.run("transport.metronome", R"({"count_in_bars": 1})");
        f.to(kStart);
        f.run("transport.record");
        f.to(kStart + 12000);
        f.run("track.set", R"({"track": "tr_2", "armed": true, "record_input": [1]})");
        f.run("track.set", R"({"track": "tr_3", "armed": true, "record_rack": "mo_1"})");
        f.run(
            "track.set",
            R"({"track": "tr_5", "armed": true, "monitor": "off", "record_mode": "midi_overdub"})");
        f.to(kStart + 24000);
        CHECK(f.run("transport.stop").find("recorded")->size() == 0);
        f.to(kAgain);
        f.run("transport.record");
        f.to(kBeat + 48000);
        const auto stopped = f.run("transport.stop");
        INFO(json::writeCompact(stopped));
        REQUIRE(stopped.find("recorded")->size() == 4);
        const auto& s = f.app->head();
        const auto take = [&](std::uint32_t track) -> const model::Take& {
            for (const auto& item : s.items)
                if (item.value->track == model::Id{model::Kind::Track, track} &&
                    !item.value->takes.empty())
                    return *s.takes.find(item.value->takes.back());
            FAIL("tr_" << track << " has no take");
            throw 0;
        };
        const auto audio = [&](std::uint32_t track) {
            const auto& t = take(track);
            const auto& media = *s.media.find(*t.source);
            return requireValue(audio::readAudio(f.app->mediaDir() / media.path)).channels.at(0);
        };
        const auto dry = audio(1), wet = audio(2), rack = audio(3);
        REQUIRE(std::min(dry.size(), wet.size()) > 40000);
        CHECK(dry[30000] > 0.1F);
        CHECK(wet[30000] == doctest::Approx(dry[30000] / 10).epsilon(0.001));
        CHECK(std::ranges::max(rack) > 0.1F);
        REQUIRE(take(5).source);
        CHECK(s.midi.find(*take(5).source)->sequence.notes.size() == 1);
    }
}
