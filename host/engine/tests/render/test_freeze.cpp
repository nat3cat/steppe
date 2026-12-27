// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <latch>
#include <mutex>
#include <thread>
#include "../../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace {
const model::Id track{model::Kind::Track, 1};
const cmd::Origin origin{cmd::Origin::Type::Test, "freeze", ""};
struct Fixture {
    std::filesystem::path dir = supple::test::uniqueTempDir("freeze-tests-");
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Fixture(AppOptions options = {}) {
        std::filesystem::create_directories(dir);
        options.workdir = dir;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Frozen source"})");
        audio::AudioData source;
        source.sampleRate = 48000;
        source.channels.assign(2, std::vector<float>(2048));
        for (std::size_t i = 0; i < source.frames(); ++i)
            source.channels[0][i] = source.channels[1][i] = float(.1 * std::sin(double(i) * .07));
        REQUIRE(audio::writeWav(dir / "input.wav", source));
        auto args =
            json::Value::object({{"track", "tr_1"}, {"audio_file", (dir / "input.wav").string()}});
        auto item = bus->execute({"item.add", args, origin});
        REQUIRE(item);
    }
    ~Fixture() {
        bus.reset();
        app.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    json::Value run(std::string name, std::string_view text = "{}") {
        auto args = requireValue(json::parse(text));
        return requireValue(bus->execute({name, args, origin}));
    }
    Result<json::Value> call(std::string name, std::string_view text) {
        return bus->execute({name, *json::parse(text), origin});
    }
};
}  // namespace
TEST_CASE("freeze: exact pre-fader capture, live mixer, history and save reopen" *
          doctest::description("rt")) {
    Fixture f;
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    f.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":-9}})");
    auto before = f.app->head();
    OfflineSettings settings;
    settings.freezeTrack = track;
    settings.tap = model::Tap::PreFader;
    settings.endSeconds = 2048. / 48000.;
    settings.tailSeconds = 1.;
    settings.threads = 1;
    auto reference = requireValue(f.app->renderSession(before, settings));
    const auto version = before.version;
    auto done = f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    CHECK(f.app->head().version == version + 1);
    auto cached = requireValue(audio::readAudio(done["path"].asString()));
    CHECK(cached.channels == reference.audio.channels);
    auto frozen = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(frozen.audio.channels == reference.audio.channels);
    const auto cache = done["path"].asString();
    auto edit = requireError(f.call("item.set", R"({"item":"it_1","gain_db":-6})"));
    CHECK(edit.code == "track.frozen");
    CHECK(edit.hint.find("track.unfreeze") != std::string::npos);
    CHECK_FALSE(f.call("fx.param.set", R"({"fx":"fx_1","values":{"gain_db":-6}})"));
    CHECK_FALSE(f.call("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})"));
    f.run("track.set", R"({"track":"tr_1","volume_db":-6,"pan":20})");
    f.run(
        "track.set",
        R"({"track":"tr_1","pan_mode":"width","width":35,"pan_left":-20,"pan_right":60,"pan_law":{"db":-3,"boost":true}})");
    f.run(
        "track.set",
        R"({"track":"tr_1","pan_mode":"pan","width":100,"pan_left":-100,"pan_right":100,"pan_law":null})");
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
    f.run("history.undo");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    CHECK(std::filesystem::exists(cache));
    f.run("history.redo");
    CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
    f.run("history.undo");
    REQUIRE(f.app->save(f.dir / "song.project"));
    REQUIRE(f.app->open(f.dir / "song.project"));
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    model::EditTxn invalid(f.app->head(), 0);
    REQUIRE(invalid.modify<model::Track>(track, [](auto& t) { t.record.armed = true; }));
    const auto loaded = requireError(invalid.commit());
    CHECK(loaded.code == "freeze.unsupported");
    CHECK(loaded.path == "/track");
    auto reopened = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(reopened.audio.channels == reference.audio.channels);
}

TEST_CASE("freeze: both executors reproduce the frozen offline graph" *
          doctest::description("rt")) {
    Fixture f;
    f.run("track.freeze", R"({"track":"tr_1"})");
    OfflineSettings settings;
    settings.endSeconds = 4096. / 48000.;
    settings.threads = 1;
    auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
    for (bool anticipative : {false, true}) {
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 4096});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = anticipative, .workers = 1}));
        f.app->engine()->play();
        for (int i = 0; i < 32; ++i) {
            if (anticipative) REQUIRE(f.app->engine()->awaitRendered((i + 1) * 128));
            backend.run(1);
        }
        f.app->stopEngine();
        CHECK(backend.capture().channels == reference.audio.channels);
    }
}

TEST_CASE("freeze: a channel that comes back while playing goes on where the song is" *
          doctest::description("rt")) {
    // Its instrument sounds the notes and controllers it holds: back inside a long note, it is
    // given them. The channel that the notes were sent to all along hears nothing new.
    for (const bool anticipative : {false, true}) {
        Fixture f;
        f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.midi-state"})");
        f.run("item.add", R"({"track":"tr_1","notation":"1: C4:w | 2: E4:w"})");
        auto edit = requireValue(f.app->beginTransaction(origin, "Controllers"));
        for (const auto& source : f.app->head().midi)
            f.app->txn().modify<model::MidiSource>(source.id, [](model::MidiSource& m) {
                // Back at rest before the end: the print needs a tail that ends.
                m.sequence.controls = {{240, midi::ControlKind::CC, 0, 1, 90},
                                       {480, midi::ControlKind::PitchBend, 0, 0, 1024},
                                       {7000, midi::ControlKind::CC, 0, 1, 0},
                                       {7000, midi::ControlKind::PitchBend, 0, 0, 0}};
            });
        REQUIRE(f.app->commitTransaction(edit));
        f.run("track.add", R"({"name":"Receiver"})");
        f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.sine"})");
        f.run("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
        constexpr std::int64_t kFrames = 96000;
        OfflineSettings settings;
        settings.endSeconds = double(kFrames) / 48000;
        settings.threads = 1;
        const auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
        f.run("track.freeze", R"({"track":"tr_1"})");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = kFrames});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = anticipative, .workers = 1}));
        Engine& engine = *f.app->engine();
        engine.play();
        for (std::int64_t i = 0; i < kFrames / 128; ++i) {
            if (i == 200) {
                f.run("track.unfreeze", R"({"track":"tr_1"})");
                REQUIRE(engine.awaitPlan());
            }
            if (anticipative) REQUIRE(engine.awaitRendered(128));
            backend.run(1);
        }
        CHECK(f.app->instanceOf(model::Id{model::Kind::Fx, 1}) != nullptr);
        f.app->stopEngine();
        INFO("anticipative " << anticipative);
        for (std::size_t side = 0; side < 2; ++side) {
            const auto& got = backend.capture().channels[side];
            const auto& want = reference.audio.channels[side];
            const auto differs = std::mismatch(got.begin(), got.end(), want.begin()).first;
            INFO("side " << side << ", first difference at " << (differs - got.begin()));
            CHECK(differs == got.end());
        }
    }
}

