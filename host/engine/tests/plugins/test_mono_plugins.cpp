// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plug-ins whose main ports are no pair (ADR-0020): a mono one meets the engine's stereo pair in
// the host, a wider one plays its first two channels and those its pins connect, and one without
// an output only hears, alike in process and bridged, offline and in both executors.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "engine_fixture.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

namespace {

using engine::test::patient;

// Every effect of `s` moved to `isolation`.
model::Session isolatedAs(const model::Session& s, model::Isolation isolation) {
    model::EditTxn t(s, s.version + 1);
    for (const auto& entry : s.fx)
        t.modify<model::FxInstance>(entry.id, [&](auto& f) { f.isolation = isolation; });
    return t.commit().value();
}

// `s` with `more` appended to its first channel's chain.
model::Session withChain(model::Session s, std::initializer_list<const char*> more) {
    model::EditTxn t(s, s.version + 1);
    const Id track = s.tracks.find(kMaster)->children.front();
    for (const char* plugin : more) {
        model::FxInstance fx;
        fx.plugin.id = plugin;
        const Id f = t.create(fx);
        t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(f); });
    }
    return t.commit().value();
}

// Plays `s` live for two seconds and compares both channels with `offline`.
void playsAsOffline(const model::Session& s, const OfflineResult& offline,
                    const EngineOptions& options, InstancePool&& pool) {
    INFO("anticipative " << options.anticipative << ", workers " << options.workers);
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000 * 2 + 4096});
    Engine engine(pool, media, patient(options));
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 96}));
    REQUIRE(engine.load(s));
    engine.play();
    if (options.anticipative)
        runAhead(engine, backend, (48000 * 2 + 4096) / 96, 96);
    else
        backend.run((48000 * 2 + 4096) / 96);
    CHECK(engine.bridgeLateCycles() == 0);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    CHECK(pool.failedErrors().empty());
    const auto& cap = backend.capture();
    const std::uint32_t L = engine.outputLatency();
    CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
    CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 96000) == 0.0);
}

float peak(const std::vector<float>& v) {
    float out = 0;
    for (float x : v) out = std::max(out, std::fabs(x));
    return out;
}

}  // namespace

TEST_CASE("mono plug-ins: each width meets the stereo pair, live as offline, bridged as not" *
          doctest::description("rt")) {
    // Two synth tracks. The first: the sine into mono in / stereo out (left y,
    // right y / 2), mono in and out (hears the mean of the two), then stereo in
    // / mono out (0.75 left + 0.25 right): its output is the same on both
    // sides. The second: the sine into mono in / stereo out alone, so the
    // master's sides differ.
    const model::Session base =
        withChain(synthSession(-3.0, "com.suppleaudio.test.mono-split", 2),
                  {"com.suppleaudio.test.mono-tremolo", "com.suppleaudio.test.mono-sum"});
    host::setBridgeExecutable(BRIDGE_PATH);
    std::optional<std::vector<float>> inProcess;
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge,
                           model::Isolation::Dedicated}) {
        CAPTURE(isolation);
        const model::Session s = isolatedAs(base, isolation);
        auto pool = makePool();
        auto offline = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
        CHECK(offline.warnings.empty());
        CHECK(pool.failedErrors().empty());
        CHECK(peak(offline.audio.channels[0]) > 0.05f);
        CHECK(offline.audio.channels[0] != offline.audio.channels[1]);
        // Bridged, the same samples as in process.
        if (!inProcess)
            inProcess = offline.audio.channels[0];
        else
            CHECK(offline.audio.channels[0] == *inProcess);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}})
            playsAsOffline(s, offline, options, makePool());
    }
}

