// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render.* and analyze.track over the bus: what is written, and how a render ends.
#include <doctest/doctest.h>
#include <supple/analysis/analysis.h>
#include <supple/audio/audio_file.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>

#include "app_rig.h"
#include "job_gate.h"
#include "render/analysis_commands.h"
#include "render/render_chain.h"
#include "render/render_names.h"
#include "render/render_run.h"
#include "supple/audio/audio_store.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "track analysis excludes unrelated tracks and validates ranges") {
    run("track.add", R"({"name":"A"})");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
    run("item.add", R"({"track":"tr_1","bar":1,"notation":"voice a; 1: A2:q r:q A2:q r:q"})");
    auto before = run("analyze.track", R"({"track":"tr_1"})");
    run("track.add", R"({"name":"B"})");
    run("fx.add", R"({"track":"tr_2","plugin":"Test Sine"})");
    run("item.add", R"({"track":"tr_2","bar":1,"notation":"voice b; 1: C4:q r:q C4:q r:q"})");
    auto after = run("analyze.track", R"({"track":"tr_1"})");
    CHECK(before["loudness"] == after["loudness"]);
    auto masking = run("analyze.masking", R"({"masker_track":"tr_1","maskee_track":"tr_2"})");
    CHECK(masking.isObject());
    const auto empty = refusal("analyze.track", R"({"track":"tr_1","start_beat":2,"end_beat":1})");
    CHECK(empty.code == "engine.range");
}

TEST_CASE_FIXTURE(AppRig,
                  "linear Console 9 stems sum to the master-less mix, and regions match dry run") {
    setupFixture(*app, d, "song_with_region");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
    run("track.add", R"({"name":"Lead"})");
    run("item.add", R"({"track":"tr_2","bar":1,"notation":"voice lead; 1: E3:q r:q E3:q r:q"})");
    run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.sine"})");
    auto mix = run("render.mix", R"({"name":"sum","end_beat":4})");
    auto plannedMix = run("render.dry-run", R"({"operation":"mix","name":"sum","end_beat":4})");
    CHECK(plannedMix.find("files")->at(0).find("path")->asString() == mix.find("path")->asString());
    auto stems = run("render.stems", R"({"end_beat":4,"pattern":"stem-{track_number:02}"})");
    const auto& files = *stems.find("files");
    REQUIRE(files.size() == 2);
    auto whole = audio::readAudio(mix.find("path")->asString());
    auto left = audio::readAudio(files.at(0).find("path")->asString());
    auto right = audio::readAudio(files.at(1).find("path")->asString());
    REQUIRE(whole);
    REQUIRE(left);
    REQUIRE(right);
    REQUIRE(whole->frames() == left->frames());
    REQUIRE(whole->frames() == right->frames());
    for (std::size_t c = 0; c < whole->channelCount(); ++c)
        for (std::size_t i = 0; i < whole->frames(); ++i)
            CHECK(static_cast<double>(whole->channels[c][i]) ==
                  doctest::Approx(static_cast<double>(left->channels[c][i]) +
                                  static_cast<double>(right->channels[c][i]))
                      .epsilon(1e-5));
    auto through = run("render.stems", R"({"tracks":["tr_1"],"mode":"through_master",
        "pattern":"through-{track}"})");
    auto mastered =
        requireValue(audio::readAudio(through.find("files")->at(0).find("path")->asString()));
    CHECK(mastered.channels == left->channels);
    auto dry =
        run("render.dry-run", R"({"regions":["rg_1"],"pattern":"region-{region_number:02}"})");
    auto rendered =
        run("render.regions", R"({"regions":["rg_1"],"pattern":"region-{region_number:02}"})");
    CHECK(dry.find("files")->at(0).find("path")->asString() ==
          rendered.find("files")->at(0).find("path")->asString());
    auto regionAudio =
        requireValue(audio::readAudio(rendered.find("files")->at(0).find("path")->asString()));
    CHECK(regionAudio.frames() == 96000);
    run("project.set",
        R"({"render":{"matrix":{"project":["tr_0"],"rg_1":["tr_1","tr_0"]},"pattern":"matrix-{region}-{track}-{counter:02}"}})");
    auto matrix = run("render.regions", R"({})");
    CHECK(matrix.find("files")->size() == 3);
}

