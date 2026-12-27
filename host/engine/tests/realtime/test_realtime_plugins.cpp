// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plug-ins in the engine: outputs, quarantine and faults.
#include <doctest/doctest.h>

#include <clap/plugin.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <supple/audio/audio_file.h>
#include <supple/base/thread.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>

#include "../../../../tests/file_platform.h"
#include "../../../clap-host/tests/lifecycle_gate.h"
#include "../../../clap-host/tests/scope_probe.h"
#include "engine_test_access.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

// synthSession's two tracks, hard left and right, each through the gain
// fixture with its 64 frames of latency, in `isolation`. The left one's stage
// is the crash fixture instead, `os` times oversampled: bypassed, or turning
// to `mode` at beat 0.25 (frame 6000, in the first note).
struct FaultSession {
    model::Session session;
    Id crash, peer, sibling;  // the stages, and the right-hand track
};

FaultSession faultSession(double mode, model::Isolation isolation, int os, bool bypass) {
    const model::Session base = synthSession(0.0, "com.suppleaudio.test.gain", 2);
    const auto& tracks = base.tracks.find(kMaster)->children;
    FaultSession out{{},
                     base.tracks.find(tracks[0])->chain[1],
                     base.tracks.find(tracks[1])->chain[1],
                     tracks[1]};
    model::EditTxn t(base, 2);
    for (std::size_t k = 0; k < 2; ++k)
        t.modify<model::Track>(tracks[k],
                               [&](model::Track& x) { x.pan = k == 0 ? -100.0 : 100.0; });
    t.modify<model::FxInstance>(out.peer, [&](model::FxInstance& fx) { fx.isolation = isolation; });
    t.modify<model::FxInstance>(out.crash, [&](model::FxInstance& fx) {
        fx.plugin.id = "com.suppleaudio.test.crash";
        fx.patch.reset();
        fx.isolation = isolation;
        fx.oversampling = os;
        fx.bypass = bypass;
    });
    if (!bypass) {
        model::Envelope env;
        env.target = {out.crash, "Mode"};
        env.points = {{0.0, 0.0, model::PointShape::Square, 0.0},
                      {0.25, mode, model::PointShape::Square, 0.0}};
        t.create(env);
    }
    out.session = t.commit().value();
    return out;
}

// What the device or a file feeds the invalid-input cases at frame f: a slow
// sine on each side, but over [kBadFrom, kBadTo), when `bad`, NaN on the
// left and infinities of both signs on the right.
constexpr std::int64_t kBadFrom = 3000, kBadTo = 3300;

float fedSample(std::uint32_t channel, std::int64_t f, bool bad) {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    if (f >= kBadFrom && f < kBadTo) {
        if (!bad) return 0.0f;
        return channel == 0 ? std::numeric_limits<float>::quiet_NaN() : f % 2 ? kInf : -kInf;
    }
    return static_cast<float>(channel == 0 ? 0.5 * std::sin(double(f) * 0.01)
                                           : -0.25 * std::sin(double(f) * 0.013));
}

// One track: the crash fixture passing audio through (mode 0), `isolation`,
// then the gain at -12 dB with 64 frames of latency, in process; both
// healthy. It hears the device, monitored, or `file` as an item from 0.
struct FedSession {
    model::Session session;
    Id pass, gain;
};

FedSession fedSession(model::Isolation isolation, const char* file, std::int64_t frames) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track tr;
    tr.name = "Fed";
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
    FedSession out;
    model::FxInstance pass;
    pass.plugin.id = "com.suppleaudio.test.crash";
    pass.isolation = isolation;
    out.pass = t.create(pass);
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.isolation = model::Isolation::InProcess;
    gain.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
        "params":{"gain":-12,"latency":"short"}})")
                     .value();
    out.gain = t.create(gain);
    t.modify<model::Track>(track, [&](model::Track& x) {
        x.chain.push_back(out.pass);
        x.chain.push_back(out.gain);
    });
    if (file) {
        model::Take take;
        take.source = t.create(model::MediaSource{file, "", "wav", 48000, 2, frames});
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.length = double(frames) / 48000;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    } else {
        model::Route r;
        r.from.hwChannels = std::vector<int>{1, 2};
        r.to.track = track;
        const Id in = t.create(r);
        t.modify<model::Track>(track, [&](model::Track& x) {
            x.record.input = in;
            x.record.monitor = model::Monitor::On;
            x.record.armed = true;
        });
    }
    out.session = t.commit().value();
    return out;
}

}  // namespace

