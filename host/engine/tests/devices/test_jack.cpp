// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The JACK backend against a stand-in libjack (fake_jack.cpp): no server and
// no device. The real server is exercised only on request:
//   SUPPLE_AUDIO_DEVICE_TEST=1 engine.tests -tc='*real JACK*'
#include <doctest/doctest.h>
#include <supple/base/environment.h>

#include <pthread.h>
#include <sys/resource.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <supple/base/main_thread_wake.h>
#include <supple/engine/bench_probe.h>
#include <supple/engine/jack.h>

#include "devices/fake_jack.h"
#include "engine_test_access.h"
#include "realtime/realtime_common.h"

using namespace supple;
using namespace supple::engine;

namespace {

// Records what the backend passes to the engine's callback.
struct Recorder {
    std::atomic<std::uint64_t> calls{0}, frames{0};
    std::atomic<std::uint32_t> maxFrames{0}, lastFrames{0};
    std::atomic<int> finals{0};
    std::atomic<bool> finalOnAudioThread{false};
    std::atomic<std::thread::id> audioThread{};
    std::atomic<float> firstInput{0.0f};

    Backend::Callback callback() {
        return [this](const float* const* in, float* const* out, std::uint32_t n) {
            if (n == 0) {
                finals.fetch_add(1);
                finalOnAudioThread = audioThread.load() == std::this_thread::get_id();
                return;
            }
            audioThread = std::this_thread::get_id();
            calls.fetch_add(1);
            frames.fetch_add(n);
            lastFrames = n;
            if (n > maxFrames.load()) maxFrames = n;
            if (in) firstInput = in[0][0];
            for (std::uint32_t i = 0; i < n; ++i) out[0][i] = out[1][i] = 0.25f;
        };
    }
};

JackBackend::Options fakeOptions() {
    JackBackend::Options o;
    o.library = FakeJack::kPath;
    o.clientName = "supple";
    return o;
}

bool waitFor(const std::function<bool()>& pred, double seconds = 5.0) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!pred()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

}  // namespace

TEST_CASE("a missing libjack is a clean error") {
    JackBackend::Options o;
    o.library = "libsupple-no-such-jack.so.0";
    JackBackend backend(o);
    Recorder rec;
    auto st = backend.start(BackendConfig{}, rec.callback());
    REQUIRE_FALSE(st);
    CHECK(st.error().code == "backend.unavailable");
    backend.stop();  // harmless when not started
}

TEST_CASE("an unreachable server is a clean error") {
    FakeJack& fake = fakeJack();
    fake.reset();
    fake.failOpen(1);
    JackBackend backend(fakeOptions());
    Recorder rec;
    auto st = backend.start(BackendConfig{}, rec.callback());
    REQUIRE_FALSE(st);
    // The server not answering is the driver not starting (the dialog's
    // words key on the code: daw/gui/app/settings/audio_device.cpp).
    CHECK(st.error().code == "backend.driver");
    CHECK(st.error().message.find("server failed") != std::string::npos);
    CHECK_FALSE(st.error().hint.empty());
    fake.reset();
}

TEST_CASE("capture names retain channel indices when a connection fails") {
    FakeJack& fake = fakeJack();
    fake.reset();
    fake.failCapture(1);
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.inputs = 2;
    REQUIRE(backend.start(cfg, rec.callback()));
    CHECK(backend.inputNames() == std::vector<std::string>{"", "system:capture_2"});
    backend.stop();
    fake.reset();
}

TEST_CASE("playback ports: one engine output each; extra outputs stay unconnected") {
    FakeJack& fake = fakeJack();
    fake.reset();
    auto names = JackBackend::playbackNames(fakeOptions());
    REQUIRE(names);
    CHECK(*names == std::vector<std::string>{"system:playback_1", "system:playback_2"});
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.outputs = 4;
    REQUIRE(backend.start(cfg, rec.callback()));
    CHECK(backend.outputNames() ==
          std::vector<std::string>{"system:playback_1", "system:playback_2", "", ""});
    backend.stop();
    fake.reset();
}

TEST_CASE("the backend runs the engine in blocks, whatever the graph's period") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    ::unsetenv("PIPEWIRE_LATENCY");
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.blockSize = 256;
    REQUIRE(backend.start(cfg, rec.callback()));
    // The latency request reached the client and left the environment clean.
    CHECK(std::string(fake.latencyEnv()) == "256/48000");
    CHECK(std::getenv("PIPEWIRE_LATENCY") == nullptr);
    CHECK(fake.connections() == 2);
    CHECK(backend.config().sampleRate == 48000.0);
    CHECK(backend.config().blockSize == 256);

    REQUIRE(waitFor([&] { return rec.calls.load() >= 40; }));
    CHECK(rec.maxFrames.load() == 256);
    CHECK(backend.stats().period == 1024);
    CHECK(backend.stats().outputLatency == 512);
    CHECK(static_cast<double>(fake.outputPeak("supple:out_1")) == doctest::Approx(0.25));

    // A smaller period passes through; an odd one is split with a remainder.
    fake.setPeriod(300);
    REQUIRE(waitFor([&] { return backend.stats().period == 300; }));
    const auto before = rec.calls.load();
    REQUIRE(waitFor([&] { return rec.calls.load() > before + 20; }));
    CHECK(rec.maxFrames.load() == 256);
    fake.setPeriod(64);
    REQUIRE(waitFor([&] { return backend.stats().period == 64; }));
    REQUIRE(waitFor([&] { return rec.lastFrames.load() == 64; }));

    backend.stop();
    CHECK(rec.finals.load() == 1);
    CHECK(rec.finalOnAudioThread.load());
    CHECK(fake.open() == 0);
    fake.reset();
}

