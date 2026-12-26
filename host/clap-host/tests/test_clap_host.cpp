// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plug-ins do the same in this process and in a bridge.
#include <dlfcn.h>
#include <doctest/doctest.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "host_fixture.h"
#include "supple/host/bridge.h"
#include "supple/host/instance.h"
#include "supple/host/scan.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::host;

namespace {
bool rtBlock(Instance& g, const ProcessBlock& b, OutputEvents& out) SUPPLE_RT {
    return g.process(b, &out);
}
}  // namespace

TEST_CASE("a multi-out instrument's auxiliary outputs reach the block, in process and bridged") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.multiout"), isolated);
        Instance& p = *made;
        CHECK(p.audioInputChannels() == 0);
        CHECK(p.audioOutputChannels() == 2);
        REQUIRE(p.auxOutputPorts().size() == 2);
        CHECK(p.auxOutputPorts()[0].name == "Kick");
        CHECK(p.auxOutputPorts()[1].name == "Snare");
        CHECK(p.auxOutputPorts()[1].channels == 2);
        CHECK(p.auxOutputChannels() == 4);
        activateAndStart(p);
        Buffers buf(32);
        std::vector<std::vector<float>> aux(3, std::vector<float>(32, -1.0f));
        float* auxOut[3] = {aux[0].data(), aux[1].data(), aux[2].data()};
        ProcessBlock b = buf.block(32, {}, false);
        b.auxOutputs = auxOut;
        b.auxOutputChannels = 3;  // one short: the Snare's right goes to scratch
        REQUIRE(p.process(b));
        CHECK(buf.ol[31] == 0.125f);
        CHECK(aux[0][0] == 0.25f);
        CHECK(aux[1][31] == 0.25f);
        CHECK(aux[2][7] == 0.5f);
        // Without aux buffers the plug-in still gets every port (scratch).
        REQUIRE(p.process(buf.block(32, {}, false)));
        CHECK(buf.orr[0] == 0.125f);
        stopAndDeactivate(p);
    }
}

TEST_CASE(
    "a main port wider than a pair: its other channels are auxiliary, in process and bridged") {
    // The fixture's tremolo starts at 0.75; channels past the pair come out at half that.
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.surround"), isolated);
        Instance& p = *made;
        CHECK(p.audioInputChannels() == 6);
        CHECK(p.audioOutputChannels() == 2);
        CHECK(p.ports().outPastPair == 4);
        REQUIRE(p.auxOutputPorts().size() == 2);
        CHECK(p.auxOutputPorts()[0].name == "Out 3/4");
        CHECK(p.auxOutputPorts()[1].name == "Out 5/6");
        CHECK(p.auxOutputChannels() == 4);
        activateAndStart(p);
        std::vector<std::vector<float>> in(6), out(6, std::vector<float>(1, -1.0f));
        std::vector<const float*> from;
        std::vector<float*> to;
        for (std::size_t c = 0; c < 6; ++c) {
            in[c] = {static_cast<float>(c + 1)};
            from.push_back(in[c].data());
            to.push_back(out[c].data());
        }
        from[4] = nullptr;  // a channel nothing is connected to
        ProcessBlock b;
        b.inputs = from.data();
        b.inputChannels = 6;
        b.outputs = to.data();
        b.outputChannels = 2;
        b.auxOutputs = to.data() + 2;
        b.auxOutputChannels = 4;
        b.frames = 1;
        REQUIRE(p.process(b));
        CHECK(out[0][0] == 0.75f);
        CHECK(out[1][0] == 1.5f);
        CHECK(out[2][0] == 1.125f);
        CHECK(out[3][0] == 1.5f);
        CHECK(out[4][0] == 0.0f);
        CHECK(out[5][0] == 2.25f);
        // Whoever gives the pair alone still runs it: the rest is silent, and goes to scratch.
        Buffers buf(16);
        REQUIRE(p.process(buf.block(16)));
        stopAndDeactivate(p);
    }
}

