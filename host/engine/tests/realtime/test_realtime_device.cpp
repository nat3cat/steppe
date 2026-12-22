// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The device: its rate, channels, periods, dropouts and loss.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <supple/audio/audio_file.h>
#include <supple/engine/realtime.h>
#include <supple/test/result.h>
#if defined(SUPPLE_TEST_JACK)
#include <supple/engine/jack.h>
#include "devices/fake_jack.h"
#endif

#include "../../../../tests/file_platform.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

// JACK only: it drives the JACK backend through the stand-in libjack (Linux).
#if defined(SUPPLE_TEST_JACK)
TEST_CASE("the engine plays through the JACK backend (a stand-in libjack)" *
          doctest::description("rt")) {
    FakeJack& fake = fakeJack();
    fake.reset(1024);  // the graph's period is four engine blocks
    auto pool = makePool();
    MediaCache media;
    JackBackend::Options o;
    o.library = FakeJack::kPath;
    JackBackend backend(o);
    Engine engine(pool, media);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
    // The stand-in client runs at normal priority, even on a hybrid machine.
    CHECK_FALSE(engine.scheduling().callback.realtime());
    CHECK(engine.scheduling().placement.method == CpuPlacement::Method::System);
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    for (int i = 0; i < 5000 && fake.outputPeak("supple:out_1") <= 0.01f; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(fake.outputPeak("supple:out_1") > 0.01f);
    CHECK(engine.transport().sample >= 256);
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());
    CHECK(engine.processErrors() == 0);
    fake.reset();
}

TEST_CASE("the engine survives the JACK server going away") {
    FakeJack& fake = fakeJack();
    fake.reset(256);
    auto pool = makePool();
    MediaCache media;
    JackBackend::Options o;
    o.library = FakeJack::kPath;
    JackBackend backend(o);
    Engine engine(pool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    const auto until = fake.cycles() + 5;
    while (fake.cycles() < until) std::this_thread::yield();
    fake.shutdown();
    CHECK(backend.stats().serverGone);
    engine.stop();  // no final callback: the plugins are stopped on this thread
    CHECK_FALSE(engine.lastStopOnAudioThread());
    CHECK_FALSE(engine.running());
    fake.reset();
}

#endif
TEST_CASE("the engine runs a session at the device's rate, not the project's") {
    // A 48 kHz project on a 44.1 kHz device: notes land at the same seconds
    // (0.25 s long, one per beat at 120 BPM) and the plugin runs at 44.1 kHz.
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        EngineOptions options;
        options.anticipative = anticipative;
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 44100, .blockSize = 147}, {.captureFrames = 44100});
        const model::Session s = synthSession(0.0);
        REQUIRE(s.project->sampleRate == 48000.0);
        REQUIRE(engine.load(s));
        engine.play();
        if (anticipative)
            runAhead(engine, backend, 44100 / 147, 147);
        else
            backend.run(44100 / 147);
        engine.stop();
        const auto& L = backend.capture().channels[0];
        REQUIRE(L.size() >= 44100);
        auto energy = [&](std::size_t from, std::size_t to) {
            double e = 0;
            for (std::size_t i = from; i < to; ++i) e += double(L[i]) * double(L[i]);
            return e;
        };
        CHECK(energy(0, 11000) > 1.0);       // note 1: 0 to 0.25 s
        CHECK(energy(11030, 22045) == 0.0);  // silence to beat 1
        CHECK(energy(22055, 33000) > 1.0);   // note 2 from 0.5 s = 22050
        CHECK(engine.transport().seconds == doctest::Approx(1.0));
    }
}

// JACK only: it drives the JACK backend through the stand-in libjack (Linux).
#if defined(SUPPLE_TEST_JACK)
TEST_CASE("anticipative: the renderer stops the plugins when the JACK server goes away") {
    FakeJack& fake = fakeJack();
    fake.reset(256);
    auto pool = makePool();
    MediaCache media;
    JackBackend::Options o;
    o.library = FakeJack::kPath;
    JackBackend backend(o);
    Engine engine(pool, media);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    const auto until = fake.cycles() + 5;
    while (fake.cycles() < until) std::this_thread::yield();
    fake.shutdown();
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());
    CHECK_FALSE(engine.running());
    fake.reset();
}