TEST_CASE("unused JACK device outputs are silent for the stereo engine") {
    FakeJack& fake = fakeJack();
    fake.reset(300);
    JackBackend backend(fakeOptions());
    Recorder rec;
    REQUIRE(backend.start({.blockSize = 64, .outputs = 4}, rec.callback()));
    REQUIRE(waitFor([&] { return fake.cycles() >= 10; }));
    CHECK(fake.outputPeak("supple:out_1") == 0.25f);
    CHECK(fake.outputPeak("supple:out_2") == 0.25f);
    CHECK(fake.outputPeak("supple:out_3") == 0.f);
    CHECK(fake.outputPeak("supple:out_4") == 0.f);
    backend.stop();
    fake.reset();
}

TEST_CASE("a user's PIPEWIRE_LATENCY wins; forceBufferSize asks for the period") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    ::setenv("PIPEWIRE_LATENCY", "512/48000", 1);
    auto o = fakeOptions();
    o.forceBufferSize = true;
    JackBackend backend(o);
    Recorder rec;
    BackendConfig cfg;
    cfg.blockSize = 64;
    REQUIRE(backend.start(cfg, rec.callback()));
    CHECK(std::string(fake.latencyEnv()) == "512/48000");
    CHECK(std::string(std::getenv("PIPEWIRE_LATENCY")) == "512/48000");
    CHECK(fake.bufferSizeRequest() == 64);
    backend.stop();
    ::unsetenv("PIPEWIRE_LATENCY");
    fake.reset();
}

TEST_CASE("a requested rate is a suggestion; forcing holds the quantum and rate while active") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    for (const char* name : {"PIPEWIRE_LATENCY", "PIPEWIRE_RATE", "PIPEWIRE_PROPS"})
        ::unsetenv(name);
    Recorder rec;
    BackendConfig cfg;
    cfg.blockSize = 128;
    {
        auto o = fakeOptions();
        o.requestRate = 44100;
        JackBackend backend(o);
        REQUIRE(backend.start(cfg, rec.callback()));
        CHECK(std::string(fake.latencyEnv()) == "128/44100");
        CHECK(std::string(fake.rateEnv()) == "1/44100");
        CHECK(std::string(fake.propsEnv()).empty());
        // The graph keeps its own rate: the backend runs at what it was given.
        CHECK(backend.config().sampleRate == 48000.0);
        backend.stop();
    }
    {
        auto o = fakeOptions();
        o.requestRate = 96000;
        o.forceGraph = true;
        JackBackend backend(o);
        REQUIRE(backend.start(cfg, rec.callback()));
        CHECK(std::string(fake.rateEnv()) == "1/96000");
        CHECK(std::string(fake.propsEnv()) == "{ node.force-quantum=128 node.force-rate=96000 }");
        backend.stop();
    }
    {
        auto o = fakeOptions();
        o.forceGraph = true;  // no rate: only the quantum is forced
        JackBackend backend(o);
        REQUIRE(backend.start(cfg, rec.callback()));
        CHECK(std::string(fake.rateEnv()).empty());
        CHECK(std::string(fake.propsEnv()) == "{ node.force-quantum=128 }");
        backend.stop();
    }
    for (const char* name : {"PIPEWIRE_LATENCY", "PIPEWIRE_RATE", "PIPEWIRE_PROPS"})
        CHECK(std::getenv(name) == nullptr);
    {
        // The user's own properties win over forcing.
        ::setenv("PIPEWIRE_PROPS", "{ node.latency=64/48000 }", 1);
        auto o = fakeOptions();
        o.forceGraph = true;
        JackBackend backend(o);
        REQUIRE(backend.start(cfg, rec.callback()));
        CHECK(std::string(fake.propsEnv()) == "{ node.latency=64/48000 }");
        backend.stop();
        CHECK(std::string(std::getenv("PIPEWIRE_PROPS")) == "{ node.latency=64/48000 }");
        ::unsetenv("PIPEWIRE_PROPS");
    }
    {
        auto o = fakeOptions();
        o.requestRate = -1;
        JackBackend backend(o);
        auto refused = backend.start(cfg, rec.callback());
        REQUIRE_FALSE(refused);
        CHECK(refused.error().code == "backend.config");
        CHECK(refused.error().path == "/rate");
    }
    fake.reset();
}

TEST_CASE("inputs reach the callback") {
    FakeJack& fake = fakeJack();
    fake.reset(128);
    fake.setInput(0.5f);
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.inputs = 2;
    REQUIRE(backend.start(cfg, rec.callback()));
    REQUIRE(waitFor([&] { return rec.firstInput.load() == 0.5f; }));
    backend.stop();
    fake.reset();
}

