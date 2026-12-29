// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the engine plays is what an offline render gives: sends, pans, strips, automation, delays,
// denormals.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

#include <supple/audio/audio_file.h>
#include <supple/base/thread.h>
#include <supple/engine/bench_probe.h>
#include <supple/engine/realtime.h>
#include <supple/host/app_paths.h>
#include <supple/host/bridge.h>
#include <supple/host/scan.h>
#include <supple/test/result.h>

#include "../../../../tests/file_platform.h"
#include "playback/plan_compile.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

// One track's fixture: S1 a sine; S2 tiny normal values on both sides of the
// probe's 2^-26 threshold; S3 values near FLT_MIN, which the strip's gains
// take below it; S4 subnormal samples; S5 a decay through every range.
constexpr std::size_t kTinySegment = 4800, kTinyDecay = 8000;

constexpr std::size_t kTinyFixture = 4 * kTinySegment + kTinyDecay;

constexpr std::size_t kTinySpacing = 36000;  // items at 0, 0.75 and 1.5 s
constexpr double kTinyBeat = 24000.0;        // frames per beat at 120 BPM
constexpr std::size_t kTinyFrames = 2 * kTinySpacing + 28800;

constexpr double kTinySeconds = 2.25;

std::vector<float> tinySignal() {
    std::vector<float> x(kTinyFixture);
    const float s2[] = {1e-9f, -1e-9f, 1e-7f, -1e-7f};
    const float s3[] = {1.5e-38f, -1.5e-38f, 4e-38f, -4e-38f};
    const float s4[] = {std::numeric_limits<float>::denorm_min(), -1e-40f, 1e-39f, -1e-39f};
    for (std::size_t i = 0; i < kTinySegment; ++i) {
        x[i] = static_cast<float>(0.25 *
                                  std::sin(2 * 3.141592653589793 * 440.0 * double(i) / 48000.0));
        x[kTinySegment + i] = s2[i % 4];
        x[2 * kTinySegment + i] = s3[i % 4];
        x[3 * kTinySegment + i] = s4[i % 4];
    }
    for (std::size_t n = 0; n < kTinyDecay; ++n)
        x[4 * kTinySegment + n] =
            static_cast<float>((n % 2 ? -0.5 : 0.5) * std::pow(0.98, double(n)));
    return x;
}

std::filesystem::path tinyMedia(const char* name) {
    const auto dir =
        std::filesystem::temp_directory_path() /
        ("supple-engine-fp-" + std::string(name) + "-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData data;
    data.sampleRate = 48000;
    data.channels.assign(2, tinySignal());
    REQUIRE(audio::writeWav(dir / "media" / "tiny.wav", data));
    return dir;
}

// Linear strips (Console 9 off) keep tiny values visible. Plain plays the
// fixture with no FX, Probe through the edge fixture's underflow probe, and
// Bridged through a dedicated-isolation probe; each at its own time, so each
// part of the master output is one track's path. `live`: Plain and Probe are
// armed and monitored (silent inputs), so the callback runs them.
model::Session tinySignalSession(bool bridged, bool live) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    const Id media = t.create(model::MediaSource{"tiny.wav", "", "wav", 48000, 2,
                                                 static_cast<std::int64_t>(kTinyFixture)});
    const char* names[] = {"Plain", "Probe", "Bridged"};
    for (std::size_t k = 0; k < (bridged ? 3u : 2u); ++k) {
        model::Track tr;
        tr.name = names[k];
        tr.parent = kMaster;
        const Id track = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
        if (k > 0) {
            model::FxInstance fx;
            fx.plugin.id = "com.suppleaudio.test.edge";
            fx.state = "sha256:underflow-probe";
            if (k == 2) fx.isolation = model::Isolation::Dedicated;
            const Id f = t.create(fx);
            t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(f); });
        }
        model::Take take;
        take.source = media;
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.position = static_cast<double>(k * kTinySpacing) / kTinyBeat;  // in beats
        item.length = 28800.0 / kTinyBeat;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        if (live && k < 2) {
            model::Route route;
            route.from.hwChannels = std::vector<int>{1, 2};
            route.to.track = track;
            const Id input = t.create(route);
            t.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = input;
                x.record.armed = true;
                x.record.monitor = model::Monitor::On;
            });
        }
    }
    t.putBlob("sha256:underflow-probe",
              std::make_shared<const model::Blob>(model::Blob{{50, 0, 0, 0}}));
    return t.commit().value();
}

OfflineResult renderTiny(const model::Session& s, const std::filesystem::path& dir,
                         unsigned threads, std::optional<Id> track = {}) {
    auto pool = makePool();
    auto r = renderOffline(
        s, pool,
        {.endSeconds = kTinySeconds, .projectDir = dir, .threads = threads, .track = track});
    REQUIRE(r);
    CHECK(r->outputLatency == 0);
    REQUIRE(r->audio.frames() >= kTinyFrames);
    return std::move(r).value();
}

// Plays the session from 0 through a manual device whose callbacks run on
// this thread; `beforeStop` runs on it before the engine stops.
std::vector<std::vector<float>> playTiny(const model::Session& s, const std::filesystem::path& dir,
                                         const EngineOptions& options, std::uint32_t block,
                                         const std::function<void()>& beforeStop = {}) {
    const auto frames = static_cast<std::int64_t>(kTinySeconds * 48000);
    auto [pool, media, backend, engine] = ManualRig(
        options, {.sampleRate = 48000, .blockSize = block, .inputs = 2}, {.captureFrames = frames});
    REQUIRE(engine.load(s, dir));
    engine.play();
    runCycles(engine, backend, options, frames / block, block);
    if (beforeStop) beforeStop();
    engine.stop();
    CHECK(engine.processErrors() == 0);
    CHECK(engine.anticipationMisses() == 0);
    CHECK(engine.outputLatency() == 0);
    return backend.capture().channels;
}

#if defined(__SSE2__)
std::size_t subnormals(const std::vector<float>& v) {
    return static_cast<std::size_t>(std::count_if(
        v.begin(), v.end(), [](float x) { return std::fpclassify(x) == FP_SUBNORMAL; }));
}

#endif

}  // namespace

TEST_CASE("real-time output equals the offline render (any block size)" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0},
                                         EngineOptions{.workers = 1}, EngineOptions{.workers = 7}})
        for (const char* extra : {static_cast<const char*>(nullptr), "com.suppleaudio.test.gain"}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers);
            // Eight independent roots exercise every requested execution thread.
            model::Session s = synthSession(-18.0, extra, 8);
            model::EditTxn mode(s, 2);
            auto project = mode.project();
            project.setConsole9(true);
            project.seed = 24681357;
            mode.setProject(project);
            s = mode.commit().value();
            auto pool = makePool();
            auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();

            BenchProbe probe(10000);
            probe.recording = true;
            auto measuredOptions = options;
            measuredOptions.benchProbe = &probe;
            auto [rtPool, media, backend, engine] =
                ManualRig(measuredOptions, {.sampleRate = 48000, .blockSize = 128},
                          {.captureFrames = 48000 * 2 + 4096});
            REQUIRE(engine.load(s));
            engine.play();
            runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
            CHECK(engine.anticipationMisses() == 0);
            engine.stop();
            CHECK(probe.renderJob.dropped == 0);
            if (options.anticipative) {
                CHECK_FALSE(probe.renderJob.samples().empty());
                CHECK(probe.aheadObservations > 0);
                CHECK(probe.aheadLowWater >= 0);
            } else {
                CHECK(probe.renderJob.samples().empty());
                CHECK(probe.aheadObservations == 0);
            }
            const std::uint32_t L = engine.outputLatency();
            CHECK(L == (extra ? 64u : 0u));
            CHECK(engine.processErrors() == 0);
            const auto& cap = backend.capture();
            // The live output lags by the plan's latency; after that it is the offline render.
            CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
            CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 96000) == 0.0);
        }
}

