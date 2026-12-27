// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A rack whose Notes module follows a track, played from the middle of the song
// (docs/specs/midi.md, "Starting in the middle"): its voices' gates and pitches on the outputs are
// those of the whole song from there.
#include "engine_fixture.h"
#include "engine_test_access.h"
#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;

// Left: how many voices are held, and with `triggers` each one's start. Right: their pitches, with
// the bend, and the mod wheel. (Keys an octave apart and a bend of half an octave, so that sums are
// exact in any order.) `delayed`: an effect with 64 frames of latency on another channel makes the
// rack wait for it. `sent`: the notes are another channel's, and reach Notes by a send.
model::Session rackSession(double rate, bool triggers, bool delayed, bool sent = false,
                           const std::string& mode = "rotate") {
    auto project = model::Project::linear();
    project.playrate = {rate, false};
    model::EditTxn t(model::Session::create(project), 1);
    const Id channel = engine_fixture::addChannel(t);
    if (delayed)
        engine_fixture::addFx(t, engine_fixture::addChannel(t),
                              engine_fixture::fxOf("com.suppleaudio.test.gain", true));
    const Id rack = t.create(model::Rack{channel, ""});
    const auto module = [&](std::string type, const std::string& params = "{}") {
        model::RackModule m;
        m.rack = rack;
        m.type = std::move(type);
        m.version = "1.0.0";
        m.params = json::parse(params).value();
        return t.create(m);
    };
    const auto cable = [&](Id from, const char* output, Id to, const char* input) {
        t.create(model::Cable{{from, output}, {to, input}, std::nullopt, ""});
    };
    const Id notes = module(std::string(model::kNotesModule),
                            R"({"bend_range": 12, "mode": ")" + mode + R"("})");
    const Id counted = module("com.suppleaudio.rack.vca"),
             sung = module("com.suppleaudio.rack.vca");
    const Id out = module("com.suppleaudio.rack.out");
    cable(notes, "gate", counted, "in");
    cable(notes, "velocity", counted, "cv");
    cable(counted, "out", out, "l");
    if (triggers) cable(notes, "retrigger", out, "l");
    cable(notes, "pitch", sung, "in");
    cable(notes, "gate", sung, "cv");
    cable(sung, "out", out, "r");
    cable(notes, "modwheel", out, "r");
    model::Route listen;
    listen.from.module = out;
    listen.to.track = channel;
    const Id input = t.create(listen);
    t.modify<model::Track>(channel, [&](model::Track& tr) { tr.record.input = input; });
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = 12 * 960;
    source.sequence.notes = {{0, 10000, 0, 48, 127, 0},
                             {1920, 5760, 0, 72, 127, 0},
                             {2400, 2400, 0, 84, 127, 0},
                             {3840, 480, 0, 72, 127, 0},
                             {4320, 4800, 0, 96, 127, 0}};
    source.sequence.controls = {{100, midi::ControlKind::CC, 0, 1, 127},
                                {2600, midi::ControlKind::PitchBend, 0, 0, 4096}};
    model::Take take;
    take.source = t.create(source);
    model::Item item;
    item.track = channel;
    if (sent) {
        item.track = engine_fixture::addChannel(t);
        model::Route send;
        send.from.track = item.track;
        send.to.module = notes;
        send.midi = model::MidiRouting{};
        t.create(send);
    }
    item.length = 12.0;
    item.takes = {t.create(take)};
    item.activeTake = item.takes.front();
    t.create(item);
    return t.commit().value();
}

// The first of `frames` at which `got` from `at` isn't `want` from `from`, or `frames`.
std::int64_t firstDifference(const std::vector<float>& got, std::int64_t at,
                             const std::vector<float>& want, std::int64_t from,
                             std::int64_t frames) {
    REQUIRE(std::int64_t(got.size()) >= at + frames);
    REQUIRE(std::int64_t(want.size()) >= from + frames);
    for (std::int64_t i = 0; i < frames; ++i)
        if (got[std::size_t(at + i)] != want[std::size_t(from + i)]) return i;
    return frames;
}

}  // namespace