TEST_CASE("mono plug-ins: a mono output is both sides; a mono input hears the mean") {
    // Track 1 alone: after mono-sum (mono out) the strip's two sides are one.
    const model::Session s =
        withChain(synthSession(0.0, "com.suppleaudio.test.mono-split"),
                  {"com.suppleaudio.test.mono-tremolo", "com.suppleaudio.test.mono-sum"});
    auto pool = makePool();
    auto mono = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}));
    CHECK(peak(mono.audio.channels[0]) > 0.05f);
    CHECK(mono.audio.channels[0] == mono.audio.channels[1]);
    // The split alone: right is half of left, so the split ran in mono on the
    // sine's identical sides and its stereo output reached the strip whole.
    auto split = makePool();
    auto halves = requireValue(renderOffline(synthSession(0.0, "com.suppleaudio.test.mono-split"),
                                             split, {.startSeconds = 0, .endSeconds = 1.0}));
    const auto& l = halves.audio.channels[0];
    const auto& r = halves.audio.channels[1];
    CHECK(peak(l) > 0.05f);
    double worst = 0;
    for (std::size_t i = 0; i < l.size(); ++i)
        worst = std::max(worst, std::fabs(double(r[i]) - 0.5 * double(l[i])));
    CHECK(worst < 1e-6);
}

TEST_CASE("mono plug-ins: a VST3 that settles on mono plays live as offline, bridged too" *
          doctest::description("rt")) {
    auto found = requireValue(host::scan(std::span<const std::filesystem::path>(&kVst3Fixture, 1)));
    const auto it = std::find_if(found.begin(), found.end(), [](const host::PluginInfo& p) {
        return p.name == "Test VST3 Mono Adapter";
    });
    REQUIRE(it != found.end());
    host::setBridgeExecutable(BRIDGE_PATH);
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
        CAPTURE(isolation);
        const model::Session s = isolatedAs(synthSession(-3.0, it->id.c_str()), isolation);
        auto pool = makeVstPool();
        auto offline = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
        CHECK(offline.warnings.empty());
        CHECK(peak(offline.audio.channels[0]) > 0.05f);
        CHECK(offline.audio.channels[0] == offline.audio.channels[1]);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}})
            playsAsOffline(s, offline, options, makeVstPool());
    }
}

TEST_CASE("mono plug-ins: take FX and a rack's plug-in module" * doctest::description("rt")) {
    SUBCASE("take FX: live as offline") {
        // The synth session's chain moved into its take, a mono tremolo after the sine.
        const model::Session chained =
            withChain(synthSession(-3.0), {"com.suppleaudio.test.mono-tremolo"});
        model::EditTxn t(chained, chained.version + 1);
        const Id track = chained.tracks.find(kMaster)->children.front();
        Id take;
        for (const auto& e : chained.takes) take = e.id;
        const auto chain = chained.tracks.find(track)->chain;
        t.modify<model::Track>(track, [](model::Track& x) { x.chain.clear(); });
        t.modify<model::Take>(take, [&](model::Take& x) { x.chain = chain; });
        const model::Session s = t.commit().value();
        auto pool = makePool();
        auto offline = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
        CHECK(offline.warnings.empty());
        CHECK(peak(offline.audio.channels[0]) > 0.05f);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
            playsAsOffline(s, offline, options, makePool());
    }
    SUBCASE("a plug-in module hears the mean and plays both sides") {
        // Transport's `playing` (1) into In L only (In R follows it): the mono
        // tremolo hears 1, so Out L and Out R are its gain, 0.5 at a trough.
        model::Project project;
        project.setConsole9(false);
        model::EditTxn t(model::Session::create(project), 1);
        model::Track tr;
        tr.parent = kMaster;
        const Id channel = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(channel); });
        const Id rack = t.create(model::Rack{channel, ""});
        auto module = [&](std::string_view type, std::optional<Id> fx = std::nullopt) {
            model::RackModule m;
            m.rack = rack;
            m.type = std::string(type);
            m.version = "1.0.0";
            m.fx = fx;
            return t.create(m);
        };
        const Id transport = module("com.suppleaudio.rack.transport");
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.mono-tremolo";
        const Id tremolo = module(model::kPluginModule, t.create(fx));
        const Id out = module("com.suppleaudio.rack.out");
        t.create(model::Cable{{transport, "playing"}, {tremolo, "in_l"}, std::nullopt, ""});
        t.create(model::Cable{{tremolo, "out_l"}, {out, "l"}, std::nullopt, ""});
        t.create(model::Cable{{tremolo, "out_r"}, {out, "r"}, std::nullopt, ""});
        model::Route listen;
        listen.from.module = out;
        listen.to.track = channel;
        const Id route = t.create(listen);
        t.modify<model::Track>(channel, [&](model::Track& x) { x.record.input = route; });
        const model::Session s = t.commit().value();
        auto pool = makePool();
        auto offline = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 0.5}));
        for (const auto& w : offline.warnings) MESSAGE(w);
        CHECK(offline.warnings.empty());
        const auto& l = offline.audio.channels[0];
        const auto& r = offline.audio.channels[1];
        CHECK(l == r);
        CHECK(double(l[7200]) == doctest::Approx(0.5).epsilon(1e-3));
        CHECK(double(l[12000]) == doctest::Approx(1.0).epsilon(1e-3));
    }
}

