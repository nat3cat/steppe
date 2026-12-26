// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the VST3 adapter promises, in this process and in a bridge.
#include <dlfcn.h>
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "../src/bridge_notifications.h"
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

// The fixture module's controller-call watch (it is dlopen'd by the host and
// by this test). Returns null when the module is not built (VST3 disabled).
struct ControllerWatch {
    int (*count)() = nullptr;
    void (*reset)() = nullptr;
    explicit ControllerWatch(const std::filesystem::path& module) {
        if (void* handle = ::dlopen(module.c_str(), RTLD_NOW)) {
            count = reinterpret_cast<int (*)()>(::dlsym(handle, "fixtureOffThreadControllerCalls"));
            reset = reinterpret_cast<void (*)()>(
                ::dlsym(handle, "fixtureResetOffThreadControllerCalls"));
        }
    }
    bool ok() const { return count && reset; }
};
}  // namespace

TEST_CASE("a VST3 instrument's auxiliary output buses are active and reach the block") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto multi = findVst3("Test VST3 Multi-Out");
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(multi, isolated);
        Instance& p = *made;
        REQUIRE(p.auxOutputPorts().size() == 1);
        CHECK(p.auxOutputPorts()[0].name == "Kick");
        CHECK(p.auxOutputChannels() == 2);
        activateAndStart(p);
        Buffers buf(32);
        std::vector<float> kl(32), kr(32);
        float* aux[2] = {kl.data(), kr.data()};
        ProcessBlock b = buf.block(32, {}, false);
        b.auxOutputs = aux;
        b.auxOutputChannels = 2;
        REQUIRE(p.process(b));
        CHECK(buf.ol[0] == 0.125f);
        CHECK(kl[0] == 0.25f);
        CHECK(kr[31] == 0.25f);
        stopAndDeactivate(p);
    }
}

TEST_CASE("a VST3 that insists on surround runs with six channels; one without outputs hears") {
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto surround = create(findVst3("Test VST3 Surround"), isolated);
        // Before it is activated too: a track's channels for it are made then.
        CHECK(surround->audioInputChannels() == 6);
        CHECK(surround->audioOutputChannels() == 2);
        REQUIRE(surround->auxOutputPorts().size() == 2);
        CHECK(surround->auxOutputPorts()[1].name == "Output 5/6");
        activateAndStart(*surround);
        const float one = 1.0f;
        const float* in[6] = {&one, &one, &one, nullptr, &one, &one};
        float out[6] = {};
        float* to[6] = {&out[0], &out[1], &out[2], &out[3], &out[4], &out[5]};
        ProcessBlock b;
        b.inputs = in;
        b.inputChannels = 6;
        b.outputs = to;
        b.outputChannels = 2;
        b.auxOutputs = to + 2;
        b.auxOutputChannels = 4;
        b.frames = 1;
        REQUIRE(surround->process(b));
        for (int c = 0; c < 6; ++c)
            CHECK(static_cast<double>(out[c]) == doctest::Approx(c == 3 ? 0.0 : 0.5 / (c + 1)));
        stopAndDeactivate(*surround);

        auto meter = create(findVst3("Test VST3 Meter"), isolated);
        CHECK(meter->audioInputChannels() == 2);
        CHECK(meter->audioOutputChannels() == 0);
        activateAndStart(*meter);
        const float loud = 0.75f;
        const float* heard[2] = {&loud, &loud};
        ProcessBlock m;
        m.inputs = heard;
        m.inputChannels = 2;
        m.frames = 1;
        REQUIRE(meter->process(m));
        stopAndDeactivate(*meter);
        double level = 0;
        const auto state = requireValue(meter->saveState());
        REQUIRE(state.size() >= sizeof level);
        // The state holds the component's part twice; the value is its last eight bytes.
        std::memcpy(&level, state.data() + state.size() - sizeof level, sizeof level);
        CHECK(level == 0.75);
    }
}

