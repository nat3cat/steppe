// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// NaN and infinity on the live audio path: what a stage hears, and what its
// resamplers make of a finite signal at float's limit, is zeroed before its
// plug-in, resamplers or delay lines keep any (no fault of the plug-in's);
// what the plug-in itself plays invalid is checked as it played it, before
// pins, resamplers or the wet/dry mix could hide it.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <supple/engine/realtime.h>
#include <supple/host/instance.h>

#include "realtime/realtime_common.h"
#include "realtime/sample_safety.h"

namespace {

constexpr std::uint32_t kBlock = 128;
constexpr std::int64_t kFrames = 8192;
constexpr float kMax = std::numeric_limits<float>::max();
constexpr const char* kPass = "com.suppleaudio.test.crash";     // mode 0: passes audio through
constexpr const char* kKeyMix = "com.suppleaudio.test.keymix";  // out = main + key
constexpr const char* kGain = "com.suppleaudio.test.gain";

// What the device feeds over [from, to): NaN on the left and infinities of
// both signs on the right, or, with `loud`, that finite value on the right.
// Elsewhere a slow sine on each side.
struct Feed {
    std::int64_t from = 0, to = 0;
    float loud = 0.0f;
};
float fed(std::uint32_t channel, std::int64_t f, const Feed& feed) {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    if (f >= feed.from && f < feed.to) {
        if (feed.loud != 0.0f) {
            if (channel == 1) return feed.loud;
        } else {
            return channel == 0 ? std::numeric_limits<float>::quiet_NaN() : f % 2 ? kInf : -kInf;
        }
    }
    return static_cast<float>(channel == 0 ? 0.5 * std::sin(double(f) * 0.01)
                                           : -0.25 * std::sin(double(f) * 0.013));
}

// A track under the master; `monitored`, it monitors device inputs 1/2.
Id addTrack(model::EditTxn& t, const char* name, bool monitored = true) {
    model::Track tr;
    tr.name = name;
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
    if (!monitored) return track;
    model::Route r;
    r.from.hwChannels = std::vector<int>{1, 2};
    r.to.track = track;
    const Id in = t.create(r);
    t.modify<model::Track>(track, [&](model::Track& x) {
        x.record.input = in;
        x.record.monitor = model::Monitor::On;
        x.record.armed = true;
    });
    return track;
}

// `plugin`, in process, as `edit` sets it up.
Id createFx(model::EditTxn& t, const char* plugin,
            const std::function<void(model::FxInstance&)>& edit) {
    model::FxInstance fx;
    fx.plugin.id = plugin;
    fx.isolation = model::Isolation::InProcess;
    if (edit) edit(fx);
    return t.create(fx);
}
// The same at the end of `track`'s chain.
Id addFx(model::EditTxn& t, Id track, const char* plugin,
         const std::function<void(model::FxInstance&)>& edit = {}) {
    const Id id = createFx(t, plugin, edit);
    t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(id); });
    return id;
}

// The same in a rack on its own channel, between the rack's In and Out:
// `source` sends to the In pre-fader (its own output muted).
Id addRackFx(model::EditTxn& t, Id source, const char* plugin,
             const std::function<void(model::FxInstance&)>& edit) {
    t.modify<model::Track>(source, [](model::Track& x) { x.mute = true; });
    const Id channel = addTrack(t, "Rack", false);
    const Id rack = t.create(model::Rack{channel, ""});
    const auto module = [&](std::string_view type, std::optional<Id> fx = std::nullopt) {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        m.fx = fx;
        return t.create(m);
    };
    const Id fx = createFx(t, plugin, edit);
    const Id in = module(model::kInModule), out = module(model::kOutModule);
    const Id host = module(model::kPluginModule, fx);
    for (const char* side : {"l", "r"}) {
        t.create(model::Cable{{in, side}, {host, std::string("in_") + side}, std::nullopt, ""});
        t.create(model::Cable{{host, std::string("out_") + side}, {out, side}, std::nullopt, ""});
    }
    model::Route send;
    send.from.track = source;
    send.to.module = in;
    send.tap = model::Tap::PreFader;
    t.create(send);
    model::Route listen;
    listen.from.module = out;
    listen.to.track = channel;
    const Id route = t.create(listen);
    t.modify<model::Track>(channel, [&](model::Track& x) { x.record.input = route; });
    return fx;
}

struct Built {
    model::Session session;
    std::vector<Id> fx;  // the plug-ins a run reports on
};

struct Played {
    audio::AudioData out;
    std::uint64_t errors = 0, nonfinite = 0;
    std::uint32_t latency = 0;
    std::vector<host::Instance::ProcessFault> faults;  // as the run left them
    std::vector<bool> processing;
    std::vector<std::pair<Id, std::string>> failures;  // codes, once serviced
};