TEST_CASE("freeze: job permits unrelated edits and rejects changed sound") {
    for (bool stale : {false, true}) {
        std::mutex mutex;
        std::condition_variable cv;
        bool released = false, entered = false, finished = false;
        AppOptions options;
        options.jobStartedHook = [&] {
            std::unique_lock lock(mutex);
            entered = true;
            cv.notify_all();
            cv.wait(lock, [&] { return released; });
        };
        options.jobFinishedHook = [&] {
            std::lock_guard lock(mutex);
            finished = true;
            cv.notify_all();
        };
        Fixture f(options);
        f.run("track.add");
        auto job = f.run("track.freeze", R"({"track":"tr_1","job":true})");
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return entered; });
        }
        f.run("track.set", R"({"track":"tr_2","volume_db":-6})");
        if (stale) f.run("item.set", R"({"item":"it_1","gain_db":-6})");
        {
            std::lock_guard lock(mutex);
            released = true;
            cv.notify_all();
        }
        // After the edit its place in the schedule is checked on a worker too.
        json::Value state;
        do {
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return finished; });
                finished = false;
            }
            f.bus->flushJobEvents();
            state = requireValue(f.bus->jobs().status(job.find("job")->asString()));
        } while (state["status"].asString() == "running");
        CHECK(state["status"].asString() == (stale ? "failed" : "done"));
        if (stale) CHECK(state["error"]["code"].asString() == "freeze.stale_target");
        CHECK(f.app->head().tracks.find(track)->freeze.has_value() == !stale);
    }
}

TEST_CASE("freeze: virtual latency preserves Console mix and auxiliary output" *
          doctest::description("rt")) {
    Fixture f;
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    auto tx = requireValue(f.app->beginTransaction(origin, "Delay fixture"));
    const model::Id fx{model::Kind::Fx, 1};
    const std::string hash = "sha256:" + std::string(64, '4');
    f.app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{{49, 37, 0, 0}}));
    f.app->txn().modify<model::FxInstance>(fx, [&](auto& value) {
        value.patch.reset();
        value.state = hash;
    });
    REQUIRE(f.app->commitTransaction(tx));
    f.run("track.set", R"({"track":"tr_1","channels":4})");
    f.run("fx.set", R"({"fx":"fx_1","pins":{"in":[1,2],"out":[3,4]}})");
    f.run("route.add", R"({"from":"tr_1","to":"tr_0","channels":{"from":[3,4],"to":[1,2]}})");
    OfflineSettings settings;
    settings.endSeconds = 4096. / 48000.;
    settings.threads = 1;
    auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
    DummyBackend captureBackend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(f.app->startEngine(captureBackend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 1}));
    f.run("track.freeze", R"({"track":"tr_1"})");
    f.app->stopEngine();
    // Capturing the live opaque state creates and retains its actual content hash.
    CHECK(f.app->head().fx.find(fx)->state != hash);
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    CHECK(f.app->head().tracks.find(track)->freeze->latencyFrames == 37);
    auto rendered = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(rendered.audio.channels == reference.audio.channels);
    CHECK(rendered.outputLatency == reference.outputLatency);
    for (bool anticipative : {false, true}) {
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 4224});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = anticipative, .workers = 1}));
        f.app->engine()->play();
        for (int i = 0; i < 33; ++i) {
            if (anticipative) REQUIRE(f.app->engine()->awaitRendered((i + 1) * 128));
            backend.run(1);
        }
        f.app->stopEngine();
        for (std::size_t c = 0; c < 2; ++c)
            CHECK(std::equal(reference.audio.channels[c].begin(), reference.audio.channels[c].end(),
                             backend.capture().channels[c].begin() + reference.outputLatency));
    }
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    auto restored = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(restored.audio.channels == reference.audio.channels);
}

