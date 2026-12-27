// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A take's or a clip's own instrument plays its notes and controllers, and the track's instrument
// everything else (docs/specs/midi.md).
#include <tuple>

#include "launcher/clip_player_support.h"
#include "playback/chase_fixture.h"
#include "supple/model/session_edits.h"

namespace {

using namespace chase_fixture;
constexpr const char* kState = "com.suppleaudio.test.midi-state";

Song controlled(Where where) {
    Song song{.length = 4, .where = where};
    song.controls = {{100, midi::ControlKind::CC, 0, 1, 40},
                     {1000, midi::ControlKind::PitchBend, 0, 0, 900}};
    song.notes = {{480, 960, 0, 60, 100, 0}};
    return song;
}

// What `track` alone comes to before its fader, from `from` to `to` seconds.
std::vector<std::vector<float>> stem(const model::Session& s, Id track, double from, double to,
                                     std::vector<LaunchLogEntry> launches = {},
                                     std::uint32_t block = 512) {
    auto pool = makePool();
    OfflineSettings settings{.startSeconds = from, .endSeconds = to, .blockSize = block};
    settings.track = track;
    settings.tap = model::Tap::PreFader;
    settings.launches = std::move(launches);
    return requireValue(renderOffline(s, pool, settings)).audio.channels;
}

Id onlyTrack(const model::Session& s) { return s.items.begin()->value->track; }

// The track that the only send of `s` goes to.
Id receiver(const model::Session& s) {
    for (const auto& route : s.routes)
        if (route.value->midi) return *route.value->to.track;
    FAIL("no send");
    return {};
}

// An item of four seconds under a pedal, a wheel and a bend, cut in the middle of them.
Song pedalled(Where where) {
    using enum midi::ControlKind;
    Song song{.length = 8, .where = where};
    song.controls = {{960, CC, 0, 64, 127},        {1500, CC, 0, 1, 40},
                     {3000, PitchBend, 0, 0, 900}, {5000, CC, 0, 1, 70},
                     {5600, PitchBend, 0, 0, 100}, {6700, CC, 0, 64, 0},
                     {6720, CC, 0, 1, 0},          {6730, PitchBend, 0, 0, 0}};
    song.notes = {{480, 960, 0, 60, 100, 0}, {3000, 2000, 0, 64, 90, 0}, {5760, 400, 0, 67, 80, 0}};
    return song;
}

// Its two pieces, `own` of which has an instrument of its own; `only` the piece that is left.
model::Session cutUp(const model::Session& whole, std::optional<int> own,
                     std::optional<int> only = {}) {
    model::EditTxn t(whole, whole.version + 1);
    const auto parts = requireValue(model::splitItem(t, whole.items.begin()->id, 4));
    const std::array<Id, 2> pieces{parts.first, parts.second};
    if (own) {
        const Id fx = t.create(engine_fixture::fxOf(kState));
        // The pieces share no take: one alone gets the instrument.
        t.modify<model::Take>(*t.preview().items.find(pieces[std::size_t(*own)])->activeTake,
                              [&](model::Take& x) { x.chain = {fx}; });
    }
    if (only)
        t.modify<model::Item>(pieces[std::size_t(1 - *only)],
                              [](model::Item& it) { it.mute = true; });
    return requireValue(t.commit());
}

}  // namespace

TEST_CASE("each piece of a split item has its pedal on the instrument that plays it") {
    const model::Session whole = songSession(pedalled(Where::Track));
    const Id track = onlyTrack(whole);
    for (const int own : {0, 1}) {
        CAPTURE(own);
        const model::Session both = cutUp(whole, own);
        for (const double from : {0.0, 1.0, 2.0, 2.5}) {
            CAPTURE(from);
            // The take's instrument and the track's, each as it plays its piece alone.
            const auto got = stem(both, track, from, 5);
            const auto first = stem(cutUp(whole, own, 0), track, from, 5);
            const auto second = stem(cutUp(whole, own, 1), track, from, 5);
            for (std::size_t side = 0; side < 2; ++side) {
                std::size_t i = 0;
                while (i < got[side].size() &&
                       std::abs(got[side][i] - (first[side][i] + second[side][i])) < 1e-5f)
                    ++i;
                CAPTURE(side);
                CHECK(i == got[side].size());
            }
        }
    }
}