// `kFrames` played live in the callback, monitored from the device.
Played play(const Built& built, const Feed& feed) {
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual,
                          .captureFrames = kFrames,
                          .input = [feed](float* const* in, std::uint32_t channels, std::uint32_t n,
                                          std::int64_t frame) {
                              for (std::uint32_t ch = 0; ch < channels && ch < 2; ++ch)
                                  for (std::uint32_t i = 0; i < n; ++i)
                                      in[ch][i] = fed(ch, frame + i, feed);
                          }});
    Engine engine(pool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2}));
    REQUIRE(engine.load(built.session));
    engine.play();
    backend.run(kFrames / kBlock);
    Played out;
    out.errors = engine.processErrors();
    out.nonfinite = engine.deadlines().nonfinite;
    out.latency = engine.outputLatency();
    for (const Id id : built.fx) {
        const host::Instance* instance = pool.find(id);
        REQUIRE(instance != nullptr);
        out.faults.push_back(instance->processFault());
        out.processing.push_back(instance->processing());
    }
    engine.service();
    for (const auto& [id, error] : pool.failedErrors()) out.failures.emplace_back(id, error.code);
    engine.stop();
    out.out = backend.capture();
    REQUIRE(out.out.channels.size() == 2);
    REQUIRE(out.out.frames() >= static_cast<std::size_t>(kFrames));
    return out;
}

// No plug-in quarantined, failed or stopped: the invalid samples were not theirs.
void checkHealthy(const Played& run) {
    CHECK(std::count(run.faults.begin(), run.faults.end(), host::Instance::ProcessFault::None) ==
          static_cast<std::ptrdiff_t>(run.faults.size()));
    CHECK(std::count(run.processing.begin(), run.processing.end(), true) ==
          static_cast<std::ptrdiff_t>(run.processing.size()));
    CHECK(run.failures.empty());
}

// Every output sample finite, and some audible over [from, kFrames).
void checkPlaying(const Played& run, std::int64_t from) {
    for (const auto& x : run.out.channels) {
        const auto end = x.begin() + kFrames;
        CHECK(std::all_of(x.begin(), end, [](float v) { return std::isfinite(v); }));
        CHECK(std::any_of(x.begin() + from, end, [](float v) { return std::fabs(v) > 0.01f; }));
    }
}

// The fed run against the clean one: finite from the first block, different
// while the fed span was heard, and the same, bit for bit, from `from` on.
void compare(const Played& got, const Played& want, std::int64_t from) {
    CHECK(got.latency == want.latency);
    REQUIRE(from + 1024 <= kFrames);
    checkPlaying(got, from);
    bool heard = false;
    for (std::size_t ch = 0; ch < 2; ++ch) {
        CAPTURE(ch);
        const auto g = got.out.channels[ch].begin(), w = want.out.channels[ch].begin();
        heard |= !std::equal(g, g + from, w);
        CHECK(std::equal(g + from, g + kFrames, w + from));
    }
    CHECK(heard);
}

// Past the span's last block, the latency (twice: the stage's and its dry
// path's or delays') and the resamplers' history.
std::int64_t settled(const Feed& feed, std::uint32_t latency) {
    return (feed.to + kBlock - 1) / kBlock * kBlock + 2 * std::int64_t{latency} + 512;
}

}  // namespace

TEST_CASE("narrowing to float zeroes only what float cannot represent") {
    using engine::detail::narrowFinite;
    const double max = static_cast<double>(kMax);
    std::uint32_t bad = 0;
    // Under half a step past the largest float rounds to it, kept: no clamping.
    CHECK(narrowFinite(max + std::ldexp(1.0, 102), bad) == kMax);
    CHECK(narrowFinite(-max, bad) == -kMax);
    CHECK(narrowFinite(1e-45, bad) == static_cast<float>(1e-45));  // a denormal
    CHECK(bad == 0);
    CHECK(narrowFinite(max * 1.01, bad) == 0.0f);
    CHECK(narrowFinite(-max * 1.01, bad) == 0.0f);
    CHECK(narrowFinite(std::numeric_limits<double>::quiet_NaN(), bad) == 0.0f);
    CHECK(bad == 3);
}

TEST_CASE("an effect keyed from auxiliary channels fed NaN or infinity stays healthy and recovers" *
          doctest::description("rt")) {
    // A monitored source sends its pre-FX input (unscrubbed: its own stage
    // zeroes only its path) to channels 3/4 of a 4-channel buss. There a key
    // mix keys from 3/4 (pinned: reads them too), then a gain at 50% wet with
    // 64 frames of latency, whose dry path and channel delays keep time. The
    // key mix zeroes the key and channels it hears, counted once; the gain
    // after it hears none, and nothing invalid reaches the output's last line.
    for (const bool pinned : {false, true}) {
        CAPTURE(pinned);
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        Built built;
        const Id source = addTrack(t, "Source");
        built.fx.push_back(addFx(t, source, kPass));
        model::Track bus;
        bus.type = model::StripType::Buss;
        bus.parent = kMaster;
        bus.channels = 4;
        const Id busId = t.create(bus);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(busId); });
        built.fx.push_back(addFx(t, busId, kKeyMix, [&](model::FxInstance& f) {
            f.pins.key = {3, 4};
            if (pinned) f.pins.in = {3, 4};
        }));
        built.fx.push_back(addFx(t, busId, kGain, [](model::FxInstance& f) {
            f.patch = json::parse(
                          R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})")
                          .value();
            f.wet = 50.0;
        }));
        model::Route aux;
        aux.from.track = source;
        aux.to.track = busId;
        aux.tap = model::Tap::PreFx;
        aux.channels = {{1, 2}, {3, 4}};
        t.create(aux);
        built.session = t.commit().value();

        const Feed bad{.from = 3000, .to = 3300};
        const Played clean = play(built, {});
        const Played got = play(built, bad);
        CHECK(clean.errors == 0);
        CHECK(got.errors == 2);  // the source's stage and the key mix, once each
        CHECK(got.nonfinite == 0);
        checkHealthy(clean);
        checkHealthy(got);
        CHECK(got.latency >= 64u);
        compare(got, clean, settled(bad, got.latency));
    }
}

