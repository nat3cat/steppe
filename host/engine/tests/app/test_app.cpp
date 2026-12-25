// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#endif
#include <supple/audio/audio_file.h>
#include <supple/cmd/examples.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <thread>

#include "app_rig.h"
#include "engine_test_access.h"
#include "history_sequence.h"
#include "render/render_host.h"
#include "render/render_run.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE("seeded command histories preserve invariants, undo and saved projects") {
    Root root;
    for (std::uint32_t seed : {1U, 7U, 42U, 2026U}) {
        EngineRegistry registry;
        auto app = makeApp(root.path / std::to_string(seed));
        cmd::Dispatcher bus(registry, *app);
        std::vector<std::uint8_t> stream;
        std::uint32_t state = seed;
        for (int i = 0; i < 64; ++i) {
            state = state * 1664525U + 1013904223U;
            stream.push_back(static_cast<std::uint8_t>(state >> 24));
        }
        // Ensure every command family is exercised even when a seeded stream
        // happens to miss it. Vary the high bits to select existing or bad IDs.
        for (int op = 0; op < 19; ++op) stream.push_back(static_cast<std::uint8_t>(op));
        auto result = supple::test::historySequence(*app, bus, stream);
        INFO("seed: " << seed);
        INFO((result ? std::string() : result.error().toString()));
        CHECK(result);
    }
}

TEST_CASE("every engine command example runs against its fixture") {
    Root root;
    EngineRegistry registry;
    int n = 0;
    // The dsp_player fixtures' examples need the script player built, and
    // dsp_player_editor's its editor, which builds without a GUI lack.
    auto st = cmd::runExamples(
        registry,
        [&](std::string_view fixture) -> std::unique_ptr<cmd::Host> {
            const fs::path dir = root.path / std::to_string(n++);
            return makeApp(dir, fixture.starts_with("dsp_player"),
                           fixture == "session_left_behind" ? dir / "unsaved" / "20261114-100000-1"
                                                            : fs::path());
        },
        [](cmd::Host& host, cmd::Dispatcher& bus, std::string_view fixture) {
            setupFixture(static_cast<EngineApp&>(host), bus, fixture);
        },
        [](std::string_view fixture) { return SUPPLE_EDITORS || fixture != "dsp_player_editor"; });
    INFO((st ? std::string() : st.error().toString()));
    CHECK(st);
    CHECK(n >= 25);
}

