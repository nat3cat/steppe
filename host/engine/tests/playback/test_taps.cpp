// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where a send, a key and a render take a track's sound (docs/specs/engine.md, "The graph"). Before
// the effects is what the first insert hears: each scene is compared with one that has no inserts
// and is tapped before its fader.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/engine/dummy_backend.h>
#include <supple/engine/realtime.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app_rig.h"

namespace {

using namespace app_test;

using Channels = std::vector<std::vector<float>>;

const model::Id kSource{model::Kind::Track, 1};
constexpr double kSeconds = 0.2;
constexpr std::int64_t kFrames = 9600;

struct TapRig : AppRig {
    TapRig() {
        run("track.add", R"({"name":"Source"})");
        run("track.add", R"({"name":"Tapped","type":"buss"})");
        run("track.set", R"({"track":"tr_1","parent_send":false})");
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(2, std::vector<float>(6000));
        for (std::size_t i = 0; i < 6000; ++i) {
            sound.channels[0][i] = float(.2 * std::sin(double(i) * .07));
            sound.channels[1][i] = float(.1 * std::sin(double(i) * .05));
        }
        REQUIRE(audio::writeWav(file(), sound));
    }
    fs::path file() const { return root.path / "input.wav"; }
    void addItem(const char* track = "tr_1") {
        run("item.add",
            json::Value::object(
                {{"track", track}, {"audio_file", file().string()}, {"position", 0.05}}));
    }
    // An insert that is late and turns down, behind one that turns nothing.
    void addInserts() {
        run("fx.add",
            R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":-12,"latency":"short"}}})");
        run("fx.add",
            R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":6}}})");
    }
    Channels offline(std::optional<model::Id> track = {}, model::Tap tap = model::Tap::PostFader) {
        OfflineSettings settings;
        settings.endSeconds = kSeconds;
        settings.threads = 1;
        settings.track = track;
        settings.tap = tap;
        return requireValue(app->renderSession(app->head(), settings)).audio.channels;
    }
    // The first device output from the song's start on; `in`: what the device brings.
    Channels played(bool anticipative, float in = 0) {
        const int blocks = int(kFrames / 128) + 8;
        DummyBackend::Options device{.mode = DummyBackend::Mode::Manual,
                                     .captureFrames = std::int64_t(blocks) * 128};
        device.input = [in](float* const* to, std::uint32_t channels, std::uint32_t frames,
                            std::int64_t) {
            for (std::uint32_t c = 0; c < channels; ++c) std::fill_n(to[c], frames, in);
        };
        DummyBackend backend(device);
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                                 {.anticipative = anticipative, .workers = 1}));
        const auto late = app->engine()->outputLatency();
        REQUIRE(late <= 8 * 128);
        app->engine()->play();
        for (int i = 0; i < blocks; ++i) {
            if (anticipative) REQUIRE(app->engine()->awaitRendered((i + 1) * 128));
            backend.run(1);
        }
        app->stopEngine();
        Channels out;
        for (std::size_t c = 0; c < 2; ++c) {
            const auto& all = backend.capture().channels[c];
            out.emplace_back(all.begin() + late, all.begin() + late + kFrames);
        }
        return out;
    }
};

double peak(const Channels& x) {
    double most = 0;
    for (const auto& channel : x)
        for (float v : channel) most = std::max(most, double(std::fabs(v)));
    return most;
}

// `scene` with inserts behind the tap, and what they hear: offline, in the callback and ahead of
// it.
template <class Scene>
void checkTap(Scene&& scene, const char* send, float in = 0) {
    TapRig with, without;
    scene(with);
    scene(without);
    with.addInserts();
    with.run("route.add", std::string(send) + R"(,"tap":"pre_fx"})");
    without.run("route.add", std::string(send) + R"(,"tap":"pre_fader"})");
    if (in == 0) {
        const auto want = without.offline();
        CHECK(peak(want) > .05);
        CHECK(with.offline() == want);
        for (bool anticipative : {false, true}) {
            CAPTURE(anticipative);
            CHECK(with.played(anticipative) == want);
        }
        return;
    }
    // A device plays only in real time.
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        const auto want = without.played(anticipative, in);
        CHECK(peak(want) > .05);
        CHECK(with.played(anticipative, in) == want);
    }
}

const char* const kToBuss = R"({"from":"tr_1","to":"tr_2")";

}  // namespace

TEST_CASE("pre-FX tap: a send carries the items, through their takes' effects" *
          doctest::description("rt")) {
    SUBCASE("plain") {
        checkTap([](TapRig& r) { r.addItem(); }, kToBuss);
    }
    SUBCASE("a take with an effect and an envelope") {
        checkTap(
            [](TapRig& r) {
                r.addItem();
                r.run(
                    "fx.add",
                    R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":-3,"latency":"short"}}})");
                r.run(
                    "env.add",
                    R"({"take":"tk_1","param":"volume","points":[{"beat":0,"value":0},{"beat":0.2,"value":-9}]})");
            },
            kToBuss);
    }
}