TEST_CASE("freeze: branch replay reuses cache and remaps new media IDs") {
    Fixture f;
    f.run("branch.create", R"({"name":"agent/freeze","switch":false})");
    f.run("item.add", R"({"track":"tr_1","notation":"1: C4:w"})");
    f.run("branch.switch", R"({"name":"agent/freeze"})");
    // Freeze the original sound, then change only an unrelated mixer control on main.
    f.run("track.freeze", R"({"track":"tr_1"})");
    const auto source = f.app->head().tracks.find(track)->freeze->source;
    f.run("branch.switch", R"({"name":"main"})");
    auto merged = f.call("branch.merge", R"({"from":"agent/freeze"})");
    // The changed source arrangement must produce a replay conflict.
    CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
    REQUIRE_FALSE(merged);
    CHECK(merged.error().code == "branch.conflict");
    f.run("history.undo");
    f.run("track.set", R"({"track":"tr_1","volume_db":-9})");
    f.run("track.add");
    audio::AudioData other;
    other.sampleRate = 48000;
    other.channels.assign(2, std::vector<float>(128, .05f));
    REQUIRE(audio::writeWav(f.dir / "other.wav", other));
    auto args =
        json::Value::object({{"track", "tr_2"}, {"audio_file", (f.dir / "other.wav").string()}});
    REQUIRE(f.bus->execute({"item.add", args, origin}));
    f.run("branch.merge", R"({"from":"agent/freeze"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    CHECK(f.app->head().tracks.find(track)->volumeDb == -9);
    CHECK(f.app->head().tracks.find(track)->freeze->source != source);
    f.run("track.duplicate", R"({"tracks":["tr_1"]})");
    const model::Id duplicate{model::Kind::Track, 3};
    REQUIRE(f.app->head().tracks.find(duplicate)->freeze);
    f.run("track.unfreeze", R"({"track":"tr_3"})");
    CHECK(f.app->head().tracks.find(track)->freeze.has_value());
}

TEST_CASE("freeze: bridged plugins retire only after plan adoption and restore" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const char* isolation : {"in_process", "shared_bridge", "dedicated"}) {
        Fixture f;
        f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        f.run("fx.set", std::string("{\"fx\":\"fx_1\",\"isolation\":\"") + isolation + "\"}");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 2048});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = true}));
        const model::Id fx{model::Kind::Fx, 1};
        REQUIRE(f.app->instanceOf(fx));
        OfflineSettings settings;
        settings.freezeTrack = track;
        settings.tap = model::Tap::PreFader;
        settings.endSeconds = 2048. / 48000.;
        settings.tailSeconds = 1.;
        settings.threads = 1;
        auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
        auto frozen = f.run("track.freeze", R"({"track":"tr_1"})");
        auto audio = requireValue(audio::readAudio(frozen["path"].asString()));
        CHECK(audio.channels == reference.audio.channels);
        // The plan that has the print follows once a worker has prepared it.
        while (f.app->preparingAudio()) {
            f.app->tick();
            std::this_thread::yield();
        }
        // Service/adoption, not elapsed time, determines when the instance can go.
        f.app->engine()->play();
        for (int i = 0; i < 16; ++i) {
            REQUIRE(f.app->engine()->awaitRendered((i + 1) * 128));
            backend.run(1);
            f.app->tick();
        }
        CHECK(f.app->instanceOf(fx) == nullptr);
        bool moved = false;
        CHECK_FALSE(f.app->moveControl(fx, "gain", [&](double, double) {
            moved = true;
            return std::optional<double>(.5);
        }));
        CHECK_FALSE(moved);
        auto description = f.run("fx.describe", R"({"fx":"fx_1","full":true})");
        CHECK(description["description"].asString().find("Frozen") != std::string::npos);
        CHECK(f.app->instanceOf(fx) == nullptr);
        f.run("track.unfreeze", R"({"track":"tr_1"})");
        CHECK(f.app->instanceOf(fx) != nullptr);
        f.app->stopEngine();
    }
}

TEST_CASE("freeze: MIDI instruments, take FX and pooled automation stay protected" *
          doctest::description("rt")) {
    Fixture f;
    f.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})");
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    f.run("item.add", R"({"track":"tr_1","notation":"1: A4:w"})");
    f.run("env.add", R"({"fx":"fx_3","param":"gain","points":[{"beat":0,"value":-3}]})");
    f.run("autoitem.add",
          R"({"env":"en_1","position":0,"length":4,"points":[{"beat":0,"value":-6}]})");
    f.run("autoitem.duplicate", R"({"item":"ai_1","position":4})");
    f.run("track.add");
    f.run("env.add", R"({"track":"tr_2","param":"volume"})");
    auto move = requireValue(f.app->beginTransaction(origin, "Cross-track pool fixture"));
    f.app->txn().modify<model::AutomationItem>(model::Id{model::Kind::AutoItem, 2}, [](auto& item) {
        item.envelope = model::Id{model::Kind::Envelope, 2};
    });
    REQUIRE(f.app->commitTransaction(move));
    OfflineSettings settings;
    settings.freezeTrack = track;
    settings.tap = model::Tap::PreFader;
    settings.endSeconds = 2.;
    settings.tailSeconds = 1.;
    settings.threads = 1;
    auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
    auto frozen = f.run("track.freeze", R"({"track":"tr_1"})");
    auto audio = requireValue(audio::readAudio(frozen["path"].asString()));
    CHECK(audio.channels == reference.audio.channels);
    auto denied = f.call("autoitem.set", R"({"item":"ai_2","points":[{"beat":0,"value":0}]})");
    REQUIRE_FALSE(denied);
    CHECK(denied.error().code == "track.frozen");
    denied = f.call("take.set", R"({"take":"tk_1","gain_db":-3})");
    REQUIRE_FALSE(denied);
    CHECK(denied.error().code == "track.frozen");
    f.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-3}]})");
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    auto restored = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(restored.audio.channels == reference.audio.channels);
}

namespace {
// Freezes the source with the edge fixture on it in the mode and with the tail of `state`.
Result<json::Value> freezeThrough(Fixture& f, std::array<std::uint8_t, 4> state) {
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    auto tx = requireValue(f.app->beginTransaction(origin, "Tail fixture"));
    const std::string hash = "sha256:" + std::string(64, '5');
    f.app->txn().putBlob(
        hash, std::make_shared<const model::Blob>(model::Blob{{state.begin(), state.end()}}));
    f.app->txn().modify<model::FxInstance>(model::Id{model::Kind::Fx, 1}, [&](auto& value) {
        value.patch.reset();
        value.state = hash;
    });
    REQUIRE(f.app->commitTransaction(tx));
    return f.call("track.freeze", R"({"track":"tr_1"})");
}
}  // namespace

TEST_CASE("freeze: a print lasts a second longer than it is heard, whatever tail is reported") {
    // None, two seconds, one that doubles to that as it plays, and one without an end, which a
    // plug-in that knows no better reports too.
    for (const auto& state : {std::array<std::uint8_t, 4>{0, 0, 0, 0},
                              {0, 0, 119, 1},
                              {20, 128, 187, 0},
                              {0, 255, 255, 255}}) {
        CAPTURE(int(state[0]));
        CAPTURE(int(state[3]));
        Fixture f;
        auto done = requireValue(freezeThrough(f, state));
        const auto freeze = *f.app->head().tracks.find(track)->freeze;
        CHECK(freeze.contentFrames == 2048);
        CHECK(freeze.tailFrames == 48000);
        CHECK(requireValue(audio::readAudio(done["path"].asString())).frames() == 50048);
    }
}