TEST_CASE("an automated master soft clipper prints exactly what every executor plays" *
          doctest::description("rt")) {
    const auto stock = host::stockPluginDir();
    if (!stock) {
        MESSAGE("partial build without stock plug-ins");
        return;
    }
    const auto module = *stock / "Cornice.clap";
    const auto plugins = requireValue(host::scan(std::span(&module, 1), {.forceInProcess = true}));
    REQUIRE(plugins.size() == 1);
    const auto resolve = [&](const model::PluginRef& ref) -> Result<host::PluginInfo> {
        if (ref.id == plugins.front().id) return plugins.front();
        return engine_fixture::fixturePlugin(ref);
    };
    host::setBridgeExecutable(BRIDGE_PATH);
    const auto dry = synthSession(0);
    model::EditTxn edit(dry, 2);
    auto clipper = engine_fixture::fxOf("com.suppleaudio.cornice");
    constexpr std::uint32_t expectedLatency = 1;
    SUBCASE("at the default settings") {}
    SUBCASE("recall a zero-latency patch") {
        clipper.patch = requireValue(
            json::parse(R"({"schema":"supple.cornice-patch/1.0","params":{"lookahead":"off"}})"));
    }
    SUBCASE("recall a lookahead patch") {
        clipper.patch = requireValue(json::parse(
            R"({"schema":"supple.cornice-patch/1.0","params":{"lookahead":"samples200"}})"));
    }
    const auto id = engine_fixture::addFx(edit, kMaster, clipper);
    // The ramp crosses the bend between block boundaries. The leading
    // samples must survive both the insert and the host's delay trim.
    model::Envelope drive;
    drive.target = {id, "drive"};
    drive.points = {{0.0, 0.0}, {0.173, 0.0}, {0.191, 30.0}};
    edit.create(drive);
    const auto mix = requireValue(edit.commit());
    constexpr std::int64_t frames = 12000;
    const OfflineSettings span{.endSeconds = 0.25};
    InstancePool dryPool(resolve), printPool(resolve);
    const auto source = requireValue(renderOffline(dry, dryPool, span));
    const auto print = requireValue(renderOffline(mix, printPool, span));
    REQUIRE(print.warnings.empty());
    REQUIRE(print.outputLatency == expectedLatency);
    REQUIRE(print.audio.frames() == frames);
    REQUIRE(source.audio.frames() == frames);
    const auto& left = print.audio.channels[0];
    CHECK(maxDiff(left, 0, source.audio.channels[0], 2048) == 0);
    // The end of the ramp drives a sustained note well into saturation.
    // A square top would sit at the ceiling and have a crest factor near one.
    constexpr std::size_t held = 10000;
    const double peak = peakOf(left, held, frames);
    double power = 0.0;
    for (std::size_t i = held; i < frames; ++i) {
        const auto sample = static_cast<double>(left[i]);
        power += sample * sample;
    }
    const double crest = peak / std::sqrt(power / (frames - held));
    CHECK(peak == doctest::Approx(0.85).epsilon(0.015));
    CHECK(crest > 1.20);
    CHECK(crest < 1.37);
    CHECK(peakOf(left, 0, frames) <= std::pow(10.0, -1.0 / 20.0) + 1e-7);

    for (const auto isolation : {model::Isolation::InProcess, model::Isolation::Dedicated,
                                 model::Isolation::SharedBridge}) {
        model::EditTxn change(mix, 3);
        change.modify<model::FxInstance>(id, [=](auto& fx) { fx.isolation = isolation; });
        const auto session = requireValue(change.commit());
        for (const auto& options : kBothExecutors) {
            CAPTURE(isolation);
            INFO("anticipative " << options.anticipative << ", workers " << options.workers);
            constexpr std::uint32_t block = 96;
            InstancePool pool(resolve);
            MediaCache media;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual,
                                  .captureFrames = frames + print.outputLatency});
            Engine engine(pool, media, patient(options));
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block}));
            REQUIRE(engine.load(session));
            REQUIRE(pool.effectiveIsolation(id, *session.fx.find(id)) == isolation);
            engine.play();
            runFrames(engine, backend, options, frames + print.outputLatency, block);
            CHECK(engine.bridgeLateCycles() == 0);
            engine.stop();
            REQUIRE(engine.outputLatency() == print.outputLatency);
            REQUIRE(engine.processErrors() == 0);
            REQUIRE(pool.failedErrors().empty());
            for (int c = 0; c < 2; ++c)
                CHECK(maxDiff(backend.capture().channels[c], print.outputLatency,
                              print.audio.channels[c], frames) == 0);
        }
    }
}

TEST_CASE("pan modes and laws: real-time output equals the offline render" *
          doctest::description("rt")) {
    // Four strips: dual, width under an automated pan, a boosted -4.5 dB
    // project law, and a strip of its own -6 dB law with a following send into
    // a buss, all through Console 9.
    model::Session s = synthSession(-12.0, nullptr, 4);
    model::EditTxn t(s, 2);
    auto project = t.project();
    project.setConsole9(true);
    project.seed = 777;
    project.panLaw = {-4.5, true};
    t.setProject(project);
    const Id dual{model::Kind::Track, 1}, wide{model::Kind::Track, 2},
        boosted{model::Kind::Track, 3}, own{model::Kind::Track, 4};
    t.modify<model::Track>(dual, [](auto& x) {
        x.panMode = model::PanMode::Dual;
        x.panLeft = -20;
        x.panRight = 70;
    });
    t.modify<model::Track>(wide, [](auto& x) {
        x.panMode = model::PanMode::Width;
        x.width = 35;
    });
    model::Envelope pan;
    pan.target = {wide, "pan"};
    pan.timebase = model::Timebase::Time;
    pan.points = {{0, -80}, {1.5, 60}};
    t.create(pan);
    for (const auto& [target, param, from, to] : {std::tuple{wide, "width", -90., 75.},
                                                  {dual, "pan_left", -100., 40.},
                                                  {dual, "pan_right", 100., -60.},
                                                  {own, "pan_boost", 0., 1.}}) {
        model::Envelope env;
        env.target = {target, param};
        env.timebase = model::Timebase::Time;
        env.points = {{0, from}, {.73, to}, {1.2, from}};
        t.create(env);
    }
    t.modify<model::Track>(boosted, [](auto& x) { x.pan = 45; });
    t.modify<model::Track>(own, [](auto& x) {
        x.pan = -30;
        x.panLaw = model::PanLaw{-6, false};
    });
    model::Track bus;
    bus.type = model::StripType::Buss;
    bus.parent = kMaster;
    const Id busId = t.create(bus);
    t.modify<model::Track>(kMaster, [&](auto& m) { m.children.push_back(busId); });
    model::Route send;
    send.from.track = own;
    send.to.track = busId;
    send.volumeDb = -3;
    t.create(send);
    s = t.commit().value();
    host::setBridgeExecutable(BRIDGE_PATH);
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge,
                           model::Isolation::Dedicated}) {
        model::EditTxn isolate(s, 3);
        for (const auto& entry : s.fx)
            isolate.modify<model::FxInstance>(entry.id, [&](auto& f) { f.isolation = isolation; });
        const auto isolated = isolate.commit().value();
        CAPTURE(isolation);
        auto pool = makePool();
        auto offline =
            renderOffline(isolated, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
        CHECK(pool.failedErrors().empty());  // a killed bridge fails as killed, not as audio
        // Bridged plug-ins run in the callback too.
        for (const EngineOptions& options : {patient(kInCallback), patient({.workers = 2})}) {
            INFO("anticipative " << options.anticipative);
            auto [rtPool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 96},
                          {.captureFrames = 48000 * 2 + 4096});
            REQUIRE(engine.load(isolated));
            engine.play();
            runCycles(engine, backend, options, (48000 * 2 + 4096) / 96, 96);
            CHECK(engine.bridgeLateCycles() == 0);
            engine.stop();
            CHECK(engine.processErrors() == 0);
            CHECK(rtPool.failedErrors().empty());
            const auto& cap = backend.capture();
            const std::uint32_t L = engine.outputLatency();
            CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
            CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 96000) == 0.0);
        }
    }
}