TEST_CASE_FIXTURE(AppRig,
                  "an LLM builds a song over the bus: batch, render, undo, save and reopen") {
    auto call = [&](std::string command, std::string_view args) {
        return d.execute({std::move(command), j(args), kTest});
    };
    auto song = call("batch", R"({
      "label": "bass part",
      "steps": [
        {"command": "track.add", "args": {"name": "Bass"}, "as": "bass"},
        {"command": "fx.add", "args": {"track": "${bass.track}", "plugin": "Test Sine"}},
        {"command": "fx.add", "args": {"track": "${bass.track}", "plugin": "com.suppleaudio.test.gain",
                                        "patch": {"params": {"gain": "-6 dB"}}}, "as": "gain"},
        {"command": "item.add", "args": {"track": "${bass.track}", "bar": 1,
                                          "notation": "voice bass; 1: A2:q A2:q E3:q A2:q | D3:h A2:h"}},
        {"command": "session.describe", "args": {}}
      ]})");
    REQUIRE_MESSAGE(
        song,
        (song ? std::string()
              : song.error().toString() + " / " +
                    (song.error().details.empty() ? "" : song.error().details[0].toString())));
    const std::string described = (*song)["results"].at(4).find("text")->asString();
    CHECK(described.find("tr_1 Bass") != std::string::npos);
    CHECK(described.find("it_1 bar 1–bar 3") != std::string::npos);
    CHECK(app->versions().history(10).size() == 2);  // one batch = one version

    auto mix = requireValue(call("render.mix", R"({"name": "take1"})"));
    CHECK(mix["seconds"].asDouble() == doctest::Approx(4.0));  // two bars at 120 BPM
    // velocity 96 sine (0.25 * 96/127), centred (-3 dB), gain -6 dB.
    CHECK(mix["peak_dbfs"].asDouble() ==
          doctest::Approx(20 * std::log10(0.25 * 96 / 127) - 6).epsilon(0.01));
    CHECK(fs::exists(mix["path"].asString()));

    auto inlineMix = requireValue(call("render.mix", R"({"name":"analyzed","analyze":"summary"})"));
    CHECK(inlineMix["analysis"]["schema"].asString() == "supple.analysis-report/1.0");
    CHECK(inlineMix["analysis"]["summary"].isString());
    auto byId = requireValue(call("analyze.render", R"({"render":"rd_1"})"));
    CHECK(byId["schema"].asString() == "supple.analysis-report/1.0");
    auto byPath = requireValue(
        call("analyze.render", json::writeCompact(j(std::string("{\"render\":") +
                                                    json::writeCompact(mix["path"]) + "}"))));
    CHECK(byPath["loudness"] == byId["loudness"]);
    REQUIRE(call("track.set", R"({"track":"tr_1","volume_db":-6})"));
    auto trackPost = call("analyze.track", R"({"track":"tr_1","tap":"post_fader"})");
    auto trackPre = call("analyze.track", R"({"track":"tr_1","tap":"pre_fader"})");
    REQUIRE(trackPost);
    REQUIRE(trackPre);
    CHECK((*trackPost)["schema"].asString() == "supple.analysis-report/1.0");
    CHECK((*trackPost)["loudness"]["integrated_lufs"].asDouble() <
          (*trackPre)["loudness"]["integrated_lufs"].asDouble() - 5.5);
    auto compared = requireValue(call("analyze.compare", R"({"reference":"rd_1","test":"rd_1"})"));
    CHECK(compared["notable"].size() == 0);
    CHECK(compared["ltas_rms_db"].asDouble() == doctest::Approx(0));
    auto masked =
        requireValue(call("analyze.masking", R"({"masker_track":"tr_1","maskee_track":"tr_1"})"));
    CHECK(masked.isObject());
    auto unknown = requireError(call("analyze.render", R"({"render":"rd_999"})"));
    CHECK(unknown.code == "engine.unknown_render");

    // An invalid step rolls back the whole batch.
    auto bad = call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Keys"}},
        {"command": "fx.param.set", "args": {"fx": "fx_2", "values": {"gian": 1}}}]})");
    REQUIRE(!bad);
    CHECK(bad.error().details[0].path == "/steps/1/args/values/gian");
    CHECK(app->head().tracks.size() == 2);

    // Parameter edits through the model, undo/redo.
    REQUIRE(call("fx.param.set", R"({"fx": "fx_2", "values": {"gain": -12}})"));
    CHECK(app->head()
              .fx.find(*model::Id::parse("fx_2"))
              ->patch->find("params")
              ->find("gain")
              ->asDouble() == -12.0);
    REQUIRE(call("history.undo", "{}"));
    CHECK(app->head()
              .fx.find(*model::Id::parse("fx_2"))
              ->patch->find("params")
              ->find("gain")
              ->asDouble() == -6.0);
    REQUIRE(call("history.redo", "{}"));

    auto notes = requireValue(call("midi.get", R"({"item": "it_1"})"));
    CHECK(notes["text"].asString().find("A2") != std::string::npos);

    REQUIRE(call("project.save", R"({"path": "song.json"})"));
    auto app2 = makeApp(root.path);
    cmd::Dispatcher d2(registry, *app2);
    REQUIRE(d2.execute({"project.open", j(R"({"path": "song.json"})"), kTest}));
    CHECK(model::serializeProject(app2->head()) == model::serializeProject(app->head()));
    auto errs = d2.execute({"track.set", j(R"({"track": "tr_9", "mute": true})"), kTest});
    REQUIRE(!errs);
    CHECK(errs.error().path == "/args/track");
    CHECK(errs.error().hint.find("tr_1") != std::string::npos);
}