// Execution scopes are compiled into every plug-in entry. They must not change a sample,
// must be open whenever plug-in code runs (so a crash inside it is attributable), and must
// leave nothing behind, in both executors and the offline render.
TEST_CASE(
    "execution scopes are open while a plug-in processes and change nothing, in both "
    "executors and offline" *
    doctest::description("rt")) {
    namespace probe = supple::scopeprobe;
    using diagctx::Entry;
    model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
    probe::Observer observer(FIXTURE_CLAP_PATH);
    const auto untracked = diagctx::table().header.untracked.load();

    // Which cells are in a Process scope, how often, and whether anything else was open.
    const auto check = [&](const std::vector<probe::Sighting>& seen, const char* what) {
        CAPTURE(what);
        const auto calls = probe::phase(seen, "process");
        CHECK(calls.size() > 100);
        // Exactly one word is open inside the plug-in's process: this instance's audio word.
        CHECK(probe::onlyOpen(seen, "process", Entry::Process, true));
        // The other callbacks the engine makes (activate, start, stop, reset, ...) are also
        // scoped; none of them ever sees a second word open.
        for (const auto& call : seen) {
            CHECK(call.count >= 1);
            CHECK(call.more == 0);
            for (std::size_t i = 0; i < call.count; ++i)
                CHECK(call.open[i].word.stack > call.observerFrame);
        }
        // Nothing is left open when the run is over.
        for (std::uint32_t cell = 0; cell < diagctx::kMaxInstances; ++cell) {
            CHECK(diagctx::unpackWord(diagctx::table().instances[cell].audio.load()).kind ==
                  Entry::None);
            CHECK(diagctx::unpackWord(diagctx::table().instances[cell].main.load()).kind ==
                  Entry::None);
        }
        CHECK(diagctx::table().header.untracked.load() == untracked);
    };

    auto pool = makePool();
    const auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 2.0}).value();
    check(observer.take(), "offline");

    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 3}}) {
        CAPTURE(options.workers);
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        REQUIRE(engine.load(s));
        (void)observer.take();  // the load's own scoped calls are not what is checked here
        engine.play();
        runCycles(engine, backend, options, (48000 * 2 + 4096) / 128, 128);
        engine.stop();
        const auto seen = observer.take();
        const std::uint32_t L = engine.outputLatency();
        const auto& cap = backend.capture();
        // Real-time output is still the offline render, sample for sample.
        CHECK(maxDiff(cap.channels[0], L, offline.audio.channels[0], 96000) == 0.0);
        check(seen, options.anticipative ? "anticipative executor" : "in-callback executor");
    }
}

TEST_CASE("a live processing error quarantines the failing stage and silences its instrument" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        const auto session = monitoring(synthSession());
        auto [pool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}, {.captureFrames = 512});
        REQUIRE(engine.load(session));
        if (options.anticipative) REQUIRE(engine.awaitPlan());
        engine.play();
        if (options.anticipative) REQUIRE(engine.awaitTransport());
        backend.run(2);
        // A process error in the in-tree instrument for one cycle (the manual
        // backend runs the callback on this thread). The callback quarantines
        // it and lets go of it after that block: playing again, it stays silent.
        host::Instance* instrument = nullptr;
        for (const auto& fx : session.fx) instrument = pool.find(fx.id);  // the only FX
        REQUIRE(instrument != nullptr);
        auto* raw = const_cast<clap_plugin_t*>(instrument->raw());
        REQUIRE(raw != nullptr);
        const auto working = raw->process;
        raw->process = [](const clap_plugin_t*, const clap_process_t*) {
            return clap_process_status{CLAP_PROCESS_ERROR};
        };
        backend.run(1);
        raw->process = working;
        backend.run(1);
        CHECK(instrument->processFault() == host::Instance::ProcessFault::Error);
        CHECK_FALSE(instrument->processing());
        // No plan needed: service() records the failure and deactivates it.
        const auto generation = EngineTestAccess::latestPlan(engine).generation;
        engine.service();
        CHECK_FALSE(instrument->active());
        CHECK(EngineTestAccess::latestPlan(engine).generation == generation);
        const auto failures = pool.failedErrors();
        REQUIRE(failures.size() == 1);
        CHECK(failures.front().second.code == "engine.plugin_process");
        CHECK(engine.processErrors() == 1);
        engine.stop();
        const auto& captured = backend.capture().channels[0];
        REQUIRE(captured.size() >= 512);
        CHECK(std::any_of(captured.begin() + 128, captured.begin() + 256,
                          [](float sample) { return std::abs(sample) > 0.01f; }));
        CHECK(std::all_of(captured.begin() + 256, captured.begin() + 512,
                          [](float sample) { return sample == 0.0f; }));
    }
}

TEST_CASE("a mute while playing fades over 10 ms instead of clicking" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
    model::Session s = synthSession(0.0);
    REQUIRE(engine.load(s));
    engine.play();
    backend.run(10);  // 2560 frames
    model::EditTxn t(s, 2);
    for (const auto& e : s.tracks)
        if (e.id != kMaster) t.modify<model::Track>(e.id, [](model::Track& x) { x.mute = true; });
    REQUIRE(engine.load(t.commit().value()));
    backend.run(10);
    engine.stop();
    const auto& L = backend.capture().channels[0];
    auto peakOf = [&](std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to; ++i) m = std::max(m, std::fabs(double(L[i])));
        return m;
    };
    const double before = peakOf(0, 2560);
    CHECK(peakOf(2560, 2560 + 184) > 0.5 * before);  // still fading
    CHECK(peakOf(2560 + 480, 5120) == 0.0);          // silent after 10 ms
    double jump = 0;  // no sample-to-sample step bigger than the sine's own slope
    for (std::size_t i = 2400; i < 3200; ++i)
        jump = std::max(jump, std::fabs(double(L[i]) - double(L[i - 1])));
    CHECK(jump < 0.02);
}