TEST_CASE("freeze: a print waits for an echo as long as the tail says" *
          doctest::description("rt")) {
    Fixture f;
    // Mode 22 plays what it heard once more after its tail, here two seconds.
    constexpr std::size_t kEcho = 96000;
    auto done = requireValue(freezeThrough(f, {22, 0, 119, 1}));
    const auto print = requireValue(audio::readAudio(done["path"].asString()));
    const auto source = requireValue(audio::readAudio(f.dir / "input.wav"));
    REQUIRE(print.frames() >= kEcho + source.frames());
    CHECK(print.frames() <= kEcho + source.frames() + 48000);
    float echo = 0, between = 0;
    for (std::size_t i = 0; i < source.frames(); ++i)
        echo = std::max(echo, std::abs(print.channels[0][kEcho + i]));
    for (std::size_t i = source.frames(); i < kEcho; ++i)
        between = std::max(between, std::abs(print.channels[0][i]));
    CHECK(echo > .01f);
    CHECK(between == 0.f);
}

TEST_CASE("freeze: what never falls silent is refused") {
    Fixture f;
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.midi-state"})");
    f.run("item.add", R"({"track":"tr_1","notation":"1: C4:w"})");
    auto edit = requireValue(f.app->beginTransaction(origin, "Stuck controller"));
    for (const auto& source : f.app->head().midi)
        f.app->txn().modify<model::MidiSource>(source.id, [](model::MidiSource& m) {
            m.sequence.controls = {{240, midi::ControlKind::CC, 0, 1, 90}};
        });
    REQUIRE(f.app->commitTransaction(edit));
    const auto refused = requireError(f.call("track.freeze", R"({"track":"tr_1"})"));
    CHECK(refused.code == "freeze.tail_limit");
    CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
}

TEST_CASE("freeze: cancellation and a branch switch cannot publish a finished job") {
    for (bool cancel : {false, true}) {
        std::mutex mutex;
        std::condition_variable cv;
        bool released = false, finished = false;
        AppOptions options;
        // The worker waits until track.freeze has returned: the bus runs posted
        // work right after the command, so a render that finished first would
        // be adopted before the cancel or switch below.
        options.jobStartedHook = [&] {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return released; });
        };
        options.jobFinishedHook = [&] {
            std::lock_guard lock(mutex);
            finished = true;
            cv.notify_all();
        };
        Fixture f(options);
        f.run("branch.create", R"({"name":"other","switch":false})");
        auto job = f.run("track.freeze", R"({"track":"tr_1","job":true})");
        {
            std::unique_lock lock(mutex);
            released = true;
            cv.notify_all();
            cv.wait(lock, [&] { return finished; });
        }
        // Completion is queued but not yet adopted on the model thread.
        if (cancel)
            REQUIRE(f.bus->jobs().cancel(job["job"].asString()));
        else {
            REQUIRE(f.app->history().switchBranch("other"));
        }
        f.bus->flushJobEvents();
        CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
        auto state = requireValue(f.bus->jobs().status(job.find("job")->asString()));
        CHECK(state["status"].asString() == (cancel ? "cancelled" : "failed"));
        for (const auto& entry : std::filesystem::directory_iterator(f.app->mediaDir()))
            CHECK(entry.path().filename().string().find("frozen") == std::string::npos);
    }
}

TEST_CASE("freeze: armed channels and live sources refuse; outgoing sends remain live") {
    Fixture f;
    f.run("track.add");
    f.run("track.set", R"({"track":"tr_2","type":"buss"})");
    f.run("track.set", R"({"track":"tr_1","armed":true})");
    auto refused = f.call("track.freeze", R"({"track":"tr_1"})");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "freeze.unsupported");
    f.run("track.set", R"({"track":"tr_1","armed":false})");
    // A key that a device plays, here through a buss.
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.keymix"})");
    f.run("track.add", R"({"name":"Mic"})");
    f.run("track.set", R"({"track":"tr_3","armed":true,"record_input":[1],"monitor":"auto"})");
    f.run("route.add", R"({"from":"tr_3","to":"tr_2"})");
    f.run("route.add", R"({"from":"tr_2","fx":"fx_1"})");
    refused = f.call("track.freeze", R"({"track":"tr_1"})");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "freeze.unsupported");
    CHECK(refused.error().message.find("Mic (tr_3)") != std::string::npos);
    f.run("track.set", R"({"track":"tr_3","monitor":"off"})");
    f.run("track.freeze", R"({"track":"tr_1"})");
    // Afterwards it may be recorded again: the print goes on without it.
    f.run("track.set", R"({"track":"tr_3","monitor":"auto"})");
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    f.run("track.remove", R"({"track":"tr_3"})");
    f.run("fx.remove", R"({"fx":"fx_1"})");
    f.run("track.freeze", R"({"track":"tr_1"})");
    f.run("route.add", R"({"from":"tr_1","to":"tr_2"})");
    refused = f.call("track.set", R"({"track":"tr_1","armed":true})");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "track.frozen");
    refused = f.call("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "track.frozen");
    CHECK(refused.error().message.find("tr_1") != std::string::npos);
    CHECK(refused.error().hint.find("Frozen source (tr_1)") != std::string::npos);
}

namespace {
// What the test plug-in's state makes its latency.
void setLatency(Fixture& f, model::Id fx, std::uint8_t frames) {
    const std::string hash = "sha256:" + std::string(63, '4') + char('0' + fx.n % 10);
    const auto tx = requireValue(f.app->beginTransaction(origin, "Delay fixture"));
    f.app->txn().putBlob(hash,
                         std::make_shared<const model::Blob>(model::Blob{{49, frames, 0, 0}}));
    f.app->txn().modify<model::FxInstance>(fx, [&](auto& value) {
        value.patch.reset();
        value.state = hash;
    });
    REQUIRE(f.app->commitTransaction(tx));
}
OfflineSettings mix(double seconds) {
    OfflineSettings settings;
    settings.endSeconds = seconds;
    settings.threads = 1;
    return settings;
}
// The song in both executors, as many frames as `reference` has.
void checkPlays(Fixture& f, const OfflineResult& reference) {
    for (bool anticipative : {false, true}) {
        const int blocks = int(reference.audio.frames() / 128) + 4;
        DummyBackend backend(
            {.mode = DummyBackend::Mode::Manual, .captureFrames = std::int64_t(blocks) * 128});
        REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = anticipative, .workers = 1}));
        const auto late = f.app->engine()->outputLatency();
        REQUIRE(late <= 4 * 128);
        f.app->engine()->play();
        for (int i = 0; i < blocks; ++i) {
            if (anticipative) REQUIRE(f.app->engine()->awaitRendered((i + 1) * 128));
            backend.run(1);
        }
        f.app->stopEngine();
        CAPTURE(anticipative);
        for (std::size_t c = 0; c < 2; ++c)
            CHECK(std::equal(reference.audio.channels[c].begin(), reference.audio.channels[c].end(),
                             backend.capture().channels[c].begin() + late));
    }
}
}  // namespace

