// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A key's pressure belongs to a note (docs/specs/midi.md, "A key's pressure"): it reaches the note
// that begins with it, not one that begins when its own ends, and goes to the key that its note
// sounds. The fixture's state instrument sounds each note by its key, velocity and pressure.
#include <map>
#include <span>
#include <string>

#include "launcher/clip_player_support.h"
#include "playback/chase_fixture.h"
#include "supple/base/files.h"
#include "supple/model/follow.h"

namespace {

using namespace chase_fixture;
using Kind = midi::ControlKind;

// What the state instrument sounds for one note on the first channel.
float level(int key, int velocity, int pressure) {
    return static_cast<float>(std::ldexp((key + 1) * (velocity + 2 * pressure) + 1000, -26));
}

Song touchedSong() {
    Song song;
    // Three notes of one key without a gap, pressed as each begins but the last, and a longer note
    // pressed as the second of them begins.
    song.notes = {{960, 960, 0, 60, 100, 0},
                  {1920, 960, 0, 60, 90, 0},
                  {2880, 960, 0, 60, 80, 0},
                  {0, 3840, 0, 67, 10, 0}};
    song.controls = {{960, Kind::PolyPressure, 0, 60, 70},
                     {1500, Kind::PolyPressure, 0, 60, 30},
                     {1920, Kind::PolyPressure, 0, 60, 50},
                     {1920, Kind::PolyPressure, 0, 67, 5}};
    return song;
}

float touchedLevel(std::int64_t frame) {
    const auto beat = frame / 24000;
    const float above = level(67, 10, beat < 2 ? 0 : 5);
    if (beat < 1) return above;
    if (beat < 2) return above + level(60, 100, frame < 37500 ? 70 : 30);
    if (beat < 3) return above + level(60, 90, 50);
    return beat < 4 ? above + level(60, 80, 0) : 0;
}

}  // namespace

TEST_CASE("a key's pressure at its note's start reaches the note") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting}) {
        CAPTURE(int(where));
        Song song = touchedSong();
        song.where = where;
        const auto session = songSession(song);
        const auto offline = rendered(session, 0, 2.5);
        const auto& left = offline.audio.channels[0];
        // A take's effects run ahead of their track, so what they delay is missing where the song
        // starts.
        const std::int64_t late = where == Where::LateTake ? 64 : 0;
        std::int64_t first = -1;
        for (std::int64_t t = late; first < 0 && t < 5 * 24000; ++t)
            if (left[std::size_t(t)] != touchedLevel(t)) first = t;
        CHECK(first == -1);
        for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
            CAPTURE(nameOf(options));
            Playing live(session, options, 64, 130000);
            live.engine.play();
            live.run(120000 + 4096);
            live.heard(live.engine.outputLatency(), offline, 5 * 24000 - 4096);
        }
        // At another playrate the frames differ, not what sounds there.
        song.rate = 1.25;
        const auto fast = rendered(songSession(song), 0, 2.5).audio.channels[0];
        std::vector<float> kinds;
        for (const float x : std::span(fast).subspan(std::size_t(late)))
            if (kinds.empty() || kinds.back() != x) kinds.push_back(x);
        std::vector<float> expected;
        for (std::int64_t t = 0; t < 5 * 24000; ++t)
            if (expected.empty() || expected.back() != touchedLevel(t))
                expected.push_back(touchedLevel(t));
        CHECK(kinds == expected);
    }
}

