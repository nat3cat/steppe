// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Someone plays into a rack while the transport stops, starts and seeks: its
// modules play on, the song's notes and controllers in it end, and what keeps
// time with the song begins with it (docs/specs/realtime.md).
#include <doctest/doctest.h>
#include <supple/engine/offline.h>
#include <supple/engine/realtime.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <utility>
#include <vector>

#include "playback/playback_fixture.h"
#include "realtime/played_support.h"

namespace {

// A rack on a channel that is its Out's, whose Notes module hears that channel
// and the keyboard.
struct RackBuilder {
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    Id channel = engine_fixture::addChannel(t);
    Id rack = t.create(model::Rack{channel, ""});
    Id notes = module(model::kNotesModule);
    Id out = module(model::kOutModule);

    RackBuilder() {
        t.modify<model::RackModule>(notes, [](model::RackModule& m) { m.device = "key"; });
        model::Route listen;
        listen.from.module = out;
        listen.to.track = channel;
        const Id input = t.create(listen);
        t.modify<model::Track>(channel, [&](model::Track& x) { x.record.input = input; });
    }
    Id module(std::string_view type, const char* params = "{}") {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        m.params = json::parse(params).value();
        return t.create(m);
    }
    Id stock(const std::string& name, const char* params = "{}") {
        return module("com.suppleaudio.rack." + name, params);
    }
    Id plugin(const char* id) {
        model::FxInstance fx;
        fx.plugin.id = id;
        const Id made = module(model::kPluginModule);
        const Id instance = t.create(fx);
        t.modify<model::RackModule>(made, [&](model::RackModule& m) { m.fx = instance; });
        return made;
    }
    void cable(Id from, const char* output, Id to, const char* input) {
        t.create(model::Cable{{from, output}, {to, input}, std::nullopt, ""});
    }
    // An item of the song's, `beats` long from `at`, on the channel or `on`.
    void song(double beats, std::vector<midi::Note> played,
              std::vector<midi::Control> controls = {}, std::optional<Id> on = {}, double at = 0) {
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = static_cast<std::int64_t>(beats * 960);
        source.sequence.notes = std::move(played);
        source.sequence.controls = std::move(controls);
        model::Take take;
        take.source = t.create(source);
        model::Item item;
        item.track = on.value_or(channel);
        item.position = at;
        item.length = beats;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        t.create(item);
    }
    model::Session done() {
        auto made = t.commit();
        REQUIRE_MESSAGE(made, made.error().message);
        return *made;
    }
};

// The first frame in which the two differ, or their length.
std::ptrdiff_t differsAt(const std::vector<float>& a, const std::vector<float>& b) {
    REQUIRE(a.size() == b.size());
    return std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin();
}

}  // namespace

TEST_CASE("played: a rack plays on through every move of the transport" *
          doctest::description("rt")) {
    // Bit for bit what a transport that never moves plays: a short note and one
    // that is held over all of it, through an oscillator, an envelope and an echo
    // whose repeats a cable takes back into it.
    const std::int64_t kFrames = 60000;
    RackBuilder b;
    const Id osc = b.stock("vco"), envelope = b.stock("adsr"), amp = b.stock("vca"),
             echo = b.stock("echo");
    b.cable(b.notes, "pitch", osc, "pitch");
    b.cable(b.notes, "gate", envelope, "gate");
    b.cable(osc, "saw", amp, "in");
    b.cable(envelope, "env", amp, "cv");
    b.cable(amp, "out", echo, "in_l");
    b.cable(echo, "wet_l", echo, "loop_l");
    b.cable(echo, "out_l", b.out, "l");
    const model::Session session = b.done();
    for (const EngineOptions& options : kExecutors)
        for (const bool edits : {false, true}) {
            INFO("anticipative " << options.anticipative << ", edits " << edits);
            std::array<std::vector<float>, 2> heard;
            for (const bool moves : {true, false}) {
                Player p{kFrames,
                         options,
                         {{2000, 0x90, 60, 100},
                          {8000, 0x80, 60, 0},
                          {10000, 0x90, 67, 80},
                          {50000, 0x80, 67, 0}}};
                p.engine.seek(4.0);
                p.load(session);
                const auto then = [&](std::int64_t frame, const std::function<void()>& move) {
                    p.runTo(frame);
                    if (moves) move();
                    if (!edits) return;
                    // The plan changes before the renderer has placed the move.
                    REQUIRE(p.engine.load(edited(session)));
                    p.runTo(p.at() + 2 * kBlock);
                    p.load(session);
                };
                then(1000, [&] { p.engine.play(); });
                then(5000, [&] { p.engine.seek(5.0); });  // while the first note is held
                then(14000, [&] { p.engine.pause(); });
                then(20000, [&] { p.engine.play(); });
                then(30000, [&] { p.engine.setLoop(5.0, 5.2, true); });
                then(40000, [&] {  // a stop is a pause and a seek
                    p.engine.pause();
                    p.engine.seek(4.0);
                });
                then(42000, [&] { p.engine.seek(6.0); });
                then(43000, [&] { p.engine.play(); });
                heard[moves] = p.finish();
            }
            CHECK(engine_fixture::peakOf(heard[0], 3000, 5000) > 0.1);
            CHECK(engine_fixture::peakOf(heard[0], 55000, kFrames) > 0.01);
            CHECK(differsAt(heard[0], heard[1]) == kFrames);
        }
}