TEST_CASE("a plug-in wider than the pair plays its first two channels, bridged too" *
          doctest::description("rt")) {
    // After a split, whose two sides differ: what the wide one plays is what its narrow
    // counterpart does with the pair.
    host::setBridgeExecutable(BRIDGE_PATH);
    struct Pair {
        const char *wide, *narrow, *missing;
    };
    for (const Pair& x : {Pair{"com.suppleaudio.test.quad-out", "com.suppleaudio.test.mono-sum",
                               "uses 2 of 4 output channels"},
                          Pair{"com.suppleaudio.test.surround", "com.suppleaudio.test.tremolo",
                               "uses 2 of 6 channels"}})
        for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
            CAPTURE(x.wide);
            CAPTURE(isolation);
            const model::Session base = synthSession(-3.0, "com.suppleaudio.test.mono-split");
            auto narrowPool = makePool();
            const auto narrow =
                requireValue(renderOffline(isolatedAs(withChain(base, {x.narrow}), isolation),
                                           narrowPool, {.startSeconds = 0, .endSeconds = 2.0}));
            CHECK(narrow.warnings.empty());
            CHECK(peak(narrow.audio.channels[0]) > 0.05f);
            const model::Session s = isolatedAs(withChain(base, {x.wide}), isolation);
            auto pool = makePool();
            const auto wide =
                requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
            REQUIRE(wide.warnings.size() == 1);
            CHECK(wide.warnings[0].find("engine.layout") != std::string::npos);
            CHECK(wide.warnings[0].find(x.missing) != std::string::npos);
            CHECK(wide.audio.channels[0] == narrow.audio.channels[0]);
            CHECK(wide.audio.channels[1] == narrow.audio.channels[1]);
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}})
                playsAsOffline(s, wide, options, makePool());
        }
}