TEST_CASE_FIXTURE(AppRig, "a batch keeps text positions of nested errors (not pointer-prefixed)") {
    const auto r = refusal("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Bass"}, "as": "b"},
        {"command": "item.add", "args": {"track": "${b.track}", "bar": 1, "notation": "voice v; 1: C4:q | 2: D4:q | 3: E4:q"}}]})");
    REQUIRE(r.details.size() == 1);
    const Error& step = r.details[0];
    CHECK(step.path == "/steps/1/args/notation");
    REQUIRE_FALSE(step.details.empty());
    CHECK(step.details[0].path.front() != '/');  // "1:16": a position in the notation text
    CHECK(step.details[0].path.find("/steps") == std::string::npos);
}

TEST_CASE_FIXTURE(AppRig,
                  "log.list: who did what, queries left out, since, origin filter, bounded") {
    const cmd::Origin gui{cmd::Origin::Type::Ui, "gui", {}};
    const cmd::Origin agent{cmd::Origin::Type::Agent, "panel", "claude-x"};
    REQUIRE(d.execute({"track.add", j(R"({"name":"A"})"), gui}));
    REQUIRE(d.execute({"track.list", j("{}"), gui}));  // a query
    REQUIRE(d.execute({"track.add", j(R"({"name":"B"})"), agent}));
    REQUIRE_FALSE(d.execute({"track.set", j(R"({"track":"tr_99","mute":true})"), agent}));
    auto log = requireValue(d.execute({"log.list", j("{}"), kTest}));
    const auto& e = *log.find("entries");
    REQUIRE(e.size() == 3);  // the query and log.list itself are left out
    CHECK(e.at(0).find("origin")->asString() == "ui:gui");
    CHECK(e.at(1).find("origin")->asString() == "agent:panel/claude-x");
    CHECK(e.at(2).find("ok")->asBool() == false);
    CHECK(e.at(2).find("error")->asString() == "track.unknown");
    // since, origin, queries.
    const auto seq = e.at(1).find("seq")->asInt();
    auto since = json::Value::object({{"since", seq}});
    CHECK(d.execute({"log.list", since, kTest})->find("entries")->size() == 1);
    CHECK(d.execute({"log.list", j(R"({"origin":"agent"})"), kTest})->find("entries")->size() == 2);
    CHECK(d.execute({"log.list", j(R"({"queries":true})"), kTest})->find("entries")->size() == 4);
    // Bounded.
    for (int i = 0; i < 2100; ++i) (void)d.execute({"project.get", j("{}"), kTest});
    CHECK(app->records().size() == engine::EngineApp::kMaxRecords);
}

TEST_CASE_FIXTURE(AppRig, "project replacement joins jobs and drops stale render completions") {
    run("track.add", R"({"name":"Vocal"})");
    REQUIRE(
        d.execute({"track.set", j(R"({"track":"tr_1","armed":true,"record_input":[1]})"), kTest}));
    REQUIRE(app->save(root.path / "old.json"));
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.blockSize = 128, .inputs = 1}, {.anticipative = false}));
    run("transport.record");
    backend.run(8);
    auto target = renderTarget(*app);
    const auto id = d.jobs().create();
    std::atomic<bool> joined{false};
    app->startJob([&](supple::StopToken stop) {
        while (!stop.stop_requested()) std::this_thread::yield();
        joined.store(true);
    });
    bool published = false;
    auto result = json::Value::object({{"path", "retained.wav"}});
    completeRenderJob(*app, d, d.jobs(), id, target, result, [&] { published = true; });
    REQUIRE(app->newProject({.name = "Fresh"}));
    auto recording = requireValue(audio::readAudio(root.path / "media" / "rec" / "Vocal-1.wav"));
    CHECK(recording.frames() == 1024);
    CHECK(app->head().items.empty());
    REQUIRE(app->engine());
    CHECK_FALSE(app->engine()->recording());
    CHECK(joined.load());
    CHECK(app->projectGeneration() == target.generation + 1);
    CHECK(app->engine()->config().blockSize == 128);
    d.flushJobEvents();
    CHECK_FALSE(published);
    auto replaced = requireValue(d.jobs().status(id));
    CHECK(*replaced.find("status") == "cancelled");
    REQUIRE(replaced.find("result"));
    CHECK(*replaced.find("result")->find("status") == "render.stale_target");
    bool stale = false;
    for (const auto& [topic, payload] : app->takeEvents())
        if (topic == "render.stale_target") stale = true;
    CHECK(stale);
    const auto branchTarget = renderTarget(*app);
    REQUIRE(app->history().store().createBranch("other", "main"));
    const auto branchJob = d.jobs().create();
    completeRenderJob(*app, d, d.jobs(), branchJob, branchTarget, result,
                      [&] { published = true; });
    REQUIRE(app->history().switchBranch("other"));
    d.flushJobEvents();
    CHECK_FALSE(published);
    auto status = requireValue(d.jobs().status(branchJob));
    // Failed, for whoever waits for it, with the file it wrote.
    CHECK(*status.find("status") == "failed");
    const auto* error = status.find("error");
    CHECK((error && *error->find("code") == "render.stale_target"));
    CHECK((error && error->find("message")->asString().ends_with("retained.wav")));
    CHECK(*status.find("result")->find("status") == "render.stale_target");
    CHECK(*status.find("result")->find("path") == "retained.wav");
    app->stopEngine();
}