TEST_CASE("freeze: a keyed effect is printed with its key" * doctest::description("rt")) {
    // Both chains are late, the keyed stage behind a late one: the key meets the sound as it did.
    Fixture f;
    f.run("track.add", R"({"name":"Kick"})");
    const auto kick = json::Value::object(
        {{"track", "tr_2"}, {"audio_file", (f.dir / "input.wav").string()}, {"position", 0.05}});
    REQUIRE(f.bus->execute({"item.add", kick, origin}));
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.keymix"})");
    f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.edge"})");
    setLatency(f, model::Id{model::Kind::Fx, 1}, 37);
    setLatency(f, model::Id{model::Kind::Fx, 3}, 90);
    const auto unkeyed = requireValue(f.app->renderSession(f.app->head(), mix(.1)));
    f.run("route.add", R"({"from":"tr_2","fx":"fx_2","volume_db":-6})");
    f.run("env.add", R"({"route":"sd_1","param":"volume","points":[{"beat":0,"value":-6}]})");
    const auto live = requireValue(f.app->renderSession(f.app->head(), mix(.1)));
    REQUIRE_FALSE(bool(live.audio.channels == unkeyed.audio.channels));

    auto done = f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    REQUIRE(done.find("warnings"));
    auto told = done["warnings"].at(0);
    CHECK(told["code"].asString() == "freeze.sources");
    CHECK(told["message"].asString().find("Kick (tr_2)") != std::string::npos);
    const auto frozen = requireValue(f.app->renderSession(f.app->head(), mix(.1)));
    CHECK(bool(frozen.audio.channels == live.audio.channels));
    checkPlays(f, frozen);

    // What keys it is in the print, and locked.
    for (const auto& [name, args] : std::vector<std::pair<const char*, const char*>>{
             {"route.set", R"({"route":"sd_1","volume_db":0})"},
             {"route.remove", R"({"route":"sd_1"})"},
             {"route.add", R"({"from":"tr_2","to":"tr_1","midi":{}})"},
             {"env.remove", R"({"env":"en_1"})"}}) {
        CAPTURE(name);
        CHECK(requireError(f.call(name, args)).code == "track.frozen");
    }
    // Its source isn't: the print goes on as it was, without it too.
    OfflineSettings print = mix(.1);
    print.track = track;
    print.tap = model::Tap::PreFader;
    const auto before = requireValue(f.app->renderSession(f.app->head(), print));
    f.run("item.set", R"({"item":"it_2","gain_db":-20})");
    f.run("track.set", R"({"track":"tr_2","mute":true})");
    f.run("track.remove", R"({"track":"tr_2"})");
    CHECK(f.app->head().routes.empty());
    CHECK(f.app->head().envelopes.empty());
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    const auto after = requireValue(f.app->renderSession(f.app->head(), print));
    CHECK(bool(before.audio.channels == after.audio.channels));
    for (int i = 0; i < 3; ++i) f.run("history.undo");

    REQUIRE(f.app->save(f.dir / "song.project"));
    REQUIRE(f.app->open(f.dir / "song.project"));
    const auto reopened = requireValue(f.app->renderSession(f.app->head(), mix(.1)));
    CHECK(bool(reopened.audio.channels == live.audio.channels));
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    const auto thawed = requireValue(f.app->renderSession(f.app->head(), mix(.1)));
    CHECK(bool(thawed.audio.channels == live.audio.channels));
}

TEST_CASE("freeze: an instrument another track plays is printed" * doctest::description("rt")) {
    // It has no items of its own, and passes the notes on.
    Fixture f;
    f.run("track.add", R"({"name":"Part"})");
    f.run("track.add", R"({"name":"Synth"})");
    f.run("track.add", R"({"name":"Second synth"})");
    f.run("fx.add", R"({"track":"tr_3","plugin":"com.suppleaudio.test.sine"})");
    f.run("fx.add", R"({"track":"tr_4","plugin":"com.suppleaudio.test.sine"})");
    f.run("item.add", R"({"track":"tr_2","notation":"voice a; 1: C4:q E4:q r:h"})");
    f.run("route.add", R"({"from":"tr_3","to":"tr_4","midi":{},"tap":"pre_fx"})");
    CHECK(requireError(f.call("track.freeze", R"({"track":"tr_3"})")).code == "freeze.empty");
    f.run("route.add", R"({"from":"tr_2","to":"tr_3","midi":{}})");
    const auto live = requireValue(f.app->renderSession(f.app->head(), mix(1.2)));
    f.run("track.freeze", R"({"track":"tr_3"})");
    REQUIRE(f.app->head().tracks.find(model::Id{model::Kind::Track, 3})->freeze);
    const auto frozen = requireValue(f.app->renderSession(f.app->head(), mix(1.2)));
    CHECK(bool(frozen.audio.channels == live.audio.channels));
    checkPlays(f, frozen);
    OfflineSettings second = mix(1.2);
    second.track = model::Id{model::Kind::Track, 4};
    const auto passedOn = requireValue(f.app->renderSession(f.app->head(), second));
    const auto& heard = passedOn.audio.channels[0];
    CHECK(std::any_of(heard.begin(), heard.end(), [](float x) { return std::abs(x) > .01f; }));
    CHECK(requireError(f.call("route.set", R"({"route":"sd_2","mute":true})")).code ==
          "track.frozen");
    f.run("track.unfreeze", R"({"track":"tr_3"})");
    const auto thawed = requireValue(f.app->renderSession(f.app->head(), mix(1.2)));
    CHECK(bool(thawed.audio.channels == live.audio.channels));
}