TEST_CASE("played: the song's notes in a rack end at a cut, the player's go on" *
          doctest::description("rt")) {
    // How many voices are held, with the song's from the channel or by a send
    // from another one.
    for (const bool sent : {false, true}) {
        RackBuilder b;
        const Id other = engine_fixture::addChannel(b.t);
        b.song(16, {{0, 16 * 960, 0, 60, 100, 0}, {7680, 960, 0, 62, 100, 0}}, {},
               sent ? other : b.channel);
        b.cable(b.notes, "gate", b.out, "l");
        if (sent) {
            model::Route send;
            send.from.track = other;
            send.to.module = b.notes;
            send.midi = model::MidiRouting{};
            b.t.create(send);
        }
        const model::Session session = b.done();
        for (const EngineOptions& options : kExecutors) {
            INFO("anticipative " << options.anticipative << ", sent " << sent);
            Player p{60000, options, {{10000, 0x90, 67, 100}, {50000, 0x80, 67, 0}}};
            p.load(session);
            const auto held = [&] {
                p.runTo(p.at() + 4 * kBlock);
                return p.rig.backend.capture().channels[0][std::size_t(p.at() - 1)];
            };
            p.engine.play();
            p.runTo(5000);
            CHECK(held() == 1);
            p.runTo(12000);
            CHECK(held() == 2);
            p.engine.pause();
            CHECK(held() == 1);
            p.engine.play();  // the song's note is played from its middle
            CHECK(held() == 2);
            p.engine.seek(4.2);  // both of the song's
            CHECK(held() == 3);
            p.engine.seek(9.0);  // past its end
            CHECK(held() == 1);
            p.runTo(52000);
            CHECK(held() == 0);
            // The player's gate never closed.
            const auto x = p.finish();
            CHECK(*std::min_element(x.begin() + 10100, x.begin() + 49900) >= 1);
        }
    }
}

TEST_CASE("played: a cut puts a rack's controllers back where the player has them" *
          doctest::description("rt")) {
    // Left: held voices, and the bend; right: the mod wheel. The song moves all three.
    RackBuilder b;
    b.song(16, {{0, 960, 0, 60, 100, 0}},
           {{10, midi::ControlKind::CC, 3, 64, 127},
            {10, midi::ControlKind::CC, 3, 1, 127},
            {20, midi::ControlKind::PitchBend, 3, 0, -8192}});
    b.t.modify<model::RackModule>(
        b.notes, [](model::RackModule& m) { m.params = json::parse(R"({"voices": 1})").value(); });
    b.cable(b.notes, "gate", b.out, "l");
    b.cable(b.notes, "bend", b.out, "l");
    b.cable(b.notes, "modwheel", b.out, "r");
    const model::Session session = b.done();
    for (const EngineOptions& options : kExecutors)
        for (const bool wheel : {false, true}) {
            INFO("anticipative " << options.anticipative << ", wheel " << wheel);
            std::vector<std::array<int, 4>> keys = {{30000, 0x90, 67, 100}, {35000, 0x80, 67, 0}};
            if (wheel) keys.insert(keys.begin(), {200, 0xb0, 1, 32});
            Player p{40000, options, keys};
            p.load(session);
            const auto now = [&] {
                const auto& channels = p.rig.backend.capture().channels;
                const auto at = std::size_t(p.at() - 1);
                return std::array{channels[0][at], channels[1][at]};
            };
            const float mine = wheel ? 32.f / 127.f : 0.f;
            p.runTo(1000);
            CHECK(now() == std::array{0.f, mine});
            p.engine.play();
            p.runTo(10000);
            CHECK(now() == std::array{0.f, 1.f});  // a voice, bent all the way down
            p.engine.pause();
            p.rig.backend.run(2);
            CHECK(now() == std::array{0.f, mine});
            p.runTo(32000);
            CHECK(now() == std::array{1.f, mine});
            p.runTo(37000);
            CHECK(now() == std::array{0.f, mine});  // no pedal holds it
            p.finish();
        }
}