TEST_CASE("a played key's pressure stays with its note within a frame") {
    model::EditTxn t(songSession({.length = 0.5}), 2);
    Id track;
    for (const auto& e : t.preview().tracks)
        if (e.id != model::kMaster) track = e.id;
    model::Route in;
    in.from.midiDevice = "key";
    in.to.track = track;
    in.midi = model::MidiRouting{};
    const Id route = t.create(in);
    t.modify<model::Track>(track, [&](model::Track& x) {
        x.record.input = route;
        x.record.armed = true;
        x.record.monitor = model::Monitor::On;
    });
    const auto session = requireValue(t.commit());
    // Struck and pressed at once; pressed, let go and struck again at once.
    const std::vector<std::array<int, 4>> keys{{1000, 0x90, 60, 100}, {1000, 0xa0, 60, 70},
                                               {5000, 0xa0, 60, 99},  {5000, 0x80, 60, 0},
                                               {5000, 0x90, 60, 90},  {9000, 0x80, 60, 0}};
    for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
        CAPTURE(nameOf(options));
        InstancePool pool = makePool();
        MediaCache media;
        DummyBackend backend(keyboard(keys, 12000));
        Engine engine(pool, media, withoutDeviceFades(options));
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 64, .midiInputs = true}));
        REQUIRE(engine.load(session));
        REQUIRE(engine.awaitPlan());
        runCycles(engine, backend, options, 12000 / 64, 64);
        std::vector<float> heard;
        for (const float x : backend.capture().channels[0])
            if (heard.empty() || heard.back() != x) heard.push_back(x);
        CHECK(heard == std::vector<float>{0, level(60, 100, 70), level(60, 90, 0), 0});
    }
}

namespace {

// A melody in C major on a song that goes from C minor to E minor, every note pressed as it begins
// and within it. `written` false: the notes and pressures as they sound there, not following.
model::Session followingSession(Where where, bool written, double rate) {
    struct Struck {
        std::int64_t at;
        int key, sounds;
    };
    std::vector<Struck> melody;
    for (const auto& [at, key] : {std::pair{0, 64}, {960, 69}, {1920, 71}, {4800, 64}, {5760, 69}})
        melody.push_back({at, key, key});
    const auto build = [&](bool sounding) {
        Song song{.where = where};
        for (const Struck& n : melody) {
            const int key = sounding ? n.sounds : n.key;
            song.notes.push_back({n.at, 900, 0, static_cast<std::uint8_t>(key), 100, 0});
            for (const int later : {0, 300})
                song.controls.push_back({n.at + later, Kind::PolyPressure, 0,
                                         static_cast<std::uint8_t>(key), 40 + later / 10});
        }
        song.rate = rate;
        model::EditTxn t(songSession(song), 2);
        const auto point = [](double beat, const char* tonic, const char* scale) {
            return model::ContextPoint{beat, model::ContextType::Key, tonic, scale, {}};
        };
        t.create(point(0, "C", "minor"));
        t.create(point(5, "E", "minor"));
        if (!sounding)
            for (const auto& e : t.preview().takes)
                t.modify<model::Take>(e.id, [&](model::Take& take) {
                    take.context = {point(0, "C", "major")};
                    take.follow = model::ClipFollow::Key;
                });
        return requireValue(t.commit());
    };
    const auto following = build(false);
    if (written) return following;
    const Id item = following.items.begin()->id;
    int moved = 0;
    for (const auto& h : model::soundingNotes(following, item, -1e18, 1e18)) {
        melody[h.note].sounds = h.sounds.pitch;
        moved += h.sounds.pitch != melody[h.note].key;
    }
    REQUIRE(moved > 2);
    return build(true);
}

}  // namespace

TEST_CASE("a following note's pressure goes to the key it sounds") {
    for (const Where where : {Where::Track, Where::Take, Where::Sent})
        for (const double rate : {1.0, 1.25}) {
            CAPTURE(int(where));
            CAPTURE(rate);
            const auto follows = rendered(followingSession(where, true, rate), 0, 4);
            const auto plain = rendered(followingSession(where, false, rate), 0, 4);
            CHECK(follows.audio.channels == plain.audio.channels);
        }
}

