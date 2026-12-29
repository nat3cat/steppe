// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The part of its content that a MIDI clip plays: a launch sounds as the item the clip makes and as
// the items a performance of it is committed as, whatever notes the window and its passes cut. The
// state instrument sounds the notes and controllers it holds, so equal samples are equal MIDI.
#include <supple/test/result.h>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

using Kind = midi::ControlKind;
constexpr const char* kState = R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})";

struct Window {
    const char* name;
    double length = 4;  // of the clip, in beats
    model::ClipLoop loop{};
    double offset = 0, playrate = 1;  // the take's
};

// Four beats of notes: into, across and past every edge used below, and past the content's end.
midi::Sequence content() {
    midi::Sequence seq;
    seq.ppq = 960;
    seq.length = 3840;
    seq.notes = {{0, 1440, 0, 50, 100, 0},
                 {960, 1440, 0, 62, 90, 0},
                 {2880, 1920, 1, 74, 80, 0},
                 {3360, 240, 0, 55, 70, 0},
                 {4000, 500, 0, 81, 60, 0}};
    seq.controls = {{300, Kind::ProgramChange, 0, 0, 7},
                    {480, Kind::CC, 0, 1, 33},
                    {700, Kind::CC, 0, 64, 127},
                    {1500, Kind::PitchBend, 1, 0, 999},
                    {2000, Kind::PolyPressure, 0, 62, 44},
                    {2900, Kind::CC, 0, 64, 0},
                    {3000, Kind::CC, 0, 1, 90},
                    {3900, Kind::CC, 0, 7, 50}};
    seq.canonicalize();
    return seq;
}

void addClip(Project& p, const Window& w, midi::Sequence notes = content()) {
    p.run("fx.add", kState);
    auto txn = requireValue(p.app->beginTransaction(kOrigin, "Clip"));
    model::EditTxn& t = p.app->txn();
    model::Take take;
    take.source = t.create(model::MidiSource{std::move(notes), false});
    take.startOffset = w.offset;
    take.playrate = w.playrate;
    model::Clip clip;
    clip.track = id("tr_1");
    clip.scene = id("sc_1");
    clip.length = w.length;
    clip.loop = w.loop;
    clip.takes = {t.create(take)};
    clip.activeTake = clip.takes.front();
    REQUIRE(t.create(clip) == id("cl_1"));
    REQUIRE(p.app->commitTransaction(txn));
}

using Sound = std::vector<std::vector<float>>;
Sound sounds(Project& p, double beats, std::vector<LaunchLogEntry> log = {}) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.endSeconds = beats / 2;
    settings.projectDir = p.app->projectDir();
    settings.track = id("tr_1");
    settings.tap = model::Tap::PreFader;
    settings.launches = std::move(log);
    return requireValue(renderOffline(p.app->head(), pool, settings)).audio.channels;
}

// The first beat of [from, to) where they differ, or `to`. `sides` 1: in their notes.
double apart(const Sound& a, const Sound& b, double from, double to, std::size_t sides = 2) {
    const auto first = std::llround(from * kBeat), last = std::llround(to * kBeat);
    for (std::int64_t t = first; t < last; ++t)
        for (std::size_t side = 0; side < sides; ++side)
            if (a[side].at(std::size_t(t)) != b[side].at(std::size_t(t))) return double(t) / kBeat;
    return to;
}

std::vector<LaunchLogEntry> played(double from, double to) {
    return {launch(std::llround(from * kBeat), "cl_1"),
            back(std::llround(to * kBeat), LaunchLogEntry::Action::Stop)};
}

// Commits cl_1 anchored on beat 4, heard over [from, to).
json::Value commit(Project& p, double from, double to) {
    json::Value perf = j(R"({"sample_rate": 48000, "launches": [
        {"frame": 0, "track": "tr_1", "action": "clip", "clip": "cl_1",
         "anchor": 96000, "anchor_beat": 4}]})");
    perf["start"] = std::llround(from * kBeat);
    perf["frames"] = std::llround((to - from) * kBeat);
    return p.runArgs("launch.commit", json::Value::object({{"performance", perf}}));
}