TEST_CASE("played: a cut puts the song's controllers back in a rack played by a send" *
          doctest::description("rt")) {
    // The rack is played through a monitored track. By the cut its send may hold controllers that
    // wait behind the latency of the track, or be muted: then it has let go of the player's wheel
    // too. Left: the bend, right: the mod wheel.
    for (const bool muted : {false, true})
        for (const bool late : {false, true}) {
            RackBuilder b;
            const Id keys = engine_fixture::addChannel(b.t);
            b.t.modify<model::RackModule>(b.notes, [](model::RackModule& m) { m.device = {}; });
            std::vector<midi::Control> turns;
            for (int tick = 10; tick < 16 * 960; tick += 2) {
                turns.push_back({tick, midi::ControlKind::CC, 3, 1, 60 + tick % 60});
                turns.push_back({tick, midi::ControlKind::PitchBend, 3, 0, -4000 - tick % 100});
            }
            b.song(16, {{0, 960, 0, 60, 100, 0}}, std::move(turns), keys, 4);
            model::Route in;
            in.from.midiDevice = "key";
            in.to.track = keys;
            in.midi = model::MidiRouting{};
            const Id input = b.t.create(in);
            model::Route sent;
            sent.from.track = keys;
            sent.to.module = b.notes;
            sent.midi = model::MidiRouting{};
            const Id send = b.t.create(sent);
            std::vector<Id> chain;
            if (late) {
                model::FxInstance fx;
                fx.plugin.id = "com.suppleaudio.test.gain";
                fx.patch = json::parse(R"({"schema": "supple.test-gain-patch/1.0",
                                           "params": {"latency": "short"}})")
                               .value();
                chain.push_back(b.t.create(fx));
            }
            b.t.modify<model::Track>(keys, [&](model::Track& x) {
                x.record.input = input;
                x.record.armed = true;
                x.record.monitor = model::Monitor::On;
                x.chain = chain;
            });
            b.cable(b.notes, "bend", b.out, "l");
            b.cable(b.notes, "modwheel", b.out, "r");
            const model::Session session = b.done();
            for (const EngineOptions& options : kExecutors)
                for (const bool stops : {false, true}) {
                    INFO("anticipative " << options.anticipative << ", muted " << muted << ", late "
                                         << late << ", stops " << stops);
                    Player p{30000, options, {{200, 0xb0, 1, 32}}};
                    p.load(session);
                    const auto now = [&] {
                        const auto& channels = p.rig.backend.capture().channels;
                        const auto at = std::size_t(p.at() - 1);
                        return std::array{channels[0][at], channels[1][at]};
                    };
                    p.runTo(1000);
                    CHECK(now() == std::array{0.f, 32.f / 127.f});
                    p.engine.seek(2.0);
                    p.engine.play();
                    p.runTo(10000);
                    CHECK(now()[0] < 0);
                    CHECK(now()[1] > .4f);
                    if (muted) {
                        model::EditTxn t(session, session.version + 1);
                        t.modify<model::Route>(send, [](model::Route& r) { r.mute = true; });
                        p.load(t.commit().value());
                        p.runTo(11000);
                    }
                    if (stops)
                        p.engine.pause();
                    else
                        p.engine.seek(0.2);  // in front of the item
                    p.runTo(14000);
                    CHECK(now() == std::array{0.f, muted ? 0.f : 32.f / 127.f});
                    p.finish();
                }
        }
}