TEST_CASE("wet and bypass edits retarget an active ramp without a step" *
          doctest::description("rt")) {
    for (const bool bypass : {false, true}) {
        INFO("bypass " << bypass);
        model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
        Id effect;
        {
            model::EditTxn t(s, 2);
            for (const auto& e : s.fx)
                if (e.value->plugin.id == "com.suppleaudio.test.gain") {
                    effect = e.id;
                    t.modify<model::FxInstance>(e.id, [](model::FxInstance& f) {
                        f.patch =
                            json::parse(
                                R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":-12,"latency":"short"}})")
                                .value();
                    });
                }
            s = t.commit().value();
        }
        auto [pool, media, backend, engine] = ManualRig(
            kInCallback, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 8192});
        REQUIRE(engine.load(s));
        engine.play();
        backend.run(10);
        auto edit = [&](bool turnOff, std::uint64_t version) {
            model::EditTxn t(s, version);
            t.modify<model::FxInstance>(effect, [&](model::FxInstance& f) {
                if (bypass)
                    f.bypass = turnOff;
                else
                    f.wet = turnOff ? 0.0 : 100.0;
            });
            s = t.commit().value();
            REQUIRE(engine.load(s));
        };
        edit(true, 3);
        backend.run(1);  // 256 samples into the 480-sample ramp
        edit(false, 4);
        backend.run(12);
        engine.stop();
        const auto& audio = backend.capture().channels[0];
        double step = 0, baselineStep = 0;
        for (std::size_t i = 2000; i < 2500; ++i)
            baselineStep =
                std::max(baselineStep, std::fabs(double(audio[i]) - double(audio[i - 1])));
        for (std::size_t i = 2700; i < 2900; ++i)
            step = std::max(step, std::fabs(double(audio[i]) - double(audio[i - 1])));
        CHECK(step < baselineStep + 0.005);
        double early = 0, final = 0;
        for (std::size_t i = 2000; i < 2500; ++i)
            early = std::max(early, std::fabs(double(audio[i])));
        for (std::size_t i = 3800; i < 4300; ++i)
            final = std::max(final, std::fabs(double(audio[i])));
        CHECK(final == doctest::Approx(early).epsilon(0.02));
    }
}

TEST_CASE("plugin outputs retain FX epoch timeline flags addresses and counted overflow") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    const auto session = edgeSession(13);
    const auto fx = session.fx.begin()->id;
    REQUIRE(engine.load(session));
    engine.seek(.5);
    engine.play();
    backend.run(1);
    auto first = engine.takePluginOutputs();
    REQUIRE(first.events.size() == 256);
    CHECK(first.dropped == 900 - 256);
    // The drop names its FX, once, for a recovery of that FX alone.
    CHECK(first.droppedFx == std::vector<model::Id>{fx});
    CHECK_FALSE(first.droppedAll);
    CHECK(first.events[0].fx == fx);
    CHECK(first.events[0].planGeneration == EngineTestAccess::latestPlan(engine).generation);
    CHECK(first.events[0].epoch == EngineTestAccess::epoch(engine));
    CHECK(first.events[0].timelineSample == 24001);
    CHECK(first.events[0].event.kind == host::OutputEvent::Kind::GestureBegin);
    CHECK(first.events[1].event.kind == host::OutputEvent::Kind::ParamValue);
    CHECK(first.events[2].event.kind == host::OutputEvent::Kind::GestureEnd);
    const auto& value = first.events[1].event;
    CHECK(value.flags == (host::OutputEvent::IsLive | host::OutputEvent::DontRecord));
    CHECK(value.port == 1);
    CHECK(value.channel == 2);
    CHECK(value.key == 3);
    CHECK(value.noteId == 4);
    CHECK_FALSE(first.events[1].idle);
    backend.run(20);
    auto overflow = engine.takePluginOutputs();
    CHECK(overflow.events.size() == 4096);
    CHECK(overflow.dropped == first.dropped + 20 * 900 - 4096);
    CHECK(engine.pluginOutputDrops() == overflow.dropped);
    CHECK(overflow.droppedFx == std::vector<model::Id>{fx});
    const auto quiet = engine.takePluginOutputs();
    CHECK(quiet.events.empty());
    CHECK(quiet.droppedFx.empty());  // nothing dropped since
    CHECK_FALSE(quiet.droppedAll);
}