const Window kWholeWindows[] = {
    {"from inside two notes", 3, {}, 1.25},
    {"from inside two notes, twice as fast", 1.5, {}, 1.25, 2},
    {"past the content's end", 5, {}},
    {"its content over and over", 4, {}},
    {"its content over and over, looped", 4, {true, 0, 4}},
    {"looped within the period", 10, {true, 0, 4}},
    {"looped within the period, from inside two notes", 6.5, {true, 0, 4}, 1.25},
    {"looped within the period, from its last note", 6.5, {true, 0, 2}, 3.25, 2},
    {"looped within the period, from a beat before it begins", 6.5, {true, 0, 4}, -1},
    {"looped within the period, from beats before it begins", 10, {true, 0, 4}, -6.25},
};

}  // namespace

TEST_CASE("a clip sounds as the item it makes, whatever its window cuts") {
    for (const Window& w : kWholeWindows) {
        CAPTURE(w.name);
        Project p;
        addClip(p, w);
        const Sound clip = sounds(p, 40, played(4, 4 + 3 * w.length));
        p.run("item.add", R"({"track": "tr_1", "bar": 2, "clip": "cl_1"})");
        CHECK(apart(clip, sounds(p, 40), 0, 4 + w.length) == 4 + w.length);
    }
}

TEST_CASE("a clip's performance commits as it sounded, whatever its window cuts") {
    for (const Window& w : kWholeWindows) {
        CAPTURE(w.name);
        // Heard from its launch, and from inside its first pass on.
        for (const double from : {4.0, 4.0 + 0.4 * w.length}) {
            CAPTURE(from);
            const double to = 4 + 3 * w.length - 0.25;
            Project p;
            addClip(p, w);
            const Sound clip = sounds(p, 40, played(4, to));
            commit(p, from, to);
            const Sound laid = sounds(p, 40);
            CHECK(apart(clip, laid, from, to, 1) == to);
            // Controllers to the tick: the last one puts back what the clip leaves on.
            constexpr double kTick = 1.0 / 960;
            CHECK(apart(clip, laid, from + kTick, to - kTick) == to - kTick);
        }
    }
}

TEST_CASE("each pass of a clip lets go of what its content lets go of at its end") {
    // As a take is that was recorded with the pedal still down.
    midi::Sequence seq = content();
    seq.controls = {{1920, Kind::CC, 0, 64, 127}, {3840, Kind::CC, 0, 64, 0}};
    for (const Window& w : {Window{"over and over", 4, {}}, Window{"looped", 4, {true, 0, 4}},
                            Window{"looped within the period", 8, {true, 0, 4}},
                            Window{"looped, and a part", 6, {true, 0, 4}}}) {
        CAPTURE(w.name);
        Project p;
        addClip(p, w, seq);
        const Sound clip = sounds(p, 40, played(4, 28));
        const auto down = [&](double beat) {
            return clip[1].at(static_cast<std::size_t>(beat * kBeat)) != 0;
        };
        for (const double pass : {4.0, 4 + w.length}) {
            CHECK_FALSE(down(pass + 1));
            CHECK(down(pass + 3));
            CHECK_FALSE(down(pass + 4.5));
        }
        CHECK_FALSE(down(29));
        // What a performance is laid as.
        commit(p, 4, 28);
        const Sound laid = sounds(p, 40);
        CHECK(apart(clip, laid, 4, 28) == 28);
        CHECK(laid[1].at(static_cast<std::size_t>(29 * kBeat)) == 0);
    }
}