TEST_CASE("played: what the song has let go of before a start stays where a rack's player has it" *
          doctest::description("rt")) {
    // Of the track that the rack follows, and of one that sends to it. Left: the bend, right: the
    // mod wheel, which the player holds.
    for (const bool sent : {false, true})
        for (const double rate : {1.0, 1.25})
            for (const EngineOptions& options : kExecutors) {
                INFO("anticipative " << options.anticipative << ", sent " << sent << ", rate "
                                     << rate);
                RackBuilder b;
                auto project = b.t.project();
                project.playrate = {rate, false};
                b.t.setProject(project);
                std::optional<Id> on;
                if (sent) {
                    on = engine_fixture::addChannel(b.t);
                    model::Route send;
                    send.from.track = *on;
                    send.to.module = b.notes;
                    send.midi = model::MidiRouting{};
                    b.t.create(send);
                }
                b.song(8, {{0, 100, 0, 60, 100, 0}},
                       {{10, midi::ControlKind::CC, 0, 1, 90},
                        {10, midi::ControlKind::PitchBend, 0, 0, -4000},
                        {800, midi::ControlKind::CC, 0, 1, 0},
                        {800, midi::ControlKind::PitchBend, 0, 0, 0}},
                       on);
                b.cable(b.notes, "bend", b.out, "l");
                b.cable(b.notes, "modwheel", b.out, "r");
                Player p{70000, options, {{200, 0xb0, 1, 32}}};
                p.engine.seek(1.0);
                p.load(b.done());
                const auto at = [&](std::int64_t frame) {
                    p.runTo(frame);
                    const auto& channels = p.rig.backend.capture().channels;
                    const auto last = std::size_t(p.at() - 1);
                    return std::array{channels[0][last], channels[1][last]};
                };
                const std::array players{0.f, 32.f / 127.f}, rests{0.f, 0.f};
                CHECK(at(1000) == players);
                p.engine.play();
                CHECK(at(12000) == players);
                p.engine.seek(2.0);
                CHECK(at(20000) == players);
                p.engine.setLoop(1.0, 1.1, true);
                p.engine.seek(1.0);
                CHECK(at(40000) == players);
                p.engine.setLoop(1.0, 1.1, false);
                p.engine.seek(0.3);
                CHECK(at(60000) == rests);  // the song itself has just let go of it
                p.engine.pause();
                CHECK(at(65000) == players);
                p.finish();
            }
}

TEST_CASE("played: what a rack times by the song begins where the song does" *
          doctest::description("rt")) {
    // Two walks, one by a clock and one by the song itself, play what the render from
    // there plays, whatever they played before, while somebody holds a note.
    RackBuilder b;
    const Id transport = b.module("com.suppleaudio.rack.transport"), clocked = b.stock("walk"),
             own = b.stock("walk", R"({"steps": 7})");
    b.cable(transport, "clock", clocked, "clock");
    b.cable(clocked, "pitch", b.out, "l");
    b.cable(own, "pitch", b.out, "l");
    b.cable(clocked, "gate", b.out, "r");
    b.cable(own, "gate", b.out, "r");
    const model::Session session = b.done();
    const auto rendered = [&](double from, double to) {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.startSeconds = from;
        settings.endSeconds = to;
        return renderOffline(session, pool, settings).value().audio.channels;
    };
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{90000, options, {{2000, 0x90, 67, 100}}};
        p.load(session);
        const auto& channels = p.rig.backend.capture().channels;
        // Gates from the first tick on, pitches once both walks have taken a step:
        // the slower one goes in eighths.
        const auto playsFrom = [&](double seconds, std::int64_t frames) {
            CAPTURE(seconds);
            const std::int64_t start = p.at(), skipped = 4 * kBlock;
            const auto want = rendered(seconds, seconds + double(frames) / 48000);
            p.runTo(start + frames);
            // The first gate that opens after some blocks aligns the two.
            const auto opens = [&](const std::vector<float>& x, std::int64_t from) {
                const auto closed = std::find(x.begin() + from + skipped, x.end(), 0.f);
                const auto open = std::find_if(closed, x.end(), [](float g) { return g > 0; });
                return std::int64_t(open - x.begin());
            };
            const std::int64_t shift = opens(channels[1], start) - opens(want[1], 0);
            const auto tick =
                std::find_if(want[1].begin(), want[1].end(), [](float g) { return g > 0; }) -
                want[1].begin();
            CAPTURE(shift - start);
            CHECK(std::abs(shift - start) <= skipped);
            for (const std::size_t side : {0u, 1u}) {
                CAPTURE(side);
                const std::int64_t from = side == 0 && tick > 0 ? 12000 : tick,
                                   length = frames - from - skipped;
                const auto played = channels[side].begin() + shift + from;
                const auto differs =
                    std::mismatch(played, played + length, want[side].begin() + from).first -
                    played;
                CHECK(differs == length);
            }
        };
        p.engine.play();
        playsFrom(0, 20000);
        p.engine.seek(2.1);
        playsFrom(2.1, 24000);
        p.engine.pause();
        p.runTo(p.at() + 4 * kBlock);
        // Its gates are closed, its pitches as they were.
        const auto stopped = std::size_t(p.at());
        const float pitch = channels[0][stopped - 1];
        CHECK(pitch == channels[0][stopped - 6 * kBlock]);
        p.runTo(p.at() + 2000);
        CHECK(engine_fixture::peakOf(channels[1], stopped, p.at()) == 0);
        CHECK(channels[0][std::size_t(p.at() - 1)] == pitch);
        p.engine.seek(4.0);
        p.engine.play();
        playsFrom(4.0, 24000);
        p.finish();
    }
}