TEST_CASE("a plug-in without an output, or without any audio, runs, in process and bridged") {
    setBridgeExecutable(BRIDGE_PATH);
    for (const char* id : {"com.suppleaudio.test.meter", "com.suppleaudio.test.remote"})
        for (bool isolated : {false, true}) {
            CAPTURE(id);
            CAPTURE(isolated);
            const bool meter = std::string_view(id).ends_with("meter");
            auto made = create(find(id), isolated);
            Instance& p = *made;
            CHECK(p.audioInputChannels() == (meter ? 2 : 0));
            CHECK(p.audioOutputChannels() == 0);
            activateAndStart(p);
            const std::vector<float> left(16, 0.25f), right(16, 0.5f);
            const float* in[2] = {left.data(), right.data()};
            ProcessBlock b;
            if (meter) b.inputs = in;
            if (meter) b.inputChannels = 2;
            b.frames = 16;
            REQUIRE(p.process(b));
            REQUIRE(p.process(b));
            stopAndDeactivate(p);
            CHECK(*p.paramValue(0) == (meter ? 0.25 : 0.0));
            CHECK(*p.paramValue(1) == (meter ? 0.5 : 0.0));
            CHECK(*p.paramValue(2) == 2.0);
        }
}

TEST_CASE("a mono main port meets a stereo block: the mean in, both sides out") {
    // The fixtures' tremolo starts at 0.75 (frame 0). Left 1, right 0.5:
    // a mono input hears 0.75; a stereo one, mono-sum, 0.75 * 1 + 0.25 * 0.5.
    setBridgeExecutable(BRIDGE_PATH);
    struct Expect {
        const char* id;
        std::uint32_t ins, outs;
        float left, right;
    };
    for (const Expect& e : {Expect{"com.suppleaudio.test.mono-tremolo", 1, 1, 0.5625f, 0.5625f},
                            Expect{"com.suppleaudio.test.mono-split", 1, 2, 0.5625f, 0.28125f},
                            Expect{"com.suppleaudio.test.mono-sum", 2, 1, 0.65625f, 0.65625f}})
        for (bool isolated : {false, true}) {
            CAPTURE(e.id);
            CAPTURE(isolated);
            auto made = create(find(e.id), isolated);
            Instance& p = *made;
            CHECK(p.audioInputChannels() == e.ins);
            CHECK(p.audioOutputChannels() == e.outs);
            activateAndStart(p);
            Buffers buf(32);
            std::fill(buf.l.begin(), buf.l.end(), 1.0f);
            std::fill(buf.r.begin(), buf.r.end(), 0.5f);
            std::fill(buf.orr.begin(), buf.orr.end(), -1.0f);  // must be written
            REQUIRE(p.process(buf.block(32)));
            CHECK(buf.ol[0] == e.left);
            CHECK(buf.orr[0] == e.right);
            // Processed in place, as the engine's probes do: the mean is taken first.
            float l = 1.0f, r = 0.5f;
            float* io[2] = {&l, &r};
            ProcessBlock inPlace;
            inPlace.inputs = io;
            inPlace.inputChannels = 2;
            inPlace.outputs = io;
            inPlace.outputChannels = 2;
            inPlace.frames = 1;
            REQUIRE(p.process(inPlace));
            CHECK(l != 1.0f);
            if (e.outs == 1) CHECK(l == r);
            stopAndDeactivate(p);
        }
}

TEST_CASE("a 49-port instrument loads with all its outputs, in process and bridged") {
    // LSP's x48 DirectOut multi-sampler has 49 output ports.
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.multiout-x48"), isolated);
        Instance& p = *made;
        REQUIRE(p.auxOutputPorts().size() == 48);
        CHECK(p.auxOutputPorts()[47].name == "Out 49");
        CHECK(p.auxOutputChannels() == 96);
        activateAndStart(p);
        Buffers buf(16);
        std::vector<std::vector<float>> aux(96, std::vector<float>(16, -1.0f));
        std::vector<float*> ptrs;
        for (auto& a : aux) ptrs.push_back(a.data());
        ProcessBlock b = buf.block(16, {}, false);
        b.auxOutputs = ptrs.data();
        b.auxOutputChannels = 96;
        REQUIRE(p.process(b));
        CHECK(buf.ol[0] == 0.125f);
        CHECK(aux[0][0] == 0.25f);
        CHECK(aux[95][15] == 0.5f);
        stopAndDeactivate(p);
    }
}