TEST_CASE("pre-FX tap: a send carries monitored input and the items over it" *
          doctest::description("rt")) {
    checkTap(
        [](TapRig& r) {
            r.addItem();
            r.run("track.set",
                  R"({"track":"tr_1","armed":true,"record_input":[1,2],"monitor":"on"})");
        },
        kToBuss, .125f);
}

TEST_CASE("pre-FX tap: a send carries the rack that a track hears, and its items" *
          doctest::description("rt")) {
    checkTap(
        [](TapRig& r) {
            r.addItem();
            r.run("rack.add", R"({"track":"tr_1"})");
            r.run("module.add", R"({"rack":"rk_1","type":"transport"})");
            r.run("cable.add", R"({"from":"mo_2.beat_phase","to":"mo_1.l"})");
        },
        kToBuss);
}

TEST_CASE("pre-FX tap: a folder's send carries its children" * doctest::description("rt")) {
    checkTap(
        [](TapRig& r) {
            r.run("track.set", R"({"track":"tr_1","type":"buss"})");
            r.run("track.add", R"({"name":"Child","parent":"tr_1"})");
            r.addItem("tr_3");
        },
        kToBuss);
}

TEST_CASE("pre-FX tap: a key hears the items" * doctest::description("rt")) {
    checkTap(
        [](TapRig& r) {
            r.addItem();
            r.run("track.add", R"({"name":"Keyed"})");
            r.run("fx.add", R"({"track":"tr_3","plugin":"com.suppleaudio.test.keymix"})");
            r.addItem("tr_3");
        },
        R"({"from":"tr_1","fx":"fx_1")");
}

TEST_CASE("pre-FX tap: a render takes what the first insert hears") {
    TapRig with, without;
    for (TapRig* r : {&with, &without}) r->addItem();
    with.addInserts();
    const auto want = without.offline(kSource, model::Tap::PreFader);
    CHECK(peak(want) > .05);
    CHECK(with.offline(kSource, model::Tap::PreFx) == want);
}

TEST_CASE("pre-FX tap: an instrument hears no sound") {
    TapRig r;
    r.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
    r.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:q E4:q r:h"})");
    r.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fx"})");
    CHECK(peak(r.offline()) == 0);
}

TEST_CASE("pre-FX tap: a send takes the channels past the pair before the effects too") {
    TapRig with, without;
    for (TapRig* r : {&with, &without}) {
        r->addItem();
        r->run("track.add", R"({"name":"Wide","type":"buss"})");
        r->run("track.set", R"({"track":"tr_3","channels":4,"parent_send":false})");
        r->run("route.add", R"({"from":"tr_1","to":"tr_3","channels":{"from":[1,2],"to":[3,4]}})");
    }
    with.run(
        "fx.add",
        R"({"track":"tr_3","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":-12,"latency":"short"}}})");
    with.run("fx.set", R"({"fx":"fx_1","pins":{"in":[3,4],"out":[3,4]}})");
    const std::string send =
        R"({"from":"tr_3","to":"tr_2","channels":{"from":[3,4],"to":[1,2]},"tap":)";
    with.run("route.add", send + R"("pre_fx"})");
    without.run("route.add", send + R"("post_fader"})");
    const auto want = without.offline();
    CHECK(peak(want) > .05);
    CHECK(with.offline() == want);
}

TEST_CASE("pre-FX tap: a frozen track's print also holds what a send takes there" *
          doctest::description("rt")) {
    TapRig r;
    r.addItem();
    r.addInserts();
    r.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fx"})");
    const auto want = r.offline();
    CHECK(peak(want) > .05);
    const auto chain = r.offline(kSource, model::Tap::PreFader);
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK(r.offline() == want);
    CHECK(r.offline(kSource, model::Tap::PreFader) == chain);
    CHECK(r.offline(kSource, model::Tap::PreFx) == want);
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        CHECK(r.played(anticipative) == want);
    }
    // Opened again, it is the same print.
    r.run("project.save", R"({"path":"song.json"})");
    r.run("project.open", R"({"path":"song.json"})");
    CHECK(r.offline() == want);
    r.run("track.unfreeze", R"({"track":"tr_1"})");
    CHECK(r.offline() == want);
}