TEST_CASE("pins connect a wide plug-in's further channels to the strip's" *
          doctest::description("rt")) {
    // A tone reaches 3/4 of a strip of six channels, whose effect works there; a buss hears that
    // pair alone. The surround fixture puts out half of what it makes of those channels, so what
    // the tremolo makes of them as its main pair is twice that.
    host::setBridgeExecutable(BRIDGE_PATH);
    const model::Session base = synthSession(-3.0, "com.suppleaudio.test.mono-split");
    const Id synth = base.tracks.find(kMaster)->children.front();
    const auto build = [&](const char* plugin, std::vector<int> in, std::vector<int> out,
                           model::Isolation isolation = model::Isolation::InProcess,
                           double wet = 1.0, bool bypass = false) {
        model::EditTxn t(base, base.version + 1);
        t.modify<model::Track>(synth, [](model::Track& x) { x.parentSend.enabled = false; });
        const Id wide = engine_fixture::addChannel(t, model::StripType::Buss);
        t.modify<model::Track>(wide, [](model::Track& x) {
            x.parentSend.enabled = false;
            x.channels = 6;
        });
        model::FxInstance fx = engine_fixture::fxOf(plugin);
        fx.pins.in = std::move(in);
        fx.pins.out = std::move(out);
        fx.isolation = isolation;
        fx.wet = 100 * wet;
        fx.bypass = bypass;
        engine_fixture::addFx(t, wide, fx);
        const Id heard = engine_fixture::addChannel(t, model::StripType::Buss);
        const auto send = [&](Id from, Id to, std::vector<int> sent, std::vector<int> received) {
            model::Route r;
            r.from.track = from;
            r.to.track = to;
            r.channels = {std::move(sent), std::move(received)};
            t.create(r);
        };
        send(synth, wide, {1, 2}, {3, 4});
        send(wide, heard, {3, 4}, {1, 2});
        return requireValue(t.commit());
    };
    const auto played = [](const model::Session& s) {
        auto pool = makePool();
        auto r = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
        for (const auto& w : r.warnings) CHECK(w.find("engine.layout") != std::string::npos);
        CHECK(pool.failedErrors().empty());
        return r;
    };
    constexpr const char* kWide = "com.suppleaudio.test.surround";
    constexpr const char* kPair = "com.suppleaudio.test.tremolo";
    const auto narrow = played(build(kPair, {3, 4}, {3, 4}));
    const auto dry = played(build(kPair, {}, {}));  // it works on 1/2, which are silent
    CHECK(peak(narrow.audio.channels[1]) > 0.02f);
    CHECK(narrow.audio.channels[0] != narrow.audio.channels[1]);
    CHECK(narrow.audio.channels[0] != dry.audio.channels[0]);
    // How far a render is from `wet` of the effect's output over the rest of what was there.
    const auto off = [&](const OfflineResult& r, double wet) {
        double worst = 0;
        for (std::size_t c : {0u, 1u})
            for (std::size_t i = 0; i < r.audio.channels[c].size(); ++i)
                worst = std::max(worst, std::fabs(double(r.audio.channels[c][i]) -
                                                  (0.5 * wet * double(narrow.audio.channels[c][i]) +
                                                   (1 - wet) * double(dry.audio.channels[c][i]))));
        return worst;
    };
    const std::vector<int> all{1, 2, 3, 4, 5, 6};
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
        CAPTURE(isolation);
        for (const double wet : {1.0, 0.25}) {
            CAPTURE(wet);
            const model::Session s = build(kWide, all, all, isolation, wet);
            const auto offline = played(s);
            CHECK(offline.warnings.empty());  // every channel has its pin
            CHECK(off(offline, wet) < 1e-6);
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}})
                playsAsOffline(s, offline, options, makePool());
        }
        CHECK(off(played(build(kWide, all, all, isolation, 1.0, true)), 0) == 0);
        // Its inputs 3 and 4 swapped sides: so are what they put out.
        const auto crossed = played(build(kWide, {1, 2, 4, 3}, {1, 2, 4, 3}, isolation));
        CHECK(crossed.audio.channels == played(build(kWide, all, all, isolation)).audio.channels);
        // No pin, or 0: silence comes in, or the strip's channel stays as it is.
        const auto deaf = played(build(kWide, {}, all, isolation));
        CHECK(deaf.warnings.size() == 1);
        CHECK(std::max(peak(deaf.audio.channels[0]), peak(deaf.audio.channels[1])) == 0);
        const auto left = played(build(kWide, {1, 2, 3}, all, isolation));
        CHECK(peak(left.audio.channels[0]) > 0.02f);
        CHECK(peak(left.audio.channels[1]) == 0);
        const auto unheard = played(build(kWide, all, {1, 2, 0, 0, 5, 6}, isolation));
        CHECK(unheard.audio.channels == dry.audio.channels);
    }
}