TEST_CASE("undersized CLAP output events are rejected locally and bridged") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        auto made = create(find("com.suppleaudio.test.edge"), isolated);
        const std::array<std::uint8_t, 4> config{40, 0, 0, 0};
        REQUIRE(made->loadState(config));
        activateAndStart(*made);
        Buffers buffer(64);
        std::array<OutputEvent, 8> storage{};
        OutputEvents sink{storage};
        REQUIRE(made->process(buffer.block(64), &sink));
        REQUIRE(sink.count == 1);
        CHECK(storage[0].kind == OutputEvent::Kind::ParamValue);
        CHECK(storage[0].paramId == 7);
        CHECK(storage[0].value == 42);
        stopAndDeactivate(*made);
    }
}

TEST_CASE("process outputs retain flags and anonymous note addresses locally and bridged") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.edge"), isolated);
        auto& p = *made;
        activateAndStart(p);
        Buffers buffers(64);
        const Event notes[] = {{.kind = Event::Kind::NoteOn,
                                .time = 3,
                                .port = 0,
                                .channel = 3,
                                .key = 64,
                                .noteId = -1},
                               {.kind = Event::Kind::NoteOff,
                                .time = 11,
                                .port = 0,
                                .channel = 3,
                                .key = 64,
                                .noteId = -1}};
        std::array<OutputEvent, 2> storage;
        OutputEvents out{storage};
        REQUIRE(rtBlock(p, buffers.block(64, notes), out));
        REQUIRE(out.count == 2);
        CHECK(out.dropped == 0);
        const auto& value = storage[0];
        CHECK(value.kind == OutputEvent::Kind::ParamValue);
        CHECK(value.flags == (OutputEvent::DontRecord | OutputEvent::IsLive));
        CHECK(value.paramId == 7);
        CHECK(value.value == 42);
        CHECK(value.noteId == -1);
        CHECK(value.port == -1);
        CHECK(value.channel == -1);
        CHECK(value.key == -1);
        const auto& end = storage[1];
        CHECK(end.kind == OutputEvent::Kind::NoteEnd);
        CHECK(end.time == 11);
        CHECK(end.noteId == -1);
        CHECK(end.port == 0);
        CHECK(end.channel == 3);
        CHECK(end.key == 64);
        CHECK(end.flags == 0);
        out.clear();
        out.storage = std::span<OutputEvent>(storage.data(), 1);
        REQUIRE(rtBlock(p, buffers.block(64, notes), out));
        CHECK(out.count == 1);
        CHECK(out.dropped == 1);
        CHECK(p.takeIdleOutputs().events.empty());
        stopAndDeactivate(p);
    }
}

namespace {
void checkIdleGesture(const Instance::IdleOutputs& out, double value) {
    REQUIRE(out.events.size() == 3);
    CHECK(out.dropped == 0);
    CHECK(out.events[0].kind == OutputEvent::Kind::GestureBegin);
    CHECK(out.events[1].kind == OutputEvent::Kind::ParamValue);
    CHECK(out.events[2].kind == OutputEvent::Kind::GestureEnd);
    CHECK(out.events[1].value == value);
    for (const auto& e : out.events) {
        CHECK(e.paramId == 7);
        CHECK(e.time == 0);
        CHECK((e.flags & OutputEvent::IsLive) != 0);
        CHECK(e.noteId == -1);
        CHECK(e.port == -1);
        CHECK(e.channel == -1);
        CHECK(e.key == -1);
    }
    CHECK((out.events[1].flags & OutputEvent::DontRecord) != 0);
}
}  // namespace