TEST_CASE("xruns are counted and a rate change is reported") {
    FakeJack& fake = fakeJack();
    fake.reset();
    JackBackend backend(fakeOptions());
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    CHECK_FALSE(backend.stats().rateChanged);  // the registration call carries the same rate
    fake.xrun();
    fake.xrun();
    fake.xrun();
    CHECK(backend.stats().xruns == 3);
    fake.setRate(44100);
    CHECK(backend.stats().rateChanged);
    backend.stop();
    fake.reset();
}

TEST_CASE("the backend reports the graph's rate, not the requested one") {
    FakeJack& fake = fakeJack();
    fake.reset();
    fake.setRate(44100);
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.sampleRate = 48000.0;
    REQUIRE(backend.start(cfg, rec.callback()));
    CHECK(backend.config().sampleRate == 44100.0);
    backend.stop();
    fake.reset();
}

TEST_CASE("a rate PipeWire reports before the first cycle neither sticks nor restarts") {
    // A 44.1 kHz graph (a browser started it) tells a starting client 48 kHz,
    // then flips while it activates. Reading that rate made the engine run at
    // the wrong one and restart for ever, glitching every other client.
    FakeJack& fake = fakeJack();
    fake.reset();
    fake.setRate(44100);
    fake.setStaleRate(48000);
    JackBackend backend(fakeOptions());
    Recorder rec;
    BackendConfig cfg;
    cfg.sampleRate = 48000.0;
    REQUIRE(backend.start(cfg, rec.callback()));
    CHECK(backend.config().sampleRate == 44100.0);
    CHECK_FALSE(backend.stats().rateChanged);
    CHECK_FALSE(backend.status().restartNeeded);
    fake.setRate(48000);  // a real change later still restarts
    CHECK(backend.status().restartNeeded);
    backend.stop();
    fake.reset();
}

TEST_CASE("stop closes the client when no cycle comes") {
    FakeJack& fake = fakeJack();
    fake.reset();
    auto o = fakeOptions();
    o.stopTimeoutSeconds = 0.05;
    JackBackend backend(o);
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    REQUIRE(waitFor([&] { return rec.calls.load() > 0; }));
    fake.stall(1);  // returns with no cycle in flight
    backend.stop();
    CHECK(rec.finals.load() == 0);  // no final callback: the engine recovers itself
    CHECK(fake.open() == 0);
    fake.reset();
}

TEST_CASE("a server shutdown is reported and stop does not wait") {
    FakeJack& fake = fakeJack();
    fake.reset();
    auto o = fakeOptions();
    o.stopTimeoutSeconds = 60.0;  // must not be spent waiting for a final cycle
    JackBackend backend(o);
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    REQUIRE(waitFor([&] { return rec.calls.load() > 0; }));
    fake.shutdown();
    CHECK(backend.stats().serverGone);
    const auto t0 = std::chrono::steady_clock::now();
    backend.stop();
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30));
    CHECK(rec.finals.load() == 0);
    CHECK(fake.open() == 0);
    fake.reset();
}

TEST_CASE("the backend restarts") {
    FakeJack& fake = fakeJack();
    fake.reset();
    JackBackend backend(fakeOptions());
    for (int round = 0; round < 3; ++round) {
        Recorder rec;
        REQUIRE(backend.start(BackendConfig{}, rec.callback()));
        CHECK_FALSE(backend.start(BackendConfig{}, rec.callback()));  // already running
        REQUIRE(waitFor([&] { return rec.calls.load() > 0; }));
        backend.stop();
        CHECK(rec.finals.load() == 1);
    }
}