TEST_CASE("bypass fades every channel that an effect's pins reach, out and in" *
          doctest::description("rt")) {
    // What each side of a strip's three pairs gets never changes, so any step in what is heard of
    // them is the effect's coming or going.
    const engine_fixture::ProcessTempDir folder("supple-pinned-bypass-", true);
    const std::array<float, 2> level{.5f, -.25f};
    audio::AudioData constant;
    constant.sampleRate = 48000;
    for (const float x : level) constant.channels.emplace_back(48000, x);
    REQUIRE(audio::writeWav(folder.path / "media" / "constant.wav", constant));
    const auto build = [&](const char* plugin, const model::PinMap& pins, double wet, int first) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        const auto strip = [&](model::StripType type, int channels, bool heard) {
            const Id track = engine_fixture::addChannel(t, type);
            t.modify<model::Track>(track, [&](model::Track& x) {
                x.parentSend.enabled = heard;
                x.channels = channels;
            });
            return track;
        };
        const auto send = [&](Id from, Id to, int out, int in) {
            model::Route r;
            r.from.track = from;
            r.to.track = to;
            r.channels = {{out, out + 1}, {in, in + 1}};
            t.create(r);
        };
        const Id source = strip(model::StripType::Channel, 2, false);
        model::Take take;
        take.source = t.create(model::MediaSource{"constant.wav", "", "wav", 48000, 2, 48000});
        const Id played = t.create(take);
        model::Item item;
        item.track = source;
        item.length = 2;
        item.takes = {played};
        item.activeTake = played;
        t.create(item);
        const Id wide = strip(model::StripType::Buss, 6, false);
        for (const int pair : {1, 3, 5}) send(source, wide, 1, pair);
        model::FxInstance fx = engine_fixture::fxOf(plugin);
        fx.pins = pins;
        fx.wet = wet;
        engine_fixture::addFx(t, wide, fx);
        send(wide, strip(model::StripType::Buss, 2, true), first, 1);
        return requireValue(t.commit());
    };
    constexpr std::uint32_t kBlock = 256;
    constexpr std::size_t kOff = 28 * kBlock, kOn = 40 * kBlock, kEnd = 76 * kBlock;
    // What is heard while the effect is bypassed at kOff and comes back at kOn, by its switch or by
    // an envelope on it.
    const auto switched = [&](model::Session s, bool drawn = false) {
        auto [pool, media, backend, engine] = ManualRig(
            kInCallback, {.sampleRate = 48000, .blockSize = kBlock}, {.captureFrames = kEnd});
        const auto set = [&](bool bypass) {
            if (drawn) return;
            model::EditTxn t(s, s.version + 1);
            for (const auto& fx : s.fx)
                t.modify<model::FxInstance>(fx.id, [&](auto& x) { x.bypass = bypass; });
            s = requireValue(t.commit());
            REQUIRE(engine.load(s, folder.path));
        };
        if (drawn) {
            model::EditTxn t(s, s.version + 1);
            for (const auto& fx : s.fx) {
                model::Envelope env;
                env.target = {fx.id, std::string(model::kBypassParam)};
                env.timebase = model::Timebase::Time;
                for (const auto& [at, value] :
                     {std::pair{0., 0.}, {double(kOff) / 48000, 1.}, {double(kOn) / 48000, 0.}})
                    env.points.push_back({at, value, model::PointShape::Square});
                t.create(env);
            }
            s = requireValue(t.commit());
        }
        REQUIRE(engine.load(s, folder.path));
        engine.play();
        backend.run(kOff / kBlock);
        set(true);
        backend.run((kOn - kOff) / kBlock);
        set(false);
        backend.run((kEnd - kOn) / kBlock);
        engine.stop();
        CHECK(pool.failedErrors().empty());
        return backend.capture().channels;
    };
    const auto check = [&](const std::vector<std::vector<float>>& heard) {
        for (const std::size_t side : {0u, 1u}) {
            CAPTURE(side);
            const auto& x = heard[side];
            float step = 0;
            for (std::size_t i = kOff - kBlock; i < kEnd; ++i)
                step = std::max(step, std::fabs(x[i] - x[i - 1]));
            CHECK(step < .003f);
            CHECK(x[kOn - 1] == level[side]);
            CHECK(std::fabs(x[kOff - 1] - level[side]) > .05f);
            CHECK(std::fabs(x[kEnd - 1] - level[side]) > .05f);
        }
    };
    constexpr const char* kWide = "com.suppleaudio.test.surround";
    const std::vector<int> all{1, 2, 3, 4, 5, 6};
    model::PinMap pins;
    const auto unpinned = switched(build(kWide, pins, 100, 1));
    check(unpinned);
    pins.in = pins.out = all;
    CHECK(switched(build(kWide, pins, 100, 1)) == unpinned);
    for (const double wet : {100., 40.})
        for (const int first : {3, 5}) {
            CAPTURE(wet);
            CAPTURE(first);
            for (const bool drawn : {false, true})
                check(switched(build(kWide, pins, wet, first), drawn));
        }
    // Its pins change sides, so that its dry signal is not what bypass lets through.
    pins.in = {1, 2};
    pins.out = {2, 1};
    for (const double wet : {100., 40., 0.}) {
        CAPTURE(wet);
        for (const bool drawn : {false, true})
            check(switched(build("com.suppleaudio.test.tremolo", pins, wet, 1), drawn));
    }
    // An instrument's outputs past its main one take the place of what their channels had.
    pins.in.clear();
    pins.out = all;
    for (const int first : {1, 3}) {
        CAPTURE(first);
        for (const bool drawn : {false, true})
            check(switched(build("com.suppleaudio.test.multiout", pins, 100, first), drawn));
    }
}