TEST_CASE("an oversampled effect fed NaN, infinity or float's largest value stays healthy" *
          doctest::description("rt")) {
    // A pass-through, oversampled, fully or half wet, its pins swapped in and
    // out or not. Fed NaN and infinities from the first block, they are
    // zeroed before the upsampler. Fed the largest float, valid input, the
    // half-band filters' overshoot past float's range at the span's edges
    // (upward, then downward a round trip later: some in each of blocks 23
    // to 26) is zeroed as they hand it on: the plug-in hears and plays only
    // valid samples, so it is not to blame, and the incident counts once. Neither
    // resamplers nor delays keep an invalid sample: the output is finite
    // throughout and the clean run's, bit for bit, once past.
    const Feed feeds[] = {{.from = 0, .to = 300}, {.from = 3000, .to = 3300, .loud = kMax}};
    for (const Feed& bad : feeds)
        for (const int os : {2, 4})
            for (const double wet : {50.0, 100.0})
                for (const bool pinned : {false, true}) {
                    CAPTURE(bad.from);
                    CAPTURE(os);
                    CAPTURE(wet);
                    CAPTURE(pinned);
                    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
                    Built built;
                    const Id track = addTrack(t, "Fed");
                    built.fx.push_back(addFx(t, track, kPass, [&](model::FxInstance& f) {
                        f.oversampling = os;
                        f.wet = wet;
                        if (pinned) f.pins.in = f.pins.out = {2, 1};
                    }));
                    built.session = t.commit().value();

                    const Played clean = play(built, {});
                    const Played got = play(built, bad);
                    CHECK(clean.errors == 0);
                    CHECK(got.errors == 1);
                    CHECK(got.nonfinite == 0);
                    checkHealthy(clean);
                    checkHealthy(got);
                    CHECK(got.latency > 0u);  // the resamplers'
                    compare(got, clean, settled(bad, got.latency));
                }
}

TEST_CASE("a plug-in's own non-finite output is quarantined in a chain, pinned or in a rack" *
          doctest::description("rt")) {
    // In a chain, the gain at +12 dB fed a finite right side too loud for it:
    // its right output is infinite, its fault, caught as played. Pinned, its
    // main output goes to channel 2 alone, so its right output is never heard.
    // A rack never feeds a plug-in a sample that loud, so there the plug-in
    // writes non-finite audio by itself (the fixture's mode 11). Each way
    // quarantined and counted once, its stage passing its compensated input
    // from then on.
    enum class Layout { Chain, Pinned, Rack };
    for (const Layout layout : {Layout::Chain, Layout::Pinned, Layout::Rack}) {
        CAPTURE(static_cast<int>(layout));
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        Built built;
        const Id track = addTrack(t, "Loud");
        const auto edit = [layout](model::FxInstance& f) {
            f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":12}})")
                          .value();
            if (layout == Layout::Pinned) f.pins.out = {2};
        };
        if (layout == Layout::Rack) {
            built.fx.push_back(addRackFx(t, track, kPass, {}));
            model::Envelope mode;
            mode.target = {built.fx[0], "Mode"};
            mode.points = {{0.0, 0.0, model::PointShape::Square, 0.0},
                           {3000 / 48000.0, 11.0, model::PointShape::Square, 0.0}};
            t.create(mode);
        } else {
            built.fx.push_back(addFx(t, track, kGain, edit));
        }
        built.session = t.commit().value();

        const Played got = play(built, {.from = 3000, .to = 3100, .loud = 2e38f});
        CHECK(got.errors == 1);
        CHECK(got.nonfinite == 0);
        REQUIRE(got.faults.size() == 1);
        CHECK(got.faults[0] == host::Instance::ProcessFault::NonFinite);
        CHECK_FALSE(got.processing[0]);
        REQUIRE(got.failures.size() == 1);
        CHECK(got.failures[0].first == built.fx[0]);
        CHECK(got.failures[0].second == "engine.plugin_nonfinite");
        checkPlaying(got, 4096);
    }
}
