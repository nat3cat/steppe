// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <limits>
#include "../src/bridge_messages.h"
#include "../src/bridge_notifications.h"
#include "../src/editor_platform.h"
#include "supple/clap/editor_keys.h"
#include "supple/host/app_paths.h"
#include "supple/host/bridge.h"
#include "supple/host/instance.h"
#include "supple/host/scan.h"
using namespace supple;
using namespace supple::host;
namespace {
PluginInfo editorFixture(const std::filesystem::path& path, std::string_view name) {
    ScanOptions options;
    options.forceInProcess = true;
    auto list = requireValue(scan(std::span(&path, 1), options));
    auto it = std::find_if(list.begin(), list.end(),
                           [&](const auto& p) { return p.id == name || p.name == name; });
    REQUIRE(it != list.end());
    return *it;
}
}  // namespace
TEST_CASE("native CLAP editor parents retain pointer width and clean up partial opens") {
    const auto info = editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    setBridgeExecutable(BRIDGE_PATH);
    for (bool isolated : {false, true}) {
        // Cocoa remote windows require a display; covered by the opt-in test.
        if (isolated && nativeWindowKind() == NativeWindow::Kind::Cocoa) continue;
        auto made = requireValue(Instance::create(info, {}, isolated));
        auto& instance = *made;
        REQUIRE(instance.hasEditor());
        const NativeWindow parent{nativeWindowKind(), 0x123456789abULL};
        for (std::uint8_t mode : {3, 4, 6}) {
            const std::array<std::uint8_t, 4> state{mode, 0, 0, 0};
            REQUIRE(instance.loadState(state));
            auto opened = instance.openEditor(parent, 1.5);
            if (mode != 6) {
                CHECK_FALSE(opened);
                CHECK_FALSE(instance.editorOpen());
                continue;
            }
            REQUIRE(opened);
            CHECK(*instance.paramValue(8) == static_cast<double>(parent.handle));
            const auto requests = instance.takeEditorRequests();
            CHECK(requests.resize);
            CHECK(requests.show);
            CHECK(requests.hide);
            auto resized = requireValue(instance.resizeEditor(30, 40));
            CHECK(resized.width == 100);
            CHECK(resized.height == 100);
            instance.closeEditor();
            instance.closeEditor();
            CHECK_FALSE(instance.editorOpen());
            REQUIRE(instance.openEditor(parent, 1));
            instance.closeEditor();
        }
        for (const auto invalidParent :
             {NativeWindow{}, NativeWindow{NativeWindow::Kind::Unavailable, 7}}) {
            auto bad = requireError(instance.openEditor(invalidParent, 1));
            CHECK(bad.code == "host.editor.parent");
            CHECK_FALSE(bad.hint.empty());
            CHECK(bad.path == "/editor/parent");
        }
        CHECK_FALSE(instance.openEditor(parent, std::numeric_limits<double>::quiet_NaN()));
    }
}
TEST_CASE("the keys an editor has no use for reach the host, in order and no more than it takes") {
    setBridgeExecutable(BRIDGE_PATH);
    const NativeWindow parent{nativeWindowKind(), 0x123456789abULL};
    const auto info = editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    for (bool isolated : {false, true}) {
        // Cocoa remote windows require a display; covered by the opt-in test.
        if (isolated && nativeWindowKind() == NativeWindow::Kind::Cocoa) continue;
        CAPTURE(isolated);
        auto instance = requireValue(Instance::create(info, {}, isolated));
        REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{56, 0, 0, 0}));
        REQUIRE(instance->openEditor(parent, 1));
        const auto pressed = instance->takeEditorRequests().keys;
        REQUIRE(pressed.size() == 2);
        CHECK(pressed[0] == Instance::EditorKey{' ', 0});
        CHECK(pressed[1] == Instance::EditorKey{CLAP_SUPPLE_KEY_USAGE | 0x3Au,
                                                CLAP_SUPPLE_KEY_CTRL | CLAP_SUPPLE_KEY_SHIFT});
        CHECK(instance->takeEditorRequests().keys.empty());
        instance->closeEditor();
    }
    // Nobody takes them: they do not pile up, here or where a bridge's answers are gathered.
    auto instance = requireValue(Instance::create(info, {}, false));
    const auto* plugin = instance->raw();
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    const auto* keys = static_cast<const clap_host_supple_editor_keys_t*>(
        host->get_extension(host, CLAP_EXT_SUPPLE_EDITOR_KEYS));
    REQUIRE(keys);
    constexpr auto kMost = Instance::EditorRequests::kMaxKeys;
    for (std::uint32_t i = 0; i < 2 * kMost; ++i) keys->unused(host, 'a' + i % 26, 0);
    const auto first = instance->takeEditorRequests();
    CHECK(first.keys.size() == kMost);
    Instance::EditorRequests gathered{.keys = {{'z', 0}}};
    bridge::mergeEditorRequests(gathered, first);
    CHECK(gathered.keys.size() == kMost);
    CHECK(gathered.keys.front().key == 'z');
    CHECK(gathered.keys[1].key == 'a');
}
TEST_CASE("a plug-in that nobody plays takes over what its editor set, and reports it") {
    using Kind = OutputEvent::Kind;
    setBridgeExecutable(BRIDGE_PATH);
    const NativeWindow parent{nativeWindowKind(), 0x123456789abULL};
    const auto info = editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    for (bool isolated : {false, true}) {
        if (isolated && nativeWindowKind() == NativeWindow::Kind::Cocoa) continue;
        CAPTURE(isolated);
        auto instance = requireValue(Instance::create(info, {}, isolated));
        REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{54, 0, 0, 0}));
        instance->serviceMainThread();  // the flush that a load asks for
        REQUIRE(instance->openEditor(parent, 1));
        instance->serviceMainThread();
        CHECK(instance->takeIdleOutputs().events.empty());
        CHECK(requireValue(instance->paramValue(7)) == 0);
        // Whoever plays it has the edit from it.
        REQUIRE(instance->claimOwner(&parent));
        REQUIRE(instance->settleEdits(48000));
        CHECK(requireValue(instance->paramValue(7)) == 0);
        instance->setOwner(nullptr);
        REQUIRE(instance->settleEdits(48000));
        CHECK(requireValue(instance->paramValue(7)) == 10);
        const auto reported = instance->takeIdleOutputs();
        REQUIRE(reported.events.size() == 4);
        CHECK(reported.dropped == 0);
        CHECK(reported.events[0].kind == Kind::GestureBegin);
        CHECK(reported.events[1].value == 5);
        CHECK(reported.events[2].value == 10);
        CHECK(reported.events[3].kind == Kind::GestureEnd);
        CHECK(instance->active());
        CHECK(instance->sampleRate() == 48000);
        CHECK_FALSE(instance->processing());
        CHECK(instance->owner() == nullptr);
        CHECK(instance->takeIdleOutputs().events.empty());
        instance->closeEditor();
    }
    // A VST3's edits wait for its processor whether or not it is active.
    auto instance = requireValue(
        Instance::create(editorFixture(FIXTURE_VST3_PATH, "Test VST3 Stepped Echo"), {}));
    REQUIRE(instance->activate(44100, 1, 64));
    REQUIRE(instance->openEditor(parent, 1));
    REQUIRE(instance->setParam(2, 0.25));  // the fixture's editor moves its Level (3)
    REQUIRE(instance->settleEdits(48000));
    const auto reported = instance->takeIdleOutputs();
    CHECK(std::any_of(reported.events.begin(), reported.events.end(), [](const OutputEvent& e) {
        return e.kind == Kind::ParamValue && e.paramId == 3 && e.value == doctest::Approx(0.25);
    }));
    CHECK(instance->sampleRate() == 44100);
    instance->closeEditor();
}
TEST_CASE("a live display-scale change reaches the plug-in and keeps a logical size") {
    const auto info = editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    setBridgeExecutable(BRIDGE_PATH);
    const bool takesScale = editorTakesScale(nativeWindowKind());
    for (bool isolated : {false, true}) {
        // Cocoa remote windows require a display; covered by the opt-in test.
        if (isolated && nativeWindowKind() == NativeWindow::Kind::Cocoa) continue;
        CAPTURE(isolated);
        auto made = requireValue(Instance::create(info, {}, isolated));
        auto& instance = *made;
        const NativeWindow parent{nativeWindowKind(), 0x123456789abULL};
        const auto scaleSeen = [&] { return *instance.paramValue(11); };
        const auto scaleCalls = [&] { return *instance.paramValue(12); };

        // Nothing is open: no factor to renegotiate.
        auto early = requireError(instance.setEditorScale(2));
        CHECK(early.code == "host.editor");

        // A plug-in that keeps its size: the resizable editor keeps the logical
        // size, 300x200 at 1x becomes 450x300 at 1.5x and 300x200 again at 1x.
        auto opened = requireValue(instance.openEditor(parent, 1));
        CHECK(opened.width == 300);
        CHECK(scaleCalls() == (takesScale ? 1 : 0));
        auto grown = requireValue(instance.setEditorScale(1.5));
        CHECK(grown.resizable);
        CHECK(grown.width == (takesScale ? 450u : 300u));
        CHECK(grown.height == (takesScale ? 300u : 200u));
        CHECK(scaleSeen() == (takesScale ? 1.5 : 0.0));
        CHECK(scaleCalls() == (takesScale ? 2 : 0));
        auto back = requireValue(instance.setEditorScale(1));
        CHECK(back.width == 300);
        CHECK(back.height == 200);
        CHECK(scaleSeen() == (takesScale ? 1.0 : 0.0));

        // Invalid factors are refused without reaching the plug-in.
        for (double bad : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()}) {
            auto refused = requireError(instance.setEditorScale(bad));
            CHECK(refused.code == "host.editor.scale");
            CHECK(refused.path == "/editor/scale");
            CHECK_FALSE(refused.hint.empty());
        }
        CHECK(scaleCalls() == (takesScale ? 3 : 0));
        instance.closeEditor();
        CHECK_FALSE(instance.setEditorScale(2));

        // A plug-in that rescales itself answers with its own size; the host
        // does not scale it a second time.
        const std::array<std::uint8_t, 4> selfScaling{7, 0, 0, 0};
        REQUIRE(instance.loadState(selfScaling));
        REQUIRE(instance.openEditor(parent, 1));
        auto own = requireValue(instance.setEditorScale(2));
        CHECK(own.width == (takesScale ? 600u : 300u));
        CHECK(own.height == (takesScale ? 400u : 200u));
        instance.closeEditor();
    }
}