// The engine on JACK's timing as it moves: a period grown past the
// render-ahead time is rendered ahead (no anticipation can cover it
// otherwise), and latencies the graph reports after the load reach sync and
// LTC at once, with no compile and no restart. A later run starts afresh.
TEST_CASE("the engine follows JACK's period and latencies while it runs" *
          doctest::description("rt")) {
    FakeJack& fake = fakeJack();
    fake.reset(256);
    fake.setLatency(0, 0);  // not known yet as the engine starts
    MainThreadWake wake;
    JackBackend backend(fakeOptions());
    backend.setMainThreadWake(&wake);
    auto pool = makePool();
    MediaCache media;
    // 5 ms (240 frames) of render-ahead: far short of a 4096-frame period.
    Engine engine(pool, media, {.renderBlock = 256, .renderAheadMs = 5, .workers = 0});
    const auto warned = [&] {
        const auto& w = engine.warnings();
        return std::any_of(w.begin(), w.end(),
                           [](const std::string& s) { return s.starts_with("render-ahead"); });
    };
    using Latencies = std::pair<std::int64_t, std::int64_t>;
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2}));
    CHECK(EngineTestAccess::aheadFrames(engine) == 512);        // two render blocks
    CHECK(EngineTestAccess::roomFrames(engine) >= 8192 + 256);  // kPeriodRoom and a block
    CHECK_FALSE(warned());
    REQUIRE(engine.load(synthSession(0.0)));
    const auto generation = engine.planGeneration();
    const std::int64_t planLatency = EngineTestAccess::syncLatencies(engine).first;
    engine.play();

    fake.setPeriod(4096);
    REQUIRE(waitFor([&] { return backend.stats().period == 4096; }));
    engine.service();
    CHECK(EngineTestAccess::aheadFrames(engine) == 4096 + 256);  // the period and a block
    fake.stall(1);  // the device holds still; the renderer fills its horizon
    CHECK(waitFor([&] { return EngineTestAccess::lead(engine) >= 4096; }, 60.0));

    while (wake.drain()) {
    }
    fake.setLatency(1024, 128);
    CHECK(waitFor([&] { return wake.drain(); }));  // the graph changed
    engine.service();
    CHECK(EngineTestAccess::syncLatencies(engine) == Latencies{planLatency + 1024, 128});
    CHECK(engine.planGeneration() == generation);
    CHECK_FALSE(backend.status().restartNeeded);

    // A period beyond the rings' room: capped there and warned of, until
    // the period the device reports takes over again.
    EngineTestAccess::takeDevice(engine, {.period = 65536});
    CHECK(EngineTestAccess::aheadFrames(engine) == EngineTestAccess::roomFrames(engine));
    CHECK(warned());
    engine.service();
    CHECK(EngineTestAccess::aheadFrames(engine) == 4096 + 256);
    CHECK_FALSE(warned());
    fake.stall(0);
    engine.stop();
    CHECK(engine.processErrors() == 0);

    // The same device for the next engine: its timing from scratch.
    fake.reset(256);
    Engine next(pool, media, {.renderBlock = 256, .renderAheadMs = 5, .workers = 0});
    REQUIRE(next.start(backend, {.sampleRate = 48000, .blockSize = 256}));
    CHECK(EngineTestAccess::aheadFrames(next) == 512);
    CHECK(EngineTestAccess::syncLatencies(next) == Latencies{512, 0});
    CHECK(next.warnings().empty());
    next.stop();
    fake.reset();
}

// Opens the real server for two seconds of silence at a 64-frame block and
// reports what the graph granted. Opt-in: it uses the audio device.
TEST_CASE("real JACK: silence at 64 frames" *
          doctest::skip(!supple::environmentFlagEnabled("SUPPLE_AUDIO_DEVICE_TEST"))) {
    JackBackend::Options o;
    o.clientName = "supple-device-test";
    JackBackend backend(o);
    Recorder rec;
    BackendConfig cfg;
    cfg.blockSize = 64;
    const Backend::Callback record = rec.callback();
    auto st = backend.start(cfg, [&](const float* const* in, float* const* out, std::uint32_t n) {
        record(in, out, n);
        for (std::uint32_t i = 0; i < n; ++i) out[0][i] = out[1][i] = 0.0f;  // silence
    });
    REQUIRE(st);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    const auto s = backend.stats();
    MESSAGE("rate " << backend.config().sampleRate << " Hz, period " << s.period
                    << " frames, output latency " << s.outputLatency << " frames, " << s.cycles
                    << " cycles, " << s.xruns << " xruns");
    backend.stop();
    CHECK(s.cycles > 0);
    CHECK(rec.maxFrames.load() <= 64);
    CHECK(rec.finals.load() == 1);
    CHECK(rec.finalOnAudioThread.load());
}

TEST_CASE("MIDI from each device reaches the callback in its block") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);  // four engine blocks of 256 per period
    JackBackend backend(fakeOptions());
    // Recorded lock-free: the callback runs in the real-time process callback.
    std::array<std::array<int, 4>, 64> seen{};  // {block frame, port, status, data1}
    std::atomic<int> count{0};
    std::atomic<bool> listening{false};
    std::atomic<std::uint64_t> blocks{0};
    BackendConfig cfg;
    cfg.midiInputs = true;
    REQUIRE(backend.start(cfg, [&](const float* const*, float* const* out, std::uint32_t n) {
        if (n == 0) return;
        const auto b = blocks.fetch_add(1);
        if (listening.load(std::memory_order_acquire))
            for (const MidiInputEvent& e : backend.midi().input()) {
                const int k = count.load(std::memory_order_relaxed);
                if (k >= static_cast<int>(seen.size())) break;
                seen[static_cast<std::size_t>(k)] = {static_cast<int>(b % 4 * 256 + e.frame),
                                                     e.port, e.bytes[0], e.bytes[1]};
                count.store(k + 1, std::memory_order_release);
            }
        for (std::uint32_t i = 0; i < n; ++i) out[0][i] = out[1][i] = 0.0f;
    }));
    const std::vector<std::string> ports = backend.midi().inputs().names;
    REQUIRE(ports.size() == 2);
    CHECK(ports[1] == "USB Keyboard:midi_out");
    CHECK(midiPortMask(ports, "keyboard") == 2u);
    CHECK(midiPortMask(ports, "*") == 3u);
    CHECK(midiPortMask(ports, "nothing") == 0u);
    // A note on the keyboard at 300 (the second block), a CC on the first
    // device at 900 (the fourth), and a system message that is not passed on.
    REQUIRE(waitFor([&] { return blocks.load() >= 8; }));
    listening.store(true, std::memory_order_release);
    fake.midi(1, 300, 0x90, 60, 100);
    fake.midi(0, 900, 0xb0, 7, 90);
    fake.midi(0, 10, 0xf8, 0, 0);
    REQUIRE(waitFor([&] { return count.load(std::memory_order_acquire) >= 2; }));
    backend.stop();
    REQUIRE(count.load() == 2);
    CHECK(seen[0] == std::array<int, 4>{300, 1, 0x90, 60});
    CHECK(seen[1] == std::array<int, 4>{900, 0, 0xb0, 7});
    fake.reset();
}