TEST_CASE_FIXTURE(AppRig, "branch render uses its own head and leaves the current branch alone") {
    setupFixture(*app, d, "song_with_item");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
    run("branch.create", R"({"name":"alternate","switch":true})");
    run("track.set", R"({"track":"tr_1","volume_db":-12})");
    run("branch.switch", R"({"name":"main"})");
    auto other = run("render.mix", R"({"branch":"alternate","name":"other","end_beat":4})");
    CHECK(app->versions().branch() == "main");
    run("branch.switch", R"({"name":"alternate"})");
    auto direct = run("render.mix", R"({"name":"direct","end_beat":4})");
    auto a = audio::readAudio(other.find("path")->asString());
    auto b = audio::readAudio(direct.find("path")->asString());
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->channels == b->channels);
    auto compared = run("branch.render-ab", R"({"a":"main","b":"alternate","end_beat":4})");
    CHECK(compared.find("a")->isString());
    CHECK(compared.find("b")->isString());
}

TEST_CASE("render job cancellation is observable before worker renders") {
    Root root;
    std::atomic<bool> entered{false}, release{false};
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {kFixture};
    options.jobStartedHook = [&] {
        entered.store(true);
        entered.notify_one();
        release.wait(false);
    };
    auto app = createApp(std::move(options));
    EngineRegistry registry;
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "song_with_item");
    auto started =
        requireValue(d.execute({"render.mix", j(R"({"end_beat":4,"job":true})"), kTest}));
    entered.wait(false);
    const auto id = started.find("job")->asString();
    auto args = json::Value::object({{"job", id}});
    auto cancelled = d.execute({"job.cancel", std::move(args), kTest});
    release.store(true);
    release.notify_one();
    REQUIRE(cancelled);
    CHECK(d.jobs().status(id)->find("status")->asString() == "cancelled");
}