TEST_CASE("several masters play to their own device outputs, in step" *
          doctest::description("rt")) {
    // Two synths: one under the main master (outputs 1/2), one under a cue
    // master on 3/4 whose latent gain makes it the later of the two.
    model::Session s = synthSession(-18.0, nullptr, 2);
    model::EditTxn t(s, 2);
    model::Track cueTrack;
    cueTrack.type = model::StripType::Master;
    cueTrack.name = "Cue";
    cueTrack.hwOutput = std::vector<int>{3, 4};
    const Id cue = t.create(cueTrack);
    auto project = t.project();
    project.masters.push_back(cue);
    project.seed = 97531;
    t.setProject(project);
    const Id moved = s.tracks.find(kMaster)->children.back();
    t.modify<model::Track>(kMaster, [&](auto& m) { std::erase(m.children, moved); });
    t.modify<model::Track>(cue, [&](auto& m) { m.children.push_back(moved); });
    t.modify<model::Track>(moved, [&](auto& tr) {
        tr.parent = cue;
        tr.volumeDb = -9.0;
    });
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.patch =
        json::parse(R"({"schema": "supple.test-gain-patch/1.0", "params": {"latency": "short"}})")
            .value();
    const Id g = t.create(gain);
    t.modify<model::Track>(cue, [&](auto& m) { m.chain.push_back(g); });
    s = t.commit().value();
    auto pool = makePool();
    auto main = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
    auto cued =
        renderOffline(s, pool, {.master = cue, .startSeconds = 0, .endSeconds = 2.0}).value();
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 3}}) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        auto [rtPool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 128, .outputs = 6},
                      {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        const std::uint32_t L = engine.outputLatency();
        CHECK(L == 64u);  // the cue master's gain: both masters wait for it
        const auto& cap = backend.capture();
        REQUIRE(cap.channels.size() == 6);
        CHECK(maxDiff(cap.channels[0], L, main.audio.channels[0], 96000) == 0.0);
        CHECK(maxDiff(cap.channels[1], L, main.audio.channels[1], 96000) == 0.0);
        CHECK(maxDiff(cap.channels[2], L, cued.audio.channels[0], 96000) == 0.0);
        CHECK(maxDiff(cap.channels[3], L, cued.audio.channels[1], 96000) == 0.0);
        double cuePeak = 0, unused = 0;
        for (std::size_t i = 0; i < 96000; ++i) {
            cuePeak = std::max(cuePeak, std::fabs(double(cap.channels[2][i])));
            unused = std::max({unused, std::fabs(double(cap.channels[4][i])),
                               std::fabs(double(cap.channels[5][i]))});
        }
        CHECK(cuePeak > 0.01);
        CHECK(unused == 0.0);
    }
}

TEST_CASE("a master with one output plays mono; outputs past the device are skipped" *
          doctest::description("rt")) {
    model::Session s = synthSession(-18.0);
    model::EditTxn t(s, 2);
    t.modify<model::Track>(kMaster, [](auto& m) { m.hwOutput = std::vector<int>{2}; });
    s = t.commit().value();
    auto pool = makePool();
    auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
    Engine engine(pool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    REQUIRE(engine.load(s));
    engine.play();
    backend.run(48000 / 128);
    // The same master on outputs 5/6 of a two-output device: nothing plays
    // there, and the engine says why.
    model::EditTxn outOfRange(s, 3);  // not `far`: a Windows header macro
    outOfRange.modify<model::Track>(kMaster, [](auto& m) { m.hwOutput = std::vector<int>{5, 6}; });
    REQUIRE(engine.load(outOfRange.commit().value()));
    const auto warnings = engine.warnings();
    CHECK(std::any_of(warnings.begin(), warnings.end(), [](const std::string& w) {
        return w.find("output 6") != std::string::npos;
    }));
    engine.stop();
    const auto& cap = backend.capture();
    double left = 0, worst = 0;
    for (std::size_t i = 0; i < 48000 - 128; ++i) {
        left = std::max(left, std::fabs(double(cap.channels[0][i])));
        const float mono = 0.5f * (offline.audio.channels[0][i] + offline.audio.channels[1][i]);
        worst = std::max(worst, std::fabs(double(cap.channels[1][i]) - double(mono)));
    }
    CHECK(left == 0.0);
    CHECK(worst == 0.0);
}

TEST_CASE("take FX: real-time output equals the offline render" * doctest::description("rt")) {
    // The synth session with its sine and a latent gain moved into the take's chain.
    model::Session base = synthSession(-3.0, "com.suppleaudio.test.gain");
    model::EditTxn t(base, 2);
    Id track, take;
    for (const auto& e : base.tracks)
        if (e.value->type == model::StripType::Channel) track = e.id;
    for (const auto& e : base.takes) take = e.id;
    const auto chain = base.tracks.find(track)->chain;
    t.modify<model::Track>(track, [](model::Track& x) { x.chain.clear(); });
    t.modify<model::Take>(take, [&](model::Take& x) { x.chain = chain; });
    const model::Session s = t.commit().value();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto pool = makePool();
        auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
        CHECK(offline.warnings.empty());
        float loud = 0;
        for (float v : offline.audio.channels[0]) loud = std::max(loud, std::fabs(v));
        CHECK(loud > 0.05f);
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        CHECK(engine.outputLatency() == 0u);  // the take's latency runs ahead, inside the track
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], 0, offline.audio.channels[0], 96000) == 0.0);
    }
}