TEST_CASE("freeze: what a source of the print lacks refuses it") {
    Fixture f;
    f.run("track.add", R"({"name":"Kick"})");
    f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.gain"})");
    f.run("route.add", R"({"from":"tr_2","to":"tr_1","midi":{}})");
    REQUIRE(f.app->save(f.dir / "song.project"));
    AppOptions options;
    options.workdir = f.dir / "reopen";
    options.pluginPath = {f.dir / "missing-plugin-folder"};
    auto missing = requireValue(EngineApp::create(options));
    REQUIRE(missing->open(f.dir / "song.project"));
    cmd::Dispatcher bus(f.registry, *missing);
    const auto refused =
        requireError(bus.execute({"track.freeze", *json::parse(R"({"track":"tr_1"})"), origin}));
    CHECK(refused.code == "freeze.render");
    CHECK(refused.message.find("fx_1") != std::string::npos);
}

TEST_CASE("freeze: reopen plays without plugins and failed unfreeze keeps the cache") {
    Fixture f;
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->save(f.dir / "frozen.project"));
    AppOptions options;
    options.workdir = f.dir / "reopen";
    options.pluginPath = {f.dir / "missing-plugin-folder"};
    auto missing = requireValue(EngineApp::create(options));
    REQUIRE(missing->open(f.dir / "frozen.project"));
    cmd::Dispatcher bus(f.registry, *missing);
    OfflineSettings settings;
    settings.endSeconds = .1;
    settings.threads = 1;
    REQUIRE(missing->renderSession(missing->head(), settings));
    auto unfreeze =
        requireError(bus.execute({"track.unfreeze", *json::parse(R"({"track":"tr_1"})"), origin}));
    CHECK(unfreeze.code == "freeze.restore");
    REQUIRE(missing->head().tracks.find(track)->freeze);
}

TEST_CASE("freeze: what another channel lacks keeps none from freezing or thawing") {
    Fixture f;
    f.run("track.add", R"({"name":"Lacking"})");
    f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.gain"})");
    REQUIRE(f.app->save(f.dir / "song.project"));
    AppOptions options;
    options.workdir = f.dir / "reopen";
    options.pluginPath = {f.dir / "missing-plugin-folder"};
    auto missing = requireValue(EngineApp::create(options));
    REQUIRE(missing->open(f.dir / "song.project"));
    cmd::Dispatcher bus(f.registry, *missing);
    const auto call = [&](const char* command) {
        return bus.execute({command, *json::parse(R"({"track":"tr_1"})"), origin});
    };
    REQUIRE(call("track.freeze"));
    REQUIRE(missing->head().tracks.find(track)->freeze);
    // What it plays from when it is thawed has to be there.
    const auto source = missing->mediaDir() / missing->head().media.begin()->value->path;
    REQUIRE(std::filesystem::exists(source));
    std::filesystem::rename(source, f.dir / "away.wav");
    const auto refused = requireError(call("track.unfreeze"));
    CHECK(refused.code == "freeze.restore");
    CHECK(refused.message.find(source.filename().string()) != std::string::npos);
    CHECK(missing->head().tracks.find(track)->freeze);
    std::filesystem::rename(f.dir / "away.wav", source);
    REQUIRE(call("track.unfreeze"));
    CHECK_FALSE(missing->head().tracks.find(track)->freeze);
}

TEST_CASE("freeze: branches switch between independently frozen performances") {
    Fixture f;
    f.run("track.freeze", R"({"track":"tr_1"})");
    const auto original = f.app->head().tracks.find(track)->freeze->source;
    f.run("branch.create", R"({"name":"original","switch":false})");
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    f.run("item.set", R"({"item":"it_1","gain_db":-6})");
    f.run("track.freeze", R"({"track":"tr_1"})");
    const auto revised = f.app->head().tracks.find(track)->freeze->source;
    REQUIRE(original != revised);
    f.run("branch.switch", R"({"name":"original"})");
    CHECK(f.app->head().tracks.find(track)->freeze->source == original);
    f.run("branch.switch", R"({"name":"main"})");
    CHECK(f.app->head().tracks.find(track)->freeze->source == revised);
}

TEST_CASE("freeze: a save elsewhere excludes a completed but unpublished artifact") {
    std::mutex mutex;
    std::condition_variable cv;
    bool finished = false;
    std::latch answered{1};
    AppOptions options;
    options.jobStartedHook = [&] { answered.wait(); };
    options.jobFinishedHook = [&] {
        std::lock_guard lock(mutex);
        finished = true;
        cv.notify_all();
    };
    bool first = false;
    SUBCASE("Save As") {}
    SUBCASE("the first save") { first = true; }
    const ProcessTempDir scratch("freeze-scratch-");
    if (first) options.scratchDir = scratch.path / "run";
    Fixture f(options);
    if (!first) REQUIRE(f.app->save(f.dir / "original" / "song.project"));
    const auto originalMedia = f.app->mediaDir();
    const auto job = f.run("track.freeze", R"({"track":"tr_1","job":true})");
    answered.count_down();
    {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return finished; });
    }
    REQUIRE(std::filesystem::exists(originalMedia / ".pending"));
    REQUIRE(f.app->save(f.dir / "copy" / "song.project"));
    f.bus->flushJobEvents();
    CHECK_FALSE(f.app->head().tracks.find(track)->freeze);
    const auto state = requireValue(f.bus->jobs().status(job.find("job")->asString()));
    CHECK(state.find("status")->asString() == "failed");
    for (const auto& directory : {originalMedia, f.app->mediaDir()}) {
        if (!std::filesystem::exists(directory)) continue;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(directory)) {
            CHECK(entry.path().filename() != ".pending");
            CHECK(entry.path().filename().string().find("frozen") == std::string::npos);
        }
    }
}