TEST_CASE("a cancelled job stops while it decodes a file to analyse") {
    Root root;
    const fs::path file = root.path / "long.flac";
    REQUIRE(audio::writeFlac(
        file, {.sampleRate = 48000, .channels = {std::vector<float>(100'000, 0.25f)}}));
    cmd::JobManager jobs;
    const auto id = jobs.create();
    const JobRun run(jobs, id, {});
    CHECK(requireValue(openSound(file, run))->frames() == 100'000);
    REQUIRE(jobs.cancel(id));
    CHECK(requireError(openSound(file, run)).code == "audio.cancelled");
}

TEST_CASE("the project stays in use while a caller waits for a render or an analysis") {
    Root root;
    std::atomic<bool> go{false};
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {kFixture};
    options.jobStartedHook = [&] { go.wait(false); };
    auto app = createApp(std::move(options));
    EngineRegistry registry;
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "song_with_item");
    REQUIRE(d.execute({"fx.add", j(R"({"track":"tr_1","plugin":"Test Sine"})"), kTest}));
    const std::vector<cmd::Invocation> work{
        {"render.mix", j(R"({"end_beat":2,"name":"mix","include_audio":true})"), kTest},
        {"render.audition", j(R"({"end_beat":2,"analyze":"summary"})"), kTest},
        {"analyze.track", j(R"({"track":"tr_1","end_beat":2})"), kTest},
        {"analyze.compare", j(R"({"reference":"tr_1","test":"tr_1"})"), kTest},
        {"branch.render-ab", j(R"({"a":"main","b":"main","end_beat":2})"), kTest},
    };
    std::vector<std::optional<Result<json::Value>>> answers(work.size());
    for (std::size_t i = 0; i < work.size(); ++i)
        d.execute(work[i], [&, i](Result<json::Value> r) { answers[i] = std::move(r); });
    // The workers are held: whatever happens now is not after them.
    const auto edited = d.execute({"track.set", j(R"({"track":"tr_1","volume_db":-90})"), kTest});
    CHECK(edited);
    for (const auto& answer : answers) CHECK_FALSE(answer);
    go.store(true);
    go.notify_all();
    while (d.nextAnswerDue()) {
        d.jobs().waitForChange(0.01);
        d.flushJobEvents();
    }
    // Each heard the project as it was when it was asked, and says what it would have said.
    REQUIRE(d.execute({"history.undo", json::Value::object(), kTest}));
    const auto alike = [](json::Value a, json::Value b) {
        for (auto* v : {&a, &b})  // each has a file of its own
            for (const char* own :
                 {"render", "path", "inline_audio", "outputs", "a", "b", "version"})
                v->asObject().erase(own);
        return a == b;
    };
    for (std::size_t i = 0; i < work.size(); ++i) {
        CAPTURE(work[i].command);
        REQUIRE(answers[i]);
        const auto later = requireValue(*answers[i]);
        CHECK(alike(later, requireValue(d.execute(work[i]))));
        if (work[i].command.starts_with("render.")) CHECK(later.find("inline_audio")->size() == 1);
    }
}

TEST_CASE("a caller who waits for a render hears when it is of a branch that was left") {
    Root root;
    std::atomic<bool> go{false};
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {kFixture};
    options.jobStartedHook = [&] { go.wait(false); };
    auto app = createApp(std::move(options));
    EngineRegistry registry;
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "song_with_item");
    REQUIRE(d.execute({"branch.create", j(R"({"name":"other","switch":false})"), kTest}));
    std::optional<Result<json::Value>> answer;
    d.execute({"render.mix", j(R"({"end_beat":2,"name":"mix","add_to_project":true})"), kTest},
              [&](Result<json::Value> r) { answer = std::move(r); });
    REQUIRE(d.execute({"branch.switch", j(R"({"name":"other"})"), kTest}));
    const auto tracks = app->head().tracks.size();
    go.store(true);
    go.notify_all();
    while (d.nextAnswerDue()) {
        d.jobs().waitForChange(0.01);
        d.flushJobEvents();
    }
    REQUIRE(answer);
    const Error error = requireError(*answer);
    CHECK(error.code == "render.stale_target");
    // It is kept, and the error says where.
    const std::string before = "; the render is ";
    const auto at = error.message.find(before);
    REQUIRE(at != std::string::npos);
    CHECK(fs::exists(root.path / error.message.substr(at + before.size())));
    CHECK(app->head().tracks.size() == tracks);
}

TEST_CASE("a job's result does not go to what a merge calls as its target was called") {
    Root root;
    engine_fixture::JobGate gate;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {kFixture};
    options.jobStartedHook = gate.hook();
    auto app = createApp(std::move(options));
    EngineRegistry registry;
    cmd::Dispatcher d(registry, *app);
    setupFixture(*app, d, "song_with_item");
    const auto run = [&](const char* command, std::string_view args) {
        return requireValue(d.execute({command, j(args), kTest}));
    };
    // Main's tr_2 is tr_3 on the branch that main takes over.
    run("branch.create", R"({"name":"idea"})");
    run("track.add", R"({"name":"Idea"})");
    run("branch.switch", R"({"name":"main"})");
    run("track.add", R"({"name":"Main"})");
    run("branch.merge", R"({"from":"main","into":"idea"})");
    gate.close();
    std::optional<Result<json::Value>> answer;
    d.execute({"render.mix", j(R"({"end_beat":2,"name":"mix","add_to_project":true})"), kTest},
              [&](Result<json::Value> r) { answer = std::move(r); });
    gate.awaitHeld();
    const auto merged = run("branch.merge", R"({"from":"idea"})");
    REQUIRE(merged.find("renumbered"));
    gate.open();
    while (d.nextAnswerDue()) {
        d.jobs().waitForChange(0.01);
        d.flushJobEvents();
    }
    REQUIRE(answer);
    CHECK(requireError(*answer).code == "render.stale_target");
    CHECK(app->head().tracks.size() == 4);
}

TEST_CASE_FIXTURE(AppRig,
                  "add_to_project puts renders on new tracks as one undo step (sync and job)") {
    setupFixture(*app, d, "song_with_item");
    // Items whose take plays `path` (and where the last one starts).
    double position = -1;
    auto itemsWithFile = [&](const std::string& path) {
        const model::Session& h = app->head();
        int n = 0;
        for (const auto& e : h.items)
            for (const model::Id& takeId : e.value->takes)
                if (const auto* take = h.takes.find(takeId); take && take->source)
                    if (const auto* src = h.media.find(*take->source);
                        src && fs::path(src->path).filename() == fs::path(path).filename()) {
                        ++n;
                        position = e.value->position;
                    }
        return n;
    };
    const std::size_t tracks = app->head().tracks.size();
    auto mix = requireValue(d.execute(
        {"render.mix", j(R"({"end_beat":2,"start_beat":1,"name":"bounce","add_to_project":true})"),
         kTest}));
    // The follow-up ran before execute() returned: a new track, the file on it at start_beat.
    CHECK(app->head().tracks.size() == tracks + 1);
    const std::string path = mix.find("path")->asString();
    CHECK(itemsWithFile(path) == 1);
    CHECK(position == doctest::Approx(1.0));
    CHECK(app->versions().history(1).front()->txn.label == "Add renders to project");
    run("history.undo", json::Value::object());
    CHECK(app->head().tracks.size() == tracks);  // the import alone is undone
    CHECK(fs::exists(path));

    auto started = d.execute(
        {"render.stems",
         j(R"({"end_beat":2,"job":true,"pattern":"stem-{track}","add_to_project":true})"), kTest});
    REQUIRE(started);
    auto args = json::Value::object({{"job", started->find("job")->asString()}, {"timeout_s", 30}});
    auto done = requireValue(d.execute({"job.wait", args, kTest}));
    // Whoever sees the job done sees its files in the project.
    const auto& files = *done.find("result")->find("files");
    REQUIRE(files.size() >= 1);
    for (const auto& f : files.asArray()) {
        CHECK(itemsWithFile(f.find("path")->asString()) == 1);
        CHECK(app->knownHashes().known(f.find("path")->asString()));  // the job read it
    }

    // A batch that waits for the job does not take the import into its own
    // undo step: the import follows as its own step once the batch closes.
    started = d.execute(
        {"render.stems",
         j(R"({"end_beat":3,"job":true,"pattern":"late-{track}","add_to_project":true})"), kTest});
    REQUIRE(started);
    const json::Value batch = j(R"({"label":"waits","steps":[
        {"command":"track.add","args":{"name":"Mine"}},
        {"command":"job.wait","args":{"timeout_s":30,"job":")" +
                                started->find("job")->asString() + R"("}}]})");
    const std::size_t before = app->head().tracks.size();
    auto waited = requireValue(d.execute({"batch", batch, kTest}));
    const auto& late = *waited.find("results")->asArray().back().find("result")->find("files");
    REQUIRE(late.size() >= 1);
    // One new track per file (identical silent stems share one media entry).
    CHECK(app->head().tracks.size() == before + 1 + late.size());
    CHECK(app->versions().history(1).front()->txn.label == "Add renders to project");
    run("history.undo", json::Value::object());
    CHECK(app->head().tracks.size() == before + 1);  // the batch's own track stays
}

TEST_CASE_FIXTURE(AppRig, "a render is whole though its files can't be copied into the project") {
    setupFixture(*app, d, "song_with_item");
    run("project.save", json::Value::object({{"path", (root.path / "song.json").string()}}));
    run("track.add", json::Value::object({{"name", "Second"}}));
    app->setCopyImportedMedia(true);
    const fs::path media = app->mediaDir();
    fs::remove_all(media);
    std::ofstream(media) << "in the way";
    const auto tracks = app->head().tracks.size();
    app->takeEvents();
    const auto started = requireValue(
        d.execute({"render.stems",
                   j(R"({"end_beat":2,"job":true,"pattern":"stem-{track}","add_to_project":true,
                        "stems":{"skip_silent":false}})"),
                   kTest}));
    const auto args =
        json::Value::object({{"job", started.find("job")->asString()}, {"timeout_s", 30}});
    const auto done = requireValue(d.execute({"job.wait", args, kTest}));
    CHECK(done.find("status")->asString() == "done");
    const auto& files = *done.find("result")->find("files");
    CHECK(files.size() == 2);
    for (const auto& file : files.asArray()) {
        CHECK(fs::exists(file.find("path")->asString()));
        // It says that it did not come in, and why.
        const auto* warnings = file.find("warnings");
        REQUIRE(warnings);
        INFO(json::writeCompact(*warnings));
        CHECK(warnings->at(0).asString().starts_with("not added to the project: cannot "));
    }
    CHECK(app->head().tracks.size() == tracks);
}

TEST_CASE_FIXTURE(AppRig, "under a master playrate a render's length is its file's") {
    setupFixture(*app, d, "song_with_item");
    const auto seconds = [&](const char* command, const char* args) {
        const auto result = requireValue(d.execute({command, j(args), kTest}));
        const auto* files = result.find("files");
        return (files ? files->at(0) : result).find("seconds")->asDouble();
    };
    run("transport.playrate.set", R"({"rate":2})");
    const char* plain = R"({"end_beat":4,"tail_s":1,"name":"plain"})";
    CHECK(seconds("render.dry-run", plain) == doctest::Approx(2.0));  // 2 s at double speed, a tail
    CHECK(seconds("render.mix", plain) == doctest::Approx(2.0));
    // A file added to the project is at the song's own speed: it plays under the rate there.
    const char* added = R"({"end_beat":4,"tail_s":0,"name":"added","add_to_project":true})";
    CHECK(seconds("render.dry-run", added) == doctest::Approx(2.0));
    CHECK(seconds("render.mix", added) == doctest::Approx(2.0));
    CHECK(model::lastItemBeat(app->head()) == doctest::Approx(4.0));
    // An envelope from 1x to 2x: 4 beats at 120 bpm take the integral of 1/rate.
    run("env.add", R"({"track":"tr_0","param":"playrate",
        "points":[{"beat":0,"value":1},{"beat":4,"value":2}]})");
    const char* ramp = R"({"end_beat":4,"tail_s":0,"name":"ramp"})";
    CHECK(seconds("render.dry-run", ramp) == doctest::Approx(2 * std::log(2.0)).epsilon(1e-3));
    CHECK(seconds("render.mix", ramp) == doctest::Approx(2 * std::log(2.0)).epsilon(1e-3));
}