TEST_CASE("a master's own items: real-time output equals the offline render" *
          doctest::description("rt")) {
    // A print on the master, after its latent insert and its fader, beside the live synth.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rt-print-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(48000));
    for (std::size_t i = 0; i < 48000; ++i)
        tone.channels[0][i] = tone.channels[1][i] =
            static_cast<float>(0.25 * std::sin(double(i) * 0.01));
    REQUIRE(audio::writeWav(dir / "media" / "print.wav", tone));
    model::Session base = synthSession(-3.0);
    model::EditTxn t(base, 2);
    const Id md = t.create(model::MediaSource{"print.wav", "", "wav", 48000, 2, 48000});
    model::Take take;
    take.source = md;
    const Id tk = t.create(take);
    model::Item item;
    item.track = kMaster;
    item.position = 0.5;
    item.length = 2.0;
    item.takes = {tk};
    item.activeTake = tk;
    t.create(item);
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.patch =
        json::parse(R"({"schema": "supple.test-gain-patch/1.0", "params": {"latency": "short"}})")
            .value();
    const Id f = t.create(gain);
    t.modify<model::Track>(kMaster, [&](model::Track& m) {
        m.chain.push_back(f);
        m.volumeDb = -6;
    });
    const model::Session s = t.commit().value();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto pool = makePool();
        MediaCache offlineMedia;
        auto offline =
            renderOffline(
                s, pool,
                {.startSeconds = 0, .endSeconds = 2.0, .projectDir = dir, .media = &offlineMedia})
                .value();
        CHECK(offline.warnings.empty());
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s, dir));
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        const std::uint32_t L = engine.outputLatency();
        CHECK(L == 64u);
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], L, offline.audio.channels[0], 96000) == 0.0);
        CHECK(maxDiff(backend.capture().channels[1], L, offline.audio.channels[1], 96000) == 0.0);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("a stretched take: real-time output equals the offline render" *
          doctest::description("rt")) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-engine-rt-stretch-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(48000));
    for (std::size_t i = 0; i < 48000; ++i) {
        const double s = 0.5 * std::sin(2 * 3.141592653589793 * 440.0 * double(i) / 48000.0);
        tone.channels[0][i] = static_cast<float>(s);
        tone.channels[1][i] = static_cast<float>(s);
    }
    REQUIRE(audio::writeWav(dir / "media" / "tone.wav", tone));

    // One audio item, half speed with the pitch preserved, 2 s long: the
    // stretcher builds this variant on the main thread when the plan loads.
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track tr;
    tr.name = "Audio";
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
    const Id md = t.create(model::MediaSource{"tone.wav", "", "wav", 48000, 2, 48000});
    model::Take take;
    take.source = md;
    take.playrate = 0.5;
    take.preservePitch = true;
    take.pitchMode = "signalsmith";
    const Id tk = t.create(take);
    model::Item item;
    item.track = track;
    item.length = 4.0;
    item.takes = {tk};
    item.activeTake = tk;
    t.create(item);
    const model::Session session = t.commit().value();

    auto pool = makePool();
    auto offline = requireValue(
        renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 2.0, .projectDir = dir}));
    REQUIRE(offline.warnings.empty());
    double offlinePeak = 0;
    for (std::size_t i = 0; i < 96000; ++i)
        offlinePeak = std::max(offlinePeak, std::fabs(double(offline.audio.channels[0][i])));
    CHECK(offlinePeak > 0.3);  // a stretched, audible take

    auto [rtPool, media, backend, engine] = ManualRig(
        kInCallback, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
    REQUIRE(engine.load(session, dir));
    engine.play();
    backend.run((48000 * 2 + 4096) / 128);
    engine.stop();
    const std::uint32_t L = engine.outputLatency();
    CHECK(engine.processErrors() == 0);
    CHECK(maxDiff(backend.capture().channels[0], L, offline.audio.channels[0], 96000) == 0.0);
    CHECK(maxDiff(backend.capture().channels[1], L, offline.audio.channels[1], 96000) == 0.0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("VST3 effect in chain: real-time output equals offline" * doctest::description("rt")) {
    auto found = host::scan(std::span<const std::filesystem::path>(&kVst3Fixture, 1));
    const auto it = std::find_if(found->begin(), found->end(), [](const host::PluginInfo& p) {
        return p.name == "Test VST3 Gain";
    });
    REQUIRE(it != found->end());
    const model::Session session = synthSession(-3.0, it->id.c_str());
    auto offlinePool = makeVstPool();
    auto offline =
        requireValue(renderOffline(session, offlinePool, {.startSeconds = 0, .endSeconds = 2.0}));
    auto rtPool = makeVstPool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000 * 2 + 4096});
    Engine engine(rtPool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    REQUIRE(engine.load(session));
    engine.play();
    backend.run((48000 * 2 + 4096) / 128);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    const auto latency = engine.outputLatency();
    CHECK(maxDiff(backend.capture().channels[0], latency, offline.audio.channels[0], 96000) == 0.0);
    CHECK(maxDiff(backend.capture().channels[1], latency, offline.audio.channels[1], 96000) == 0.0);
}

TEST_CASE("an automated VST3 parameter renders real time = offline" * doctest::description("rt")) {
    // The plug-in's parameter is automated in the plain domain every command
    // uses; the engine converts the lane into the normalized domain at compile
    // time (Instance::paramsNormalized), so the audio thread sends normalized
    // values and never calls the edit controller (the host fixture test asserts
    // that count is zero). This fixture's two domains coincide, so the check
    // that matters here is that the automation is applied and that both paths
    // agree to the sample.
    auto found = requireValue(host::scan(std::span<const std::filesystem::path>(&kVst3Fixture, 1)));
    const auto it = std::find_if(found.begin(), found.end(), [](const host::PluginInfo& p) {
        return p.name == "Test VST3 Gain";
    });
    REQUIRE(it != found.end());
    model::Session session = synthSession(0.0, it->id.c_str());
    Id gainFx;
    bool placed = false;
    for (const auto& e : session.fx)
        if (e.value->plugin.id == it->id) {
            gainFx = e.id;
            placed = true;
        }
    REQUIRE(placed);
    {
        model::EditTxn t(session, 2);
        model::Envelope env;
        env.target = {gainFx, "Gain"};  // the fixture declares one parameter, "Gain"
        env.points = {{0.0, 0.9, model::PointShape::Linear, 0.0},
                      {2.0, 0.1, model::PointShape::Linear, 0.0}};
        t.create(env);
        session = t.commit().value();
    }
    auto offlinePool = makeVstPool();
    auto offline =
        requireValue(renderOffline(session, offlinePool, {.startSeconds = 0, .endSeconds = 2.0}));
    CHECK(offline.warnings.empty());
    auto rtPool = makeVstPool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000 * 2 + 4096});
    Engine engine(rtPool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    REQUIRE(engine.load(session));
    engine.play();
    backend.run((48000 * 2 + 4096) / 128);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    const auto latency = engine.outputLatency();
    CHECK(maxDiff(backend.capture().channels[0], latency, offline.audio.channels[0], 96000) == 0.0);
    // And the envelope is what was rendered: 0.9 at the start (the lane holds
    // the last point after beat 2), 0.1 from beat 2 on.
    const auto& audio = offline.audio.channels[0];
    auto peak = [&](std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to && i < audio.size(); ++i)
            m = std::max(m, std::fabs(double(audio[i])));
        return m;
    };
    const double early = peak(4800, 9600), late = peak(72000, 76800);
    REQUIRE(early > 0.01);
    CHECK(late / early == doctest::Approx(0.1 / 0.9).epsilon(0.05));
}

TEST_CASE("plugin automation: real-time output equals the offline render" *
          doctest::description("rt")) {
    model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
    Id gainFx;
    for (const auto& e : s.fx)
        if (e.value->plugin.id == "com.suppleaudio.test.gain") gainFx = e.id;
    model::EditTxn t(s, 2);
    model::Envelope env;
    env.target = {gainFx, "gain"};
    env.points = {{0.0, 0.0, model::PointShape::Linear, 0.0},
                  {2.0, -30.0, model::PointShape::Slow, 0.0},
                  {3.0, 6.0, model::PointShape::Square, 0.0}};
    t.create(env);
    s = t.commit().value();
    auto pool = makePool();
    auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 3}}) {
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        const std::uint32_t L = engine.outputLatency();
        const auto& cap = backend.capture();
        CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
    }
}

// --- the transport loop -------------------------------------------------------------------------

TEST_CASE("loop playback wraps without a gap: the output is the offline render, unrolled" *
          doctest::description("rt")) {
    // Loop 1 s .. 2 s (beats 2..4: two notes); play from 0 for 3.5 s. Blocks
    // of 256 and chunks of 1024 do not divide the loop, so wraps fall
    // mid-block and chunks are cut short at the loop end.
    constexpr std::int64_t kFrames = 168000;
    auto timelineOf = [](std::int64_t s) { return s < 96000 ? s : 48000 + (s - 96000) % 48000; };
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 3}})
        for (const char* extra : {static_cast<const char*>(nullptr), "com.suppleaudio.test.gain"}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << ", latency " << (extra != nullptr));
            const model::Session s = synthSession(-3.0, extra);
            auto pool = makePool();
            auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
            auto [rtPool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256},
                          {.captureFrames = kFrames + 4096});
            REQUIRE(engine.load(s));
            engine.setLoop(1.0, 2.0, true);
            engine.play();
            const std::int64_t cycles = (kFrames + 4096) / 256;
            runCycles(engine, backend, options, cycles, 256);
            CHECK(engine.anticipationMisses() == 0);
            CHECK(engine.processErrors() == 0);
            const TransportState t = engine.transport();
            CHECK(t.loop.active());
            CHECK(t.sample == timelineOf(cycles * 256));  // the listener's position wrapped
            engine.stop();
            const std::int64_t L = engine.outputLatency();
            const auto& cap = backend.capture();
            double worst = 0;
            std::int64_t at = -1;
            for (std::int64_t j = L; j < kFrames; ++j)
                for (int c = 0; c < 2; ++c) {
                    const double d = std::fabs(
                        double(cap.channels[c][static_cast<std::size_t>(j)]) -
                        double(offline.audio
                                   .channels[c][static_cast<std::size_t>(timelineOf(j - L))]));
                    if (d > worst) {
                        worst = d;
                        at = j;
                    }
                }
            INFO("worst at " << at);
            CHECK(worst == 0.0);
        }
}