TEST_CASE("MIDI sends: frozen channels keep sending timeline MIDI at every tap" *
          doctest::description("rt")) {
    Fixture f;
    f.run("track.add", R"({"name":"MIDI receiver"})");
    f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.sine"})");
    f.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:q r:*"})");
    f.run("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
    OfflineSettings settings;
    settings.track = model::Id{model::Kind::Track, 2};
    settings.endSeconds = .5;
    settings.threads = 1;
    const auto reference = requireValue(f.app->renderSession(f.app->head(), settings));
    f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    const auto hash = model::freezeDependencyHash(f.app->head(), track);
    for (const char* tap : {"pre_fx", "pre_fader", "post_fader"}) {
        f.run("route.set", std::string(R"({"route":"sd_1","tap":")") + tap + R"("})");
        const auto frozen = requireValue(f.app->renderSession(f.app->head(), settings));
        CHECK(bool(frozen.audio.channels == reference.audio.channels));
        CHECK(model::freezeDependencyHash(f.app->head(), track) == hash);
    }
}

TEST_CASE("MIDI bus: a frozen channel's post-FX sends carry its timeline MIDI" *
          doctest::description("rt")) {
    // Its echo sends a fifth up while it plays; frozen, the chain no longer
    // runs, and the freeze says so.
    Fixture f;
    f.run("track.add", R"({"name":"MIDI receiver"})");
    f.run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.sine"})");
    f.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:q r:*"})");
    f.run("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
    OfflineSettings settings;
    settings.track = model::Id{model::Kind::Track, 2};
    settings.endSeconds = .5;
    settings.threads = 1;
    const auto timeline = requireValue(f.app->renderSession(f.app->head(), settings));
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.note-echo"})");
    const auto echoed = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK_FALSE(bool(echoed.audio.channels == timeline.audio.channels));
    // midi_output is part of the sound a freeze captures.
    const auto replace = model::freezeDependencyHash(f.app->head(), track);
    f.run("fx.set", R"({"fx":"fx_2","midi_output":"merge"})");
    CHECK(model::freezeDependencyHash(f.app->head(), track) != replace);
    f.run("fx.set", R"({"fx":"fx_2","midi_output":"replace"})");
    CHECK(model::freezeDependencyHash(f.app->head(), track) == replace);
    const auto frozen = f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(frozen.find("warnings"));
    CHECK(frozen.find("warnings")->at(0).find("code")->asString() == "freeze.midi_output");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    const auto played = requireValue(f.app->renderSession(f.app->head(), settings));
    CHECK(bool(played.audio.channels == timeline.audio.channels));
    CHECK(f.call("fx.set", R"({"fx":"fx_2","midi_output":"merge"})").error().code ==
          "track.frozen");
}