TEST_CASE("stopped editor flush outputs survive locally and bridged, on both flush threads") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.edge"), isolated);
        auto& p = *made;
        const std::uint8_t state[4] = {9, 0, 0, 0};
        REQUIRE(p.loadState(state));
        p.serviceMainThread();
        checkIdleGesture(p.takeIdleOutputs(), 1);
        REQUIRE(p.openEditor(0x5a17, 1.0));  // fixture editor uses no display/window
        p.serviceMainThread();
        checkIdleGesture(p.takeIdleOutputs(), 2);
        CHECK(p.takeIdleOutputs().events.empty());
        REQUIRE(p.activate(48000, 1, 64));
        REQUIRE(p.loadState(state));
        p.serviceMainThread();
        REQUIRE(p.needsAudioFlush());
        std::thread audio([&] { p.flushParams(); });
        audio.join();
        checkIdleGesture(p.takeIdleOutputs(), 3);
        p.deactivate();
        REQUIRE(p.setParam(7, 0));
        checkIdleGesture(p.takeIdleOutputs(), 4);
        p.closeEditor();
        const auto empty = p.takeIdleOutputs();
        CHECK(empty.events.empty());
        CHECK(empty.dropped == 0);
    }
}

TEST_CASE("idle output overflow is counted and draining reopens capacity") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        for (bool active : {false, true}) {
            CAPTURE(isolated);
            CAPTURE(active);
            auto made = create(find("com.suppleaudio.test.edge"), isolated);
            auto& p = *made;
            if (active) REQUIRE(p.activate(48000, 1, 64));
            auto flush = [&](std::uint8_t mode) {
                const std::uint8_t state[4] = {mode, 0, 0, 0};
                REQUIRE(p.loadState(state));
                p.serviceMainThread();
                if (active) {
                    std::thread audio([&] { p.flushParams(); });
                    audio.join();
                }
            };
            flush(10);
            flush(10);
            const auto out = p.takeIdleOutputs();
            REQUIRE(out.events.size() == Instance::IdleOutputs::kCapacity);
            CHECK(out.dropped == 3600 - Instance::IdleOutputs::kCapacity);
            for (std::size_t i = 0; i < out.events.size(); ++i) {
                const OutputEvent::Kind kinds[] = {OutputEvent::Kind::GestureBegin,
                                                   OutputEvent::Kind::ParamValue,
                                                   OutputEvent::Kind::GestureEnd};
                CHECK(out.events[i].kind == kinds[i % 3]);
            }
            const auto empty = p.takeIdleOutputs();
            CHECK(empty.events.empty());
            CHECK(empty.dropped == 0);
            flush(9);
            checkIdleGesture(p.takeIdleOutputs(), 3);
            if (active) p.deactivate();
        }
    }
}

TEST_CASE("lifecycle: a bridged plug-in's restart waits for processing too, and says so") {
    setBridgeExecutable(BRIDGE_PATH);
    auto inst = create(find("com.suppleaudio.test.gain"), true);
    auto& g = *inst;
    REQUIRE(g.activate(48000, 1, 256));
    REQUIRE(g.startProcessing());
    Buffers buf(64);
    Event e{.kind = Event::Kind::Param, .paramId = 1, .value = 1.0};  // latency "short"
    REQUIRE(g.process(buf.block(64, std::span<const Event>(&e, 1))));
    g.serviceMainThread();
    CHECK(g.restartPending());
    CHECK(g.latency() == 0);
    g.stopProcessing();
    for (int i = 0; i < 10 && g.latency() != 64; ++i) g.serviceMainThread();
    CHECK(g.latency() == 64);
    CHECK_FALSE(g.restartPending());
    g.deactivate();
}

TEST_CASE("an editor opens in process and through the bridge; a dead bridge closes it") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(find("com.suppleaudio.test.edge"), isolated);
        Instance& p = *made;
        REQUIRE(p.hasEditor());
        // The parent window id reaches the plug-in (across the process boundary).
        auto size = requireValue(p.openEditor(0x5a17, 1.0));
        CHECK(size.width == 300);
        CHECK(size.height == 200);
        CHECK(size.resizable);
        CHECK(p.editorOpen());
        CHECK(p.paramValue(8).value() == 0x5a17);
        // The resize it asked for when shown arrives (polled through the bridge).
        Instance::EditorRequests q;
        while (!q.resize) {
            q = p.takeEditorRequests();
            if (!q.resize) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(q.resize);
        CHECK(q.width == 320);
        CHECK(q.height == 240);
        CHECK(p.nextTimerMs() >= -1);
        // A host-driven resize is adjusted by the plug-in.
        auto resized = requireValue(p.resizeEditor(50, 400));
        CHECK(resized.width == 100);
        CHECK(resized.height == 400);
        p.closeEditor();
        CHECK_FALSE(p.editorOpen());
        CHECK(p.paramValue(8).value() == 0);
        if (!isolated) continue;
        // The bridge dies with the editor open: the next poll reports it closed.
        REQUIRE(p.openEditor(0x5a18, 1.0));
        REQUIRE(p.bridgePid() > 0);
        ::kill(p.bridgePid(), SIGKILL);
        q = {};
        while (!q.closed) {
            q = p.takeEditorRequests();
            if (!q.closed) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(q.closed);
        CHECK_FALSE(p.editorOpen());
        CHECK_FALSE(p.hasEditor());
    }
}