TEST_CASE("a note held across the loop end is released at the wrap" * doctest::description("rt")) {
    // Loop 0.5 s .. 1 s. A note from 0.6 s to 2 s is silent from the wrap until its start comes
    // round again. One from 0 to 2 s ends there too, and starts again with the loop, which begins
    // inside it: every pass sounds the same.
    const model::Session base = synthSession(0.0);
    const auto withNote = [&](std::int64_t start, std::int64_t length) {
        model::EditTxn t(base, 2);
        for (const auto& e : base.midi)
            t.modify<model::MidiSource>(e.id, [&](model::MidiSource& m) {
                m.sequence.notes = {{start, length, 0, 60, 100, 0}};
            });
        return t.commit().value();
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const bool spans : {false, true}) {
            INFO("anticipative " << options.anticipative << ", spans the loop " << spans);
            auto [pool, media, backend, engine] = ManualRig(
                options, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 96000});
            REQUIRE(engine.load(spans ? withNote(0, 4 * 960) : withNote(1152, 2688)));
            engine.setLoop(0.5, 1.0, true);
            engine.play();
            runCycles(engine, backend, options, 96000 / 256, 256);
            engine.stop();
            const auto& out = backend.capture().channels[0];
            const auto peak = [&](std::size_t from, std::size_t to) {
                double most = 0;
                for (std::size_t i = from; i < to; ++i)
                    most = std::max(most, std::fabs(double(out[i])));
                return most;
            };
            CHECK(peak(30000, 47000) > 0.1);
            if (spans) {
                CHECK(peak(48000 + 512, 71000) > 0.1);
                for (std::size_t i = 48000 + 512; i < 71000; ++i)
                    if (out[i] != out[i + 24000]) {
                        INFO("frame " << i);
                        REQUIRE(out[i] == out[i + 24000]);
                    }
            } else {
                CHECK(peak(48000 + 512, 52800) == 0.0);
                CHECK(peak(53000, 71000) > 0.1);
                CHECK(peak(72000 + 512, 76800) == 0.0);
            }
        }
}

// Under a master playrate a timeline note at the very start of the song
// plays: offline and in real time, in both executors, on the track's
// instrument and on a take's (a take chain, with its own fresh window).
TEST_CASE("master playrate: a note at tick 0 sounds, offline and in real time" *
          doctest::description("rt")) {
    enum class Kind { Track, Take };
    const auto session = [](Kind kind, bool preserve) {
        model::Session base;
        if (kind == Kind::Track) {
            base = heldNoteSession(false, model::Monitor::On, "com.suppleaudio.test.sine");
        } else {
            model::EditTxn t(model::Session::create(model::Project::linear()), 1);
            model::Track track;
            track.parent = kMaster;
            const Id tr = t.create(track);
            t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(tr); });
            model::FxInstance synth;
            synth.plugin.id = "com.suppleaudio.test.sine";
            model::Take take;
            take.chain = {t.create(synth)};
            model::MidiSource src;
            src.sequence.ppq = 960;
            src.sequence.length = 8 * 960;
            src.sequence.notes = {{0, 8 * 960, 0, 60, 100, 0}};
            take.source = t.create(src);
            const Id tk = t.create(take);
            model::Item item;
            item.track = tr;
            item.length = 8.0;
            item.takes = {tk};
            item.activeTake = tk;
            t.create(item);
            base = t.commit().value();
        }
        model::EditTxn t(base, 3);
        auto project = t.project();
        project.playrate = {1.25, preserve};
        t.setProject(project);
        return t.commit().value();
    };
    // The first 2000 frames' peak: the note starts at the first frame.
    const auto first = [](const std::vector<float>& x) {
        double peak = 0;
        for (std::size_t i = 0; i < 2000; ++i) peak = std::max(peak, std::fabs(double(x[i])));
        return peak;
    };
    for (const Kind kind : {Kind::Track, Kind::Take})
        for (const bool preserve : {false, true}) {
            INFO("kind " << static_cast<int>(kind) << ", preserve pitch " << preserve);
            const auto s = session(kind, preserve);
            auto pool = makePool();
            const auto offline =
                renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
            const auto& want = offline.audio.channels[0];
            REQUIRE(want.size() >= 24000);  // timeline seconds: 38400 device frames at 1.25
            CHECK(first(want) > 0.05);
            for (const EngineOptions& options : kBothExecutors) {
                INFO("anticipative " << options.anticipative << ", workers " << options.workers);
                auto rtPool = makePool();
                MediaCache media;
                DummyBackend backend(keyboard({}, 24000 + 4096));
                Engine engine(rtPool, media, options);
                REQUIRE(
                    engine
                        .start(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true})
                        .ok());
                REQUIRE(engine.load(s));
                REQUIRE(engine.awaitPlan());
                engine.play();
                runFrames(engine, backend, options, 24000, 256);
                CHECK(engine.processErrors() == 0);
                engine.stop();
                REQUIRE(engine.outputLatency() == 0);
                const auto& got = backend.capture().channels[0];
                CHECK(first(got) > 0.05);
                CHECK(maxDiff(got, 0, want, 24000) == 0.0);
            }
        }
}

TEST_CASE("selectable console summing: real-time output equals the offline render" *
          doctest::description("rt")) {
    // Three synths, one through a buss by a -3 dB send: every encode and
    // decode stage, under matched and mismatched everyconsole pairs.
    using A = model::ConsoleAlgorithm;
    const model::Session base = synthSession(-3.0, nullptr, 3);
    for (const auto& [encode, decode] :
         {std::pair{A::Console6, A::Console6}, std::pair{A::ConsoleZero, A::Original},
          std::pair{A::BShifty, A::Console9}, std::pair{A::None, A::SinAsin},
          std::pair{A::Console7, A::None}}) {
        CAPTURE(static_cast<int>(encode));
        CAPTURE(static_cast<int>(decode));
        model::EditTxn t(base, 2);
        auto project = t.project();
        project.consoleEncode = encode;
        project.consoleDecode = decode;
        project.seed = 4711;
        t.setProject(project);
        model::Track bus;
        bus.type = model::StripType::Buss;
        bus.parent = kMaster;
        const Id busId = t.create(bus);
        t.modify<model::Track>(kMaster, [&](auto& m) { m.children.push_back(busId); });
        model::Route send;
        send.from.track = Id{model::Kind::Track, 1};
        send.to.track = busId;
        send.volumeDb = -3;
        t.create(send);
        const model::Session s = t.commit().value();
        auto pool = makePool();
        auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
        for (const EngineOptions& options :
             {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 2}}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers);
            auto [rtPool, media, backend, engine] = ManualRig(
                options, {.sampleRate = 48000, .blockSize = 96}, {.captureFrames = 52096});
            REQUIRE(engine.load(s));
            engine.play();
            runCycles(engine, backend, options, 52096 / 96, 96);
            engine.stop();
            CHECK(engine.processErrors() == 0);
            const auto& cap = backend.capture();
            const std::uint32_t L = engine.outputLatency();
            CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 48000) == 0.0);
            CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 48000) == 0.0);
        }
    }
}