TEST_CASE("sync messages reach the callback beside the channel messages") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    JackBackend backend(fakeOptions());
    // {block, frame, port, size, first byte, last byte}, recorded lock-free.
    std::array<std::array<int, 6>, 64> seen{};
    std::atomic<int> count{0}, channel{0};
    std::atomic<bool> listening{false};
    std::atomic<std::uint64_t> blocks{0};
    BackendConfig cfg;
    cfg.midiInputs = true;
    REQUIRE(backend.start(cfg, [&](const float* const*, float* const* out, std::uint32_t n) {
        if (n == 0) return;
        const auto b = blocks.fetch_add(1);
        if (listening.load(std::memory_order_acquire)) {
            channel.fetch_add(static_cast<int>(backend.midi().input().size()));
            for (const SyncMidiEvent& e : backend.midi().sync()) {
                const int k = count.load(std::memory_order_relaxed);
                if (k >= static_cast<int>(seen.size())) break;
                seen[static_cast<std::size_t>(k)] = {
                    static_cast<int>(b % 4), static_cast<int>(e.frame), e.port, e.size, e.bytes[0],
                    e.bytes[e.size - 1]};
                count.store(k + 1, std::memory_order_release);
            }
        }
        for (std::uint32_t i = 0; i < n; ++i) out[0][i] = out[1][i] = 0.0f;
    }));
    REQUIRE(waitFor([&] { return blocks.load() >= 8 && blocks.load() % 4 == 0; }));
    listening.store(true, std::memory_order_release);
    const unsigned char clock[] = {0xF8}, start[] = {0xFA}, quarter[] = {0xF1, 0x23},
                        spp[] = {0xF2, 0x10, 0x00},
                        full[] = {0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x21, 0x02, 0x03, 0x04, 0xF7},
                        other[] = {0xF0, 0x41, 0x10, 0xF7}, sense[] = {0xFE};
    fake.midiRaw(0, 5, start, 1);
    fake.midiRaw(0, 6, clock, 1);
    fake.midiRaw(1, 300, quarter, 2);
    fake.midiRaw(1, 600, full, 10);
    fake.midiRaw(0, 900, spp, 3);
    fake.midiRaw(0, 901, other, 4);  // other SysEx and active sensing: nothing listens
    fake.midiRaw(0, 902, sense, 1);
    fake.midiRaw(0, 903, quarter, 1);  // cut short: a loss
    fake.midi(0, 950, 0x90, 60, 100);  // a note goes to input()
    REQUIRE(waitFor([&] { return count.load(std::memory_order_acquire) >= 5; }));
    REQUIRE(waitFor([&] { return channel.load() >= 1; }));
    // Losses are counted: the malformed message, then a period's sync
    // messages past its bound.
    CHECK(waitFor([&] { return backend.midi().inputDropped() == 1; }));
    listening.store(false, std::memory_order_release);
    fake.stall(1);  // no cycle in flight: the next period takes them all
    for (int i = 0; i < static_cast<int>(kMaxSyncMidiEvents) + 88; ++i)
        fake.midiRaw(0, static_cast<std::uint32_t>(i), clock, 1);
    fake.stall(0);
    CHECK(waitFor([&] { return backend.midi().inputDropped() == 1 + 88; }));
    backend.stop();
    REQUIRE(count.load() == 5);
    CHECK(seen[0] == std::array<int, 6>{0, 5, 0, 1, 0xFA, 0xFA});
    CHECK(seen[1] == std::array<int, 6>{0, 6, 0, 1, 0xF8, 0xF8});
    CHECK(seen[2] == std::array<int, 6>{1, 300 - 256, 1, 2, 0xF1, 0x23});
    CHECK(seen[3] == std::array<int, 6>{2, 600 - 512, 1, 10, 0xF0, 0xF7});
    CHECK(seen[4] == std::array<int, 6>{3, 900 - 768, 0, 3, 0xF2, 0x00});
    CHECK(channel.load() == 1);
    fake.reset();
}

TEST_CASE("JACK rejects an invalid rate before constructing a latency request") {
    for (double rate : {0.0, -1.0, 768001.0, 1e300, std::numeric_limits<double>::infinity(),
                        std::numeric_limits<double>::quiet_NaN()}) {
        JackBackend backend({.library = FAKE_JACK_PATH});
        const auto status = backend.start({.sampleRate = rate},
                                          [](const float* const*, float* const*, std::uint32_t) {});
        CHECK_FALSE(status);
        if (!status) CHECK(status.error().code == "backend.config");
    }
}