TEST_CASE("isolation: a bridged instance behaves like the in-process one") {
    setBridgeExecutable(BRIDGE_PATH);
    auto local = Instance::create(find("com.suppleaudio.test.gain"), {});
    auto remote = Instance::create(find("com.suppleaudio.test.gain"), {}, true);
    REQUIRE(local);
    REQUIRE(remote);
    Instance& l = **local;
    Instance& r = **remote;
    CHECK(r.isolated());
    CHECK_FALSE(l.isolated());
    CHECK(r.audioInputChannels() == 2);
    CHECK(r.audioOutputChannels() == 2);
    CHECK(r.info().semantic);
    const auto lp = l.params(), rp = r.params();
    REQUIRE(rp.size() == lp.size());
    for (std::size_t i = 0; i < lp.size(); ++i) {
        CHECK(rp[i].id == lp[i].id);
        CHECK(rp[i].name == lp[i].name);
        CHECK(rp[i].max == lp[i].max);
    }
    CHECK(*r.paramText(0, gainClap(-6)) == "-6.0 dB");
    CHECK(*r.paramFromText(0, "-6 dB") == doctest::Approx(gainClap(-6)));
    CHECK_FALSE(r.paramFromText(0, "loud"));
    REQUIRE(r.semanticSchema());
    REQUIRE(r.setPatch(R"({"params": {"gain": "-4.5 dB"}})", CLAP_SUPPLE_SET_MERGE));
    CHECK(*r.describe(true) == "Gain: Gain -4.5 dB");
    auto bad = r.setPatch(R"({"params": {"gian": 1}})", CLAP_SUPPLE_SET_MERGE);
    REQUIRE_FALSE(bad.ok());
    CHECK(bad.error().code == "params.unknown_key");  // errors cross the bridge intact
    CHECK(bad.error().path == "/params/gian");
    auto state = requireValue(r.saveState());
    REQUIRE(l.loadState(state));
    CHECK(*l.paramValue(0) == doctest::Approx(gainClap(-4.5)));

    // Latency: a restart in the bridge, reported back.
    REQUIRE(r.activate(48000, 1, 256));
    REQUIRE(l.activate(48000, 1, 256));
    REQUIRE(r.setPatch(R"({"params": {"latency": "short"}})", CLAP_SUPPLE_SET_MERGE));
    REQUIRE(l.setPatch(R"({"params": {"latency": "short"}})", CLAP_SUPPLE_SET_MERGE));
    for (int i = 0; i < 10 && r.latency() != 64; ++i) r.serviceMainThread();
    l.serviceMainThread();
    CHECK(r.latency() == 64);

    // Processing: identical output, sample-accurate events.
    REQUIRE(r.startProcessing());
    REQUIRE(l.startProcessing());
    Buffers bl(256), br(256);
    for (std::uint32_t i = 0; i < 256; ++i)
        bl.l[i] = bl.r[i] = br.l[i] = br.r[i] = std::sin(0.01f * static_cast<float>(i));
    Event e{.kind = Event::Kind::Param, .time = 100, .paramId = 0, .value = gainClap(-60)};
    for (int block = 0; block < 4; ++block) {
        REQUIRE(l.process(bl.block(256, std::span<const Event>(&e, block == 1 ? 1 : 0))));
        REQUIRE(r.process(br.block(256, std::span<const Event>(&e, block == 1 ? 1 : 0))));
        CHECK(bl.ol == br.ol);
        CHECK(bl.orr == br.orr);
    }
    r.reset();
    r.stopProcessing();
    l.stopProcessing();
    CHECK_FALSE(r.failed());
    r.deactivate();
}