TEST_CASE("a send hears no seam where one piece of a split item has an instrument of its own") {
    const model::Session whole = songSession(pedalled(Where::Sent));
    const Id synth = receiver(whole);
    for (const double from : {0.0, 1.0, 2.0, 2.5}) {
        CAPTURE(from);
        const auto want = stem(whole, synth, from, 5);
        for (const int own : {0, 1}) {
            CAPTURE(own);
            CHECK((stem(cutUp(whole, own), synth, from, 5) == want));
        }
    }
}

TEST_CASE("a take's controllers go to its own instrument alone") {
    const model::Session alone = songSession(controlled(Where::Take));
    model::EditTxn t(alone, 1);
    engine_fixture::addFx(t, alone.items.begin()->value->track, engine_fixture::fxOf(kState));
    const model::Session both = t.commit().value();
    const OfflineResult one = rendered(alone, 0, 2), two = rendered(both, 0, 2);
    CHECK(one.audio.channels[1][30000] != 0);
    CHECK(one.audio.channels == two.audio.channels);
}

TEST_CASE("a send hears the controllers of a take with an instrument of its own") {
    const model::Session sent = songSession(controlled(Where::Sent));
    const OfflineResult want = rendered(sent, 0, 2);
    CHECK(want.audio.channels[1][30000] != 0);
    model::EditTxn t(sent, 1);
    const Id own = t.create(engine_fixture::fxOf(kState));
    t.modify<model::Take>(*sent.items.begin()->value->activeTake,
                          [&](model::Take& x) { x.chain = {own}; });
    // Both instruments sound the same.
    const OfflineResult both = rendered(t.commit().value(), 0, 2);
    for (std::size_t side = 0; side < 2; ++side)
        for (std::size_t i = 0; i < want.audio.frames(); ++i)
            REQUIRE(both.audio.channels[side][i] == 2 * want.audio.channels[side][i]);
}

TEST_CASE("a port hears no seam where one piece of a split item has an instrument of its own" *
          doctest::description("rt")) {
    const auto routed = [](const model::Session& s, model::Tap tap) {
        model::EditTxn t(s, s.version + 1);
        model::Route send;
        send.from.track = onlyTrack(s);
        send.to.midiDevice = "Synth";
        send.midi = model::MidiRouting{};
        send.tap = tap;
        t.create(send);
        return requireValue(t.commit());
    };
    using Message = std::tuple<std::int64_t, int, int, int>;
    const auto sent = [](const model::Session& s, const EngineOptions& options, double from) {
        auto [pool, media, backend, engine] =
            engine_fixture::ManualRig(options, {.blockSize = 64, .midiOutputs = true},
                                      {.midiOutputPorts = {"Synth"}, .midiCaptureEvents = 4096});
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
        engine.seek(from);
        engine.play();
        runCycles(engine, backend, options, 4 * 750, 64);
        std::vector<Message> out;
        for (const auto& m : backend.midiCapture())
            if (m.event.bytes[0] >= 0xa0)  // a note that is held over the cut is struck again
                out.emplace_back(m.frame, m.event.bytes[0], m.event.bytes[1], m.event.bytes[2]);
        engine.stop();
        return out;
    };
    const model::Session whole = songSession(pedalled(Where::Track));
    for (const model::Tap tap : {model::Tap::PreFx, model::Tap::PostFader})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
            for (const double from : {0.0, 2.5}) {
                CAPTURE(tap);
                CAPTURE(options.anticipative);
                CAPTURE(from);
                const auto want = sent(routed(whole, tap), options, from);
                CHECK(want.size() >= 6);
                for (const int own : {0, 1})
                    CHECK((sent(routed(cutUp(whole, own), tap), options, from) == want));
            }
}

TEST_CASE("a clip with its own instrument leaves the arrangement's notes to the track's") {
    using namespace clip_player_test;
    clip_player_test::Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
    p.run("item.add", R"({"track": "tr_1", "position": 0, "notation": "1: C4:w"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "notation": "1: E4:w"})");
    p.run("fx.add", R"({"take": "tk_2", "plugin": "com.suppleaudio.test.midi-state"})");
    const auto plain = arrangement(p, 2);
    CHECK(plain[1000] != 0);
    // Launched at the arrangement's end: until then nothing is different.
    const auto launched = replay(p, 2, {launch(4 * kBeat, "cl_1")});
    CHECK(std::equal(plain.begin(), plain.begin() + 3 * kBeat, launched.begin()));
}