#endif
// The meters (realtime.md): a strip's reading covers what the
// listener has *heard*. With anticipation the renderer is up to `render_ahead`
// ahead of the playhead, so its numbers must be held back until the callback
// has played them.
TEST_CASE("meters report what has been heard, not what has been rendered" *
          doctest::description("rt")) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-engine-meters-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    // A -6 dBFS sine item (amplitude 0.5) on one track, a silent track beside it.
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(96000));
    for (std::size_t i = 0; i < tone.channels[0].size(); ++i) {
        const double s = 0.5 * std::sin(2 * 3.141592653589793 * 440.0 * double(i) / 48000.0);
        tone.channels[0][i] = static_cast<float>(s);
        tone.channels[1][i] = static_cast<float>(s);
    }
    REQUIRE(audio::writeWav(dir / "media" / "tone.wav", tone));

    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track sine;
    sine.name = "Sine";
    sine.parent = kMaster;
    sine.volumeDb = -6.0;  // so the meter's fader factor is not unity either
    const Id sineTrack = t.create(sine);
    model::Track quiet;
    quiet.name = "Quiet";
    quiet.parent = kMaster;
    const Id quietTrack = t.create(quiet);
    t.modify<model::Track>(kMaster, [&](model::Track& m) {
        m.children.push_back(sineTrack);
        m.children.push_back(quietTrack);
    });
    const Id md = t.create(model::MediaSource{"tone.wav", "", "wav", 48000, 2, 96000});
    model::Take take;
    take.source = md;
    const Id tk = t.create(take);
    model::Item item;
    item.track = sineTrack;
    item.length = 2.0;
    item.takes = {tk};
    item.activeTake = tk;
    t.create(item);
    const model::Session session = t.commit().value();
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 0}, {.sampleRate = 48000, .blockSize = 128},
                  {.captureFrames = 48000});  // anticipative
    REQUIRE(engine.load(session, dir));
    const auto bank = engine.meterBank();
    REQUIRE(bank != nullptr);
    const Id master = kMaster;
    // One read per call is one GUI frame: the readings cover the audio heard
    // since the previous frame, so a test must not read twice and expect both.
    struct Levels {
        double peak = -1.0, rms = -1.0;
    };
    auto frame = [&] {
        const Engine::MeterClock clock = engine.meterClock();
        return bank->read(clock.epoch, clock.heardStream);
    };
    auto levelOf = [](const std::vector<MeterReading>& readings, model::Id which) {
        Levels out;
        for (const MeterReading& r : readings)
            if (r.track == which) {
                out.peak = std::max(static_cast<double>(r.peak[0]), static_cast<double>(r.peak[1]));
                out.rms = std::max(static_cast<double>(r.rms[0]), static_cast<double>(r.rms[1]));
            }
        return out;
    };

    engine.play();
    // The renderer is 200 ms ahead of the playhead and the callback has pulled
    // nothing, so nothing has been heard yet: every meter is silent.
    REQUIRE(engine.awaitRendered(9600));
    CHECK(engine.cycles() == 0);
    const auto before = frame();
    CHECK(levelOf(before, sineTrack).peak == 0.0);
    CHECK(levelOf(before, quietTrack).peak == 0.0);
    CHECK(levelOf(before, master).peak == 0.0);

    // The callback pulls 200 ms: the sine is heard, the silent strip is not.
    runAhead(engine, backend, 9600 / 128, 128);
    CHECK(engine.cycles() >= 9600 / 128);
    const auto after = frame();
    CHECK(levelOf(after, quietTrack).peak == 0.0);
    CHECK(levelOf(after, quietTrack).rms == 0.0);
    // A strip's meter is its signal after the fader and after the pan law, and
    // before the Console 9 encode — so a -6 dBFS item on a -6 dB fader reads
    // its own peak times the fader law times the pan law at centre: unity
    // under the default 0 dB law (ADR-0066).
    const double panLeft = 1.0;
    double sourcePeak = 0.0;
    for (std::size_t i = 0; i < 9600 && i < tone.channels[0].size(); ++i)
        sourcePeak = std::max(sourcePeak, std::fabs(static_cast<double>(tone.channels[0][i])));
    CHECK(sourcePeak > 0.49);  // the item is -6 dBFS
    const double fader = console9::faderGain(-6.0);
    CHECK(levelOf(after, sineTrack).peak ==
          doctest::Approx(sourcePeak * fader * panLeft).epsilon(1e-3));
    // A steady sine: the RMS is the peak over √2, so a strip's peak and energy
    // are of the same signal.
    CHECK(levelOf(after, sineTrack).rms * std::sqrt(2.0) ==
          doctest::Approx(levelOf(after, sineTrack).peak).epsilon(0.01));
    // What is heard: the master's meter is exactly the level an offline render
    // of the same span writes — metering never touches the signal.
    auto offline = requireValue(
        renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 0.2, .projectDir = dir}));
    double offlinePeak = 0.0;
    for (float sample : offline.audio.channels[0])
        offlinePeak = std::max(offlinePeak, std::fabs(static_cast<double>(sample)));
    CHECK(levelOf(after, master).peak == doctest::Approx(offlinePeak).epsilon(1e-6));
    CHECK_FALSE(bank->droppedRenderer());  // the reader kept up
    engine.stop();
    std::filesystem::remove_all(dir);
}