TEST_CASE("seeking restarts the console seeds in both executors" * doctest::description("rt")) {
    model::Session s = synthSession();
    model::EditTxn edit(s, 2);
    auto project = edit.project();
    project.setConsole9(true);
    project.seed = 12345;
    edit.setProject(project);
    s = edit.commit().value();
    auto offlinePool = makePool();
    auto reference = requireValue(renderOffline(s, offlinePool, {.endSeconds = 0.1, .threads = 1}));
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        auto [pool, media, backend, engine] =
            ManualRig(withoutDeviceFades(options), {.blockSize = 128}, {.captureFrames = 8192});
        REQUIRE(engine.load(s));
        engine.play();
        if (options.anticipative) REQUIRE(engine.awaitRendered(2048));
        backend.run(16);
        engine.seek(0);
        if (options.anticipative) REQUIRE(engine.awaitRendered(6144));
        backend.run(48);
        engine.stop();
        CHECK(maxDiff(backend.capture().channels[0], 2048, reference.audio.channels[0], 4800) == 0);
        CHECK(maxDiff(backend.capture().channels[1], 2048, reference.audio.channels[1], 4800) == 0);
    }
}

TEST_CASE("a keyed plug-in plays in real time as offline, rendered ahead or live" *
          doctest::description("rt")) {
    // synthSession's track (a sine and a 64-sample latent gain) keys a key mix
    // on a second track. Monitoring that track makes it live: the key then
    // crosses from the renderer to the callback through a frontier ring.
    for (const bool postSolo : {false, true})
        for (const bool monitored : {false, true})
            for (const EngineOptions& options :
                 {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 3}}) {
                INFO("monitored " << monitored << ", anticipative " << options.anticipative
                                  << ", workers " << options.workers);
                model::Session s = synthSession(-3.0, "com.suppleaudio.test.gain");
                {
                    model::EditTxn t(s, 2);
                    auto project = t.project();
                    project.setConsole9(true);
                    project.seed = 8901;
                    t.setProject(project);
                    Id source;
                    for (const auto& e : s.tracks)
                        if (e.id != kMaster) source = e.id;
                    model::Track tr;
                    tr.name = "Keyed";
                    tr.parent = kMaster;
                    const Id keyed = t.create(tr);
                    t.modify<model::Track>(kMaster,
                                           [&](model::Track& m) { m.children.push_back(keyed); });
                    model::FxInstance fx;
                    fx.plugin.id = "com.suppleaudio.test.keymix";
                    const Id f = t.create(fx);
                    t.modify<model::Track>(keyed, [&](model::Track& x) { x.chain.push_back(f); });
                    model::Route key;
                    key.from.track = source;
                    key.to.fx = f;
                    if (postSolo) {
                        key.tap = model::Tap::PostFader;
                        t.modify<model::Track>(
                            keyed, [](auto& keyedTrack) { keyedTrack.solo = model::Solo::On; });
                    }
                    t.create(key);
                    model::Track bus;
                    bus.type = model::StripType::Buss;
                    bus.parent = kMaster;
                    const Id busId = t.create(bus);
                    t.modify<model::Track>(kMaster, [&](auto& m) {
                        std::erase(m.children, keyed);
                        m.children.push_back(busId);
                    });
                    t.modify<model::Track>(keyed, [&](auto& child) { child.parent = busId; });
                    t.modify<model::Track>(busId,
                                           [&](auto& group) { group.children.push_back(keyed); });
                    model::Route send;
                    send.from.track = source;
                    send.to.track = busId;
                    send.tap = model::Tap::PreFader;
                    send.volumeDb = -6;
                    t.create(send);
                    s = t.commit().value();
                }
                if (monitored) s = monitoring(s);  // the last track: the keyed one
                auto pool = makePool();
                auto offline =
                    renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
                auto [rtPool, media, backend, engine] =
                    ManualRig(options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                              {.captureFrames = 48000 * 2 + 4096});
                REQUIRE(engine.load(s));
                if (options.anticipative) REQUIRE(engine.awaitPlan());
                engine.play();
                if (options.anticipative && !monitored)
                    runAhead(engine, backend, (48000 * 2 + 4096) / 128, 128);
                else if (options.anticipative) {
                    REQUIRE(engine.awaitTransport());
                    for (int i = 0; i < (48000 * 2 + 4096) / 128; i += 16) {
                        REQUIRE(engine.awaitRendered(4096));
                        backend.run(16);
                    }
                } else {
                    backend.run((48000 * 2 + 4096) / 128);
                }
                engine.stop();
                CHECK(engine.processErrors() == 0);
                const std::uint32_t L = engine.outputLatency();
                const auto& cap = backend.capture();
                CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
                CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 96000) == 0.0);
                double energy = 0;
                for (std::size_t i = 0; i < 96000; ++i)
                    energy += static_cast<double>(offline.audio.channels[0][i]) *
                              static_cast<double>(offline.audio.channels[0][i]);
                CHECK(energy > 1.0);
            }
}

TEST_CASE("a key routed while playing reaches a plug-in that follows port activation" *
          doctest::description("rt")) {
    // The key mix offers CLAP port activation: a processing instance cannot
    // be told its key is routed now, so it gets a fresh one that is.
    model::Session s = synthSession();
    Id source, keyedFx;
    {
        model::EditTxn t(s, 2);
        for (const auto& e : s.tracks)
            if (e.id != kMaster) source = e.id;
        model::Track tr;
        tr.name = "Keyed";
        tr.parent = kMaster;
        const Id keyed = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(keyed); });
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.keymix";
        keyedFx = t.create(fx);
        t.modify<model::Track>(keyed, [&](model::Track& x) { x.chain.push_back(keyedFx); });
        s = t.commit().value();
    }
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128});
    REQUIRE(engine.load(s));
    engine.play();
    backend.run(8);
    REQUIRE(pool.find(keyedFx));
    CHECK(pool.find(keyedFx)->processing());
    CHECK_FALSE(pool.find(keyedFx)->sidechainActive());
    {
        model::EditTxn t(s, 3);
        model::Route key;
        key.from.track = source;
        key.to.fx = keyedFx;
        t.create(key);
        s = t.commit().value();
    }
    REQUIRE(engine.load(s));
    backend.run(8);
    REQUIRE(pool.find(keyedFx));
    CHECK(pool.find(keyedFx)->sidechainActive());
    engine.stop();
    CHECK(engine.processErrors() == 0);
}

