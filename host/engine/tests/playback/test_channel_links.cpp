// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a route takes past the main pairs (ADR-0020): at the same level as what it takes between
// them, into a strip, a plug-in's key or a rack.
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>

#include "plugins/wide_strip.h"

using namespace wide_strip;

namespace {

enum class To { Strip, Key, Rack };

// A synth whose left channel a route takes twice, once from main channel to main channel and once
// through an auxiliary one, to where the master hears the first on its left and the other on its
// right. `other` feeds the same strip and has nothing to play. `phase` rises over a beat.
struct Linked {
    model::Session base;
    Id source, other, target, route, phase;

    Linked(To to, model::Tap tap) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        target = engine_fixture::addChannel(
            t, to == To::Rack ? model::StripType::Channel : model::StripType::Buss);
        source = engine_fixture::addChannel(t);
        other = engine_fixture::addChannel(t);
        t.modify<model::Track>(source, [](model::Track& x) {
            x.parentSend.enabled = false;
            x.channels = 4;
        });
        t.modify<model::Track>(other, [](model::Track& x) { x.parentSend.enabled = false; });
        engine_fixture::addFx(t, source, engine_fixture::fxOf("com.suppleaudio.test.sine"));
        model::MidiSource notes;
        notes.sequence.ppq = 960;
        notes.sequence.length = 960;
        notes.sequence.notes = {{0, 960, 0, 69, 100, 0}};
        model::Take take;
        take.source = t.create(notes);
        model::Item item;
        item.track = source;
        item.length = 1.0;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        t.create(item);

        model::Route r;
        r.from.track = source;
        r.tap = tap;
        r.channels = {{1, 1}, {1, 3}};
        if (to == To::Strip) {
            r.to.track = target;
        } else if (to == To::Key) {
            r.to.fx = engine_fixture::addFx(
                t, target, effect("com.suppleaudio.test.surround-keymix", kAll, kAll));
            r.channels = {{1, 1, 1, 1, 1, 1}, kAll};
        } else {
            // The rack's In has a pair: it is the source that has the sound on a further channel.
            engine_fixture::addFx(t, source, effect("com.suppleaudio.test.gain", {1, 2}, {3, 4}));
            r.channels = {{1, 3}, {1, 2}};
            const Id rack = t.create(model::Rack{target, ""});
            const Id in = engine_fixture::addModule(t, rack, model::kInModule);
            const Id out = engine_fixture::addModule(t, rack, model::kOutModule);
            for (const char* side : {"l", "r"})
                t.create(model::Cable{{in, side}, {out, side}, std::nullopt, ""});
            model::Route listen;
            listen.from.module = out;
            listen.to.track = target;
            const Id heard = t.create(listen);
            t.modify<model::Track>(target, [&](model::Track& x) { x.record.input = heard; });
            r.to.module = in;
        }
        if (to != To::Rack) {
            t.modify<model::Track>(target, [](model::Track& x) { x.channels = 6; });
            engine_fixture::addFx(t, target, effect("com.suppleaudio.test.gain", {1, 3}, {1, 2}));
        }
        route = t.create(r);
        if (to != To::Rack) {
            model::Route silent;
            silent.from.track = other;
            silent.to.track = target;
            t.create(silent);
        }

        const Id racked = t.create(model::Rack{other, ""});
        const Id clock = engine_fixture::addModule(t, racked, "com.suppleaudio.rack.transport");
        phase = engine_fixture::addModule(t, racked, model::kModOutModule);
        t.create(model::Cable{{clock, "beat_phase"}, {phase, "in_1"}, std::nullopt, ""});
        base = requireValue(t.commit());
    }

    model::Session with(const std::function<void(model::EditTxn&)>& edit) const {
        model::EditTxn t(base, base.version + 1);
        edit(t);
        return requireValue(t.commit());
    }
    // `param` of `object` along a curve.
    model::Session curved(Id object, const char* param,
                          std::initializer_list<model::EnvPoint> points) const {
        return with([&](model::EditTxn& t) {
            model::Envelope curve;
            curve.target = {object, param};
            curve.timebase = model::Timebase::Time;
            curve.points = points;
            t.create(curve);
        });
    }
    void modulate(model::EditTxn& t, Id object, const char* param) const {
        model::Modulation m;
        m.source = {phase, "in_1"};
        m.target = {object, param};
        m.depth = -30;
        t.create(m);
    }
    model::Session modulated(Id object, const char* param) const {
        return with([&](model::EditTxn& t) { modulate(t, object, param); });
    }
};