TEST_CASE_FIXTURE(AppRig, "stem render job publishes files and analysis summaries") {
    setupFixture(*app, d, "song_with_item");
    auto started = requireValue(d.execute(
        {"render.stems", j(R"({"end_beat":4,"job":true,"pattern":"queued-{track}"})"), kTest}));
    const auto id = started.find("job")->asString();
    auto args = json::Value::object({{"job", id}, {"timeout_s", 30}});
    auto done = d.execute({"job.wait", args, kTest});
    INFO((done ? std::string() : done.error().toString()));
    REQUIRE(done);
    CHECK(done->find("status")->asString() == "done");
    const auto& file = done->find("result")->find("files")->at(0);
    CHECK(fs::exists(file.find("path")->asString()));
    CHECK(file.find("analysis") != nullptr);
    auto get = json::Value::object({{"job", id}});
    auto status = requireValue(d.execute({"job.get", get, kTest}));
    CHECK(status.find("status")->asString() == "done");
}

TEST_CASE_FIXTURE(AppRig, "a render job that fails at a later task lists the files it wrote") {
    // A multi-task job keeps the files of the tasks it finished; its result says which they are.
    // The second stem's track holds a plug-in that refuses to start (the edge fixture,
    // configuration byte 1), so its render fails after the first file.
    setupFixture(*app, d, "song_with_item");
    auto added = requireValue(d.execute({"track.add", j(R"({"name":"Refuses"})"), kTest}));
    const std::string refusing = added.find("track")->asString();
    auto fxArgs =
        json::Value::object({{"track", refusing}, {"plugin", "com.suppleaudio.test.edge"}});
    auto fx = requireValue(d.execute({"fx.add", fxArgs, kTest}));
    const auto fxId = model::Id::parse(fx.find("fx")->asString());
    REQUIRE(fxId);
    auto setup = requireValue(app->beginTransaction(kTest, "Refusing start"));
    const std::string hash = "sha256:" + std::string(64, '1');
    app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{{1, 0, 0, 0}}));
    app->txn().modify<model::FxInstance>(*fxId, [&](auto& value) {
        value.patch.reset();
        value.state = hash;
    });
    REQUIRE(app->commitTransaction(setup));
    auto started = requireValue(d.execute(
        {"render.stems", j(R"({"end_beat":4,"job":true,"pattern":"partial-{track}"})"), kTest}));
    auto args = json::Value::object({{"job", started.find("job")->asString()}, {"timeout_s", 30}});
    const auto done = run("job.wait", args);
    CHECK(done.find("status")->asString() == "failed");
    CHECK(done.find("error")->find("code")->asString() == "engine.start_failed");
    const json::Value* result = done.find("result");
    REQUIRE(result);
    const json::Value* files = result->find("files");
    REQUIRE(files);
    REQUIRE(files->size() == 1);
    const std::string path = files->at(0).find("path")->asString();
    CHECK(fs::exists(path));
    CHECK(path.find("Refuses") == std::string::npos);  // the first track's
    CHECK_FALSE(files->at(0).find("render")->asString().empty());
    CHECK(result->find("unfinished_task_files") == nullptr);
    // job.get answers the same.
    auto get = json::Value::object({{"job", args["job"]}});
    auto status = requireValue(d.execute({"job.get", get, kTest}));
    REQUIRE(status.find("result"));
    CHECK(*status.find("result") == *result);
}