TEST_CASE("idle flush outputs join the main-thread engine take API") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    const auto session = edgeSession(10);
    const auto fx = session.fx.begin()->id;
    REQUIRE(engine.load(session));
    engine.service();
    auto outputs = engine.takePluginOutputs();
    REQUIRE(outputs.events.size() == host::Instance::IdleOutputs::kCapacity);
    CHECK(outputs.dropped == 1800 - host::Instance::IdleOutputs::kCapacity);
    for (const auto& output : outputs.events) {
        CHECK(output.idle);
        CHECK(output.fx == fx);
    }
    CHECK((outputs.events[1].event.flags & host::OutputEvent::DontRecord) != 0);
}

TEST_CASE("plug-ins keep running while the transport is stopped, in both executors") {
    // Hosts run plug-ins while stopped: a sampler loads the file its editor
    // picked only in process() (LSP's multi-samplers do). The edge fixture
    // reports every call with an output event.
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.renderBlock = 64, .renderAheadMs = 20, .workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 64, .inputs = 2});
        REQUIRE(engine.load(edgeSession(0)));
        if (options.anticipative) REQUIRE(engine.awaitPlan());
        std::size_t calls = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (calls < 8 && std::chrono::steady_clock::now() < deadline) {
            backend.run(1);
            calls += engine.takePluginOutputs().events.size();
            if (options.anticipative) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(calls >= 8);
        CHECK(engine.processErrors() == 0);
    }
}

TEST_CASE("both anticipative executors publish plug-in outputs through their own queues") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = true, .renderBlock = 64, .renderAheadMs = 20, .workers = 2},
                  {.sampleRate = 48000, .blockSize = 64, .inputs = 2});
    auto session = edgeSession(12, false, true);
    model::EditTxn edit(session, 2);
    model::Track track;
    track.parent = kMaster;
    track.name = "Rendered";
    const auto tr = edit.create(track);
    edit.modify<model::Track>(kMaster, [&](auto& master) { master.children.push_back(tr); });
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    const auto renderedFx = edit.create(fx);
    edit.modify<model::Track>(tr, [&](auto& t) { t.chain.push_back(renderedFx); });
    session = edit.commit().value();
    REQUIRE(engine.load(session));
    engine.play();
    REQUIRE(engine.awaitRendered(128));
    backend.run(2);
    auto outputs = engine.takePluginOutputs();
    CHECK(std::any_of(outputs.events.begin(), outputs.events.end(), [&](const auto& output) {
        return output.fx == renderedFx && output.anticipative;
    }));
    CHECK(std::any_of(outputs.events.begin(), outputs.events.end(), [&](const auto& output) {
        return output.fx != renderedFx && !output.anticipative;
    }));
    CHECK(outputs.dropped == 0);
}

TEST_CASE("plug-in output timeline samples subtract the latency ahead of the stage") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 128});
    auto session = synthSession(0, "com.suppleaudio.test.gain");
    model::EditTxn edit(session, 2);
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    const auto outputFx = edit.create(fx);
    for (const auto& track : session.tracks)
        if (!track.value->chain.empty())
            edit.modify<model::Track>(track.id, [&](auto& t) { t.chain.push_back(outputFx); });
    session = edit.commit().value();
    REQUIRE(engine.load(session));
    engine.seek(.5);
    engine.play();
    backend.run(1);
    const auto outputs = engine.takePluginOutputs();
    REQUIRE(outputs.events.size() == 1);
    CHECK(outputs.events[0].fx == outputFx);
    CHECK(outputs.events[0].timelineSample == 24000 - 64);
}

TEST_CASE("a plug-in's output after a loop's turn is placed where the song it heard was") {
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.renderBlock = 128, .workers = 0}}) {
        CAPTURE(options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 128});
        // Its gain has 64 frames of latency, and Test Edge says something in every call.
        auto session = synthSession(0, "com.suppleaudio.test.gain");
        model::EditTxn edit(session, 2);
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        const auto outputFx = edit.create(fx);
        for (const auto& track : session.tracks)
            if (!track.value->chain.empty())
                edit.modify<model::Track>(track.id, [&](auto& t) { t.chain.push_back(outputFx); });
        REQUIRE(engine.load(edit.commit().value()));
        engine.setLoop(.5, .5 + 1024. / 48000, true);
        engine.seek(.5);
        engine.play();
        std::vector<std::int64_t> places;
        for (int i = 0; i < 24; ++i) {
            if (options.anticipative) REQUIRE(engine.awaitRendered(128));
            backend.run(1);
            for (const auto& event : engine.takePluginOutputs().events)
                places.push_back(event.timelineSample);
        }
        // The pass began at a standstill, so nothing of the song came before. A block ends where
        // the song turns, and where what the plug-in hears does. Then the callback does the rest
        // of its period, and the renderer a whole block.
        constexpr std::int64_t kPass = 1024, kBlock = 128, kLate = 64;
        std::vector<std::int64_t> expected;
        for (std::int64_t at = 0; expected.size() < 19;) {
            const std::int64_t heard = at - kLate;
            expected.push_back(24000 + (heard < 0 ? heard : heard % kPass));
            const auto left = [&](std::int64_t place, std::int64_t length) {
                return place < 0 ? kBlock : length - place % length;
            };
            at += std::min({options.anticipative ? kBlock : left(at, kBlock), left(at, kPass),
                            left(heard, kPass)});
        }
        // How many blocks the renderer ran before the song started, and how far ahead it is at the
        // end, is up to its thread.
        places.erase(places.begin(), std::ranges::find(places, expected.front()));
        REQUIRE(places.size() >= expected.size());
        places.resize(expected.size());
        CHECK(places == expected);
        CHECK(engine.processErrors() == 0);
    }
}