TEST_CASE("a live display-scale change reaches a VST3 content-scale view") {
    const auto info = editorFixture(FIXTURE_VST3_PATH, "Test VST3 Separate Gain");
    auto made = requireValue(Instance::create(info, {}));
    auto& instance = *made;
    REQUIRE(instance.openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    auto size = instance.setEditorScale(2);
    REQUIRE(size);
#if defined(__linux__)
    // The fixture's X11 view cannot resize, so its size is its own.
    CHECK_FALSE(size->resizable);
    CHECK(size->width == 300);
    CHECK(size->height == 200);
#else
    CHECK(size->resizable);
    if (editorTakesScale(nativeWindowKind())) {
        CHECK(size->width == 640);  // 320x240 at 1x, kept at 2x
        CHECK(size->height == 480);
    } else {
        CHECK(size->width == 320);
        CHECK(size->height == 240);
    }
#endif
    CHECK_FALSE(instance.setEditorScale(0));
    instance.closeEditor();
    CHECK_FALSE(instance.setEditorScale(2));
}

TEST_CASE("the rescale rule only sizes pixels for editors that take a scale") {
    CHECK(editorTakesScale(NativeWindow::Kind::X11));
    CHECK(editorTakesScale(NativeWindow::Kind::Win32));
    CHECK_FALSE(editorTakesScale(NativeWindow::Kind::Cocoa));
    CHECK_FALSE(editorTakesScale(NativeWindow::Kind::Floating));
    CHECK_FALSE(editorTakesScale(NativeWindow::Kind::Unavailable));
    std::uint32_t w = 800, h = 600;
    rescaleEditorSize(w, h, 1, 1.5);
    CHECK(w == 1200);
    CHECK(h == 900);
    rescaleEditorSize(w, h, 1.5, 1.25);
    CHECK(w == 1000);
    CHECK(h == 750);
    std::uint32_t tiny = 1, tall = 3;
    rescaleEditorSize(tiny, tall, 4, 1);
    CHECK(tiny == 1);  // never zero
    CHECK(tall == 1);
    rescaleEditorSize(w, h, 0, 2);  // an unusable source scale leaves the size alone
    CHECK(w == 1000);
    CHECK(validEditorScale(1));
    CHECK_FALSE(validEditorScale(0));
    CHECK_FALSE(validEditorScale(-2));
    CHECK_FALSE(validEditorScale(std::numeric_limits<double>::infinity()));
}

TEST_CASE("an editor window's frame crosses the bridge, and an impossible one is refused") {
    const auto open = [](std::optional<EditorFrame> frame) {
        return bridge::encode(
            bridge::msg::EditorOpen{{}, {NativeWindow::Kind::Floating, 0}, 1.75, frame});
    };
    const auto opened = [](const bridge::Bytes& bytes) {
        return bridge::decode<bridge::msg::EditorOpen>(bytes);
    };
    for (const std::optional<EditorFrame> frame :
         {std::optional<EditorFrame>{}, std::optional<EditorFrame>{EditorFrame{-1440, 25, 0, 0}},
          std::optional<EditorFrame>{EditorFrame{120, 80, 800, 500}}}) {
        const auto request = opened(open(frame));
        REQUIRE(request);
        CHECK(request->frame == frame);
        CHECK(request->scale == 1.75);
        // The same frame comes back when the window closes, and with its requests.
        using Closed = bridge::msg::EditorClose::Reply;
        const auto closed = bridge::decode<Closed>(bridge::encode(Closed(frame)));
        REQUIRE(closed);
        CHECK(*closed == frame);
        Instance::EditorRequests requests;
        requests.frame = frame;
        const auto told =
            bridge::decode<Instance::EditorRequests>(bridge::encode(std::move(requests)));
        REQUIRE(told);
        CHECK(told->frame == frame);
    }
    CHECK(opened(open(EditorFrame{0, 0, bridge::kMaxEditorFrame, 10})));
    CHECK_FALSE(opened(open(EditorFrame{0, 0, bridge::kMaxEditorFrame + 1, 10})));
    auto cut = open(EditorFrame{0, 0, 10, 10});
    cut.pop_back();
    CHECK_FALSE(opened(cut));
    auto longer = open({});
    longer.push_back(0);
    CHECK_FALSE(opened(longer));
}

TEST_CASE("the latest editor window frame survives merged requests") {
    Instance::EditorRequests pending;
    CHECK_FALSE(bridge::hasEditorRequests(pending));
    Instance::EditorRequests moved;
    moved.frame = Instance::EditorFrame{10, 20, 300, 200};
    CHECK(bridge::hasEditorRequests(moved));  // a frame alone is worth a wake
    bridge::mergeEditorRequests(pending, moved);
    Instance::EditorRequests resized;
    resized.frame = Instance::EditorFrame{10, 20, 640, 480};
    bridge::mergeEditorRequests(pending, resized);
    Instance::EditorRequests other;  // later requests without a frame keep it
    other.show = true;
    bridge::mergeEditorRequests(pending, other);
    REQUIRE(pending.frame);
    CHECK(pending.frame->width == 640);
    CHECK(pending.frame->height == 480);
    CHECK(pending.show);
}

TEST_CASE("native hosts advertise timers and only serviceable POSIX descriptors") {
    auto made = requireValue(
        Instance::create(editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge"), {}));
    const auto* plugin = made->raw();
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    REQUIRE(host);
    CHECK(host->get_extension(host, CLAP_EXT_TIMER_SUPPORT) != nullptr);
#if defined(_WIN32)
    CHECK(host->get_extension(host, CLAP_EXT_POSIX_FD_SUPPORT) == nullptr);
#else
    CHECK(host->get_extension(host, CLAP_EXT_POSIX_FD_SUPPORT) != nullptr);
#endif
}

TEST_CASE("native VST3 editors negotiate the platform API and repeatedly detach") {
    const auto info = editorFixture(FIXTURE_VST3_PATH, "Test VST3 Separate Gain");
    auto made = Instance::create(info, {});
    REQUIRE(made);
    REQUIRE((*made)->hasEditor());
    for (int cycle = 0; cycle < 3; ++cycle) {
        auto size = (*made)->openEditor({nativeWindowKind(), 0x123456789abULL}, 1.5);
        REQUIRE(size);
#if defined(__linux__)
        CHECK(size->width == 300);
        CHECK(size->height == 200);
#else
        CHECK(size->width == 320);
        CHECK(size->height == 240);
#endif
#if !defined(__linux__)
        auto requests = (*made)->takeEditorRequests();
        CHECK(requests.resize);
        CHECK(requests.width == 320);
        CHECK(requests.height == 240);
        REQUIRE((*made)->resizeEditor(500, 400));
#endif
        (*made)->closeEditor();
        CHECK_FALSE((*made)->editorOpen());
    }
}
TEST_CASE("an open native editor closes when its shared bridge crashes") {
    if (nativeWindowKind() == NativeWindow::Kind::Cocoa)
        return;  // display opt-in owns the NSWindow case
    setBridgeExecutable(BRIDGE_PATH);
    auto bridgeProcess = requireValue(createBridgeProcess());
    auto editor = Instance::create(editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge"),
                                   {}, true, bridgeProcess);
    auto crash = Instance::create(editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.crash"),
                                  {}, true, bridgeProcess);
    REQUIRE(editor);
    REQUIRE(crash);
    REQUIRE((*editor)->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    REQUIRE((*crash)->activate(48000, 1, 64));
    REQUIRE((*crash)->setParam(1, 1));
    REQUIRE((*crash)->startProcessing());
    std::array<float, 64> left{}, right{};
    float* outputs[]{left.data(), right.data()};
    ProcessBlock block;
    block.outputs = outputs;
    block.outputChannels = 2;
    block.frames = 64;
    REQUIRE((*crash)->process(block));
    CHECK((*editor)->failed());
    CHECK((*editor)->takeEditorRequests().closed);
    CHECK_FALSE((*editor)->editorOpen());
    (*editor)->closeEditor();
    (*crash)->stopProcessing();
    (*crash)->deactivate();
}

TEST_CASE("reopening a bridged editor discards the previous window's close snapshot") {
    if (nativeWindowKind() == NativeWindow::Kind::Cocoa)
        return;  // native windows require the display opt-in
    setBridgeExecutable(BRIDGE_PATH);
    auto made = requireValue(
        Instance::create(editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge"), {}, true));
    const std::array<std::uint8_t, 4> state{47, 0, 0, 0};
    REQUIRE(made->loadState(state));
    NativeWindow parent{nativeWindowKind(), 0x123456789abULL};
    REQUIRE(made->openEditor(parent, 1));
    // A control round-trip lets child main retain its close snapshot without
    // consuming it into the parent's editor cache.
    REQUIRE(made->paramValue(8));
    REQUIRE(made->openEditor(parent, 1));
    CHECK_FALSE(made->takeEditorRequests().closed);
    CHECK(made->editorOpen());
    made->closeEditor();
}

TEST_CASE("an editor parent of an unknown kind does not cross the bridge") {
    const auto crosses = [](NativeWindow::Kind kind) {
        return bridge::decode<bridge::msg::EditorOpen>(
                   bridge::encode(bridge::msg::EditorOpen{{}, {kind, 0x12345678}, 1, {}}))
            .has_value();
    };
    CHECK(crosses(nativeWindowKind()));
    CHECK_FALSE(crosses(static_cast<NativeWindow::Kind>(255)));
}

TEST_CASE("stock modules advertise the native editor API without creating a window") {
#if SUPPLE_TEST_STOCK_EDITORS
    auto directory = stockPluginDir();
    if (!directory) {
        MESSAGE("skipped: this partial build has no staged stock modules");
        return;
    }
    ScanOptions options;
    options.forceInProcess = true;
    auto list = requireValue(scan(std::span(&*directory, 1), options));
    if (list.empty()) {
        MESSAGE("skipped: this partial build has no staged stock modules");
        return;
    }
    int count = 0;
    for (const auto& info : list) {
        auto made = requireValue(Instance::create(info, {}));
        if (made->hasEditor()) ++count;
        CHECK_FALSE(made->editorOpen());
    }
    CHECK(count >= 8);
#endif
}

TEST_CASE("Cocoa bridge editor parents carry server window numbers without pointers") {
    const auto pointer = cocoaBridgeParent({NativeWindow::Kind::Cocoa, 0x123456789abULL});
    CHECK(pointer.kind == NativeWindow::Kind::Floating);
    CHECK(pointer.handle == 0);
    for (std::uintptr_t number :
         {std::uintptr_t{0}, std::uintptr_t{1234}, std::uintptr_t{0xffffffffU}}) {
        const auto parent = cocoaBridgeParent({NativeWindow::Kind::Floating, number});
        CHECK(validFloatingEditorParent(parent));
        const auto request = bridge::decode<bridge::msg::EditorOpen>(
            bridge::encode(bridge::msg::EditorOpen{{}, parent, 1, {}}));
        REQUIRE(request);
        CHECK(request->parent.kind == NativeWindow::Kind::Floating);
        CHECK(request->parent.handle == number);
    }
    const NativeWindow invalid{NativeWindow::Kind::Floating, 0x100000000ULL};
    CHECK_FALSE(validFloatingEditorParent(invalid));
    CHECK_FALSE(validFloatingEditorParent({NativeWindow::Kind::Cocoa, 1234}));
    CHECK_FALSE(bridge::decode<bridge::msg::EditorOpen>(
        bridge::encode(bridge::msg::EditorOpen{{}, invalid, 1, {}})));
    if (nativeWindowKind() == NativeWindow::Kind::Cocoa) {
        setBridgeExecutable(BRIDGE_PATH);
        auto instance = requireValue(Instance::create(
            editorFixture(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge"), {}, true));
        auto opened = requireError(instance->openEditor(invalid, 1));
        CHECK(opened.code == "host.editor.parent");
    }
}