// A monitored input is heard while the transport is stopped (nothing is
// rendered ahead of it, so there is no play position to wait for): its meter
// shows it, and the master's meter is exactly what the device was given.
TEST_CASE("meters show a monitored input while the transport is stopped" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                  constantInput(4096));  // no anticipation: the callback meters
    REQUIRE(engine.load(monitoring(synthSession(-6.0206))));  // its track monitors 1-2
    backend.run(4);                                           // stopped: input only

    const auto bank = engine.meterBank();
    REQUIRE(bank != nullptr);
    const Engine::MeterClock clock = engine.meterClock();
    const auto readings = bank->read(clock.epoch, clock.heardStream);
    double monitorPeak = -1.0, masterPeak = -1.0;
    for (const MeterReading& r : readings) {
        const double peak =
            std::max(static_cast<double>(r.peak[0]), static_cast<double>(r.peak[1]));
        if (r.track == kMaster)
            masterPeak = peak;
        else
            monitorPeak = std::max(monitorPeak, peak);
    }
    CHECK(monitorPeak > 0.0);  // the monitored input reached the strip
    const auto& cap = backend.capture();
    double devicePeak = 0.0;
    for (float sample : cap.channels[0])
        devicePeak = std::max(devicePeak, std::fabs(static_cast<double>(sample)));
    CHECK(masterPeak == doctest::Approx(devicePeak).epsilon(1e-6));
}

TEST_CASE("the audio path runs at the rate the device granted, not the one requested" *
          doctest::description("rt")) {
    // The device grants 44.1 kHz for a 48 kHz request: the count-in's clicks
    // (synthesised on the audio thread at the engine's device rate) must be
    // those of a device asked for 44.1 kHz in the first place.
    constexpr std::uint32_t kBlock = 256;
    constexpr std::int64_t kBar = 88200, kCycles = kBar / kBlock + 8;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto runOnce = [&](double requested, double granted) {
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = requested, .blockSize = kBlock},
                          {.captureFrames = kCycles * kBlock, .grantedRate = granted});
            CHECK(engine.config().sampleRate == 44100.0);
            REQUIRE(engine.load(synthSession(0.0)));
            engine.setMetronome(false, 0.0);  // the count clicks regardless
            engine.playCountIn(kBar, kBar / 4, 4);
            runCycles(engine, backend, options, kCycles, kBlock);
            engine.stop();
            return backend.capture().channels[0];
        };
        const auto asked = runOnce(44100.0, 0.0);
        const auto granted = runOnce(48000.0, 44100.0);
        REQUIRE(asked.size() == granted.size());
        REQUIRE(std::any_of(asked.begin(), asked.begin() + kBar,
                            [](float v) { return std::fabs(v) > 0.05f; }));
        std::size_t differ = 0;
        for (std::size_t i = 0; i < static_cast<std::size_t>(kBar); ++i)
            differ += asked[i] != granted[i];
        CHECK(differ == 0);
    }
}