TEST_CASE("a bypassed note target still receives note releases before it resumes") {
    auto [pool, media, backend, engine] = ManualRig(
        {.anticipative = false}, {.sampleRate = 48000, .blockSize = 64}, {.captureFrames = 32000});
    const auto session = synthSession();
    const auto fx = session.fx.begin()->id;
    REQUIRE(engine.load(session));
    engine.play();
    backend.run(1);
    model::EditTxn bypass(session, 2);
    bypass.modify<model::FxInstance>(fx, [](auto& value) { value.bypass = true; });
    const auto bypassed = bypass.commit().value();
    REQUIRE(engine.load(bypassed));
    backend.run(250);  // the first note-off, before the next note-on
    model::EditTxn resume(bypassed, 3);
    resume.modify<model::FxInstance>(fx, [](auto& value) { value.bypass = false; });
    REQUIRE(engine.load(resume.commit().value()));
    backend.run(20);
    float peak = 0;
    for (std::size_t i = 251 * 64; i < 271 * 64; ++i)
        peak = std::max(peak, std::fabs(backend.capture().channels[0][i]));
    CHECK(peak == 0);  // the held voice was released while bypassed
}

TEST_CASE("pause resets DSP and its owned voice tracker together") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    REQUIRE(engine.load(synthSession()));
    engine.play();
    backend.run(1);
    const auto& plan = EngineTestAccess::latestPlan(engine);
    CHECK(std::any_of(plan.nodes.begin(), plan.nodes.end(), [](const auto& node) {
        return !node.chain.empty() && !node.chain[0].voices.empty();
    }));
    engine.pause();
    backend.run(1);
    for (const auto& node : plan.nodes) {
        for (const auto& stage : node.chain) CHECK(stage.voices.empty());
        CHECK(
            std::all_of(node.held.begin(), node.held.end(), [](auto count) { return count == 0; }));
    }
}