TEST_CASE("a sidechain key reaches CLAP and VST3 plug-ins, in process and isolated") {
    // Every declared port gets a buffer (the key-mix fixture errors otherwise);
    // the key sums into the output; without a key the plug-in hears silence.
    auto check = [](Instance& inst, bool keyActive) {
        REQUIRE(inst.sidechainChannels() == 2);
        REQUIRE(inst.setSidechainActive(keyActive));
        activateAndStart(inst);
        Buffers buffer(64);
        std::fill(buffer.l.begin(), buffer.l.end(), 0.25f);
        std::fill(buffer.r.begin(), buffer.r.end(), 0.25f);
        std::vector<float> kl(64, 0.5f), kr(64, -0.5f);
        const float* key[2] = {kl.data(), kr.data()};
        ProcessBlock b = buffer.block(64);
        b.sidechain = key;
        b.sidechainChannels = 2;
        REQUIRE(inst.process(b));
        const double withKeyL = static_cast<double>(buffer.ol[7]),
                     withKeyR = static_cast<double>(buffer.orr[7]);
        REQUIRE(inst.process(buffer.block(64)));  // no key: silence
        const double withoutL = static_cast<double>(buffer.ol[7]);
        stopAndDeactivate(inst);
        return std::array<double, 3>{withKeyL, withKeyR, withoutL};
    };
    auto clap = requireValue(scan(std::span<const std::filesystem::path>(&kFixture, 1)));
    const auto keyMix = std::find_if(clap.begin(), clap.end(), [](const PluginInfo& p) {
        return p.id == "com.suppleaudio.test.keymix";
    });
    REQUIRE(keyMix != clap.end());
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(*keyMix, isolated);
        auto r = check(*made, true);
        CHECK(r[0] == doctest::Approx(0.75));
        CHECK(r[1] == doctest::Approx(-0.25));
        CHECK(r[2] == doctest::Approx(0.25));
        // Unrouted, the key port is deactivated (audio-ports-activation) and
        // hears nothing whatever the block holds: the fixture keys from its
        // main input instead.
        r = check(*made, false);
        CHECK(r[0] == doctest::Approx(0.5));
        CHECK(r[2] == doctest::Approx(0.5));
    }
    const auto sidechain = findVst3("Test VST3 Sidechain Gain");
    for (bool isolated : {false, true})
        for (bool active : {true, false}) {
            CAPTURE(isolated);
            CAPTURE(active);
            auto made = create(sidechain, isolated);
            REQUIRE(made->setParam(1, 1.0));
            const auto r = check(*made, active);
            // An inactive key bus hears nothing, as when no route feeds it.
            CHECK(r[0] == doctest::Approx(active ? 0.75 : 0.25));
            CHECK(r[2] == doctest::Approx(0.25));
        }
}

TEST_CASE("a plug-in is told of a file being made, unless it can only run in real time") {
    auto clap = requireValue(scan(std::span<const std::filesystem::path>(&kFixture, 1)));
    const auto named = [&](std::string_view id) {
        const auto found = std::ranges::find(clap, id, &PluginInfo::id);
        REQUIRE(found != clap.end());
        return *found;
    };
    const struct {
        PluginInfo info;
        float offline;
    } cases[] = {{named("com.suppleaudio.test.quality"), 1.0f},
                 {named("com.suppleaudio.test.hardware"), 0.5f},
                 {findVst3("Test VST3 Quality"), 1.0f},
                 {findVst3("Test VST3 Live Only"), 0.5f}};
    for (const auto& c : cases)
        for (const bool isolated : {false, true}) {
            CAPTURE(c.info.name);
            CAPTURE(isolated);
            auto made = create(c.info, isolated);
            const auto gain = [&] {
                activateAndStart(*made);
                Buffers buffer(64);
                std::fill(buffer.l.begin(), buffer.l.end(), 1.0f);
                std::fill(buffer.r.begin(), buffer.r.end(), 1.0f);
                REQUIRE(made->process(buffer.block(64)));
                const float out = buffer.ol[7];
                CHECK(requireError(made->setRenderMode(RenderMode::Realtime)).code ==
                      "host.render_mode");
                stopAndDeactivate(*made);
                return out;
            };
            CHECK(gain() == 0.5f);
            REQUIRE(made->setRenderMode(RenderMode::Offline));
            CHECK(gain() == c.offline);
            CHECK(gain() == c.offline);  // it holds for each activation that follows
            REQUIRE(made->setRenderMode(RenderMode::Realtime));
            CHECK(gain() == 0.5f);
        }
}