TEST_CASE("offline render reports progress and honors cancellation between blocks") {
    Root root;
    auto app = makeApp(root.path);
    OfflineSettings settings;
    settings.endSeconds = 1.0;
    settings.progressFlag = std::make_shared<std::atomic<double>>(0.0);
    auto rendered = app->renderMix(settings);
    REQUIRE(rendered);
    CHECK(settings.progressFlag->load() == doctest::Approx(1.0));
    auto cancel = std::make_shared<std::atomic<bool>>(true);
    settings.cancelFlag = cancel;
    auto stopped = app->renderMix(settings);
    CHECK_FALSE(stopped);
    if (!stopped) CHECK(stopped.error().code == "job.cancelled");
}

TEST_CASE("render patterns cover the closed tokens, filters, empty separators and escapes") {
    RenderNames c;
    c.project = "Big Song";
    c.track = "Lead Vocal";
    c.folderPath = "Band/Vocals";
    c.region = "Verse";
    c.marker = "Start";
    c.item = "it_1";
    c.take = "Main";
    c.trackNumber = 4;
    c.regionNumber = 2;
    c.counter = 7;
    c.startBeats = 8;
    c.startSeconds = 4;
    c.sampleRate = 48000;
    c.bitDepth = 24;
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"{project}", "Big Song"},
        {"{track}", "Lead Vocal"},
        {"{track_number:02}", "04"},
        {"{folder_path}", "Band/Vocals"},
        {"{region}", "Verse"},
        {"{region_number:02}", "02"},
        {"{marker}", "Start"},
        {"{item}", "it_1"},
        {"{take}", "Main"},
        {"{start:beats}", "8"},
        {"{start:seconds}", "4"},
        {"{start:timecode}", "00-00-04"},
        {"{format}", "wav"},
        {"{sample_rate}", "48000"},
        {"{bit_depth}", "24"},
        {"{counter:03}", "007"},
        {"{track|lower}", "lead vocal"},
        {"{region|upper}", "VERSE"},
        {"{track|replace(\" \",\"_\")}", "Lead_Vocal"},
        {"{track|max(4)}", "Lead"},
    };
    for (const auto& [pattern, expected] : cases) {
        auto out = expandRenderName(pattern, c);
        INFO(pattern);
        REQUIRE(out);
        CHECK(*out == expected);
    }
    // Any name makes one file, and the same one on every platform.
    c.track = "AC/DC: take?";
    c.region = "Wait...";
    CHECK(expandRenderName("{track}", c).value() == "AC-DC- take-");
    CHECK(expandRenderName("{region}-{track_number}", c).value() == "Wait...-4");
    CHECK(expandRenderName("{region}/{region}", c).value() == "Wait/Wait");
    c.track = "Aux";
    CHECK(expandRenderName("{track}", c).value() == "Aux_");
    c.track = std::string(300, 'a');
    CHECK(expandRenderName("{track}/{track} mix", c).value() ==
          std::string(200, 'a') + "/" + std::string(200, 'a'));
    c.track = "\xc3\xa9\xc3\xa9\xc3\xa9";  // three é
    CHECK(expandRenderName("{track|max(2)}", c).value() == "\xc3\xa9\xc3\xa9");
    CHECK(expandRenderName("x-{marker}-y", RenderNames{}).value() == "x-y");
    CHECK_FALSE(expandRenderName("../escape", c));
    CHECK_FALSE(expandRenderName("a/../../escape", c));
    CHECK_FALSE(expandRenderName("/escape", c));
    CHECK_FALSE(expandRenderName("{unknown}", c));
    CHECK_FALSE(expandRenderName("{track|bogus}", c));
    CHECK(expandRenderName("{date:YYYY-MM-DD}", c)->size() == 10);
    CHECK(expandRenderName("{time:HH-mm-ss}", c)->size() == 8);
}