TEST_CASE("a held following note keeps its pressure where the harmony is edited under it") {
    // It keeps its key, too. The note after it, of the same key, has its new one.
    const auto song = [](const char* tonic, Where where, double rate) {
        const auto point = [](const char* key, const char* scale) {
            return model::ContextPoint{0, model::ContextType::Key, key, scale, {}};
        };
        Song made{.rate = rate, .where = where};
        made.notes = {
            {0, 6000, 0, 64, 100, 0}, {960, 5040, 0, 71, 90, 0}, {6000, 5000, 0, 64, 80, 0}};
        for (int at = 0; at < 11000; at += 120)
            for (const std::uint8_t key : {std::uint8_t(64), std::uint8_t(71)})
                made.controls.push_back({at, Kind::PolyPressure, 0, key, at / 100 + key % 3});
        model::EditTxn t(songSession(made), 2);
        t.create(point(tonic, "minor"));
        for (const auto& e : t.preview().takes)
            t.modify<model::Take>(e.id, [&](model::Take& take) {
                take.context = {point("C", "major")};
                take.follow = model::ClipFollow::Key;
            });
        return requireValue(t.commit());
    };
    // With `clip`, the item is a clip that is launched as the song starts.
    const auto launched = [](const model::Session& session) {
        model::EditTxn t(session, session.version + 1);
        const auto& item = *session.items.begin();
        model::Clip clip;
        clip.track = item.value->track;
        clip.scene = t.create(model::Scene{"A", "", 0});
        clip.length = item.value->length;
        clip.takes = item.value->takes;
        clip.activeTake = item.value->activeTake;
        const model::Take& take = *session.takes.find(*clip.activeTake);
        clip.context = take.context;
        clip.follow = take.follow;
        t.modify<model::Take>(*clip.activeTake, [](model::Take& x) {
            x.context.clear();
            x.follow = model::ClipFollow::None;
        });
        t.remove<model::Item>(item.id);
        const Id made = t.create(clip);
        return std::pair{requireValue(t.commit()),
                         LaunchRequest{.track = clip.track, .clip = made}};
    };
    for (const bool clip : {false, true})
        for (const Where where : {Where::Track, Where::Take, Where::Sent})
            for (const double rate : {1.0, 1.25}) {
                CAPTURE(clip);
                CAPTURE(int(where));
                CAPTURE(rate);
                auto was = song("C", where, rate), is = song("E", where, rate);
                std::optional<LaunchRequest> launch;
                if (clip) {
                    std::tie(was, launch) = launched(was);
                    is = launched(is).first;
                }
                const auto offline = [&](const model::Session& session) {
                    auto pool = makePool();
                    OfflineSettings settings{.startSeconds = 0, .endSeconds = 5};
                    if (launch) {
                        LaunchLogEntry entry;
                        entry.track = launch->track;
                        entry.action = LaunchLogEntry::Action::Clip;
                        entry.clip = launch->clip;
                        settings.launches = {entry};
                    }
                    return requireValue(renderOffline(session, pool, settings));
                };
                const auto before = offline(was), after = offline(is);
                for (const auto& options :
                     {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
                    INFO(std::string(nameOf(options)));
                    Playing live(was, options, 64, 5 * 48000);
                    if (launch)
                        REQUIRE(live.engine.launch(std::span(&*launch, 1),
                                                   model::LaunchQuantize::None));
                    live.engine.play();
                    live.run(48000);
                    REQUIRE(live.engine.load(is));
                    if (rate == 1.0) REQUIRE(live.engine.awaitPlan());
                    live.run(4 * 48000 - 4800);
                    const auto from = live.engine.outputLatency();
                    const auto turn = std::int64_t(150000 / rate);
                    live.heard(from + 72000, before, turn - 72000 - 100, 72000, 1);
                    live.heard(from + turn + 100, after, 60000, turn + 100, 1);
                    CHECK(before.audio.channels[0][100000] != after.audio.channels[0][100000]);
                }
            }
}

TEST_CASE("a launched following clip's pressures go where its notes do") {
    using namespace clip_player_test;
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
    p.runArgs("context.write", json::Value::object({{"text",
                                                     "1: key C minor ~:w\n2: ~:w\n"
                                                     "3: key E minor ~:w\n4: ~:w"}}));
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: E3:q A3:q B3:h", "context": "1: key C major ~:w",
        "follow": "key"})");
    json::Value ops = json::Value::array();
    for (const auto& [key, beat] : {std::pair{52, 0.0}, {57, 1.0}, {59, 2.0}, {59, 3.0}}) {
        json::Value points = json::Value::array();
        points.push_back(json::Value::object({{"beat", beat}, {"value", 40 + int(beat)}}));
        ops.push_back(
            json::Value::object({{"op", "poly_pressure.set"}, {"pitch", key}, {"points", points}}));
    }
    p.runArgs("midi.edit", json::Value::object({{"item", "cl_1"}, {"ops", ops}}));
    const auto launched =
        p.render(7.0, {launch(4 * kBeat, "cl_1"), back(12 * kBeat, LaunchLogEntry::Action::Stop)});
    // Each note as the song's key has it, with its pressure from its start: E flat, A flat and B
    // flat in C minor, then G, C and D in E minor.
    const auto sounds = [&](double beat) { return launched[std::size_t(beat * double(kBeat))]; };
    const int written[] = {52, 57, 59}, first[] = {51, 56, 58}, later[] = {55, 60, 62};
    std::map<int, int> velocities;
    for (const auto& n : p.app->head().midi.begin()->value->sequence.notes)
        velocities[n.pitch] = n.velocity;
    for (int k = 0; k < 3; ++k) {
        const int velocity = velocities.at(written[k]);
        CHECK(sounds(4.5 + k) == level(first[k], velocity, 40 + k));
        CHECK(sounds(8.5 + k) == level(later[k], velocity, 40 + k));
    }
    CHECK(sounds(7.5) == level(58, velocities.at(59), 43));
    CHECK(sounds(11.5) == level(62, velocities.at(59), 43));
}