TEST_CASE("pre-FX tap: a print holds what a send takes there though nothing plays it yet") {
    // The key goes where the plan has no input for it while the track is frozen.
    for (const std::string away : {"offline", "frozen"}) {
        CAPTURE(away);
        TapRig r;
        r.addItem();
        r.run("track.set", R"({"track":"tr_1","channels":4})");
        r.addInserts();
        r.run("track.add", R"({"name":"Keyed"})");
        r.run("fx.add", R"({"track":"tr_3","plugin":"com.suppleaudio.test.keymix"})");
        r.run("route.add", R"({"from":"tr_1","fx":"fx_3","tap":"pre_fx"})");
        const auto want = r.offline();
        CHECK(peak(want) > .05);
        if (away == "offline") r.run("fx.set", R"({"fx":"fx_3","offline":true})");
        if (away == "frozen") r.run("track.freeze", R"({"track":"tr_3"})");
        r.run("track.freeze", R"({"track":"tr_1"})");
        if (away == "offline") r.run("fx.set", R"({"fx":"fx_3","offline":false})");
        if (away == "frozen") r.run("track.unfreeze", R"({"track":"tr_3"})");
        CHECK(r.offline() == want);
    }
}

TEST_CASE("pre-FX tap: a track with as many channels as there are freezes with its send") {
    TapRig r;
    r.addItem();
    r.run("track.set", R"({"track":"tr_1","channels":128})");
    r.addInserts();
    // The last effect plays on the last channels, which a send takes to the right of the bus.
    r.run("fx.set", R"({"fx":"fx_2","pins":{"in":[1,2],"out":[127,128]}})");
    r.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fx",
                           "channels":{"from":[1],"to":[1]}})");
    r.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fader",
                           "channels":{"from":[128],"to":[2]}})");
    const auto want = r.offline();
    CHECK(peak({want[0]}) > .05);
    CHECK(peak({want[1]}) > .01);
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK(r.offline() == want);
    r.run("project.save", R"({"path":"song.json"})");
    r.run("project.open", R"({"path":"song.json"})");
    CHECK(r.offline() == want);
}

TEST_CASE("pre-FX tap: a send that a frozen track gets later says that the print lacks it") {
    TapRig r;
    SUBCASE("audio") { r.addItem(); }
    SUBCASE("notes that the take's own instrument plays") {
        r.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:q E4:q r:h"})");
        r.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.sine"})");
    }
    r.addInserts();
    const auto want = r.offline(kSource, model::Tap::PreFx);
    CHECK(peak(want) > .05);
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK(r.offline(kSource, model::Tap::PreFx) == want);  // made from the items
    const auto warned = [&](std::string_view command, std::string_view args) {
        const auto done = r.run(std::string(command), args);
        const auto* warnings = done.find("warnings");
        return warnings && std::any_of(warnings->asArray().begin(), warnings->asArray().end(),
                                       [](const json::Value& w) {
                                           return w.find("code")->asString() == "freeze.pre_fx";
                                       });
    };
    CHECK_FALSE(warned("route.add", R"({"from":"tr_1","to":"tr_2","tap":"post_fader"})"));
    CHECK(warned("route.set", R"({"route":"sd_1","tap":"pre_fx"})"));
    OfflineSettings settings;
    settings.endSeconds = kSeconds;
    const auto lacking = requireValue(r.app->renderSession(r.app->head(), settings));
    CHECK(std::any_of(lacking.warnings.begin(), lacking.warnings.end(), [](const auto& w) {
        return w.find("frozen without a send") != std::string::npos;
    }));
    r.run("track.unfreeze", R"({"track":"tr_1"})");
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK(r.offline() == want);
}

TEST_CASE("recording: a rack's Out is recorded without the items that play over it" *
          doctest::description("rt")) {
    for (bool inputFx : {false, true}) {
        CAPTURE(inputFx);
        std::vector<Channels> takes;
        for (bool over : {false, true}) {
            TapRig r;
            r.run("rack.add", R"({"track":"tr_1"})");
            r.run("module.add", R"({"rack":"rk_1","type":"transport"})");
            r.run("cable.add", R"({"from":"mo_2.beat_phase","to":"mo_1.l"})");
            if (over) r.addItem();
            r.run("track.set", R"({"track":"tr_1","armed":true,"monitor":"off"})");
            if (inputFx)
                r.run("fx.add",
                      R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","chain":"input"})");
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            REQUIRE(r.app->startEngine(backend,
                                       {.sampleRate = 48000, .blockSize = 128, .inputs = 0},
                                       {.anticipative = false}));
            r.run("transport.record");
            backend.run(75);
            auto stopped = r.run("transport.stop");
            r.app->stopEngine();
            auto& recorded = stopped["recorded"].asArray().front();
            takes.push_back(requireValue(audio::readAudio(recorded["file"].asString())).channels);
        }
        CHECK(peak(takes[0]) > .05);
        CHECK(takes[0] == takes[1]);
    }
}