TEST_CASE_FIXTURE(AppRig, "render dry run rejects paths through symlinks outside renders") {
    fs::create_directories(app->rendersDir());
    fs::create_directory_symlink(root.path.parent_path(), app->rendersDir() / "escape");
    auto result =
        d.execute({"render.dry-run", j(R"({"end_beat":1,"pattern":"escape/out"})"), kTest});
    CHECK_FALSE(result);
    if (!result) CHECK(result.error().code == "render.path");
}

TEST_CASE_FIXTURE(AppRig, "render mix honors normalization and PCM export settings") {
    setupFixture(*app, d, "song_with_fx");
    auto render = d.execute({"render.mix", j(R"({"name":"mastered","end_beat":4,
        "sample_rate":44100,"channels":1,"bit_depth":16,
        "normalize":{"mode":"lufs_i","target":-20},"limit_true_peak_db":-1})"),
                             kTest});
    INFO((render ? std::string() : render.error().toString()));
    REQUIRE(render);
    auto audio = requireValue(audio::readAudio(render->find("path")->asString()));
    CHECK(audio.sampleRate == 44100);
    CHECK(audio.channelCount() == 1);
    const float* mono[] = {audio.channels[0].data()};
    auto report = requireValue(analysis::analyze({mono, static_cast<std::int64_t>(audio.frames()),
                                                  audio.sampleRate, analysis::Layout::Mono}));
    CHECK(report.loudness->integrated == doctest::Approx(-20).epsilon(0.04));
    CHECK(report.loudness->truePeak <= -0.9);
}