namespace {

using clip_player_test::Project;

// An item on the song of the clip above, at beat 4 from the second quarter of its clip. With
// `loop` it goes on into the next key, where the same notes sound elsewhere.
void addFollowingItem(Project& p, bool loop) {
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
    p.runArgs("context.write", json::Value::object({{"text",
                                                     "1: key C minor ~:w\n2: ~:w\n"
                                                     "3: key E minor ~:w\n4: ~:w"}}));
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: E3:q E3:q A3:q B3:q", "context": "1: key C major ~:w"})");
    p.run("midi.edit", R"({"item": "cl_1", "ops": [
        {"op": "poly_pressure.set", "pitch": 52, "points": [
            {"beat": 0, "value": 10}, {"beat": 1, "value": 20}, {"beat": 1.5, "value": 30}]},
        {"op": "poly_pressure.set", "pitch": 57, "points": [{"beat": 2, "value": 40}]},
        {"op": "poly_pressure.set", "pitch": 59, "points": [{"beat": 3.25, "value": 50}]},
        {"op": "poly_pressure.set", "pitch": 60, "points": [{"beat": 2.5, "value": 99}]}]})");
    p.run("item.add", R"({"track": "tr_1", "clip": "cl_1", "position": 4, "follow": "key"})");
    if (loop) p.run("item.set", R"({"item": "it_1", "length": 10, "loop": true})");
}

std::vector<midi::Control> pressures(const midi::Sequence& seq) {
    std::vector<midi::Control> out;
    for (const auto& c : seq.controls)
        if (c.kind == Kind::PolyPressure) out.push_back(c);
    return out;
}

}  // namespace

