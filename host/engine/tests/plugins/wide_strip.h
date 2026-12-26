// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A strip of six channels, each with a sound of its own, for the tests of what effects do past the
// pair (ADR-0020).
#pragma once

#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "plugins/bridge_patience.h"
#include "realtime/realtime_common.h"
#include "supple/engine/offline.h"

namespace wide_strip {

using Channels = std::vector<std::vector<float>>;
using Chain = std::vector<model::FxInstance>;

inline const std::vector<int> kAll{1, 2, 3, 4, 5, 6};
inline constexpr double kSeconds = 0.5;
inline constexpr std::size_t kFrames = 24000;

inline model::FxInstance effect(const char* plugin, std::vector<int> in, std::vector<int> out) {
    model::FxInstance fx = engine_fixture::fxOf(plugin);
    fx.pins.in = std::move(in);
    fx.pins.out = std::move(out);
    return fx;
}
// The gain fixture at -6 dB, 64 samples late, on two channels.
inline model::FxInstance late(std::vector<int> pins) {
    model::FxInstance fx = effect("com.suppleaudio.test.gain", pins, pins);
    fx.patch = json::parse(R"({"schema": "supple.test-gain-patch/1.0",
                               "params": {"gain": -6, "latency": "short"}})")
                   .value();
    return fx;
}

// Three synth tracks, each with a tone of its own, twice as loud on the left, that feed 1/2, 3/4
// and 5/6 of a buss, and `chain` on the buss. The master hears its channels 2 * pair + 1 and + 2,
// which a gain of 1 brings to 1/2 behind the chain. `key`: another strip with the same channels in
// the other order (5, 6, 3, 4, 1, 2), one buss further from the synths.
struct Strip {
    model::Session base;
    Id buss, key;
    std::array<Id, 3> synths;

    explicit Strip(const char* source = "com.suppleaudio.test.sine") {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        for (std::size_t k = 0; k < 3; ++k) {
            synths[k] = engine_fixture::addChannel(t);
            t.modify<model::Track>(synths[k],
                                   [](model::Track& x) { x.parentSend.enabled = false; });
            engine_fixture::addFx(t, synths[k], engine_fixture::fxOf(source));
            engine_fixture::addFx(t, synths[k],
                                  engine_fixture::fxOf("com.suppleaudio.test.mono-split"));
            model::MidiSource notes;
            notes.sequence.ppq = 960;
            notes.sequence.length = 960;
            notes.sequence.notes = {{0, 960, 0, static_cast<std::uint8_t>(57 + 7 * k), 100, 0}};
            model::Take take;
            take.source = t.create(notes);
            model::Item item;
            item.track = synths[k];
            item.length = 1.0;
            item.takes = {t.create(take)};
            item.activeTake = item.takes.front();
            t.create(item);
        }
        for (Id* strip : {&buss, &key}) {
            *strip = engine_fixture::addChannel(t, model::StripType::Buss);
            t.modify<model::Track>(*strip, [](model::Track& x) { x.channels = 6; });
            for (int k = 0; k < 3; ++k) {
                const int pair = strip == &buss ? k : 2 - k;
                route(t, synths[static_cast<std::size_t>(k)], *strip, {1, 2},
                      {2 * pair + 1, 2 * pair + 2});
            }
        }
        t.modify<model::Track>(key, [](model::Track& x) { x.parentSend.enabled = false; });
        base = requireValue(t.commit());
    }
    // Linear, at unity: from before the fader, on the channels alone.
    static Id route(model::EditTxn& t, Id from, Id to, std::vector<int> out, std::vector<int> in) {
        model::Route r;
        r.from.track = from;
        r.to.track = to;
        r.tap = model::Tap::PreFader;
        r.channels = {std::move(out), std::move(in)};
        return t.create(r);
    }
    model::Session with(const Chain& chain, int pair = 0) const {
        model::EditTxn t(base, base.version + 1);
        for (const model::FxInstance& fx : chain) engine_fixture::addFx(t, buss, fx);
        engine_fixture::addFx(
            t, buss, effect("com.suppleaudio.test.gain", {2 * pair + 1, 2 * pair + 2}, {1, 2}));
        return requireValue(t.commit());
    }
};