TEST_CASE(
    "a process fault refuses an offline render; live, its stage plays its compensated dry "
    "while the sibling and the bridge play on" *
    doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    struct Case {
        double mode;  // 10: CLAP_PROCESS_ERROR, 11: non-finite output
        model::Isolation isolation;
        bool anticipative;
        int os;
    };
    // Every sample of [from, to) finite, and one louder than 0.05.
    const auto audible = [](const std::vector<float>& ch, std::size_t from, std::size_t to) {
        bool loud = false;
        for (std::size_t i = from; i < to; ++i) {
            if (!std::isfinite(ch[i])) return false;
            loud |= std::fabs(ch[i]) > 0.05f;
        }
        return loud;
    };
    for (const Case& c : {Case{10.0, model::Isolation::InProcess, false, 2},
                          Case{11.0, model::Isolation::InProcess, true, 2},
                          Case{10.0, model::Isolation::SharedBridge, true, 1},
                          Case{11.0, model::Isolation::SharedBridge, false, 2}}) {
        CAPTURE(c.mode);
        CAPTURE(static_cast<int>(c.isolation));
        CAPTURE(c.anticipative);
        CAPTURE(c.os);
        const bool shared = c.isolation == model::Isolation::SharedBridge;
        const bool error = c.mode == 10.0;
        const FaultSession faulted = faultSession(c.mode, c.isolation, c.os, false);
        {
            // Offline there is no quarantine to play through: the render is
            // refused, while a shared bridge's other plug-in plays on.
            auto pool = makePool();
            const Error refused =
                requireError(renderOffline(faulted.session, pool, {.endSeconds = 0.5}));
            CHECK(refused.code == "engine.process_error");
            CHECK_FALSE(refused.hint.empty());
            if (shared) {
                host::Instance* peer = pool.find(faulted.peer);
                REQUIRE(peer != nullptr);
                const int pid = peer->bridgePid();
                CHECK(pid > 0);
                const auto sibling = requireValue(renderOffline(
                    faulted.session, pool, {.endSeconds = 0.25, .track = faulted.sibling}));
                CHECK(audible(sibling.audio.channels[1], 0, sibling.audio.frames()));
                CHECK(peer->bridgePid() == pid);
                CHECK_FALSE(peer->failed());
            }
        }
        // What the faulty track plays once quarantined: its stage bypassed.
        auto refPool = makePool();
        const auto ref = requireValue(renderOffline(
            faultSession(c.mode, c.isolation, c.os, true).session, refPool, {.endSeconds = 1.0}));
        REQUIRE(ref.audio.channels.size() == 2);
        REQUIRE(ref.audio.frames() >= 48000);

        const EngineOptions options = patient({.anticipative = c.anticipative, .workers = 0});
        auto [pool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 + 2048});
        REQUIRE(engine.load(faulted.session));
        host::Instance* crash = pool.find(faulted.crash);
        host::Instance* peer = pool.find(faulted.peer);
        REQUIRE(crash != nullptr);
        REQUIRE(peer != nullptr);
        const int pid = peer->bridgePid();
        if (shared) CHECK((pid > 0 && crash->bridgePid() == pid));
        const std::uint32_t latency = engine.outputLatency();
        CHECK(latency == ref.outputLatency);
        if (c.os > 1) CHECK(latency > 64u);  // the oversampled stage's own latency leads
        engine.play();
        // Well past the fault: quarantined, counted once, and let go by its
        // executor after the block. service() records the failure and
        // deactivates it, with no plan to wait for.
        runFrames(engine, backend, options, 24576, 128);
        CHECK(crash->processFault() == (error ? host::Instance::ProcessFault::Error
                                              : host::Instance::ProcessFault::NonFinite));
        CHECK_FALSE(crash->processing());
        CHECK(engine.processErrors() == 1);
        engine.service();
        CHECK_FALSE(crash->active());
        const auto failures = pool.failedErrors();
        REQUIRE(failures.size() == 1);
        const auto& [failedFx, failure] = failures.front();
        CHECK(failedFx == faulted.crash);
        CHECK(failure.code == (error ? "engine.plugin_process" : "engine.plugin_nonfinite"));
        CHECK(failure.path == "/fx/" + faulted.crash.str());
        CHECK_FALSE(failure.message.empty());
        CHECK_FALSE(failure.hint.empty());
        CHECK(pool.failureIncident(faulted.crash).empty());  // no bridge incident
        // The rest of 1 s and the latency.
        runFrames(engine, backend, options, 48000 + std::int64_t{latency} + 256 - 24576, 128);
        CHECK(engine.processErrors() == 1);
        CHECK(engine.outputLatency() == latency);
        CHECK(engine.bridgeLateCycles() == 0);
        CHECK(engine.anticipationMisses() == 0);
        CHECK_FALSE(peer->failed());
        if (shared) CHECK(peer->bridgePid() == pid);
        engine.stop();

        // A render using an already quarantined pool reports the live
        // failure as a warning and preserves the bypass latency and audio.
        const auto again = requireValue(renderOffline(faulted.session, pool, {.endSeconds = 1.0}));
        CHECK(again.outputLatency == latency);
        CHECK(again.audio.channels == ref.audio.channels);
        CHECK(std::any_of(again.warnings.begin(), again.warnings.end(), [&](const auto& warning) {
            return warning.find(failure.code) != std::string::npos;
        }));

        const auto& cap = backend.capture();
        REQUIRE(cap.channels.size() == 2);
        REQUIRE(cap.frames() >= latency + 48000);
        for (std::size_t ch = 0; ch < 2; ++ch) {
            CAPTURE(ch);
            CHECK(audible(cap.channels[ch], 0, cap.frames()));
            CHECK(audible(ref.audio.channels[ch], 16384, 48000));
            // Bit for bit as bypassed: the faulty track (left) once its
            // oversampled stage's filters no longer differ from its dry path,
            // the sibling (right) throughout.
            const std::size_t from = ch == 0 && c.os > 1 ? 16384 : 0;
            const auto& want = ref.audio.channels[ch];
            CHECK(std::equal(want.begin() + from, want.begin() + 48000,
                             cap.channels[ch].begin() + latency + from));
        }
    }
}