TEST_CASE("auxiliary channels play in real time as offline, rendered ahead or live" *
          doctest::description("rt")) {
    // synthSession's track feeds channels 3/4 of a 4-channel buss whose key
    // mix keys from them. Monitoring a channel under the buss makes the buss
    // live; its aux source must then play live too (aux links stay within
    // one executor).
    for (const bool monitored : {false, true})
        for (const EngineOptions& options :
             {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 3}}) {
            INFO("monitored " << monitored << ", anticipative " << options.anticipative
                              << ", workers " << options.workers);
            model::Session s = synthSession(-3.0, "com.suppleaudio.test.gain");
            {
                model::EditTxn t(s, 2);
                auto project = t.project();
                project.setConsole9(true);
                project.seed = 4321;
                t.setProject(project);
                Id source;
                for (const auto& e : s.tracks)
                    if (e.id != kMaster) source = e.id;
                model::Track bus;
                bus.type = model::StripType::Buss;
                bus.parent = kMaster;
                bus.channels = 4;
                const Id busId = t.create(bus);
                t.modify<model::Track>(kMaster, [&](auto& m) { m.children.push_back(busId); });
                model::FxInstance fx;
                fx.plugin.id = "com.suppleaudio.test.keymix";
                fx.pins.key = {3, 4};
                const Id f = t.create(fx);
                t.modify<model::Track>(busId, [&](model::Track& x) { x.chain.push_back(f); });
                model::Track mon;
                mon.name = "Mon";
                mon.parent = busId;
                const Id monId = t.create(mon);
                t.modify<model::Track>(busId, [&](auto& b) { b.children.push_back(monId); });
                model::Route aux;
                aux.from.track = source;
                aux.to.track = busId;
                aux.tap = model::Tap::PreFader;
                aux.volumeDb = -6;
                aux.channels = {{1, 2}, {3, 4}};
                t.create(aux);
                s = t.commit().value();
            }
            if (monitored) s = monitoring(s);  // the last channel: "Mon", under the buss
            auto pool = makePool();
            auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
            REQUIRE(offline.warnings.empty());
            auto [rtPool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                          {.captureFrames = 48000 * 2 + 4096});
            REQUIRE(engine.load(s));
            if (options.anticipative) REQUIRE(engine.awaitPlan());
            engine.play();
            if (options.anticipative && !monitored)
                runAhead(engine, backend, (48000 * 2 + 4096) / 128, 128);
            else if (options.anticipative) {
                REQUIRE(engine.awaitTransport());
                for (int i = 0; i < (48000 * 2 + 4096) / 128; i += 16) {
                    REQUIRE(engine.awaitRendered(4096));
                    backend.run(16);
                }
            } else {
                backend.run((48000 * 2 + 4096) / 128);
            }
            engine.stop();
            CHECK(engine.processErrors() == 0);
            const std::uint32_t L = engine.outputLatency();
            const auto& cap = backend.capture();
            CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
            CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 96000) == 0.0);
            double energy = 0;
            for (std::size_t i = 0; i < 96000; ++i)
                energy += static_cast<double>(offline.audio.channels[0][i]) *
                          static_cast<double>(offline.audio.channels[0][i]);
            CHECK(energy > 1.0);
        }
}

TEST_CASE("a multi-out instrument's outputs play in real time as offline" *
          doctest::description("rt")) {
    // Drums (6 channels, not to its parent) plays the multi-out fixture with
    // its Kick and Snare on 3/4 and 5/6; the Snare's pair feeds buss K. With
    // "Mon" (under K) monitored, K plays live and Drums with it.
    for (const bool monitored : {false, true})
        for (const EngineOptions& options :
             {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 3}}) {
            INFO("monitored " << monitored << ", anticipative " << options.anticipative
                              << ", workers " << options.workers);
            model::EditTxn t(model::Session::create({.seed = 4321}), 2);
            model::Track drums;
            drums.name = "Drums";
            drums.parent = kMaster;
            drums.channels = 6;
            drums.parentSend.enabled = false;
            const Id drumsId = t.create(drums);
            model::Track bus;
            bus.type = model::StripType::Buss;
            bus.parent = kMaster;
            const Id busId = t.create(bus);
            t.modify<model::Track>(kMaster, [&](auto& m) {
                m.children.push_back(drumsId);
                m.children.push_back(busId);
            });
            model::FxInstance fx;
            fx.plugin.id = "com.suppleaudio.test.multiout";
            fx.pins.out = {1, 2, 3, 4, 5, 6};
            const Id f = t.create(fx);
            t.modify<model::Track>(drumsId, [&](model::Track& x) { x.chain.push_back(f); });
            model::Track mon;
            mon.name = "Mon";
            mon.parent = busId;
            const Id monId = t.create(mon);
            t.modify<model::Track>(busId, [&](auto& b) { b.children.push_back(monId); });
            model::Route snare;
            snare.from.track = drumsId;
            snare.to.track = busId;
            snare.volumeDb = -6;
            snare.channels = {{5, 6}, {1, 2}};
            t.create(snare);
            model::Session s = t.commit().value();
            if (monitored) s = monitoring(s);  // the last channel: "Mon", under the buss
            auto pool = makePool();
            auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
            REQUIRE(offline.warnings.empty());
            auto [rtPool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                          {.captureFrames = 48000 + 4096});
            REQUIRE(engine.load(s));
            if (options.anticipative) REQUIRE(engine.awaitPlan());
            engine.play();
            if (options.anticipative && !monitored)
                runAhead(engine, backend, (48000 + 4096) / 128, 128);
            else if (options.anticipative) {
                REQUIRE(engine.awaitTransport());
                for (int i = 0; i < (48000 + 4096) / 128; i += 16) {
                    REQUIRE(engine.awaitRendered(4096));
                    backend.run(16);
                }
            } else {
                backend.run((48000 + 4096) / 128);
            }
            engine.stop();
            CHECK(engine.processErrors() == 0);
            const std::uint32_t L = engine.outputLatency();
            const auto& cap = backend.capture();
            CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 48000) == 0.0);
            CHECK(maxDiff(cap.channels[1], L, offline.audio.channels[1], 48000) == 0.0);
            double energy = 0;
            for (std::size_t i = 0; i < 48000; ++i)
                energy += static_cast<double>(offline.audio.channels[0][i]) *
                          static_cast<double>(offline.audio.channels[0][i]);
            CHECK(energy > 100.0);
        }
}

TEST_CASE("multiple masters: real-time main output is independent of later roots" *
          doctest::description("rt")) {
    model::EditTxn t(synthSession(), 2);
    model::Track master;
    master.type = model::StripType::Master;
    const Id alt = t.create(master);
    auto project = t.project();
    project.masters.push_back(alt);
    t.setProject(project);
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.patch =
        json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})")
            .value();
    const Id fx = t.create(gain);
    t.modify<model::Track>(alt, [&](auto& tr) { tr.chain.push_back(fx); });
    const auto s = requireValue(t.commit());
    auto pool = makePool();
    auto offline = requireValue(renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 0.1}));
    CHECK(offline.outputLatency == 0);
    auto other =
        requireValue(renderOffline(s, pool, {.master = alt, .startSeconds = 0, .endSeconds = 0.1}));
    CHECK(other.outputLatency == 64);
    for (const auto& options : {kInCallback, EngineOptions{.workers = 3}}) {
        auto [rtPool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 8192});
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, 64, 128);
        CHECK(engine.outputLatency() == 0);
        CHECK(engine.processErrors() == 0);
        engine.stop();
        CHECK(maxDiff(backend.capture().channels[0], 0, offline.audio.channels[0], 4800) == 0);
    }
}

TEST_CASE("a master key is legal and its downstream node follows the live executor") {
    model::EditTxn t(monitoring(synthSession()), 2);
    model::Track alt;
    alt.type = model::StripType::Master;
    const Id root = t.create(alt);
    auto project = t.project();
    project.masters.push_back(root);
    t.setProject(project);
    model::FxInstance keyed;
    keyed.plugin.id = "com.suppleaudio.test.keymix";
    const Id fx = t.create(keyed);
    t.modify<model::Track>(root, [&](auto& tr) { tr.chain.push_back(fx); });
    model::Route key;
    key.from.track = kMaster;
    key.to.fx = fx;
    t.create(key);
    t.modify<model::Track>(kMaster, [](auto& tr) { tr.hwOutput = std::vector<int>{1, 2}; });
    auto s = requireValue(t.commit());
    auto pool = makePool();
    auto plan = requireValue(detail::compile(s, pool, 0, 128));
    CHECK(plan.nodes[plan.mainMaster].live);
    auto other = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                              [&](const auto& n) { return n.id == root; });
    REQUIRE(other != plan.nodes.end());
    CHECK(other->live);
}