TEST_CASE("racks: a start in the middle of the song gives Notes the voices held there") {
    for (const double rate : {1.0, 1.25}) {
        const auto session = rackSession(rate, false, false);
        const auto whole = rendered(session, 0, 5);
        for (const double at : {0.5, 1.0, 1.3, 2.05, 2.5}) {
            CAPTURE(rate);
            CAPTURE(at);
            const auto part = rendered(session, at, 5);
            const auto from = std::llround(at * 48000 / rate);
            const auto frames = std::int64_t(part.audio.frames());
            for (std::size_t side = 0; side < 2; ++side) {
                CAPTURE(side);
                CHECK(part.audio.channels[side][0] != 0.f);
                CHECK(firstDifference(part.audio.channels[side], 0, whole.audio.channels[side],
                                      from, frames) == frames);
            }
        }
    }
}

TEST_CASE("racks: a send that is muted, heard again or removed leaves Notes with what it holds" *
          doctest::description("rt")) {
    const auto open = rackSession(1.0, false, false, true);
    Id send;
    for (const auto& route : open.routes)
        if (route.value->midi) send = route.id;
    REQUIRE(send != Id{});
    const auto edited = [&](auto&& change) {
        model::EditTxn t(open, open.version + 1);
        change(t);
        return t.commit().value();
    };
    const auto closed = edited([&](model::EditTxn& t) {
        t.modify<model::Route>(send, [](model::Route& r) { r.mute = true; });
    });
    const auto without = edited([&](model::EditTxn& t) { t.remove<model::Route>(send); });
    const auto want = rendered(open, 0, 4), silent = rendered(without, 0, 4);
    CHECK(rendered(closed, 0, 4).audio.channels == silent.audio.channels);
    for (const EngineOptions& options : kBothExecutors) {
        CAPTURE(options.anticipative);
        Playing live(open, options, 256, 6 * 48000);
        live.engine.play();
        live.run(48000);  // with the wheel up
        live.load(closed);
        live.run(60000);
        const std::int64_t began = live.began();
        live.heard(began + 48000 + 24000, silent, 24000, 48000 + 24000);
        live.load(open);  // with the bend that came meanwhile
        live.run(48000);
        live.heard(began + 108000 + 24000, want, 12000, 108000 + 24000);
        live.load(without);
        live.run(48000);
        live.heard(began + 156000 + 24000, silent, 12000, 156000 + 24000);
    }
}

TEST_CASE("racks: a send muted within a block leaves Notes the wheel of the track it follows") {
    // The mute comes at tick 1921, and at 1923 the track's own item moves the wheel or puts it
    // back: until then it is at rest, or where that item has had it.
    const auto open = rackSession(1.0, false, false, true);
    for (const bool puts : {false, true}) {
        CAPTURE(puts);
        model::EditTxn t(open, open.version + 1);
        for (const auto& route : open.routes)
            if (route.value->midi) {
                model::Envelope mute;
                mute.target = {route.id, "mute"};
                mute.points = {{0, 0, model::PointShape::Square},
                               {1921.0 / 960, 1, model::PointShape::Square}};
                t.create(mute);
            }
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = 12 * 960;
        if (puts) source.sequence.controls.push_back({200, midi::ControlKind::CC, 0, 1, 64});
        source.sequence.controls.push_back({1923, midi::ControlKind::CC, 0, 1, puts ? 0 : 64});
        model::Take take;
        take.source = t.create(source);
        model::Item own;
        own.track = (*open.racks.begin()).value->track;
        own.length = 12.0;
        own.takes = {t.create(take)};
        own.activeTake = own.takes.front();
        t.create(own);
        const auto session = t.commit().value();
        const auto small = rendered(session, 0, 2, 48).audio.channels[1];
        CHECK(small == rendered(session, 0, 2, 512).audio.channels[1]);
        // (The wheel's range is 8.)
        CHECK(small[48060] == doctest::Approx(puts ? 8.f * 64 / 127 : 0.f));
        CHECK(small[60000] == doctest::Approx(puts ? 0.f : 8.f * 64 / 127));
    }
}

TEST_CASE("racks: an edit leaves Notes the wheel where the song has it") {
    for (const double rate : {1.0, 1.25})
        for (const bool sent : {false, true}) {
            CAPTURE(rate);
            CAPTURE(sent);
            const auto up = rackSession(rate, false, false, sent);
            model::EditTxn t(up, up.version + 1);
            t.modify<model::MidiSource>(up.midi.begin()->id, [](model::MidiSource& source) {
                std::erase_if(source.sequence.controls, [](const midi::Control& c) {
                    return c.kind == midi::ControlKind::CC;
                });
            });
            const auto down = t.commit().value();
            becomes(up, down);
            becomes(down, up);
        }
}