TEST_CASE("each pass of a clip's loop strikes the notes its window begins inside") {
    // Beats 1.25 to 2.75 of the content over a period of four: no item plays such a loop, so the
    // passes are written out here.
    Project p;
    addClip(p, {"", 4, {true, 1.25, 1.5}});
    const Sound clip = sounds(p, 14, played(4, 12));
    Project written;
    midi::Sequence seq = content();
    seq.length = 7680;
    seq.notes.clear();
    // From before the window, in every pass.
    seq.controls = {
        {0, Kind::ProgramChange, 0, 0, 7}, {0, Kind::CC, 0, 1, 33}, {0, Kind::CC, 0, 64, 127}};
    const auto pass = [&](std::int64_t at, std::int64_t length) {
        seq.notes.push_back({at, std::min<std::int64_t>(240, length), 0, 50, 100, 0});
        seq.notes.push_back({at, std::min<std::int64_t>(1200, length), 0, 62, 90, 0});
        seq.controls.push_back({at + 300, Kind::PitchBend, 1, 0, 999});
        seq.controls.push_back({at + 800, Kind::PolyPressure, 0, 62, 44});
    };
    for (const std::int64_t period : {0, 3840}) {
        pass(period, 1440);
        pass(period + 1440, 1440);
        pass(period + 2880, 960);
    }
    seq.canonicalize();
    addClip(written, {"", 8}, seq);
    CHECK(apart(clip, sounds(written, 14, played(4, 12)), 0, 12) == 12);
}

TEST_CASE("a note longer than the clip's loop sounds through every pass") {
    midi::Sequence seq = content();
    seq.notes = {{0, 3840, 0, 60, 100, 0}};
    seq.controls.clear();
    Project p;
    addClip(p, {"", 3, {true, 1, 1}}, seq);
    const Sound clip = sounds(p, 14, played(4, 10));
    const float held = clip[0][std::size_t(4 * kBeat)];
    CHECK(held != 0);
    for (std::int64_t t = 4 * kBeat; t < 10 * kBeat; ++t) REQUIRE(clip[0][std::size_t(t)] == held);
    CHECK(clip[0][std::size_t(10 * kBeat)] == 0);
}

TEST_CASE("each pass of a clip's loop presses the notes that it strikes") {
    // A note that began before the loop's window is pressed in every pass where the content presses
    // it, also with another note of its key behind it.
    struct Case {
        const char* what;
        model::ClipLoop loop;
        std::vector<midi::Note> notes;
        std::vector<midi::Control> presses;
        // Of one pass, from its start.
        std::vector<midi::Note> passNotes;
        std::vector<midi::Control> passPresses;
    };
    const auto press = [](std::int64_t tick, int value) {
        return midi::Control{tick, Kind::PolyPressure, 0, 60, value};
    };
    const Case cases[] = {{"a long note",
                           {true, 2, 1},
                           {{0, 3840, 0, 60, 100, 0}},
                           {press(2400, 55), press(2640, 0)},
                           {{0, 960, 0, 60, 100, 0}},
                           {press(480, 55), press(720, 0)}},
                          {"pressed before the window",
                           {true, 1, 2},
                           {{0, 2400, 0, 60, 100, 0}, {2496, 384, 0, 60, 90, 0}},
                           {press(480, 55)},
                           {{0, 1440, 0, 60, 100, 0}, {1536, 384, 0, 60, 90, 0}},
                           {press(0, 55)}}};
    for (const Case& c : cases) {
        INFO(std::string(c.what));
        midi::Sequence seq = content();
        seq.notes = c.notes;
        seq.controls = c.presses;
        Project p;
        addClip(p, {"", 4, c.loop}, seq);
        const auto pass = std::llround(c.loop.length * 960);
        seq.notes.clear();
        seq.controls.clear();
        for (std::int64_t at = 0; at < 3840; at += pass) {
            for (midi::Note n : c.passNotes) {
                n.start += at;
                seq.notes.push_back(n);
            }
            for (midi::Control x : c.passPresses) {
                x.tick += at;
                seq.controls.push_back(x);
            }
        }
        seq.canonicalize();
        Project written;
        addClip(written, {"", 4}, seq);
        CHECK(apart(sounds(p, 14, played(4, 12)), sounds(written, 14, played(4, 12)), 0, 12) == 12);
    }
}