TEST_CASE("VST3 fixture notes, latency, and bridge") {
    const auto sine = findVst3("Test VST3 Sine");
    CHECK(sine.instrument);
    auto instrument = create(sine);
    REQUIRE(instrument->acceptsNotes());
    activateAndStart(*instrument);
    Buffers buf(64);
    Event note{.kind = Event::Kind::NoteOn, .time = 10, .key = 69, .noteId = 7};
    REQUIRE(instrument->process(buf.block(64, std::span<const Event>(&note, 1), false)));
    CHECK(buf.ol[4] == 0);
    CHECK(std::abs(buf.ol[14]) > 0.01f);
    stopAndDeactivate(*instrument);

    auto delay = create(findVst3("Test VST3 Latency"));
    REQUIRE(delay->activate(48000, 1, 64));
    CHECK(delay->latency() == 0);
    REQUIRE(delay->setParam(1, 1));
    CHECK(delay->serviceMainThread());
    CHECK(delay->takeNotifications().latencyChanged);
    CHECK(delay->latency() == 64);
    CHECK_FALSE(delay->restartPending());  // not processing: reactivated at once
    // kLatencyChanged while processing: the reactivation VST3 asks for waits.
    REQUIRE(delay->startProcessing());
    REQUIRE(delay->setParam(1, 0));
    delay->serviceMainThread();
    CHECK(delay->restartPending());
    CHECK(delay->active());
    delay->stopProcessing();
    CHECK(delay->serviceMainThread());
    CHECK_FALSE(delay->restartPending());
    CHECK(delay->active());
    CHECK(delay->latency() == 0);
    delay->deactivate();

    setBridgeExecutable(BRIDGE_PATH);
    auto bridged = create(findVst3("Test VST3 Gain"), true);
    CHECK(bridged->raw() == nullptr);
    REQUIRE(bridged->setParam(1, 0.2));
    activateAndStart(*bridged);
    CHECK(bridged->takeProcessRequest());  // what was set before it was active waits for a block
    CHECK_FALSE(bridged->processRequested());
    REQUIRE(bridged->setParam(1, 0.2));
    CHECK(bridged->processRequested());  // queued edit, before any service reply
    CHECK(bridged->takeProcessRequest());
    CHECK_FALSE(bridged->processRequested());
    std::fill(buf.l.begin(), buf.l.end(), 1.0f);
    std::fill(buf.r.begin(), buf.r.end(), 1.0f);
    REQUIRE(bridged->process(buf.block(64)));
    CHECK(static_cast<double>(buf.ol[0]) == doctest::Approx(0.2));
    stopAndDeactivate(*bridged);
}

TEST_CASE("a VST3's edit controller is reached from the main thread only") {
    // A VST3 parameter has two domains: the plain value the commands use and
    // the normalized value the processor is given with its events. The engine
    // converts before the audio thread (paramsNormalized() tells it to), and
    // the conversions themselves are UI-thread calls per the SDK — this counts
    // any that run on another thread while the plug-in is processing.
    const auto gain = findVst3("Test VST3 Gain");
    const ControllerWatch watch(std::filesystem::path(FIXTURE_VST3_MODULE));
    REQUIRE(watch.ok());
    watch.reset();
    auto made = create(gain);
    auto& instance = *made;
    CHECK(instance.paramsNormalized());  // and the engine converts for it
    CHECK(*instance.normalizedParam(1, 0.25) == doctest::Approx(0.25));
    CHECK(*instance.plainParam(1, 0.75) == doctest::Approx(0.75));
    activateAndStart(instance);
    Buffers buffer(64);
    std::fill(buffer.l.begin(), buffer.l.end(), 1.0f);
    std::fill(buffer.r.begin(), buffer.r.end(), 1.0f);
    REQUIRE(instance.setParam(1, 0.25));  // converted here, not on the audio thread
    CHECK(instance.processRequested());
    CHECK(instance.takeProcessRequest());
    CHECK_FALSE(instance.processRequested());
    CHECK_FALSE(instance.takeProcessRequest());
    Event automation{.kind = Event::Kind::Param, .time = 10, .paramId = 1, .value = 0.75};
    REQUIRE(instance.process(buffer.block(64, std::span<const Event>(&automation, 1))));
    CHECK(static_cast<double>(buffer.ol[9]) == doctest::Approx(0.25));   // queued first
    CHECK(static_cast<double>(buffer.ol[10]) == doctest::Approx(0.75));  // then the lane
    CHECK(watch.count() == 0);
    // The watch itself: a second thread in the controller while processing is
    // what it counts (calling the controller concurrently is the caller's bug).
    std::thread other([&] { (void)instance.paramValue(1); });
    other.join();
    CHECK(watch.count() >= 1);
    stopAndDeactivate(instance);
    // CLAP has a single domain: the conversions are the identity there.
    auto clapGain = find("com.suppleaudio.test.gain");
    auto plain = requireValue(Instance::create(clapGain, {}));
    CHECK_FALSE(plain->paramsNormalized());
    CHECK(*plain->normalizedParam(1, 0.4) == doctest::Approx(0.4));
    CHECK(*plain->plainParam(1, 0.4) == doctest::Approx(0.4));
}