double most(const std::vector<float>& x, std::size_t from = 0, std::size_t to = SIZE_MAX) {
    double peak = 0;
    for (std::size_t i = from; i < std::min(to, x.size()); ++i)
        peak = std::max(peak, std::fabs(double(x[i])));
    return peak;
}

// Both ways of `s` are as loud at every moment, here and while it plays. What the main way does:
// `starts` and `ends`, whether it is heard in the first and in the last tenth of a second.
void sameLevel(const model::Session& s, bool starts, bool ends) {
    const auto r = offline(s);
    for (const auto& w : r.warnings) MESSAGE(w);
    CHECK(r.warnings.empty());
    const auto& main = r.audio.channels[0];
    const auto& further = r.audio.channels[1];
    CHECK((most(main, 0, 4800) > 0.01) == starts);
    CHECK((most(main, kFrames - 4800, kFrames) > 0.01) == ends);
    CHECK(off(further, main) < 1e-6);
    playsAs(s, r.audio.channels);
}

const std::initializer_list<model::EnvPoint> kFades{{0, 0}, {0.35, -80}};
const std::initializer_list<model::EnvPoint> kMutes{{0, 0, model::PointShape::Square, 0},
                                                    {0.25, 1, model::PointShape::Square, 0}};

}  // namespace

TEST_CASE("a route is as loud on a further channel as on the main pair" *
          doctest::description("rt")) {
    for (const To to : {To::Strip, To::Key, To::Rack})
        for (const auto tap : {model::Tap::PostFader, model::Tap::PreFader}) {
            // A source's further channel does not go through its fader.
            if (to == To::Rack && tap == model::Tap::PostFader) continue;
            CAPTURE(static_cast<int>(to));
            CAPTURE(static_cast<int>(tap));
            const Linked l(to, tap);
            const bool post = tap == model::Tap::PostFader;
            sameLevel(l.base, true, true);
            // The source's fader and mute, where the route is taken after them.
            sameLevel(l.curved(l.source, "volume", kFades), true, !post);
            sameLevel(l.curved(l.source, "mute", kMutes), true, !post);
            sameLevel(l.modulated(l.source, "volume"), true, true);
            sameLevel(l.with([&](model::EditTxn& t) {
                t.modify<model::Track>(l.source, [](model::Track& x) { x.volumeDb = -9; });
            }),
                      true, true);
            sameLevel(l.with([&](model::EditTxn& t) {
                t.modify<model::Track>(l.source, [](model::Track& x) { x.mute = true; });
            }),
                      !post, !post);
            // The route's own.
            sameLevel(l.curved(l.route, "volume", kFades), true, false);
            sameLevel(l.curved(l.route, "mute", kMutes), true, false);
            if (to == To::Strip) sameLevel(l.modulated(l.route, "volume"), true, true);
            sameLevel(l.with([&](model::EditTxn& t) {
                t.modify<model::Route>(l.route, [](model::Route& x) {
                    x.volumeDb = -9;
                    x.phaseInvert = true;
                });
            }),
                      true, true);
        }
}