TEST_CASE("played: a loop takes no note from someone who plays into a rack" *
          doctest::description("rt")) {
    // Bit for bit what the song without a loop gives: a held note in a module's
    // envelope, in a plug-in of the rack, and in one a Note Out sends it to.
    const std::int64_t kFrames = 60000;
    for (const double rate : {1.0, 1.25}) {
        RackBuilder b;
        auto project = b.t.project();
        project.playrate = {rate, false};
        b.t.setProject(project);
        const Id osc = b.stock("vco"), envelope = b.stock("adsr"), amp = b.stock("vca"),
                 synth = b.plugin("com.suppleaudio.test.sine"),
                 sent = b.module(model::kNotesOutModule);
        b.cable(b.notes, "pitch", osc, "pitch");
        b.cable(b.notes, "gate", envelope, "gate");
        b.cable(osc, "saw", amp, "in");
        b.cable(envelope, "env", amp, "cv");
        b.cable(amp, "out", b.out, "l");
        for (const Id& to : {synth, sent})
            for (const char* jack : {"pitch", "gate", "velocity"}) b.cable(b.notes, jack, to, jack);
        b.cable(synth, "out_l", b.out, "l");
        const Id other = engine_fixture::addChannel(b.t);
        engine_fixture::addFx(b.t, other, engine_fixture::fxOf("com.suppleaudio.test.sine"));
        model::Route send;
        send.from.module = sent;
        send.to.track = other;
        send.midi = model::MidiRouting{};
        b.t.create(send);
        const model::Session session = b.done();
        for (const EngineOptions& options : kExecutors) {
            INFO("anticipative " << options.anticipative << ", rate " << rate);
            std::array<std::vector<float>, 2> heard;
            for (const bool loops : {true, false}) {
                Player p{kFrames, options, {{6000, 0x90, 60, 100}, {50000, 0x80, 60, 0}}};
                if (loops) p.engine.setLoop(0.0, 0.2, true);
                p.load(session);
                p.runTo(1000);
                p.engine.play();
                heard[loops] = p.finish();
            }
            CHECK(engine_fixture::peakOf(heard[0], 40000, 50000) > 0.5);
            CHECK(differsAt(heard[0], heard[1]) == kFrames);
        }
    }
}