TEST_CASE("a plug-in without an output hears the track, and the audio passes it, delayed" *
          doctest::description("rt")) {
    // The meter reports a latency: its track stays in time with the other one only when what
    // passes it is held back as long.
    host::setBridgeExecutable(BRIDGE_PATH);
    // Six decibels less on the left alone: the sides differ, and unlike the tremolos this one
    // does not count frames, so it does the same to a track that plays ahead of the others.
    const model::Session base = [] {
        const model::Session s = synthSession(-3.0, "com.suppleaudio.test.gain", 2);
        model::EditTxn t(s, s.version + 1);
        for (const Id track : s.tracks.find(kMaster)->children)
            t.modify<model::Track>(track, [](model::Track& x) { x.channels = 4; });
        for (const auto& entry : s.fx)
            if (entry.value->plugin.id == "com.suppleaudio.test.gain")
                t.modify<model::FxInstance>(entry.id, [](model::FxInstance& fx) {
                    fx.patch = requireValue(json::parse(
                        R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":-6}})"));
                    fx.pins.out = {1, 3};  // its right side goes where nobody hears it
                });
        return requireValue(t.commit());
    }();
    auto plainPool = makePool();
    const auto plain =
        requireValue(renderOffline(base, plainPool, {.startSeconds = 0, .endSeconds = 2.0}));
    for (const char* id : {"com.suppleaudio.test.meter", "com.suppleaudio.test.remote"})
        for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
            CAPTURE(id);
            CAPTURE(isolation);
            const model::Session s = isolatedAs(withChain(base, {id}), isolation);
            const Id fx = s.tracks.find(s.tracks.find(kMaster)->children.front())->chain.back();
            auto pool = makePool();
            const auto offline =
                requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}));
            CHECK(offline.warnings.empty());
            CHECK(offline.audio.channels[0] == plain.audio.channels[0]);
            CHECK(offline.audio.channels[1] == plain.audio.channels[1]);
            auto* in = pool.find(fx);
            REQUIRE(in);
            const bool meter = std::string_view(id).ends_with("meter");
            const double left = *in->paramValue(0), right = *in->paramValue(1);
            CHECK(right == doctest::Approx(1.99526 * left));  // as the gain leaves the two sides
            CHECK((left > 0.05) == meter);
            CHECK(*in->paramValue(2) > 0);  // the blocks it was given
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}})
                playsAsOffline(s, offline, options, makePool());
        }
}

TEST_CASE("a plug-in without an output stops when it is bypassed" * doctest::description("rt")) {
    const model::Session s = synthSession(-3.0, "com.suppleaudio.test.meter");
    const Id fx = s.tracks.find(s.tracks.find(kMaster)->children.front())->chain.back();
    model::EditTxn t(s, s.version + 1);
    t.modify<model::FxInstance>(fx, [](model::FxInstance& x) { x.bypass = true; });
    const model::Session bypassed = t.commit().value();
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    Engine engine(pool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 96}));
    REQUIRE(engine.load(s));
    engine.play();
    backend.run(50);
    auto* in = pool.find(fx);
    REQUIRE(in);
    CHECK(*in->paramValue(2) > 0);
    REQUIRE(engine.load(bypassed));
    backend.run(50);  // the change is taken
    const double blocks = *in->paramValue(2);
    backend.run(50);
    CHECK(*in->paramValue(2) == blocks);
    engine.stop();
}