TEST_CASE("true peak limiting keeps distant audio at the normalization gain") {
    audio::AudioData original;
    original.sampleRate = 48000;
    original.channels.assign(1, std::vector<float>(96000));
    for (std::size_t i = 0; i < original.frames(); ++i)
        original.channels[0][i] = static_cast<float>(
            0.05 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(i) / 48000.0));
    original.channels[0][48000] = 1.0f;
    const auto normalized = [&](std::optional<double> ceiling) {
        audio::HeldAudio held(original);
        RenderSound sound;
        REQUIRE(copyFrames(held, sound.sink()));
        REQUIRE(sound.normalize(rs::NormalizeMode::LufsI, -20, false));
        if (ceiling) REQUIRE(sound.limitTruePeak(*ceiling));
        return requireValue(audio::readAll(sound));
    };
    const auto unlimited = normalized({}), limited = normalized(-1);
    const std::size_t late = 10000;
    CHECK(std::fabs(static_cast<double>(limited.channels[0][late])) >=
          0.8 * std::fabs(static_cast<double>(unlimited.channels[0][late])));
    const float* channels[] = {limited.channels[0].data()};
    auto report =
        requireValue(analysis::analyze({channels, static_cast<std::int64_t>(limited.frames()),
                                        limited.sampleRate, analysis::Layout::Mono}));
    CHECK(report.loudness->truePeak <= -0.95);
}