TEST_CASE("a late bridged effect plays its compensated dry live, stays healthy and resumes" *
          doctest::description("rt")) {
    // A live block a bridged effect does not answer in time is not silence:
    // its stage plays its dry, delayed by its latency as when bypassed. The
    // instance is neither failed nor quarantined; from its next answered
    // block the stage ramps back to its wet level over 10 ms, then plays as
    // if nothing had happened. The gain (-12 dB, 64 frames of latency)
    // follows the in-process sine, whose first note is held through it. One
    // chosen process() waits at the lifecycle gate until the test opens it
    // after that cycle: late however fast the machine, while the 1 s deadline
    // keeps every other block on time (as for the echo's lost block).
    host::setBridgeExecutable(BRIDGE_PATH);
    const auto build = [](model::Isolation isolation, bool bypass, Id& gain) {
        auto base = monitoring(synthSession(0, "com.suppleaudio.test.gain"));
        model::EditTxn t(base, 2);
        for (const auto& fx : base.fx)
            if (fx.value->plugin.id == "com.suppleaudio.test.gain") {
                gain = fx.id;
                t.modify<model::FxInstance>(fx.id, [&](auto& f) {
                    f.isolation = isolation;
                    f.bypass = bypass;
                    f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                        "params":{"gain":-12,"latency":"short"}})")
                                  .value();
                });
            }
        return t.commit().value();
    };
    constexpr std::uint32_t kBlock = 128;
    constexpr int kLate = 16, kPlayed = 96;  // cycles from play; the late one is in the first note
    constexpr int kRamp = (480 + kBlock - 1) / kBlock;  // blocks of the plan's 10 ms wet ramp
    constexpr int kStartRoom = 4000;  // stopped cycles, 10 ms apart, for the bridge's start
    // In process, `preRoll` cycles stopped (the sine silent), then kPlayed
    // playing: what each block plays processed, or bypassed (its dry).
    const auto reference = [&](const EngineOptions& options, bool bypass, int preRoll) {
        Id gain;
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2},
                      {.captureFrames = std::int64_t{preRoll + kPlayed} * kBlock});
        REQUIRE(engine.load(build(model::Isolation::InProcess, bypass, gain)));
        backend.run(preRoll);
        engine.play();
        backend.run(kPlayed);
        engine.stop();
        return backend.capture();
    };
    struct Case {
        EngineOptions options;
        model::Isolation isolation;
    };
    for (const Case& c :
         {Case{{.anticipative = false, .workers = 0, .liveBridgeDeadlineMs = 1000.0},
               model::Isolation::Dedicated},
          Case{{.anticipative = false, .workers = 2, .liveBridgeDeadlineMs = 1000.0},
               model::Isolation::SharedBridge}}) {
        CAPTURE(c.options.workers);
        const supple::test::LifecycleGate gate(supple::test::GatedCall::None);
        REQUIRE(gate.mapped());
        Id gainId;
        const auto session = build(c.isolation, false, gainId);
        auto [pool, media, backend, engine] =
            ManualRig(c.options, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2},
                      {.captureFrames = std::int64_t{kStartRoom + kPlayed} * kBlock});
        REQUIRE(engine.load(session));
        gate.hide();  // the bridge has it
        host::Instance* gain = pool.find(gainId);
        REQUIRE(gain != nullptr);
        REQUIRE(gain->isolated());
        int preRoll = 0;  // stopped until its start is answered (asked in the callback)
        while (!gain->processing()) {
            REQUIRE(preRoll < kStartRoom);
            REQUIRE_FALSE(gain->failed());
            backend.run(1);
            ++preRoll;
            if (!gain->processing()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        engine.play();
        backend.run(kLate);
        const auto lateBefore = engine.bridgeLateCycles();
        CHECK(lateBefore == 0);  // the healthy baseline
        gate.arm(supple::test::GatedCall::Process);
        backend.run(1);  // its process() is held past this cycle's deadline
        const bool entered = gate.entered();
        gate.release();
        REQUIRE(entered);
        CHECK(engine.bridgeLateCycles() == lateBefore + 1);
        REQUIRE(gate.wentOn());
        backend.run(kPlayed - kLate - 1);
        CHECK(engine.bridgeLateCycles() == lateBefore + 1);  // that block alone
        // Healthy: not failed or quarantined, processing, nothing reported.
        CHECK_FALSE(gain->failed());
        CHECK(gain->processing());
        CHECK(gain->processFault() == host::Instance::ProcessFault::None);
        CHECK(engine.processErrors() == 0);
        engine.service();
        CHECK(gain->active());
        CHECK(pool.failedErrors().empty());
        engine.stop();
        const audio::AudioData got = backend.capture();
        const auto wet = reference(c.options, false, preRoll);
        const auto dry = reference(c.options, true, preRoll);
        const auto frames = static_cast<std::size_t>(preRoll + kPlayed) * kBlock;
        for (const audio::AudioData* a : {&got, &wet, &dry}) {
            REQUIRE(a->channels.size() == 2);
            REQUIRE(a->frames() >= frames);
        }
        // Block k of `a` is block k of `b`, on both sides.
        const auto same = [](const audio::AudioData& a, const audio::AudioData& b, int k) {
            const auto at = static_cast<std::ptrdiff_t>(k) * kBlock;
            for (std::size_t ch = 0; ch < 2; ++ch)
                if (!std::equal(a.channels[ch].begin() + at, a.channels[ch].begin() + at + kBlock,
                                b.channels[ch].begin() + at))
                    return false;
            return true;
        };
        for (int k = preRoll; k < preRoll + kPlayed; ++k) {
            CAPTURE(k - preRoll);
            const int after = k - preRoll - kLate;
            if (after == 0) {
                // The held note's dry, compensated, where silence was played.
                CHECK(same(got, dry, k));
                CHECK_FALSE(same(got, wet, k));
                const auto block =
                    got.channels[0].begin() + static_cast<std::ptrdiff_t>(k) * kBlock;
                CHECK(std::any_of(block, block + kBlock,
                                  [](float x) { return std::fabs(x) > 0.05f; }));
            } else if (after > 0 && after <= kRamp) {
                // Ramping back: every sample between its dry and its wet.
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (std::size_t i = std::size_t(k) * kBlock; i < std::size_t(k + 1) * kBlock;
                         ++i) {
                        const float d = dry.channels[ch][i], w = wet.channels[ch][i];
                        const float x = got.channels[ch][i];
                        if (x < std::min(d, w) - 1e-6f || x > std::max(d, w) + 1e-6f) {
                            FAIL_CHECK("outside the ramp at " << i << ": " << x);
                            break;
                        }
                    }
            } else {
                CHECK(same(got, wet, k));  // processed, before and after
            }
        }
    }
}