TEST_CASE("parallel, oversampled and pdc-ignored FX: real-time output equals the offline render" *
          doctest::description("rt")) {
    model::Session base = synthSession(-3.0);
    model::EditTxn t(base, 2);
    Id track;
    for (const auto& e : base.tracks)
        if (e.value->type == model::StripType::Channel) track = e.id;
    auto gain = [&](const char* latency, auto&& edit) {
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.gain";
        fx.patch = json::parse(std::string(R"({"schema": "supple.test-gain-patch/1.0", "params": )"
                                           R"({"gain": -6, "latency": ")") +
                               latency + "\"}}")
                       .value();
        edit(fx);
        const Id f = t.create(fx);
        t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(f); });
    };
    gain("short", [](model::FxInstance& f) { f.oversampling = 4; });
    gain("none", [](model::FxInstance& f) { f.parallel = true; });
    gain("short", [](model::FxInstance& f) { f.pdc = model::PdcMode::Ignore; });
    const model::Session s = t.commit().value();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto pool = makePool();
        auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
        CHECK(offline.warnings.empty());
        CHECK(offline.outputLatency == 80 + 16);  // 4x round trip, 64 at the high rate
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        const std::uint32_t L = engine.outputLatency();
        CHECK(L == 96u);
        CHECK(engine.processErrors() == 0);
        for (std::size_t c = 0; c < 2; ++c)
            CHECK(maxDiff(backend.capture().channels[c], L, offline.audio.channels[c], 96000) ==
                  0.0);
    }
}

TEST_CASE("tiny signals and long decays render identically in every executor and the bridge" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    const auto dir = tinyMedia("executors");
    const auto full = tinySignalSession(true, false);
    const auto reference = renderTiny(full, dir, 1);

#if defined(__SSE2__)
    // The policy, in the reference: nothing subnormal leaves a node, and the
    // probe (in process and bridged) ran with FTZ/DAZ. It equals the plain
    // path where its intermediate stays normal and is zero elsewhere, while
    // the plain path keeps tiny normal values.
    const auto x = tinySignal();
    for (const auto& y : reference.audio.channels) {
        CHECK(subnormals(y) == 0);
        CHECK(y[kTinySegment] != 0.0f);  // 1e-9 through linear strips alone
        std::size_t sourceSubnormalsHeard = 0;
        for (std::size_t i = 3 * kTinySegment; i < 4 * kTinySegment; ++i)
            sourceSubnormalsHeard += y[i] != 0.0f;
        CHECK(sourceSubnormalsHeard == 0);
        for (std::size_t probe : {kTinySpacing, 2 * kTinySpacing}) {
            INFO("probe at " << probe);
            std::size_t wrong = 0, flushed = 0;
            for (std::size_t i = 0; i < kTinyFixture; ++i) {
                const bool normal = std::fabs(x[i]) >= 0x1p-26f;
                const float expected = normal ? y[i] : 0.0f;
                wrong += y[probe + i] != expected;
                flushed += !normal && y[i] != 0.0f;
            }
            CHECK(wrong == 0);
            CHECK(flushed > 2000);  // the probe flushed what the plain path kept
        }
    }
    // The offline stem decoder runs under the same policy as the graph.
    std::optional<Id> plain;
    for (const auto& entry : full.tracks)
        if (entry.value->name == "Plain") plain = entry.id;
    REQUIRE(plain);
    const auto stem = renderTiny(full, dir, 1, plain);
    for (const auto& y : stem.audio.channels) CHECK(subnormals(y) == 0);
#endif

    const auto threaded = renderTiny(full, dir, 4);
    for (unsigned c = 0; c < 2; ++c)
        CHECK(maxDiff(threaded.audio.channels[c], 0, reference.audio.channels[c], kTinyFrames) ==
              0.0);

    // Rendered ahead, serially and with background workers (the bridge runs there).
    for (int workers : {0, 3}) {
        INFO("anticipative, workers " << workers);
        const auto heard = playTiny(full, dir, {.workers = workers}, 128);
        for (unsigned c = 0; c < 2; ++c)
            CHECK(maxDiff(heard[c], 0, reference.audio.channels[c], kTinyFrames) == 0.0);
    }
    // In the callback, serially and with live helpers. A bridged stage passes
    // through on a callback node by contract, so these sessions have none.
    const auto callbackSession = tinySignalSession(false, false);
    const auto callbackReference = renderTiny(callbackSession, dir, 1);
    for (unsigned c = 0; c < 2; ++c)
        CHECK(maxDiff(callbackReference.audio.channels[c], 0, reference.audio.channels[c],
                      2 * kTinySpacing) == 0.0);
    for (int workers : {0, 3})
        for (std::uint32_t block : {128u, 64u}) {
            INFO("in the callback, workers " << workers << ", block " << block);
            const auto heard =
                playTiny(callbackSession, dir, {.anticipative = false, .workers = workers}, block);
            for (unsigned c = 0; c < 2; ++c)
                CHECK(maxDiff(heard[c], 0, callbackReference.audio.channels[c], kTinyFrames) ==
                      0.0);
        }
    // Live nodes on the callback and its helpers, the rest (and the bridge)
    // rendered ahead.
    const auto live = tinySignalSession(true, true);
    const auto liveReference = renderTiny(live, dir, 1);
    for (unsigned c = 0; c < 2; ++c)
        CHECK(maxDiff(liveReference.audio.channels[c], 0, reference.audio.channels[c],
                      kTinyFrames) == 0.0);
    const auto heard = playTiny(live, dir, {.workers = 3}, 128);
    for (unsigned c = 0; c < 2; ++c)
        CHECK(maxDiff(heard[c], 0, liveReference.audio.channels[c], kTinyFrames) == 0.0);
    std::filesystem::remove_all(dir);
}

#if defined(__SSE2__)
TEST_CASE("the device thread's MXCSR is restored after every node" * doctest::description("rt")) {
    struct ScopedMxcsr {
        unsigned saved = _mm_getcsr();
        explicit ScopedMxcsr(unsigned value) { _mm_setcsr(value); }
        ~ScopedMxcsr() { _mm_setcsr(saved); }
        ScopedMxcsr(const ScopedMxcsr&) = delete;
        ScopedMxcsr& operator=(const ScopedMxcsr&) = delete;
    };
    constexpr unsigned kControl = 0xffc0;  // without the sticky exception flags
    const auto dir = tinyMedia("mxcsr");
    const auto callbackSession = tinySignalSession(false, false);
    const auto liveSession = tinySignalSession(false, true);
    const auto callbackReference = renderTiny(callbackSession, dir, 1);
    const auto liveReference = renderTiny(liveSession, dir, 1);
    // The measured callback (FTZ and DAZ clear), then FTZ alone: whatever the
    // device thread brings, it gets back, and the output does not depend on it.
    for (unsigned before : {0x1f80u, 0x9f80u})
        for (int variant = 0; variant < 3; ++variant) {
            INFO("MXCSR " << before << ", variant " << variant);
            const bool live = variant == 2;
            const EngineOptions options =
                live ? EngineOptions{.workers = 3}
                     : EngineOptions{.anticipative = false, .workers = variant == 0 ? 0 : 3};
            unsigned during = 0, after = 0;
            std::vector<std::vector<float>> heard;
            {
                ScopedMxcsr device(before);
                heard = playTiny(live ? liveSession : callbackSession, dir, options, 128,
                                 [&] { during = _mm_getcsr(); });
                after = _mm_getcsr();  // after the backend's final, zero-frame callback
            }
            CHECK((during & kControl) == before);
            CHECK((after & kControl) == before);
            const auto& reference = live ? liveReference : callbackReference;
            for (unsigned c = 0; c < 2; ++c)
                CHECK(maxDiff(heard[c], 0, reference.audio.channels[c], kTinyFrames) == 0.0);
        }
    std::filesystem::remove_all(dir);
}

#endif