TEST_CASE("a following take writes its pressures out as they sound") {
    for (const bool loop : {false, true}) {
        CAPTURE(loop);
        Project p;
        addFollowingItem(p, loop);
        const auto before = p.render(9, {});
        // In C minor E flat, A flat and B flat. The C that nothing strikes is left out.
        const auto file = p.root / "bass.mid";
        p.runArgs("item.export", json::Value::object({{"item", "it_1"}, {"path", file.string()}}));
        const auto exported = requireValue(midi::readSmf(requireValue(readFile(file))));
        auto touches = pressures(exported);
        REQUIRE(touches.size() >= 5);
        touches.resize(5);
        const auto at = [&](double beat, int key, int value) {
            return midi::Control{std::llround(beat * exported.ppq), Kind::PolyPressure, 0,
                                 static_cast<std::uint8_t>(key), value};
        };
        CHECK(touches == std::vector{at(0, 51, 10), at(1, 51, 20), at(1.5, 51, 30), at(2, 56, 40),
                                     at(3.25, 58, 50)});
        auto sounding = p.run("midi.get", R"({"item": "it_1", "sounding": true})");
        CHECK(sounding["text"].asString().find("poly Eb3") != std::string::npos);
        CHECK(sounding["text"].asString().find("poly E3") == std::string::npos);
        p.run("take.bake", R"({"take": "tk_2"})");
        CHECK(p.app->head().items.begin()->value->loop == false);
        CHECK(p.render(9, {}) == before);
    }
}

TEST_CASE("midi.edit takes a key's pressure along with its note") {
    Project p;
    p.run("item.add", R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:q C4:q E4:h"})");
    p.run("midi.edit", R"({"item": "it_1", "ops": [
        {"op": "poly_pressure.set", "pitch": 60, "points": [
            {"beat": 0, "value": 1}, {"beat": 0.5, "value": 2}, {"beat": 1, "value": 3},
            {"beat": 1.25, "value": 4}]},
        {"op": "poly_pressure.set", "pitch": 64, "points": [
            {"beat": 2, "value": 5}, {"beat": 3, "value": 6}]}]})");
    const auto touches = [&] {
        std::map<std::pair<double, int>, int> out;  // by beat and key
        const auto& seq = p.app->head().midi.begin()->value->sequence;
        for (const auto& c : pressures(seq))
            CHECK(out.emplace(std::pair{double(c.tick) / seq.ppq, int(c.number)}, c.value).second);
        return out;
    };
    using Touches = std::map<std::pair<double, int>, int>;
    const auto edit = [&](const std::string& ops) {
        p.run("midi.edit", R"({"item": "it_1", "ops": [)" + ops + "]}");
    };
    // The first goes up and later, over the third, whose touch at that place gives way.
    edit(R"({"op": "move", "notes": [0], "beats": 2, "semitones": 4})");
    CHECK(touches() ==
          Touches{{{1, 60}, 3}, {{1.25, 60}, 4}, {{2, 64}, 1}, {{2.5, 64}, 2}, {{3, 64}, 6}});
    p.run("history.undo", "{}");
    // What a later operation draws or clears lies where the note is by then.
    edit(R"({"op": "move", "notes": [1], "semitones": 2},
            {"op": "poly_pressure.clear", "pitch": 62, "from": 1.25, "to": 2},
            {"op": "poly_pressure.set", "pitch": 62, "points": [{"beat": 1.5, "value": 7}]},
            {"op": "move", "notes": [1], "beats": 0.25})");
    CHECK(touches() == Touches{{{0, 60}, 1},
                               {{0.5, 60}, 2},
                               {{1.25, 62}, 3},
                               {{1.75, 62}, 7},
                               {{2, 64}, 5},
                               {{3, 64}, 6}});
    p.run("history.undo", "{}");
    edit(R"({"op": "transpose_degrees", "notes": [0, 2], "degrees": 1, "key": "C major"},
            {"op": "resize", "notes": [2], "start_delta": -0.5},
            {"op": "quantize", "notes": [1], "grid": 4})");
    CHECK(touches() == Touches{{{0, 60}, 3},
                               {{0.25, 60}, 4},
                               {{0, 62}, 1},
                               {{0.5, 62}, 2},
                               {{2, 65}, 5},
                               {{3, 65}, 6}});
}