TEST_CASE("played: at a loop's end only the song's note in a rack ends" *
          doctest::description("rt")) {
    // Left: how many voices are held; right: a trigger as each starts, which is the
    // song's with every pass.
    for (const double rate : {1.0, 1.25}) {
        RackBuilder b;
        auto project = b.t.project();
        project.playrate = {rate, false};
        b.t.setProject(project);
        b.song(16, {{0, 16 * 960, 0, 60, 100, 0}});
        b.cable(b.notes, "gate", b.out, "l");
        b.cable(b.notes, "retrigger", b.out, "r");
        const model::Session session = b.done();
        model::EditTxn t(session, 2);
        t.modify<model::RackModule>(b.notes, [](model::RackModule& m) { m.device.reset(); });
        const model::Session unheard = t.commit().value();
        for (const EngineOptions& options : kExecutors) {
            INFO("anticipative " << options.anticipative << ", rate " << rate);
            std::array<std::vector<float>, 3> held, starts;
            for (std::size_t k = 0; k < 3; ++k) {
                std::vector<std::array<int, 4>> keys;
                if (k == 0) keys = {{6000, 0x90, 67, 100}, {50000, 0x80, 67, 0}};
                Player p{60000, options, keys};
                p.engine.setLoop(0.0, 0.2, true);
                p.load(k < 2 ? session : unheard);
                p.runTo(1000);
                p.engine.play();
                held[k] = p.finish();
                starts[k] = p.rig.backend.capture().channels[1];
            }
            const auto count = [](const std::vector<float>& x, float n) {
                return std::count(x.begin() + 7000, x.begin() + 49900, n);
            };
            CHECK(count(held[0], 2) == 42900);
            // A trigger is 48 frames long.
            const auto passes = std::llround(42900 / (9600 / rate));
            CHECK(count(starts[0], 1) >= 48 * (passes - 1));
            CHECK(count(starts[0], 1) <= 48 * (passes + 1));
            CHECK(count(held[1], 1) >= 42900 - (passes + 1));
            CHECK(held[0].back() == 1);
            // As long as nobody plays, it is what the renderer plays, from the frame on
            // which each began.
            for (const auto& channel : {held, starts}) {
                const auto from = [&](std::size_t k) {
                    return std::find_if(channel[k].begin(), channel[k].end(),
                                        [](float x) { return x != 0; });
                };
                const auto length =
                    std::min(channel[1].end() - from(1), channel[2].end() - from(2));
                CHECK(length > 58000);
                CHECK(std::equal(from(1), from(1) + length, from(2)));
            }
        }
    }
}

namespace {

// A move of the transport that the callback meets half done. The renderer is in the middle of a
// pass for which it has read where the song was (`before`), or it has gone there with the plan
// made for it and has yet to hand that over. Then the callback plays a cycle at each of the
// renderer's next steps, or it has looked for plans and plays once the renderer is through
// (`looks`).
struct Meeting {
    using Step = EngineTestAccess::PassStep;
    const bool before, looks;
    Player* player = nullptr;
    std::atomic<std::optional<Step>> holdsAt{};
    std::atomic<bool> looking{false};
    std::binary_semaphore held{0}, goOn{0};
    std::mutex cycles;
    int left = 0;  // to play at the renderer's steps

    Meeting(bool half, bool late) : before(half), looks(late) {}
    void arm(Engine& engine) {
        EngineTestAccess::whileItMoves(
            engine, [](void* self, Step at) { static_cast<Meeting*>(self)->step(at); },
            [](void* self) { static_cast<Meeting*>(self)->looked(); }, this);
    }
    void step(Step at) {
        if (holdsAt.load() == at) {
            holdsAt = std::nullopt;
            held.release();
            goOn.acquire();
        }
        const std::lock_guard one(cycles);
        if (left > 0) {
            --left;
            player->rig.backend.run(1);
        }
    }
    void looked() {
        if (!looking.exchange(false)) return;
        [[maybe_unused]] const supple::rt::ScopedRtsanDisabler off;  // the test's thread
        goOn.release();
        REQUIRE(player->engine.awaitRendered(1));
    }
    void meet(Player& p, const std::function<void()>& move) {
        player = &p;
        holdsAt = before ? Step::Picked : Step::Begins;
        EngineTestAccess::wakeRenderer(p.engine);
        held.acquire();
        move();
        if (!before) {
            holdsAt = Step::Placing;
            goOn.release();
            held.acquire();
        }
        if (looks) {
            looking = true;
            p.rig.backend.run(1);
        } else {
            left = 6;
            goOn.release();
        }
        REQUIRE(p.engine.awaitRendered(1));
        const std::lock_guard one(cycles);
        left = 0;
    }
};

}  // namespace