TEST_CASE("an audio clip that loops its content from inside it sounds as its item") {
    // One second from its middle on, around its end, at unity and under a playrate; as a plan reads
    // it from memory and from a disk.
    for (const double rate : {1.0, 1.25})
        for (const double length : {1.0, 2.5}) {
            CAPTURE(rate);
            CAPTURE(length);
            Project p;
            auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
            args["audio_file"] = p.ramp("second.wav", 48000).string();
            p.runArgs("clip.add", args);
            auto set = j(R"({"clip": "cl_1", "loop": {"on": true, "start": 0, "length": 1}})");
            set["length"] = length;
            p.runArgs("clip.set", set);
            auto txn = requireValue(p.app->beginTransaction(kOrigin, "Offset"));
            p.app->txn().modify<model::Take>(id(takeOf(p, "cl_1").c_str()),
                                             [](model::Take& x) { x.startOffset = .375; });
            REQUIRE(p.app->commitTransaction(txn));
            if (rate != 1)
                p.run("transport.playrate.set", R"({"rate": 1.25, "preserve_pitch": false})");
            const double pass = 2 * length, to = 4 + 3 * pass - 0.25;
            auto log = played(4, to);
            for (LaunchLogEntry& entry : log)  // (its running frames are the device's)
                entry.runningFrame = std::llround(double(entry.runningFrame) / rate);
            const Sound clip = sounds(p, 40, log);
            if (rate == 1) {
                // Before the content's end, and after it.
                CHECK(clip[0][96000 + 1000] == rampAt(18000 + 1000));
                CHECK(clip[0][96000 + 29999] == rampAt(47999));
                CHECK(clip[0][96000 + 30000] == rampAt(0));
            }
            // (Over a launch's fade.)
            const double from = 4 / rate + .02;
            p.run("item.add", R"({"track": "tr_1", "bar": 2, "clip": "cl_1"})");
            // The clip goes on into its next period, and so do its items.
            p.runArgs(
                "item.add",
                json::Value::object({{"track", "tr_1"}, {"position", 4 + pass}, {"clip", "cl_1"}}));
            const Sound item = sounds(p, 40);
            // (A playrate's converter reads both to within a rounding.)
            const auto begin = std::llround(from * kBeat),
                       end = std::llround((4 + pass) / rate * kBeat);
            float most = 0;
            for (std::int64_t f = begin; f < end; ++f)
                most = std::max(most,
                                std::abs(clip[0].at(std::size_t(f)) - item[0].at(std::size_t(f))));
            CHECK(most <= (rate == 1 ? 0 : 1e-7f));
            if (rate != 1) continue;
            p.run("history.undo", "{}");
            commit(p, 4, to);
            CHECK(apart(clip, sounds(p, 40), from, to) == to);
        }
}

TEST_CASE("an audio clip whose take has a speed of its own is committed as it was heard") {
    struct Heard {
        double playrate;
        bool keep;
        double seconds;  // of the period
        bool loop;
        bool warns = false;
    };
    // A second of audio: once a period, twice, and a time and a half.
    for (const Heard& h : std::vector<Heard>{{.8, false, 1.25, false},
                                             {.8, false, 2.5, true},
                                             {.8, false, 1.875, true},
                                             {1.7, false, 1.3, true},
                                             {.8, true, 1.25, false},
                                             {.8, true, 2.5, true},
                                             {1.6, true, .625, false},
                                             {.8, true, 1.875, true, true}}) {
        CAPTURE(h.playrate);
        CAPTURE(h.keep);
        CAPTURE(h.seconds);
        // One period and a part of it, and three and a part.
        for (const double periods : {.6, 1.3, 3.4}) {
            CAPTURE(periods);
            Project p;
            auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
            args["audio_file"] = p.ramp("second.wav", 48000).string();
            p.runArgs("clip.add", args);
            p.runArgs("take.set", json::Value::object({{"take", takeOf(p, "cl_1")},
                                                       {"playrate", h.playrate},
                                                       {"preserve_pitch", h.keep}}));
            auto set = json::Value::object({{"clip", "cl_1"}, {"length", h.seconds}});
            if (h.loop) set["loop"] = j(R"({"on": true, "start": 0})");
            if (h.loop) set["loop"]["length"] = 1 / h.playrate;
            p.runArgs("clip.set", set);
            const double to = 4 + periods * h.seconds * 2;
            const Sound clip = sounds(p, 24, played(4, to));
            const auto done = commit(p, 4, to);
            const auto* const stretched = done.find("stretched");
            CHECK((stretched && stretched->asArray().size() == 1) == h.warns);
            if (!h.warns) CHECK(apart(clip, sounds(p, 24), 4.02, to) == to);
        }
    }
}