TEST_CASE("racks: an edit of the notes leaves those held in Notes to their own ends") {
    using Notes = std::vector<midi::Note>;
    const auto edited = [](const model::Session& s, auto&& change) {
        model::EditTxn t(s, s.version + 1);
        t.modify<model::MidiSource>(
            s.midi.begin()->id, [&](model::MidiSource& source) { change(source.sequence.notes); });
        return t.commit().value();
    };
    for (const double rate : {1.0, 1.25})
        for (const bool sent : {false, true})
            for (const char* mode : {"rotate", "mono_last"}) {
                CAPTURE(rate);
                CAPTURE(sent);
                CAPTURE(std::string(mode));
                // One that is held at the edit ends in what is compared.
                const auto one =
                    edited(rackSession(rate, false, false, sent, mode), [](Notes& notes) {
                        notes.insert(notes.begin() + 1, midi::Note{960, 3000, 0, 60, 127, 0});
                    });
                // Another comes in ahead of those that are held, and goes again.
                const auto two = edited(one, [](Notes& notes) {
                    notes.insert(notes.begin(), midi::Note{0, 200, 0, 36, 127, 0});
                });
                becomes(one, two);
                becomes(two, one);
                // It is made shorter, to where it hasn't ended yet.
                const auto shorter = edited(one, [](Notes& notes) { notes[1].length = 2400; });
                becomes(one, shorter);
                becomes(shorter, one);
                // Or to where it has, or it is taken out.
                becomes(one, edited(one, [](Notes& notes) { notes[1].length = 480; }));
                becomes(one, edited(one, [](Notes& notes) { notes.erase(notes.begin() + 1); }));
            }
}

TEST_CASE("racks: an edit of the harmony leaves the notes held in Notes to their own ends") {
    // Their gates are compared: they keep their keys.
    const auto song = [](const char* tonic, double rate) {
        const auto point = [](const char* key, const char* scale) {
            return model::ContextPoint{0, model::ContextType::Key, key, scale, {}};
        };
        const auto made = rackSession(rate, false, false);
        model::EditTxn t(made, made.version + 1);
        t.create(point(tonic, "minor"));
        t.modify<model::Take>(made.takes.begin()->id, [&](model::Take& take) {
            take.context = {point("C", "major")};
            take.follow = model::ClipFollow::Key;
        });
        t.modify<model::MidiSource>(made.midi.begin()->id, [](model::MidiSource& source) {
            auto& notes = source.sequence.notes;
            notes.insert(notes.begin() + 1, midi::Note{960, 3000, 0, 60, 127, 0});
        });
        return t.commit().value();
    };
    for (const double rate : {1.0, 1.25}) {
        CAPTURE(rate);
        becomes(song("C", rate), song("E", rate), 1);
    }
}

TEST_CASE("racks: an edit of a launched clip leaves the notes held in Notes to their own ends") {
    for (const double rate : {1.0, 1.25}) {
        CAPTURE(rate);
        const auto item = rackSession(rate, false, false);
        model::EditTxn t(item, item.version + 1);
        model::Clip clip;
        clip.track = item.items.begin()->value->track;
        clip.scene = t.create(model::Scene{"A", "", 0});
        clip.length = item.items.begin()->value->length;
        clip.takes = item.items.begin()->value->takes;
        clip.activeTake = item.items.begin()->value->activeTake;
        t.remove<model::Item>(item.items.begin()->id);
        const LaunchRequest launch{.track = clip.track, .clip = t.create(clip)};
        t.modify<model::MidiSource>(item.midi.begin()->id, [](model::MidiSource& source) {
            auto& notes = source.sequence.notes;
            notes.insert(notes.begin() + 1, midi::Note{960, 3000, 0, 60, 127, 0});
        });
        const auto one = t.commit().value();
        model::EditTxn more(one, one.version + 1);
        more.modify<model::MidiSource>(one.midi.begin()->id, [](model::MidiSource& source) {
            auto& notes = source.sequence.notes;
            notes.insert(notes.begin(), midi::Note{0, 200, 0, 36, 127, 0});
        });
        const auto two = more.commit().value();
        becomes(one, two, 2, &launch);
        becomes(two, one, 2, &launch);
    }
}