TEST_CASE("played: a move plays its own plan from the first frame, whenever that is handed over" *
          doctest::description("rt")) {
    // Under a playrate each move has a plan made for the place where the song goes on, and a new
    // tempo comes with one. Left: how many notes are held; right: their pitch.
    enum class Move { Play, Seek, Tempo };
    for (const Move how : {Move::Play, Move::Seek, Move::Tempo})
        for (const bool heard : {true, false}) {  // the rack is the callback's, or the renderer's
            CAPTURE(int(how));
            CAPTURE(heard);
            RackBuilder b;
            auto project = b.t.project();
            if (how != Move::Tempo) project.playrate = {1.25, false};
            b.t.setProject(project);
            if (!heard)
                b.t.modify<model::RackModule>(b.notes,
                                              [](model::RackModule& m) { m.device.reset(); });
            std::vector<midi::Note> notes{{0, 16 * 960, 0, 30, 100, 0}};
            for (int i = 0; i < 16 * 32; ++i)
                notes.push_back({i * 30, 30, 0, std::uint8_t(36 + i % 49), 100, 0});
            b.song(16, notes);
            b.cable(b.notes, "gate", b.out, "l");
            b.cable(b.notes, "pitch", b.out, "r");
            const model::Session session = b.done();
            model::EditTxn t(session, 2);
            for (const auto& point : session.tempo)
                t.modify<model::TempoPointObj>(point.id, [](auto& x) { x.bpm = 90; });
            const model::Session slower = t.commit().value();
            const auto play = [&](Meeting* meeting) {
                Player p{40000, withoutDeviceFades({.workers = 0}), {}, [&](Engine& e) {
                             if (meeting) meeting->arm(e);
                         }};
                p.load(session);
                p.runTo(1000);
                if (how != Move::Play) {
                    p.engine.play();
                    p.runTo(12000);
                }
                const auto move = [&] {
                    if (how == Move::Play) p.engine.play();
                    if (how == Move::Seek) p.engine.seek(1.1);
                    if (how == Move::Tempo) CHECK(p.engine.loadOnBeats(slower, {}, 0, 0, false));
                };
                meeting ? meeting->meet(p, move) : move();
                p.runTo(p.frames);
                const std::int64_t played = EngineTestAccess::played(p.engine);  // since the move
                const auto left = p.finish();
                const auto& right = p.rig.backend.capture().channels[1];
                std::vector<std::pair<float, float>> out;
                for (auto i = left.size() - std::size_t(played); i < left.size(); ++i)
                    out.emplace_back(left[i], right[i]);
                return out;
            };
            const auto want = play(nullptr);
            for (const bool before : {false, true})
                for (const bool looks : {false, true}) {
                    CAPTURE(before);
                    CAPTURE(looks);
                    Meeting meeting(before, looks);
                    const auto got = play(&meeting);
                    const auto n = std::ptrdiff_t(std::min(want.size(), got.size()));
                    CHECK(n > 20000);
                    CHECK(std::mismatch(want.begin(), want.begin() + n, got.begin()).first -
                              want.begin() ==
                          n);
                }
        }
}

TEST_CASE("played: a Note Out plays what someone plays into its rack while the song stands" *
          doctest::description("rt")) {
    // Bit for bit as while the song plays, and through its stops. What the rack does
    // by itself plays another track only with the song.
    const std::int64_t kFrames = 40000;
    for (const bool played : {true, false}) {
        RackBuilder b;
        const Id sent = b.module(model::kNotesOutModule);
        if (played) {
            for (const char* jack : {"pitch", "gate", "velocity"})
                b.cable(b.notes, jack, sent, jack);
        } else {
            b.t.modify<model::RackModule>(b.notes, [](model::RackModule& m) { m.device.reset(); });
            b.cable(b.stock("lfo", R"({"rate": 20})"), "trigger", sent, "gate");
        }
        const Id synth = engine_fixture::addChannel(b.t);
        engine_fixture::addFx(b.t, synth, engine_fixture::fxOf("com.suppleaudio.test.sine"));
        model::Route send;
        send.from.module = sent;
        send.to.track = synth;
        send.midi = model::MidiRouting{};
        b.t.create(send);
        const model::Session session = b.done();
        for (const EngineOptions& options : kExecutors) {
            INFO("anticipative " << options.anticipative << ", played " << played);
            enum { kStands, kPlays, kStops };
            std::array<std::vector<float>, 3> heard;
            for (const int how : {kStands, kPlays, kStops}) {
                Player p{kFrames,
                         options,
                         {{4000, 0x90, 60, 100},
                          {12000, 0x80, 60, 0},
                          {14000, 0x90, 67, 80},
                          {36000, 0x80, 67, 0}}};
                p.load(session);
                p.runTo(1000);
                if (how != kStands) p.engine.play();
                p.runTo(20000);
                if (how == kStops) p.engine.pause();
                p.runTo(28000);
                if (how == kStops) p.engine.play();
                heard[std::size_t(how)] = p.finish();
            }
            const double stands = engine_fixture::peakOf(heard[kStands], 0, kFrames);
            CHECK(engine_fixture::peakOf(heard[kPlays], 15000, 36000) > 0.05);
            if (played) {
                CHECK(stands > 0.05);
                CHECK(differsAt(heard[kStands], heard[kPlays]) == kFrames);
                CHECK(differsAt(heard[kStops], heard[kPlays]) == kFrames);
            } else {
                CHECK(stands == 0);
            }
        }
    }
}