TEST_CASE("freeze: a frozen home locks its racks, whose sends keep playing") {
    Fixture f;
    // A rack on the frozen channel: VCA into its Out, a plug-in in the
    // patch, an envelope on a knob, and a rack send to a buss.
    const auto added = f.run("rack.add", R"({"track":"tr_1"})");
    const std::string rack = added.find("rack")->asString(), out = added.find("out")->asString();
    const auto module = [&](std::string body) {
        return f.run("module.add", "{\"rack\":\"" + rack + "\"," + body + "}")["module"].asString();
    };
    const std::string vca = module(R"("type":"vca")");
    const std::string plugin = module(R"("plugin":"com.suppleaudio.test.gain")");
    f.run("cable.add", "{\"from\":\"" + vca + ".out\",\"to\":\"" + plugin + ".in_l\"}");
    f.run("cable.add", "{\"from\":\"" + plugin + ".out_l\",\"to\":\"" + out + ".l\"}");
    f.run("env.add", "{\"module\":\"" + vca + "\",\"param\":\"level\"}");
    const auto buss = f.run("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    const auto send =
        f.run("route.add", "{\"from\":{\"module\":\"" + out + "\"},\"to\":\"" + buss + "\"}")["id"]
            .asString();
    // A second channel hears the Out too, so it could become the rack's home.
    const auto second = f.run("track.add", R"({"name":"Second"})")["track"].asString();
    f.run("track.set", "{\"track\":\"" + second + "\",\"record_rack\":\"" + out + "\"}");
    const auto* pluginModule = f.app->head().modules.find(*model::Id::parse(plugin));
    REQUIRE(pluginModule);
    REQUIRE(pluginModule->fx);
    const std::string fx = pluginModule->fx->str();
    f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    CHECK(model::frozenRackHome(f.app->head(), *model::Id::parse(vca)) == track);
    CHECK(model::frozenRackHome(f.app->head(), *pluginModule->fx) == track);
    // The rack is not the freeze's: its plug-in keeps its instance.
    CHECK_FALSE(model::frozenOwner(f.app->head(), *pluginModule->fx));
    auto refused = [&](const std::string& name, const std::string& args) {
        CAPTURE(name);
        CAPTURE(args);
        const auto version = f.app->head().version;
        auto r = requireError(f.call(name, args));
        CHECK(r.code == "track.frozen");
        CHECK(r.hint.find("track.unfreeze") != std::string::npos);
        CHECK(f.app->head().version == version);
    };
    refused("module.set", "{\"module\":\"" + vca + "\",\"params\":{\"level\":-6}}");
    refused("module.add", "{\"rack\":\"" + rack + "\",\"type\":\"vca\"}");
    refused("module.remove", "{\"module\":\"" + vca + "\"}");
    refused("cable.remove", R"({"cable":"cb_1"})");
    refused("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-12}]})");
    refused("fx.param.set", "{\"fx\":\"" + fx + "\",\"values\":{\"gain\":-6}}");
    refused("rack.set", "{\"rack\":\"" + rack + "\",\"track\":\"" + second + "\"}");
    refused("rack.remove", "{\"rack\":\"" + rack + "\"}");
    // Its layout and its sends stay editable.
    f.run("module.set", "{\"module\":\"" + vca + "\",\"x\":400,\"y\":120,\"label\":\"Amp\"}");
    f.run("route.set", "{\"route\":\"" + send + "\",\"volume_db\":-12}");
    // Unfrozen, the rack edits again.
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    f.run("module.set", "{\"module\":\"" + vca + "\",\"params\":{\"level\":-6}}");
}

TEST_CASE("freeze: a frozen home locks its racks' learn bindings") {
    Fixture f;
    // A rack on the frozen channel with a VCA and a plug-in into its Out,
    // a controller on each, and a rack send to a buss.
    const auto added = f.run("rack.add", R"({"track":"tr_1"})");
    const std::string rack = added.find("rack")->asString(), out = added.find("out")->asString();
    const auto module = [&](std::string body) {
        return f.run("module.add", "{\"rack\":\"" + rack + "\"," + body + "}")["module"].asString();
    };
    const std::string vca = module(R"("type":"vca")");
    const std::string plugin = module(R"("plugin":"com.suppleaudio.test.gain")");
    f.run("cable.add", "{\"from\":\"" + vca + ".out\",\"to\":\"" + plugin + ".in_l\"}");
    f.run("cable.add", "{\"from\":\"" + plugin + ".out_l\",\"to\":\"" + out + ".l\"}");
    const auto* pluginModule = f.app->head().modules.find(*model::Id::parse(plugin));
    REQUIRE(pluginModule);
    REQUIRE(pluginModule->fx);
    const std::string fx = pluginModule->fx->str();
    const auto buss = f.run("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    const auto send =
        f.run("route.add", "{\"from\":{\"module\":\"" + out + "\"},\"to\":\"" + buss + "\"}")["id"]
            .asString();
    const std::string cc21 = R"("midi":{"kind":"cc","channel":1,"number":21})";
    const std::string cc22 = R"("midi":{"kind":"cc","channel":1,"number":22})";
    f.run("module.learn.set", "{\"module\":\"" + vca + "\",\"param\":\"level\"," + cc21 + "}");
    f.run("fx.learn.set", "{\"fx\":\"" + fx + "\",\"param\":\"gain\"," + cc21 + "}");
    f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    auto refused = [&](const std::string& name, const std::string& args) {
        CAPTURE(name);
        CAPTURE(args);
        const auto version = f.app->head().version;
        auto r = requireError(f.call(name, args));
        CHECK(r.code == "track.frozen");
        CHECK(r.hint.find("track.unfreeze") != std::string::npos);
        CHECK(f.app->head().version == version);
    };
    // A controller turns the rack's knobs, which play through its sends.
    refused("module.learn.set", "{\"module\":\"" + vca + "\",\"param\":\"level\"," + cc22 + "}");
    refused("module.learn.remove", "{\"module\":\"" + vca + "\",\"param\":\"level\"}");
    refused("fx.learn.set", "{\"fx\":\"" + fx + "\",\"param\":\"gain\"," + cc22 + "}");
    refused("fx.learn.remove", "{\"fx\":\"" + fx + "\",\"param\":\"gain\"}");
    // The send's own controller is a mix control, and stays editable.
    f.run("route.learn.set", "{\"route\":\"" + send + "\",\"param\":\"volume\"," + cc22 + "}");
    // Unfrozen, the rack's controllers edit again.
    f.run("track.unfreeze", R"({"track":"tr_1"})");
    f.run("module.learn.set", "{\"module\":\"" + vca + "\",\"param\":\"level\"," + cc22 + "}");
    f.run("module.learn.remove", "{\"module\":\"" + vca + "\",\"param\":\"level\"}");
}

TEST_CASE("freeze: a drawn wet level and bypass are in the print" * doctest::description("rt")) {
    Fixture f;
    f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    f.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":-12}})");
    const auto still = requireValue(f.app->renderSession(f.app->head(), mix(.05)));
    f.run(
        "env.add",
        R"({"fx":"fx_1","param":"host.wet","points":[{"beat":0,"value":0},{"beat":0.05,"value":100}]})");
    f.run(
        "env.add",
        R"({"fx":"fx_1","param":"host.bypass","points":[{"beat":0,"value":0,"shape":"square"},{"beat":0.06,"value":1}]})");
    const auto live = requireValue(f.app->renderSession(f.app->head(), mix(.05)));
    REQUIRE_FALSE(bool(live.audio.channels == still.audio.channels));
    f.run("track.freeze", R"({"track":"tr_1"})");
    const auto frozen = requireValue(f.app->renderSession(f.app->head(), mix(.05)));
    CHECK(bool(frozen.audio.channels == live.audio.channels));
    checkPlays(f, frozen);
    CHECK(requireError(f.call("env.remove", R"({"env":"en_1"})")).code == "track.frozen");
}

TEST_CASE("freeze: a modulated take FX prints as it plays" * doctest::description("rt")) {
    // A rack on another channel moves the gain in the item's take chain by
    // Transport's beat phase: the frozen print equals the unfrozen track's
    // pre-fader sound, and the route is in the freeze's dependencies.
    Fixture f;
    f.run("track.add", R"({"name":"Modulators"})");                // tr_2
    f.run("rack.add", R"({"track":"tr_2"})");                      // rk_1, mo_1 its Out
    f.run("module.add", R"({"rack":"rk_1","type":"mod_out"})");    // mo_2
    f.run("module.add", R"({"rack":"rk_1","type":"transport"})");  // mo_3
    f.run("cable.add", R"({"from":"mo_3.beat_phase","to":"mo_2.in_1"})");
    f.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})");  // fx_1
    const auto routed = f.app->head();
    f.run("modulation.add", R"({"source":{"module":"mo_2","input":"in_1"},
        "target":{"fx":"fx_1","param":"gain"},"depth":0.3})");
    const auto before = f.app->head();
    CHECK(model::freezeDependencyHash(before, track) != model::freezeDependencyHash(routed, track));
    OfflineSettings played;
    played.track = track;
    played.tap = model::Tap::PreFader;
    played.endSeconds = 2048. / 48000.;
    played.threads = 1;
    auto heard = requireValue(f.app->renderSession(before, played));
    auto unmodulated = requireValue(f.app->renderSession(routed, played));
    CHECK_FALSE(bool(heard.audio.channels == unmodulated.audio.channels));
    auto done = f.run("track.freeze", R"({"track":"tr_1"})");
    REQUIRE(f.app->head().tracks.find(track)->freeze);
    auto cached = requireValue(audio::readAudio(done["path"].asString()));
    REQUIRE(cached.frames() >= 2048);
    for (std::size_t c = 0; c < 2; ++c)
        for (std::size_t i = 0; i < 2048; ++i)
            REQUIRE(cached.channels[c][i] == heard.audio.channels[c][i]);
}