TEST_CASE_FIXTURE(AppRig,
                  "render.stems leaves out a channel that can produce no audio, and says why") {
    setupFixture(*app, d, "song_with_item");
    const auto fileCount = [](const json::Value& r) { return r.find("files")->asArray().size(); };
    const auto skippedReasons = [](const json::Value& r) {
        std::string out;
        if (const json::Value* skipped = r.find("skipped"))
            for (const auto& e : skipped->asArray())
                out += e.find("track")->asString() + ":" + e.find("reason")->asString() + " ";
        return out;
    };
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    const auto made =
        run("modulate", R"({"target": {"fx": "fx_1", "param": "gain"}, "source": "lfo"})");
    const std::string channel = made.find("channel")->asString();
    // By default the Modulators channel (a rack with only a Mod Out, nothing feeding it) is
    // left out, named with its reason, and the song's own track is rendered.
    const auto stems = run("render.stems", R"({"end_beat": 4, "pattern": "stem-{counter}"})");
    CHECK(skippedReasons(stems) == channel + ":no_audio ");
    CHECK(stems.find("skipped")->at(0).find("detail") != nullptr);
    CHECK(fileCount(stems) >= 1);
    // The skipped channel does not move the counter: the first file is stem-1.
    CHECK(stems.find("files")->at(0).find("path")->asString().find("stem-1.") != std::string::npos);
    // Named in tracks, it is rendered, whatever it holds.
    const auto named = run("render.stems", R"({"end_beat": 4, "tracks": [")" + channel + R"("]})");
    CHECK(fileCount(named) == 1);
    CHECK(skippedReasons(named).empty());
    // The dry run lists the skip without a path.
    const auto dry = run("render.dry-run", R"({"operation": "stems", "end_beat": 4})");
    bool listed = false;
    for (const auto& e : dry.find("files")->asArray())
        listed |= e.find("skip") && e.find("track") && e.find("track")->asString() == channel &&
                  e.find("reason")->asString() == "no_audio";
    CHECK(listed);
    // The Out that rack.add made stays silent: a control signal patched to it is still no
    // audio, so the channel is still left out; an audio signal patched to it makes it heard.
    const auto rack = made.find("rack")->asString();
    const auto drum = run("module.add", R"({"rack": ")" + rack + R"(", "type": "impact"})");
    const std::string id = drum.find("module")->asString();
    run("cable.add", R"({"from": ")" + id + R"(.env", "to": "mo_1.l"})");
    CHECK(skippedReasons(run("render.stems", R"({"end_beat": 4, "if_exists": "overwrite"})")) ==
          channel + ":no_audio ");
    run("cable.add", R"({"from": ")" + id + R"(.out", "to": "mo_1.l"})");
    CHECK(skippedReasons(run("render.stems", R"({"end_beat": 4, "if_exists": "overwrite"})"))
              .empty());
}

TEST_CASE_FIXTURE(AppRig, "a render that no file or disk can hold is refused before it starts") {
    setupFixture(*app, d, "song_with_item");
    const auto refused = [&](const char* command, const char* args) {
        return requireError(d.execute({command, j(args), kTest}));
    };
    // An AIFF counts its bytes in 32 bits; the same range fits a WAV.
    for (const char* command : {"render.mix", "render.dry-run"}) {
        const auto aiff = refused(command, R"({"end_beat":40000,"outputs":[{"format":"wav"},
            {"format":"aiff","bit_depth":24}]})");
        CHECK(aiff.code == "audio.encode");
        CHECK(aiff.path == "/args/outputs/1");
    }
    REQUIRE(d.execute({"render.dry-run", j(R"({"end_beat":40000})"), kTest}));
    // Hundreds of stems of 44 hours at 96 kHz: tens of terabytes.
    REQUIRE(d.execute({"track.add", j(R"({"name":"One"})"), kTest}));
    for (int i = 0; i < 300; ++i)
        REQUIRE(d.execute({"track.duplicate", j(R"({"tracks":["tr_1"]})"), kTest}));
    const char* stems = R"({"end_beat":316000,"sample_rate":96000,"pattern":"{counter}"})";
    const auto space = refused("render.stems", stems);
    CHECK(space.code == "render.space");
    CHECK(space.path == "/args/outputs");
    CHECK_FALSE(space.hint.empty());
    REQUIRE(d.execute({"render.dry-run",
                       j(R"({"operation":"stems","end_beat":316000,"sample_rate":96000,
                             "pattern":"{counter}"})"),
                       kTest}));
}