TEST_CASE("VST3 parameter outputs retain normalized values and default metadata") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto gain = findVst3("Test VST3 Gain");
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(gain, isolated);
        auto& p = *made;
        activateAndStart(p);
        const Event param{.kind = Event::Kind::Param, .time = 7, .paramId = 1, .value = 0.625};
        Buffers buffers(64);
        std::array<OutputEvent, 1> storage;
        OutputEvents out{storage};
        REQUIRE(rtBlock(p, buffers.block(64, std::span<const Event>(&param, 1)), out));
        REQUIRE(out.count == 1);
        CHECK(out.dropped == 0);
        const auto& value = storage[0];
        CHECK(value.kind == OutputEvent::Kind::ParamValue);
        CHECK(value.time == 7);
        CHECK(value.paramId == 1);
        CHECK(value.value == 0.625);
        CHECK(value.flags == 0);
        CHECK(value.noteId == -1);
        CHECK(value.port == -1);
        CHECK(value.channel == -1);
        CHECK(value.key == -1);
        CHECK(p.paramsNormalized());
        stopAndDeactivate(p);
    }
}

TEST_CASE("VST3 scan retains search path precedence and suppresses repeated bundles") {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("supple-vst3-order-" + std::to_string(getpid()));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const auto first = root / "z-first" / "Fixture.vst3";
    const auto second = root / "a-second" / "Fixture.vst3";
    for (const auto& bundle : {first, second}) {
        fs::create_directories(bundle / "Contents/Resources");
        fs::copy_file(kVst3Fixture / "Contents/Resources/moduleinfo.json",
                      bundle / "Contents/Resources/moduleinfo.json",
                      fs::copy_options::overwrite_existing);
    }
    const std::array<fs::path, 3> paths{first.parent_path(), second.parent_path(), first};
    auto found = requireValue(scan(paths));
    REQUIRE(found.size() == 36);  // two bundles of eighteen classes
    CHECK(found.front().path == first);
    CHECK(found.back().path == second);
}

TEST_CASE(
    "VST3 editors are sized before attached; run-loop callbacks skip handlers unregistered by an "
    "earlier callback") {
    void* module = ::dlopen(FIXTURE_VST3_MODULE, RTLD_NOW);
    REQUIRE(module);
    struct Close {
        void* module;
        ~Close() { ::dlclose(module); }
    } close{module};
    auto removed = reinterpret_cast<int (*)()>(::dlsym(module, "fixtureRemovedHandlerCalls"));
    auto timers = reinterpret_cast<int (*)()>(::dlsym(module, "fixtureTimerCalls"));
    auto fds = reinterpret_cast<int (*)()>(::dlsym(module, "fixtureFdCalls"));
    REQUIRE(removed);
    REQUIRE(timers);
    REQUIRE(fds);
    auto unsized = reinterpret_cast<int (*)()>(::dlsym(module, "fixtureAttachedUnsized"));
    REQUIRE(unsized);
    auto made = create(findVst3("Test VST3 Separate Gain"));
    const auto removedBefore = removed(), timerBefore = timers(), fdBefore = fds();
    auto size = requireValue(made->openEditor(1234, 1));
    // Its size is asked before it is attached, so a view that sizes itself in
    // attached() opens at its size, not its minimum.
    CHECK(unsized() == 0);
    CHECK(size.width == 300);
    CHECK(size.height == 200);
    made->onFd(123, CLAP_POSIX_FD_READ);
    CHECK(fds() == fdBefore + 1);
    CHECK(removed() == removedBefore);
    while (timers() == timerBefore) made->serviceMainThread();
    CHECK(timers() == timerBefore + 1);
    CHECK(removed() == removedBefore);
    made->closeEditor();
}

TEST_CASE("a VST3 view is given the content scale at open and again when it changes") {
    void* module = ::dlopen(FIXTURE_VST3_MODULE, RTLD_NOW);
    REQUIRE(module);
    struct Close {
        void* module;
        ~Close() { ::dlclose(module); }
    } close{module};
    auto scale = reinterpret_cast<float (*)()>(::dlsym(module, "fixtureContentScale"));
    auto calls = reinterpret_cast<int (*)()>(::dlsym(module, "fixtureContentScaleCalls"));
    REQUIRE(scale);
    REQUIRE(calls);
    auto made = create(findVst3("Test VST3 Separate Gain"));
    const int before = calls();
    REQUIRE(made->openEditor(1234, 1.5));
    CHECK(calls() == before + 1);
    CHECK(scale() == 1.5f);
    REQUIRE(made->setEditorScale(2));
    CHECK(calls() == before + 2);
    CHECK(scale() == 2.0f);
    CHECK_FALSE(made->setEditorScale(-1));
    CHECK(calls() == before + 2);  // refused before the view
    made->closeEditor();
}

