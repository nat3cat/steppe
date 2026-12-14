// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// NaN and infinity on the live audio path: what a stage hears is zeroed
// before its plug-in, resamplers or delay lines keep any (no fault of the
// plug-in's), and what the plug-in itself plays invalid is checked as it
// played it, before pins, resamplers or the wet/dry mix could hide it.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <supple/engine/realtime.h>
#include <supple/host/clap_host.h>

#include "realtime_common.h"

namespace {

constexpr std::uint32_t kBlock = 128;
constexpr std::int64_t kFrames = 8192;
constexpr const char* kPass = "com.suppleaudio.test.crash";     // mode 0: passes audio through
constexpr const char* kKeyMix = "com.suppleaudio.test.keymix";  // out = main + key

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

// A track under the master monitoring device inputs 1/2.
Id monitoredTrack(model::EditTxn& t, const char* name) {
    model::Track tr;
    tr.name = name;
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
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

// `plugin`, in process, at the end of `track`'s chain, as `edit` sets it up.
Id addFx(model::EditTxn& t, Id track, const char* plugin,
         const std::function<void(model::FxInstance&)>& edit = {}) {
    model::FxInstance fx;
    fx.plugin.id = plugin;
    fx.isolation = model::Isolation::InProcess;
    if (edit) edit(fx);
    const Id id = t.create(fx);
    t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(id); });
    return id;
}

struct Built {
    model::Session session;
    std::vector<Id> fx;  // the plug-ins a run reports on
};

struct Played {
    audio::AudioData out;
    std::uint64_t errors = 0, nonfinite = 0;
    std::uint32_t latency = 0;
    struct Fx {
        host::Instance::ProcessFault fault;
        bool processing;
    };
    std::vector<Fx> fx;                                // as the run left them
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
        out.fx.push_back({instance->processFault(), instance->processing()});
    }
    engine.service();
    for (const auto& [id, error] : pool.failedErrors()) out.failures.emplace_back(id, error.code);
    engine.stop();
    out.out = backend.capture();
    return out;
}

// No plug-in quarantined, failed or stopped: the invalid input was not theirs.
void checkHealthy(const Played& run) {
    for (std::size_t k = 0; k < run.fx.size(); ++k) {
        CAPTURE(k);
        CHECK(run.fx[k].fault == host::Instance::ProcessFault::None);
        CHECK(run.fx[k].processing);
    }
    CHECK(run.failures.empty());
}

// The fed run against the clean one: finite from the first block, different
// while the invalid span was heard, and the same, audibly, from `from` on.
void compare(const Played& got, const Played& want, std::int64_t from) {
    CHECK(got.latency == want.latency);
    REQUIRE(got.out.channels.size() == 2);
    REQUIRE(want.out.channels.size() == 2);
    REQUIRE(got.out.frames() >= static_cast<std::size_t>(kFrames));
    REQUIRE(want.out.frames() >= static_cast<std::size_t>(kFrames));
    REQUIRE(from + 1024 <= kFrames);
    const auto at = static_cast<std::ptrdiff_t>(from), end = static_cast<std::ptrdiff_t>(kFrames);
    bool heard = false;
    for (std::size_t ch = 0; ch < 2; ++ch) {
        CAPTURE(ch);
        const auto g = got.out.channels[ch].begin(), w = want.out.channels[ch].begin();
        CHECK(std::all_of(g, g + end, [](float x) { return std::isfinite(x); }));
        heard |= !std::equal(g, g + at, w);
        CHECK(std::equal(g + at, g + end, w + at));
        CHECK(std::any_of(w + at, w + end, [](float x) { return std::fabs(x) > 0.01f; }));
    }
    CHECK(heard);
}

// Past the span's last block, the latency (twice: the stage's and its dry
// path's or delays') and the resamplers' history.
std::int64_t settled(const Feed& feed, std::uint32_t latency) {
    return (feed.to + kBlock - 1) / kBlock * kBlock + 2 * std::int64_t{latency} + 512;
}

}  // namespace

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
        const Id source = monitoredTrack(t, "Source");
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
        built.fx.push_back(addFx(t, busId, "com.suppleaudio.test.gain", [](model::FxInstance& f) {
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

TEST_CASE(
    "an oversampled effect at partial wet fed NaN or infinity from its first block "
    "stays healthy and recovers" *
    doctest::description("rt")) {
    // Zeroed before the upsampler: neither the resamplers' history nor the
    // dry path's delay keeps an invalid sample, so the output is finite from
    // the first block and the clean run's, bit for bit, once they are past.
    for (const int os : {2, 4}) {
        CAPTURE(os);
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        Built built;
        const Id track = monitoredTrack(t, "Fed");
        built.fx.push_back(addFx(t, track, kPass, [os](model::FxInstance& f) {
            f.oversampling = os;
            f.wet = 50.0;
        }));
        built.session = t.commit().value();

        const Feed bad{.from = 0, .to = 300};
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

TEST_CASE("a plug-in's own non-finite output is quarantined though its pins would drop it" *
          doctest::description("rt")) {
    // A key mix keyed from its own input plays 2 * input; its main output
    // pinned to channel 2 alone, its right output is never heard. Fed a
    // finite right side too loud to double, that output is infinite: the
    // plug-in's fault, caught as played though no output sample shows it.
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    Built built;
    const Id track = monitoredTrack(t, "Loud");
    built.fx.push_back(addFx(t, track, kKeyMix, [](model::FxInstance& f) {
        f.pins.key = {1, 2};
        f.pins.out = {2};
    }));
    built.session = t.commit().value();

    const Played got = play(built, {.from = 3000, .to = 3100, .loud = 1.8e38f});
    CHECK(got.errors == 1);
    CHECK(got.nonfinite == 0);
    REQUIRE(got.fx.size() == 1);
    CHECK(got.fx[0].fault == host::Instance::ProcessFault::NonFinite);
    CHECK_FALSE(got.fx[0].processing);
    REQUIRE(got.failures.size() == 1);
    CHECK(got.failures[0].first == built.fx[0]);
    CHECK(got.failures[0].second == "engine.plugin_nonfinite");
    REQUIRE(got.out.channels.size() == 2);
    REQUIRE(got.out.frames() >= static_cast<std::size_t>(kFrames));
    for (std::size_t ch = 0; ch < 2; ++ch) {
        CAPTURE(ch);
        const auto& x = got.out.channels[ch];
        CHECK(
            std::all_of(x.begin(), x.begin() + kFrames, [](float v) { return std::isfinite(v); }));
        // Its compensated input from then on.
        CHECK(std::any_of(x.begin() + 4096, x.begin() + kFrames,
                          [](float v) { return std::fabs(v) > 0.01f; }));
    }
}