TEST_CASE("racks: each pass of a loop gives Notes the voices held at its start" *
          doctest::description("rt")) {
    // 1.3 s to 2.2 s, a whole number of frames at both rates. At the second one the wrap falls
    // inside a block. Each voice starts once a pass.
    for (const double rate : {1.0, 1.25})
        for (const bool delayed : {false, true}) {
            const auto session = rackSession(rate, true, delayed);
            const auto first = rendered(session, 1.3, 2.2);
            // A start strikes the voices of a delayed rack as its stream begins, before anything is
            // heard. A pass strikes them where the loop begins, and that is heard.
            const auto later = rendered(rackSession(rate, true, false), 1.3, 2.2);
            const std::int64_t length = rate == 1.0 ? 43200 : 34560;
            for (const EngineOptions& options : kBothExecutors) {
                CAPTURE(rate);
                CAPTURE(delayed);
                CAPTURE(options.anticipative);
                CAPTURE(options.workers);
                auto pool = makePool();
                MediaCache media;
                DummyBackend backend(keyboard({}, 5 * length));
                Engine engine(pool, media, withoutDeviceFades(options));
                REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}).ok());
                REQUIRE(engine.load(session));
                REQUIRE(engine.awaitPlan());
                engine.setLoop(1.3, 2.2, true);
                engine.seek(1.3);
                engine.play();
                const std::int64_t cycles = 4 * length / 256;
                runCycles(engine, backend, options, cycles, 256);
                const std::int64_t late = engine.outputLatency();
                CHECK(late == (delayed ? 64 : 0));
                const std::int64_t began =
                    cycles * 256 - EngineTestAccess::playedStream(engine) + late;
                CHECK(engine.processErrors() == 0);
                engine.stop();
                for (std::int64_t k = 0; k < 3; ++k)
                    for (std::size_t side = 0; side < 2; ++side) {
                        CAPTURE(k);
                        CAPTURE(side);
                        const auto& pass = (k == 0 ? first : later).audio.channels[side];
                        CHECK(firstDifference(backend.capture().channels[side], began + k * length,
                                              pass, 0, length) == length);
                    }
            }
        }
}

TEST_CASE("racks: a loop's end ends the notes held in Notes through an edit") {
    for (const double rate : {1.0, 1.25}) {
        const auto was = rackSession(rate, true, false);
        model::EditTxn t(was, was.version + 1);
        t.modify<model::MidiSource>(was.midi.begin()->id, [](model::MidiSource& source) {
            auto& notes = source.sequence.notes;
            notes.insert(notes.begin(), midi::Note{0, 200, 0, 36, 127, 0});
        });
        const auto is = t.commit().value();
        const auto want = rendered(is, 1.3, 2.2);
        const std::int64_t length = rate == 1.0 ? 43200 : 34560, cycles = 4 * length / 256;
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(rate);
            CAPTURE(options.anticipative);
            CAPTURE(options.workers);
            auto pool = makePool();
            MediaCache media;
            DummyBackend backend(keyboard({}, 5 * length));
            Engine engine(pool, media, withoutDeviceFades(options));
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}).ok());
            REQUIRE(engine.load(was));
            REQUIRE(engine.awaitPlan());
            engine.setLoop(1.3, 2.2, true);
            engine.seek(1.3);
            engine.play();
            runCycles(engine, backend, options, cycles / 8, 256);
            REQUIRE(engine.load(is));
            if (rate == 1.0) REQUIRE(engine.awaitPlan());
            runCycles(engine, backend, options, cycles - cycles / 8, 256);
            const std::int64_t began =
                cycles * 256 - EngineTestAccess::playedStream(engine) + engine.outputLatency();
            CHECK(engine.processErrors() == 0);
            engine.stop();
            for (std::int64_t k = 1; k < 3; ++k)
                for (std::size_t side = 0; side < 2; ++side) {
                    CAPTURE(k);
                    CAPTURE(side);
                    CHECK(firstDifference(backend.capture().channels[side], began + k * length,
                                          want.audio.channels[side], 0, length) == length);
                }
        }
    }
}