TEST_CASE("bench callback probe measures complete JACK periods, not engine chunks") {
    FakeJack& fake = fakeJack();
    fake.reset(128);
    BenchProbe probe(10000);
    probe.recording = true;
    auto options = fakeOptions();
    options.benchProbe = &probe;
    JackBackend backend(options);
    Recorder rec;
    REQUIRE(backend.start({.blockSize = 64}, rec.callback()));
    REQUIRE(waitFor([&] { return rec.calls.load() >= 20; }));
    backend.stop();
    CHECK(probe.callback.samples().size() == fake.cycles());
    CHECK(probe.callback.dropped == 0);
    REQUIRE_FALSE(probe.callback.samples().empty());
    for (const auto& sample : probe.callback.samples()) CHECK(sample.frames == 128);
    CHECK(rec.frames.load() == rec.calls.load() * 64);
    CHECK(fake.bufferSizeRequest() == 0);
    fake.reset();
}

TEST_CASE("JACK live helper setup needs a started backend and accepts non-RT test threads") {
    FakeJack& fake = fakeJack();
    fake.reset();
    JackBackend backend(fakeOptions());
    CHECK(backend.liveThreadCapacity() == 0);
    auto unavailable = backend.prepareLiveThread(::pthread_self());
    REQUIRE_FALSE(unavailable);
    CHECK(unavailable.error().code == "engine.live_threads");
    CHECK_FALSE(unavailable.error().hint.empty());
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    // The fake JACK callback is normal scheduling. The calling test thread is
    // a normal helper stand-in; setup must not promote it or require RT rights.
    int beforePolicy = 0, afterPolicy = 0;
    sched_param before{}, after{};
    REQUIRE(::pthread_getschedparam(::pthread_self(), &beforePolicy, &before) == 0);
    REQUIRE(backend.prepareLiveThread(::pthread_self()));
    REQUIRE(::pthread_getschedparam(::pthread_self(), &afterPolicy, &after) == 0);
    CHECK(afterPolicy == beforePolicy);
    CHECK(after.sched_priority == before.sched_priority);
    backend.stop();
}

TEST_CASE("JACK live helpers take the round robin scheduling RealtimeKit grants") {
    rlimit rtprio{};
    REQUIRE(::getrlimit(RLIMIT_RTPRIO, &rtprio) == 0);
    if (rtprio.rlim_cur < 1) {
        MESSAGE("skipped: this process may not run real-time threads");
        return;
    }
    FakeJack& fake = fakeJack();
    fake.reset();
    JackBackend backend(fakeOptions());
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    fake.stall(1);
    REQUIRE(fake.realtime(1) == 0);
    const ThreadPolicy granted{ThreadPolicy::Kind::RoundRobin, 1};
    CHECK(backend.callbackPolicy() == granted);
    std::atomic<bool> done{false};
    std::thread helper([&] { done.wait(false); });
    const Status prepared = backend.prepareLiveThread(helper.native_handle());
    const ThreadPolicy policy = threadPolicy(helper.native_handle());
    done = true;
    done.notify_one();
    helper.join();
    CHECK(prepared);
    CHECK(policy == granted);
    backend.stop();
    fake.reset();
}

TEST_CASE("JACK reports its callback thread's scheduling once started") {
    FakeJack& fake = fakeJack();
    fake.reset();
    JackBackend backend(fakeOptions());
    CHECK(backend.callbackPolicy() == ThreadPolicy{});  // no client yet
    Recorder rec;
    REQUIRE(backend.start(BackendConfig{}, rec.callback()));
    // The fake library's process thread is an ordinary thread.
    CHECK(backend.callbackPolicy() == ThreadPolicy{ThreadPolicy::Kind::Normal, 0});
    backend.stop();
    CHECK(backend.callbackPolicy() == ThreadPolicy{});
}

TEST_CASE("JACK MIDI outputs connect, clear periods, sort frames and report signed latency") {
    auto& fake = fakeJack();
    fake.reset(211);
    JackBackend backend(fakeOptions());
    std::atomic<bool> emit{false}, done{false};
    unsigned chunk = 0;
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true}, [&](auto, auto, unsigned n) {
        if (!n || !emit.load(std::memory_order_acquire)) return;
        // Two callbacks in one 211-frame period. Deliberately unsorted ties.
        if (!chunk) {
            backend.midi().write({63, 0, 1, {0xf8}});
            backend.midi().write({1, 1, 3, {0xf2, 1, 2}});
            backend.midi().write({1, 1, 2, {0xf1, 3}});
            backend.midi().write({0, 0, 10, {0xf0, 0x7f, 0x7f, 1, 1, 0, 2, 3, 4, 0xf7}});
        } else if (chunk == 1) {
            backend.midi().write({0, 0, 1, {0xfa}});
        }
        ++chunk;
        if (chunk == 4) {
            emit.store(false);
            done.store(true, std::memory_order_release);
        }
    }));
    CHECK(backend.midi().outputs().names ==
          std::vector<std::string>{"system:midi_playback_1", "Synth:midi_in"});
    CHECK(backend.midiOutputLatency() == std::vector<std::int64_t>{384, -256});
    CHECK(fake.connections() == 4);  // two audio + two MIDI
    // Stall establishes the start of an entire device period.
    fake.stall(1);
    emit.store(true, std::memory_order_release);
    fake.stall(0);
    while (!done.load(std::memory_order_acquire)) std::this_thread::yield();
    fake.stall(1);
    REQUIRE(fake.midiWritten() == 5);
    const auto clears = fake.midiClears();
    CHECK(clears >= 2);
    const auto cycles = fake.cycles();
    FakeJack::WrittenMidi e;
    fake.midiRead(0, &e);
    CHECK(e.frame == 0);
    CHECK(e.size == 10);
    fake.midiRead(1, &e);
    CHECK(e.frame == 1);
    CHECK(e.bytes[0] == 0xf2);
    fake.midiRead(2, &e);
    CHECK(e.frame == 1);
    CHECK(e.bytes[0] == 0xf1);
    fake.midiRead(3, &e);
    CHECK(e.frame == 63);
    fake.midiRead(4, &e);
    CHECK(e.frame == 64);
    CHECK(backend.midi().outputDropped() == 0);
    fake.stall(0);
    while (fake.cycles() <= cycles + 1) std::this_thread::yield();
    fake.stall(1);
    CHECK(fake.midiClears() > clears);
    CHECK(fake.midiWritten() == 5);  // no event repeated into subsequent periods
    fake.stall(0);
    backend.stop();
}