TEST_CASE("a healthy plug-in fed NaN or infinity is not quarantined and plays on finite" *
          doctest::description("rt")) {
    // Compare every sample with the same signal explicitly zeroed at the
    // source. A block dropped, a reset or a fade would change valid samples.
    host::setBridgeExecutable(BRIDGE_PATH);
    constexpr std::int64_t kFrames = 8192;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rt-nonfinite-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    for (const bool bad : {false, true}) {
        audio::AudioData file;
        file.sampleRate = 48000;
        file.channels.assign(2, std::vector<float>(static_cast<std::size_t>(kFrames)));
        for (std::uint32_t c = 0; c < 2; ++c)
            for (std::int64_t f = 0; f < kFrames; ++f)
                file.channels[c][static_cast<std::size_t>(f)] = fedSample(c, f, bad);
        REQUIRE(audio::writeWav(dir / "media" / (bad ? "bad.wav" : "clean.wav"), file));
    }
    const auto fileOf = [](bool fromFile, bool bad) -> const char* {
        return !fromFile ? nullptr : bad ? "bad.wav" : "clean.wav";
    };
    const auto healthy = [](InstancePool& pool, const FedSession& s) {
        for (const Id id : {s.pass, s.gain}) {
            const host::Instance* instance = pool.find(id);
            REQUIRE(instance != nullptr);
            CHECK(instance->processFault() == host::Instance::ProcessFault::None);
            CHECK_FALSE(instance->failed());
            CHECK(instance->processing());
        }
        CHECK(pool.failedErrors().empty());
    };
    // Live: fed by the device (monitored) or the file, from play.
    struct Case {
        bool fromFile;
        EngineOptions options;
        model::Isolation isolation;  // the first stage's
    };
    for (const Case& c : {Case{false, kInCallback, model::Isolation::InProcess},
                          Case{false, patient({.workers = 0}), model::Isolation::SharedBridge},
                          Case{true, kInCallback, model::Isolation::InProcess}}) {
        CAPTURE(c.fromFile);
        CAPTURE(c.options.anticipative);
        CAPTURE(static_cast<int>(c.isolation));
        std::array<audio::AudioData, 2> out;  // clean, bad
        for (const bool bad : {false, true}) {
            CAPTURE(bad);
            const FedSession s = fedSession(c.isolation, fileOf(c.fromFile, bad), kFrames);
            auto [pool, media, backend, engine] =
                ManualRig(c.options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                          {.captureFrames = kFrames,
                           .input = [bad](float* const* in, std::uint32_t channels, std::uint32_t n,
                                          std::int64_t frame) {
                               for (std::uint32_t ch = 0; ch < channels && ch < 2; ++ch)
                                   for (std::uint32_t i = 0; i < n; ++i)
                                       in[ch][i] = fedSample(ch, frame + i, bad);
                           }});
            REQUIRE(engine.load(s.session, dir));
            engine.play();
            if (c.options.anticipative) REQUIRE(engine.awaitTransport());
            backend.run(kFrames / 128);  // every node live: the device's or the callback's
            CHECK(engine.processErrors() == (bad ? 1u : 0u));  // once while it lasts
            CHECK(engine.bridgeLateCycles() == 0);
            CHECK(engine.deadlines().nonfinite == 0);
            engine.service();
            healthy(pool, s);
            engine.stop();
            out[bad ? 1 : 0] = backend.capture();
        }
        REQUIRE(out[0].channels.size() == 2);
        REQUIRE(out[1].channels.size() == 2);
        for (std::size_t ch = 0; ch < 2; ++ch) {
            CAPTURE(ch);
            const auto& want = out[0].channels[ch];
            const auto& got = out[1].channels[ch];
            REQUIRE(want.size() >= kFrames);
            CHECK(std::any_of(want.begin() + kBadTo, want.end(),
                              [](float x) { return std::fabs(x) > 0.01f; }));
            CHECK(std::all_of(got.begin(), got.end(), [](float x) { return std::isfinite(x); }));
            CHECK(got == want);
        }
    }
    std::filesystem::remove_all(dir);
}