inline OfflineResult offline(const model::Session& s, InstancePool&& pool = makePool()) {
    auto r = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = kSeconds}));
    CHECK(pool.failedErrors().empty());
    return r;
}
// The strip's six channels behind `chain`, without a warning.
inline Channels heard(const Strip& strip, const Chain& chain) {
    Channels out;
    for (int pair = 0; pair < 3; ++pair) {
        auto r = offline(strip.with(chain, pair));
        for (const auto& w : r.warnings) MESSAGE(w);
        CHECK(r.warnings.empty());
        for (auto& channel : r.audio.channels) out.push_back(std::move(channel));
    }
    return out;
}

// What the first synth's track plays with `chain` instead of its own on six channels, its
// channels `from` and the next at the master.
inline Channels onSynth(const Chain& chain, int from) {
    const Strip strip;
    model::EditTxn t(strip.base, strip.base.version + 1);
    const Id track = strip.synths[0];
    const std::vector<Id> old = strip.base.tracks.find(track)->chain;
    t.modify<model::Track>(track, [](model::Track& x) {
        x.channels = 6;
        x.chain.clear();
        x.parentSend.enabled = true;
    });
    for (Id fx : old) t.remove<model::FxInstance>(fx);
    t.modify<model::Track>(strip.buss, [](model::Track& x) { x.parentSend.enabled = false; });
    for (const model::FxInstance& fx : chain) engine_fixture::addFx(t, track, fx);
    engine_fixture::addFx(t, track, effect("com.suppleaudio.test.gain", {from, from + 1}, {1, 2}));
    auto r = offline(requireValue(t.commit()));
    for (const auto& w : r.warnings) MESSAGE(w);
    CHECK(r.warnings.empty());
    return std::move(r.audio.channels);
}

// `s` in both executors, to the sample what `rendered` is. `edit`, played from the start: `s` takes
// its place after a tenth of a second. What follows once the plug-ins that need it have started
// again, and what was rendered ahead has been played, is compared. `errors`: how many plug-ins fail
// meanwhile, before what is compared.
inline void playsAs(const model::Session& s, const Channels& rendered,
                    const model::Session* edit = nullptr, std::uint64_t errors = 0) {
    constexpr std::uint32_t kBlock = 96;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}}) {
        CAPTURE(options.anticipative);
        MediaCache media;
        InstancePool pool = makePool();
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = kFrames + 4096});
        Engine engine(pool, media, engine::test::patient(options));
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock}));
        const auto play = [&](std::int64_t frames) {
            for (std::int64_t left = frames / kBlock; left > 0; --left) {
                if (options.anticipative) REQUIRE(engine.awaitRendered(kBlock));
                backend.run(1);
                if (edit) engine.service();
            }
        };
        REQUIRE(engine.load(edit ? *edit : s));
        engine.play();
        const std::int64_t before = edit ? 4800 : 0;
        play(before);
        if (edit) REQUIRE(engine.load(s));
        play(static_cast<std::int64_t>(kFrames) + 4032 - before);
        CHECK(engine.bridgeLateCycles() == 0);
        CHECK(engine.processErrors() == errors);
        CHECK(pool.failedErrors().size() == errors);
        for (const auto& fx : s.fx) {
            const host::Instance* in = pool.find(fx.id);
            REQUIRE(in);
            CHECK(in->sampleRate() == 48000.0 * fx.value->oversampling);
        }
        engine.stop();
        const std::size_t latency = engine.outputLatency();
        const std::size_t from = edit || errors ? 19200 : 0;
        for (std::size_t c : {0u, 1u}) {
            const std::vector<float> tail(rendered[c].begin() + static_cast<std::ptrdiff_t>(from),
                                          rendered[c].end());
            CHECK(maxDiff(backend.capture().channels[c], latency + from, tail, tail.size()) == 0.0);
        }
    }
}

// How far `a` is from `gain` times `b` at most, from frame `from` on.
inline double off(const std::vector<float>& a, const std::vector<float>& b, double gain = 1,
                  std::size_t from = 0) {
    REQUIRE(a.size() == b.size());
    double most = 0;
    for (std::size_t i = from; i < a.size(); ++i)
        most = std::max(most, std::fabs(double(a[i]) - gain * double(b[i])));
    return most;
}

}  // namespace wide_strip