TEST_CASE("JACK reports MIDI devices that came or went, not the ports of other programs") {
    auto& fake = fakeJack();
    fake.reset(64);
    MainThreadWake wake;
    JackBackend backend(fakeOptions());
    backend.setMainThreadWake(&wake);
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [](auto, auto, auto) {}));
    while (wake.drain()) {
    }
    fake.topology(1);  // a program opened an audio stream
    CHECK(waitFor([&] { return wake.drain(); }));
    CHECK_FALSE(backend.status().midiDevicesChanged);
    fake.midiDevice(1);
    CHECK(backend.status().midiDevicesChanged);
    CHECK_FALSE(backend.status().restartNeeded);
    CHECK(backend.midi().inputs().names.size() == 2);  // from the next start
    // Back as they were, but the one that left has lost its connection to us.
    fake.midiDevice(0);
    CHECK(backend.status().midiDevicesChanged);
    backend.stop();
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [](auto, auto, auto) {}));
    CHECK_FALSE(backend.status().midiDevicesChanged);
    backend.stop();
    fake.reset();
}

TEST_CASE("JACK reports a MIDI device that left and was back before anyone looked") {
    auto& fake = fakeJack();
    fake.reset(64);
    fake.midiDevice(1);
    JackBackend backend(fakeOptions());
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [](auto, auto, auto) {}));
    REQUIRE(backend.midi().inputs().names.size() == 3);
    CHECK_FALSE(backend.status().midiDevicesChanged);
    fake.midiDevice(0);
    fake.midiDevice(1);  // the same name, no longer connected to us
    CHECK(backend.status().midiDevicesChanged);
    backend.stop();
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [](auto, auto, auto) {}));
    CHECK_FALSE(backend.status().midiDevicesChanged);
    backend.stop();
    fake.reset();
}

TEST_CASE("JACK: an input whose device or connection is gone is said to be, once") {
    auto& fake = fakeJack();
    fake.reset(64);
    fake.midiDevice(1);
    JackBackend backend(fakeOptions());
    std::array<std::atomic<int>, 3> gone{};
    std::atomic<std::uint64_t> blocks{0};
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [&](auto, auto, auto frames) {
        if (!frames) return;
        for (std::size_t p = 0; p < gone.size(); ++p)
            gone[p].fetch_add((backend.midi().inputsGone() >> p & 1) != 0);
        blocks.fetch_add(1);
    }));
    REQUIRE(backend.midi().inputs().names.size() == 3);
    using Told = std::array<int, 3>;
    const auto told = [&] {
        (void)backend.status();
        const auto from = blocks.load();
        REQUIRE(waitFor([&] { return blocks.load() >= from + 4; }));
        return Told{gone[0].load(), gone[1].load(), gone[2].load()};
    };
    CHECK(told() == Told{0, 0, 0});
    fake.midiDevice(0);
    CHECK(told() == Told{0, 0, 1});
    fake.midiDevice(1);  // back, but not connected to us
    CHECK(told() == Told{0, 0, 1});
    fake.midiDisconnect();  // in a patchbay: the devices stay
    CHECK(told() == Told{1, 1, 1});
    backend.stop();
    fake.reset();
}

TEST_CASE("JACK: a MIDI connection taken by hand is not a device that left") {
    auto& fake = fakeJack();
    fake.reset(64);
    JackBackend backend(fakeOptions());
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true, .midiOutputs = true},
                          [](auto, auto, auto) {}));
    fake.topology(0);  // a program closed its audio stream
    CHECK_FALSE(backend.status().midiDevicesChanged);
    fake.midiDisconnect();
    CHECK_FALSE(backend.status().midiDevicesChanged);
    fake.topology(0);
    CHECK_FALSE(backend.status().midiDevicesChanged);
    backend.stop();
    fake.reset();
}