TEST_CASE_FIXTURE(
    AppRig, "app service subscriptions keep local instance callbacks alive after engine stop") {
    setupFixture(*app, d, "song_with_fx");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    const model::Id fx{model::Kind::Fx, 1};
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance);
    app->stopEngine();
    CHECK_FALSE(app->nextServiceDelayMs());
    // Use an edge fixture so its host callbacks and timer extension are visible.
    auto info = requireValue(app->plugins().find("com.suppleaudio.test.edge"));
    auto transaction = requireValue(app->beginTransaction(kTest, "Local subscriptions"));
    app->txn().modify<model::FxInstance>(fx, [&](auto& value) {
        value.plugin.id = info.id;
        value.patch.reset();
        value.state.reset();
    });
    REQUIRE(app->commitTransaction(transaction));
    REQUIRE(
        app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64}, {.anticipative = false}));
    instance = app->instanceOf(fx);
    REQUIRE(instance);
    app->stopEngine();
    const auto* plugin = instance->raw();
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    REQUIRE(host);
    const auto* timers = static_cast<const clap_host_timer_support_t*>(
        host->get_extension(host, CLAP_EXT_TIMER_SUPPORT));
    const auto* descriptors = static_cast<const clap_host_posix_fd_support_t*>(
        host->get_extension(host, CLAP_EXT_POSIX_FD_SUPPORT));
    clap_id timer = CLAP_INVALID_ID;
    REQUIRE(timers->register_timer(host, 3'600'000, &timer));
    REQUIRE(app->nextServiceDelayMs());
    REQUIRE(timers->unregister_timer(host, timer));
    CHECK_FALSE(app->nextServiceDelayMs());
#if defined(_WIN32)
    CHECK_FALSE(descriptors);  // CLAP's posix-fd extension: not offered on Windows
#else
    int fds[2];
    REQUIRE(::pipe(fds) == 0);
    REQUIRE(descriptors->register_fd(host, fds[0], CLAP_POSIX_FD_READ));
    auto watches = app->serviceFds();
    REQUIRE(watches.size() == 1);
    CHECK(watches[0].owner == instance);
    CHECK(watches[0].fd == fds[0]);
    REQUIRE(descriptors->unregister_fd(host, fds[0]));
    CHECK(app->serviceFds().empty());
    app->serviceFdReady(watches[0], POLLIN);  // stale snapshots are harmless
#endif
    // Main-thread callback request is delivered by explicit service, with no device/editor.
    host->request_callback(host);
    app->tick();
    CHECK_FALSE(instance->serviceMainThread());
#if !defined(_WIN32)
    ::close(fds[0]);
    ::close(fds[1]);
#endif
}