TEST_CASE("played: a rack starts afresh where the playback is recorded" *
          doctest::description("rt")) {
    engine_fixture::ProcessTempDir dir("supple-played-racks-", true);
    RackBuilder b;
    b.cable(b.notes, "gate", b.out, "l");
    b.t.modify<model::Track>(kMaster, [](model::Track& m) { m.record.armed = true; });
    const model::Session session = b.done();
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Player p{30000, options, {{2000, 0x90, 67, 100}}};
        p.load(session);
        const auto held = [&] {
            p.runTo(p.at() + 8 * kBlock);
            return p.rig.backend.capture().channels[0][std::size_t(p.at() - 1)];
        };
        p.engine.play();
        p.runTo(3000);
        p.engine.pause();
        RecordTarget master;
        master.track = kMaster;
        master.output = true;
        master.file = dir.path / (options.anticipative ? "ahead.wav" : "callback.wav");
        REQUIRE(p.engine.startRecording({master}));
        CHECK(held() == 1);
        p.engine.play();
        CHECK(held() == 0);
        CHECK(p.engine.stopRecording());
        p.finish();
    }
}

TEST_CASE("played: a rack rings on after a stop, and ends with a second one without a step" *
          doctest::description("rt")) {
    RackBuilder b;
    const Id synth = b.plugin("com.suppleaudio.test.sine");
    for (const char* jack : {"pitch", "gate", "velocity"}) b.cable(b.notes, jack, synth, jack);
    b.cable(synth, "out_l", b.out, "l");
    const model::Session session = b.done();
    for (EngineOptions options : kExecutors)
        for (const bool smooth : {true, false}) {
            INFO("anticipative " << options.anticipative << ", smooth " << smooth);
            options.smoothTransport = smooth;
            const std::int64_t kFrames = 36000;
            Player p{kFrames, options, {{2000, 0x90, 36, 127}, {30000, 0x90, 48, 127}}};
            p.load(session);
            p.runTo(5000);
            p.engine.play();
            p.runTo(12000);
            const auto& heard = p.rig.backend.capture().channels[0];
            const auto sounds = [&] { return std::fabs(heard[std::size_t(p.at() - 1)]) >= 0.1f; };
            const auto pause = [&](std::int64_t by) {
                while (!sounds() && p.at() < by) p.runTo(p.at() + kBlock);
                REQUIRE(sounds());
                p.engine.pause();
                return p.at();
            };
            const std::int64_t first = pause(20000);
            std::int64_t cut = first;
            if (smooth) {
                p.runTo(20000);
                cut = pause(28000);
            }
            const auto x = p.finish();
            if (smooth) {
                CHECK(largestStep(x, 3000, 29000) < 0.01);
                CHECK(engine_fixture::peakOf(x, std::size_t(first) + 1000, 20000) > 0.1);
            } else {
                CHECK(largestStep(x, 3000, 29000) > 0.05);
            }
            CHECK(engine_fixture::peakOf(x, 7000, 11000) > 0.1);
            CHECK(engine_fixture::peakOf(x, std::size_t(cut) + 1000, 29000) == 0);
            CHECK(engine_fixture::peakOf(x, 31000, kFrames) > 0.1);  // it still plays
        }
}