TEST_CASE("a send with a sound of its own moves with its source's modulated fader and pan" *
          doctest::description("rt")) {
    const Linked l(To::Strip, model::Tap::PostFader);
    for (const std::string param : {"volume", "pan", "width"}) {
        CAPTURE(param);
        const auto sent = [&](bool inverted, bool moves = true) {
            return l.with([&](model::EditTxn& t) {
                if (moves) l.modulate(t, l.source, param.c_str());
                if (param == "width") {  // of a sound on the right alone
                    engine_fixture::addFx(t, l.source,
                                          effect("com.suppleaudio.test.gain", {3, 1}, {1, 3}));
                    t.modify<model::Track>(
                        l.source, [](model::Track& x) { x.panMode = model::PanMode::Width; });
                }
                t.modify<model::Route>(l.route, [&](model::Route& x) {
                    x.channels = {};
                    x.phaseInvert = inverted;
                });
                // The master hears the strip's pair.
                t.modify<model::FxInstance>(l.base.tracks.find(l.target)->chain.front(),
                                            [](model::FxInstance& x) { x.pins = {}; });
            });
        };
        // As it is, it shares the source's own signal; inverted, it is made apart from it.
        const auto plain = offline(sent(false)).audio.channels;
        auto apart = offline(sent(true)).audio.channels;
        for (auto& channel : apart)
            for (float& x : channel) x = -x;
        const auto still = offline(sent(false, false)).audio.channels;
        CHECK(off(plain[0], still[0]) + off(plain[1], still[1]) > 0.01);
        CHECK(off(apart[0], plain[0]) < 1e-6);
        CHECK(off(apart[1], plain[1]) < 1e-6);
        playsAs(sent(true), offline(sent(true)).audio.channels);
    }
}

TEST_CASE("a solo silences what a route takes to a further channel, but no key" *
          doctest::description("rt")) {
    const auto solo = [](const Linked& l, Id track) {
        return l.with([&](model::EditTxn& t) {
            t.modify<model::Track>(track, [](model::Track& x) { x.solo = model::Solo::On; });
        });
    };
    for (const auto tap : {model::Tap::PostFader, model::Tap::PreFader}) {
        CAPTURE(static_cast<int>(tap));
        // `other` keeps the strip both feed audible, and not the synth.
        const Linked strip(To::Strip, tap);
        sameLevel(solo(strip, strip.other), false, false);
        sameLevel(solo(strip, strip.source), true, true);
        const Linked key(To::Key, tap);
        sameLevel(solo(key, key.target), true, true);
        sameLevel(solo(key, key.other), true, true);
    }
}

TEST_CASE("a VCA moves what a route takes to a further channel" * doctest::description("rt")) {
    for (const To to : {To::Strip, To::Key}) {
        CAPTURE(static_cast<int>(to));
        const Linked l(to, model::Tap::PostFader);
        const auto grouped = [&](double db, bool mute, std::optional<Id> solo) {
            return l.with([&](model::EditTxn& t) {
                model::TrackGroup g;
                g.members = {l.source};
                g.vca = model::Vca{db, mute, false, {}, {}};
                t.create(g);
                if (solo)
                    t.modify<model::Track>(*solo,
                                           [](model::Track& x) { x.solo = model::Solo::On; });
            });
        };
        sameLevel(grouped(-6, false, {}), true, true);
        sameLevel(grouped(-6, true, {}), false, false);
        sameLevel(grouped(-6, false, l.other), to == To::Key, to == To::Key);
    }
}

TEST_CASE("the level of what a route takes to a further channel moves without a step" *
          doctest::description("rt")) {
    const Linked l(To::Strip, model::Tap::PostFader);
    for (const Id moved : {l.source, l.route}) {
        const model::Session quiet = l.with([&](model::EditTxn& t) {
            if (moved == l.route)
                t.modify<model::Route>(moved, [](model::Route& x) { x.mute = true; });
            else
                t.modify<model::Track>(moved, [](model::Track& x) { x.mute = true; });
        });
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}}) {
            CAPTURE(options.anticipative);
            MediaCache media;
            InstancePool pool = makePool();
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = kFrames});
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 96}));
            const auto play = [&](int blocks) {
                for (; blocks > 0; --blocks) {
                    if (options.anticipative) REQUIRE(engine.awaitRendered(96));
                    backend.run(1);
                }
            };
            REQUIRE(engine.load(l.base));
            engine.play();
            play(80);
            REQUIRE(engine.load(quiet));
            play(150);  // past what was rendered ahead
            engine.stop();
            const auto& main = backend.capture().channels[0];
            const auto& further = backend.capture().channels[1];
            CHECK(most(further, 2000, 6000) > 0.05);
            CHECK(most(further, 19200, 22080) == 0);
            double apart = 0;
            for (std::size_t i = 0; i < 22080; ++i)
                apart = std::max(apart, std::fabs(double(main[i]) - double(further[i])));
            CHECK(apart < 1e-6);
        }
    }
}