TEST_CASE("a JACK MIDI input that does not connect is left out with a warning") {
    auto& fake = fakeJack();
    fake.reset(64);
    fake.failMidiInput(1);  // the first
    JackBackend backend(fakeOptions());
    std::atomic<int> port{-1};
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [&](auto, auto, auto) {
        for (const MidiInputEvent& e : backend.midi().input()) port = e.port;
    }));
    CHECK(backend.midi().inputs().names == std::vector<std::string>{"USB Keyboard:midi_out"});
    const auto warnings = backend.midi().inputs().warnings;
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].device == "system:midi_capture_1");
    CHECK(warnings[0].osError == 5);
    fake.midi(1, 0, 0x90, 60, 100);  // our second port is now the first input
    CHECK(waitFor([&] { return port.load() == 0; }));
    backend.stop();
    fake.reset();
}

TEST_CASE("JACK MIDI output failures are best effort and writes count losses") {
    auto& fake = fakeJack();
    fake.reset(64);
    SUBCASE("port registration refusal") { fake.midiFail(0, 1, 0); }
    SUBCASE("connection refusal") { fake.midiFail(0, 0, 1); }
    JackBackend backend(fakeOptions());
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true}, [](auto, auto, auto) {}));
    CHECK(backend.midi().outputs().names.empty());
    REQUIRE(backend.midi().outputs().warnings.size() == 2);
    CHECK_FALSE(backend.midi().outputs().warnings[0].hint.empty());
    backend.stop();
    fake.reset(64);
    fake.midiFail(1, 0, 0);
    std::atomic<bool> emit{false}, done{false};
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true}, [&](auto, auto, unsigned n) {
        if (!n || !emit.exchange(false, std::memory_order_acq_rel)) return;
        for (std::size_t k = 0; k <= kMaxMidiOutputEvents; ++k)
            backend.midi().write({0, 0, 1, {0xf8}});
        done.store(true, std::memory_order_release);
    }));
    emit.store(true, std::memory_order_release);
    while (!done.load(std::memory_order_acquire)) std::this_thread::yield();
    fake.stall(1);
    CHECK(backend.midi().outputDropped() == kMaxMidiOutputEvents + 1);
    CHECK(fake.midiWritten() == 0);
    fake.stall(0);
    backend.stop();
    CHECK(backend.midi().outputDropped() == kMaxMidiOutputEvents + 1);  // still readable
    fake.reset(64);
}

TEST_CASE("JACK MIDI ingress rejects malformed channel messages and stably sorts reverse ties") {
    FakeJack& fake = fakeJack();
    fake.reset(128);
    JackBackend backend(fakeOptions());
    std::array<MidiInputEvent, 16> seen{};
    std::atomic<std::size_t> count{0};
    std::atomic<bool> listening{false};
    REQUIRE(backend.start({.blockSize = 128, .midiInputs = true},
                          [&](const float* const*, float* const* out, std::uint32_t n) {
                              if (n == 0) return;
                              if (listening.load(std::memory_order_acquire))
                                  for (const MidiInputEvent& e : backend.midi().input()) {
                                      const auto k = count.load(std::memory_order_relaxed);
                                      if (k < seen.size()) seen[k] = e;
                                      count.store(k + 1, std::memory_order_release);
                                  }
                              for (std::uint32_t i = 0; i < n; ++i) out[0][i] = out[1][i] = 0.0f;
                          }));
    fake.stall(1);
    listening.store(true, std::memory_order_release);
    struct RawMsg {
        std::uint32_t port, frame;
        std::size_t size;
        unsigned char bytes[3];
    };
    const RawMsg msgs[] = {
        {0, 1, 3, {0x70, 60, 100}},    // bad status
        {0, 2, 2, {0x90, 60, 0}},      // short note
        {0, 3, 3, {0xc0, 5, 0}},       // overlong program
        {0, 4, 3, {0x9f, 0x80, 100}},  // high-bit key
        {0, 5, 3, {0x90, 60, 0x81}},   // high-bit velocity
        // Reverse order with equal-frame ties within port 0 and across port 0 vs port 1.
        {0, 40, 2, {0xc2, 7, 0}},
        {0, 10, 3, {0x90, 61, 100}},
        {0, 10, 3, {0x90, 62, 100}},
        {1, 10, 3, {0x90, 63, 100}},
    };
    for (const auto& m : msgs) fake.midiRaw(m.port, m.frame, m.bytes, m.size);
    fake.stall(0);
    REQUIRE(waitFor([&] { return count.load(std::memory_order_acquire) >= 4; }));
    CHECK(waitFor([&] { return backend.midi().inputDropped() == 5; }));
    backend.stop();
    REQUIRE(count.load() == 4);
    const std::array<std::array<unsigned, 4>, 4> expected{{
        {10, 0, 3, 61},
        {10, 0, 3, 62},
        {10, 1, 3, 63},
        {40, 0, 2, 7},
    }};
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(seen[i].frame == expected[i][0]);
        CHECK(seen[i].port == expected[i][1]);
        CHECK(seen[i].size == expected[i][2]);
        CHECK(seen[i].bytes[1] == expected[i][3]);
    }
    CHECK(seen[3].bytes[0] == 0xc2);
    fake.reset();
}