TEST_CASE("a plugin found in two places resolves to the first on the search path") {
    // The same id in an explicit path and in ~/.clap (an older install): the
    // explicit one must win however the paths sort.
    namespace fs = std::filesystem;
    const fs::path base =
        fs::temp_directory_path() / ("supple-shadow-" + std::to_string(::getpid()));
    const fs::path first = base / "zz-explicit", second = base / "aa-installed";
    fs::create_directories(first);
    fs::create_directories(second);
    fs::copy_file(FIXTURE_CLAP_PATH, first / "fixture.clap", fs::copy_options::overwrite_existing);
    fs::copy_file(FIXTURE_CLAP_PATH, second / "fixture.clap", fs::copy_options::overwrite_existing);
    const std::vector<fs::path> path = {first, second};
    auto list = requireValue(host::scan(path));
    host::orderCatalogue(list);
    std::optional<std::size_t> at;
    for (std::size_t i = 0; i < list.size(); ++i)
        if (!at && fs::canonical(list[i].path.parent_path()) == fs::canonical(first)) at = i;
    REQUIRE(at);
    const std::string id = list[*at].id;
    std::size_t firstOfId = list.size();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i].id == id) {
            firstOfId = i;
            break;
        }
    CHECK(fs::canonical(list[firstOfId].path.parent_path()) ==
          fs::canonical(first));  // what a lookup by id takes
    CHECK_FALSE(host::shadowed(list, firstOfId));
    REQUIRE(firstOfId + 1 < list.size());
    CHECK(fs::canonical(list[firstOfId + 1].path.parent_path()) == fs::canonical(second));
    CHECK(host::shadowed(list, firstOfId + 1));
    fs::remove_all(base);
}

TEST_CASE("activation and process reject invalid dimensions before touching buffers") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        auto made = create(find("com.suppleaudio.test.edge"), isolated);
        auto& instance = *made;
        for (double rate : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::quiet_NaN()})
            CHECK_FALSE(instance.activate(rate, 1, 64));
        CHECK_FALSE(instance.activate(48000, 0, 64));
        CHECK_FALSE(instance.activate(48000, 65, 64));
        if (isolated) CHECK_FALSE(instance.activate(48000, 1, UINT32_MAX));
        activateAndStart(instance);
        Buffers buffer(65);
        std::fill(buffer.ol.begin(), buffer.ol.end(), 123.0f);
        CHECK_FALSE(instance.process(buffer.block(65)));
        CHECK_FALSE(instance.process(buffer.block(0)));
        CHECK(buffer.ol.front() == 123.0f);
        CHECK(buffer.ol.back() == 123.0f);
        CHECK(instance.process(buffer.block(64)));
        stopAndDeactivate(instance);
    }
}

TEST_CASE("invalid CLAP symlink paths return a structured error instead of throwing") {
    namespace fs = std::filesystem;
    const auto path =
        fs::temp_directory_path() / ("supple-clap-loop-" + std::to_string(getpid()) + ".clap");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove(path); }
    } cleanup{path};
    fs::remove(path);
    fs::create_symlink(path.filename(), path);
    auto info = find("com.suppleaudio.test.edge");
    info.path = path;
    auto made = requireError(Instance::create(info, {}));
    CHECK(made.code == "host.load");
}