TEST_CASE("VST3 notes preserve overlapping counts and ids and expand wildcard offs") {
    void* module = ::dlopen(FIXTURE_VST3_MODULE, RTLD_NOW);
    REQUIRE(module);
    struct Close {
        void* module;
        ~Close() { ::dlclose(module); }
    } close{module};
    auto offs = reinterpret_cast<int (*)(int)>(::dlsym(module, "fixtureNoteOffs"));
    REQUIRE(offs);
    auto made = create(findVst3("Test VST3 Sine"));
    activateAndStart(*made);
    Buffers buffers(64);
    const int before = offs(-1), wildcards = offs(-2), id1 = offs(1), id2 = offs(2);
    std::array<Event, 4> notes{};
    for (auto& note : notes) note = {.kind = Event::Kind::NoteOn, .channel = 0, .key = 69};
    notes[2].noteId = 1;
    notes[3].noteId = 2;
    REQUIRE(made->process(buffers.block(64, notes, false)));
    Event stop{.kind = Event::Kind::NoteOff, .channel = 0, .key = 69, .noteId = 1};
    REQUIRE(made->process(buffers.block(64, std::span(&stop, 1), false)));
    CHECK(offs(1) == id1 + 1);
    made->reset();
    REQUIRE(made->process(buffers.block(64, {}, false)));
    CHECK(offs(-1) == before + 4);
    CHECK(offs(2) == id2 + 1);
    CHECK(offs(-2) == wildcards);
    REQUIRE(made->process(buffers.block(64, notes, false)));
    stop = {.kind = Event::Kind::NoteChoke, .port = -1, .channel = -1, .key = -1};
    REQUIRE(made->process(buffers.block(64, std::span(&stop, 1), false)));
    CHECK(offs(-1) == before + 8);
    CHECK(offs(-2) == wildcards);
    stopAndDeactivate(*made);
}

TEST_CASE("VST3 layouts beyond the supported bus and channel limits are refused") {
    void* module = ::dlopen(FIXTURE_VST3_MODULE, RTLD_NOW);
    REQUIRE(module);
    auto mode = reinterpret_cast<void (*)(int)>(::dlsym(module, "fixtureLayoutMode"));
    REQUIRE(mode);
    struct Cleanup {
        void* module;
        void (*mode)(int);
        ~Cleanup() {
            mode(0);
            ::dlclose(module);
        }
    } cleanup{module, mode};
    auto list = requireValue(scan(std::span<const std::filesystem::path>(&kVst3Fixture, 1)));
    for (int layout : {1, 2}) {
        mode(layout);
        auto made = requireError(Instance::create(list.front(), {}));
        CHECK(made.code == "host.layout");
    }
}

TEST_CASE("a VST3 controller without state of its own still saves the component's") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto info = findVst3("Test VST3 Stateless Controller Gain");
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(info, isolated);
        REQUIRE(made->setParam(1, 0.8));
        // The controller's getState answers kNotImplemented, as sfizz's does.
        auto saved = requireValue(made->saveState());
        auto restored = create(info, isolated);
        REQUIRE(restored->loadState(saved));
        const auto value = requireValue(restored->paramValue(1));
        CHECK(value == doctest::Approx(0.8));
    }
}

TEST_CASE("a VST3 that settles on another layout is served it, in process or isolated") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto adapter = findVst3("Test VST3 Mono Adapter");
    for (bool isolated : {false, true}) {
        CAPTURE(isolated);
        auto made = create(adapter, isolated);
        Instance& p = *made;
        CHECK(p.audioOutputChannels() == 2);  // offered stereo
        auto activated = p.activate(48000, 1, 64);
        REQUIRE(activated);
        CHECK(p.audioInputChannels() == 1);  // settled on mono
        CHECK(p.audioOutputChannels() == 1);
        REQUIRE(p.startProcessing());
        std::vector<float> in(32, 1.0f), out(32, 0.0f);
        const float* ins[1] = {in.data()};
        float* outs[1] = {out.data()};
        ProcessBlock b;
        b.inputs = ins;
        b.inputChannels = 1;
        b.outputs = outs;
        b.outputChannels = 1;
        b.frames = 32;
        REQUIRE(p.process(b));
        CHECK(out[31] == doctest::Approx(0.5));
        stopAndDeactivate(p);
    }
}