TEST_CASE("state restore is a queued-edit barrier and inactive saves flush edits") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool vst3 : {false, true})
        for (bool isolated : {false, true}) {
            CAPTURE(isolated);
            CAPTURE(vst3);
            const PluginInfo info =
                vst3 ? findVst3("Test VST3 Separate Gain") : find("com.suppleaudio.test.gain");
            auto made = create(info, isolated);
            auto& instance = *made;
            const auto id = vst3 ? 1u : 0u;
            const double original = vst3 ? 0.25 : gainClap(-6);
            const double edited = vst3 ? 0.75 : gainClap(0);
            REQUIRE(instance.setParam(id, original));
            auto saved = requireValue(instance.saveState());
            REQUIRE(instance.activate(48000, 1, 64));
            REQUIRE(instance.setParam(id, edited));
            REQUIRE(instance.loadState(saved));
            REQUIRE(instance.startProcessing());
            Buffers buffers(64);
            std::fill(buffers.l.begin(), buffers.l.end(), 1.0f);
            std::fill(buffers.r.begin(), buffers.r.end(), 1.0f);
            REQUIRE(instance.process(buffers.block(64)));
            CHECK(buffers.ol[0] == doctest::Approx(vst3 ? 0.25 : std::pow(10.0, -6.0 / 20.0)));
            instance.stopProcessing();
            REQUIRE(instance.setParam(id, edited));
            instance.deactivate();
            auto flushed = requireValue(instance.saveState());
            auto restored = create(info, isolated);
            REQUIRE(restored->loadState(flushed));
            activateAndStart(*restored);
            REQUIRE(restored->process(buffers.block(64)));
            CHECK(buffers.ol[0] == doctest::Approx(vst3 ? 0.75 : 1.0));
            stopAndDeactivate(*restored);
        }
}

TEST_CASE("editor failures destroy the partial editor and show-hide requests reach its owner") {
    for (std::uint8_t mode : {3, 4}) {
        auto made = create(find("com.suppleaudio.test.edge"));
        const std::array<std::uint8_t, 4> config{mode, 0, 0, 0};
        REQUIRE(made->loadState(config));
        CHECK_FALSE(made->openEditor(1234, 1));
        CHECK_FALSE(made->editorOpen());
        const std::array<std::uint8_t, 4> good{6, 0, 0, 0};
        REQUIRE(made->loadState(good));
        REQUIRE(made->openEditor(1234, 1));
        auto requests = made->takeEditorRequests();
        CHECK(requests.show);
        CHECK(requests.hide);
        CHECK(requests.width == 320);
        CHECK(requests.height == 240);
        made->closeEditor();
    }
}

TEST_CASE("editor resize requests publish dimensions as one pair") {
    void* module = ::dlopen(kFixture.c_str(), RTLD_NOW);
    REQUIRE(module);
    struct Close {
        void* module;
        ~Close() { ::dlclose(module); }
    } close{module};
    auto stress = reinterpret_cast<void (*)()>(::dlsym(module, "supple_fixture_resize_stress"));
    REQUIRE(stress);
    auto made = create(find("com.suppleaudio.test.edge"));
    REQUIRE(made->openEditor(1234, 1));
    (void)made->takeEditorRequests();
    std::atomic<bool> done{false};
    std::thread producer([&] {
        stress();
        done.store(true, std::memory_order_release);
    });
    bool consistent = true;
    auto check = [&] {
        const auto request = made->takeEditorRequests();
        if (request.resize && request.height != (request.width ^ UINT32_MAX)) consistent = false;
    };
    while (!done.load(std::memory_order_acquire)) check();
    producer.join();
    check();
    CHECK(consistent);
    made->closeEditor();
}

TEST_CASE("semantic IDs absent from CLAP degrade to plain parameters with a warning") {
    for (bool isolated : {false, true}) {
        auto info = find("com.suppleaudio.test.semantic-id-mismatch");
        CHECK_FALSE(info.semantic);
        auto made = create(info, isolated);
        CHECK_FALSE(made->info().semantic);
        CHECK_FALSE(made->semanticSchema());
        REQUIRE(made->paramValue(0));
        made->serviceMainThread();
        auto logs = made->takeLog();
        CHECK(std::any_of(logs.begin(), logs.end(), [](const auto& line) {
            return line.find("invalid semantic schema") != std::string::npos;
        }));
    }
}
