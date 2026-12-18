// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/test/result.h>
#include <set>
#include "music_fixture.h"
#include "music_jobs.h"
#include "music_publish.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace engine_fixture;
namespace {
using Value = json::Value;
namespace fs = std::filesystem;
using namespace music_fixture;
constexpr auto kBell =
    R"json({"track":"tr_1","length":2,"seed":71,"source":"local x = knob('Decay',.25,.1,.8)\nlocal g=instrument('Glass',sine(pitch)*decay(x))\nplay(g,.25,'D5',1,.35,.2)"})json";
constexpr auto kItem = R"({"item":"it_1"})";

TEST_CASE("music: a take and its source survive revisions, with traceable dry notes") {
    Rig r;
    const auto start = r.app->head().version;
    auto made = r.run("music.write", kBell);
    CHECK(made["take"] == "tk_1");
    CHECK(r.app->head().version == start + 1);
    auto original = r.run("music.get", kItem);
    CHECK(original["name"] == "Glass");
    auto silent = r.run("music.check", R"({"item":"it_1","at":0.2})");
    CHECK(silent["active_count"].asInt() == 0);
    auto check = r.run("music.check", R"({"item":"it_1","at":0.5})");
    CHECK(check["active_count"].asInt() == 1);
    CHECK(check["active"].at(0).find("line")->asInt() == 3);
    CHECK(check["active"].at(0).find("pitch")->asInt() == 74);
    CHECK(check["active"].at(0).find("instrument")->asString() == "Glass");
    CHECK(check["seed"].asInt() == 71);
    auto preview = r.run("music.preview", R"({"item":"it_1","preview":false})");
    REQUIRE(preview["inline_audio"].size() == 1);
    CHECK(requireValue(sha256File(preview["path"].asString())) ==
          original["recipe"]["output_hash"]);
    CHECK(r.app->head().version == start + 1);
    auto next = r.run("music.write", R"({"item":"it_1","controls":{"Decay":0.6}})");
    CHECK(next["item"] == made["item"]);
    CHECK(next["take"] == "tk_2");
    auto regenerated = r.run("music.get", kItem);
    CHECK(regenerated["recipe"]["output_hash"] != original["recipe"]["output_hash"]);
    CHECK(regenerated["recipe"]["controls"].at(0).find("value")->asDouble() == .6);
    CHECK(r.app->head().version == start + 2);
    r.run("history.undo");
    CHECK(r.run("music.get", kItem) == original);
    r.run("history.redo");
    CHECK(r.run("music.get", kItem) == regenerated);
    r.run("music.detach", kItem);
    CHECK(requireError(r.call("music.get", kItem)).code == "music.missing");
    r.run("history.undo");
    CHECK(r.run("music.get", kItem) == regenerated);
}

TEST_CASE(
    "music: changing a voice preserves the heard window on both sides of a split and in loops") {
    Rig r;
    r.run("music.write", kBell);
    r.run("item.set", R"({"item":"it_1","length":8,"loop":true})");
    auto mix = [&](const char* name) {
        auto a = Value::object({{"name", name}, {"end_beat", 8}});
        auto result = requireValue(r.bus->execute({"render.mix", std::move(a), origin}));
        return requireValue(audio::readAudio(result["path"].asString())).channels;
    };
    const auto full = mix("before");
    CHECK(r.run("music.check", R"({"item":"it_1","at":6.5})")["active_count"].asInt() == 1);
    r.run("music.write", kItem);
    CHECK(mix("loop") == full);
    r.run("item.split", R"({"item":"it_1","at":0.5})");
    auto check = r.run("music.check", R"({"item":"it_2","at":0})");
    CHECK(check["position"].asDouble() == doctest::Approx(0));
    CHECK(check["length"].asDouble() == 2);
    CHECK(check["active_count"].asInt() == 1);
    CHECK(check["source_beat"].asDouble() == doctest::Approx(.5));
    CHECK(check["active"].at(0).find("beat")->asDouble() == .25);
    const auto split = mix("split");
    r.run("music.write", kItem);
    r.run("music.write", R"({"item":"it_2"})");
    CHECK(mix("split_again") == split);
    r.run("music.write", R"({"item":"it_2","controls":{"Decay":0.4}})");
    CHECK(mix("changed") != split);
    r.run("history.undo");
    CHECK(mix("undo") == split);
}
TEST_CASE("music: a split keeps its musical offset when the source tempo changes") {
    Rig r;
    SUBCASE("constant tempo") {}
    SUBCASE("the source starts in a ramp") {
        r.run("tempo.set", R"({"points":[{"beat":0,"bpm":120,"ramp":true},{"beat":9,"bpm":180}]})");
    }
    r.run(
        "music.write",
        R"json({"track":"tr_1","position":4,"source":"for i=0,3 do play(sine(pitch)*decay(.1),i,60+i*5,.9) end"})json");
    r.run("item.split", R"({"item":"it_1","at":6})");
    auto trace = [&] {
        auto result = r.run("music.check", R"({"item":"it_2","at":0.1})");
        REQUIRE(result["active_count"].asInt() == 1);
        CHECK(result["position"].asDouble() == doctest::Approx(4));
        CHECK(result["active"].at(0).find("pitch")->asInt() == 70);
    };
    trace();
    r.run("tempo.set", R"({"points":[{"beat":0,"bpm":60}]})");
    trace();
    auto made = r.run("music.write", R"({"item":"it_2"})");
    auto* take = r.app->head().takes.find(*model::Id::parse(made["take"].asString()));
    REQUIRE(take != nullptr);
    CHECK(take->startOffset == doctest::Approx(2));
    trace();
}

TEST_CASE("music: a new track is atomic and a traced event can be heard alone") {
    Rig r;
    auto args = requireValue(json::parse(kBell));
    args.asObject().erase("track");
    args["new_track"] = true;
    auto added = requireValue(r.bus->execute({"music.write", args, origin}));
    CHECK(added["track"] == "tr_2");
    auto check = r.run("music.check", R"({"item":"it_1","at":0.5,"outline":true})");
    CHECK(check["outline"].at(0) == check["active"].at(0));
    auto event = r.run("music.preview",
                       R"({"item":"it_1","event":1,"preview":false,"include_audio":false})");
    CHECK(event["solo"] == check["active"].at(0));
    CHECK(event["frames"].asInt() == 24000);
    CHECK(requireError(r.call("music.preview", R"({"item":"it_1","event":2})")).code ==
          "music.event");
    r.run("history.undo");
    CHECK(r.app->head().items.empty());
    CHECK_FALSE(r.app->head().tracks.find(*model::Id::parse("tr_2")));
}

TEST_CASE("music: a piano-roll split and its loop keep the correct source beats") {
    Rig r;
    r.run("music.write",
          R"json({"track":"tr_1","source":"note(0,60,.5) note(1,64,1)","length":2})json");
    r.run("item.set", R"({"item":"it_1","length":6,"loop":true})");
    r.run("item.split", R"({"item":"it_1","at":1.25})");
    r.run("music.write", R"({"item":"it_2"})");
    auto check = r.run("music.check", R"({"item":"it_2","at":2})");
    REQUIRE(check["active_count"].asInt() == 1);
    CHECK(check["active"].at(0).find("pitch")->asInt() == 64);
    CHECK(check["source_beat"].asDouble() == doctest::Approx(1.25));
    CHECK(r.app->head().takes.find(*model::Id::parse("tk_3"))->startOffset == 1.25);
}

TEST_CASE("music: invalid or conflicting material does not change the session") {
    Rig r;
    const auto snapshot = r.app->head().version;
    for (auto text : {R"({"source":"x=1"})", R"({"track":"tr_1","source":"while true do end"})",
                      R"json({"track":"tr_1","source":"emit(t/t,0,1)"})json",
                      R"json({"track":"tr_1","position":0,"bar":1,"source":"note(0,60,1)"})json",
                      R"json({"track":"tr_0","source":"note(0,60,1)"})json",
                      R"json({"track":"tr_1","source":"note(0,60,1)","controls":{"a":1}})json"}) {
        CAPTURE(text);
        auto error = requireError(r.call("music.write", text));
        CHECK_FALSE(error.hint.empty());
        CHECK(r.app->head().version == snapshot);
    }
    r.run("music.write", kBell);
    r.run("item.set", R"({"item":"it_1","locked":true})");
    CHECK(requireError(r.call("music.write", kItem)).code == "item.locked");
    CHECK(requireError(r.call("music.detach", kItem)).code == "item.locked");
    r.run("item.set", R"({"item":"it_1","locked":false})");
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK(requireError(r.call("music.write", kItem)).code == "track.frozen");
    CHECK(requireError(r.call("music.detach", kItem)).code == "track.frozen");
    CHECK(r.run("music.check", kItem)["events"].asInt() == 1);
}

TEST_CASE("music: existing files are never overwritten and wrong bytes cannot enter the model") {
    Rig r;
    auto preview = r.run("music.preview", R"json({"source":"emit(t,0,1)","preview":false})json");
    auto hash = requireValue(sha256File(preview["path"].asString()));
    const auto conflict = r.app->mediaDir() / ("music-" + hash.substr(7) + ".wav");
    REQUIRE(writeFileAtomic(conflict, "preserve"));
    const auto before = r.app->head().version;
    CHECK_FALSE(r.call("music.write", R"json({"source":"emit(t,0,1)","track":"tr_1"})json"));
    CHECK(r.app->head().version == before);
    CHECK(requireValue(readTextFile(conflict)) == "preserve");
    CHECK(r.app->head().items.empty());
}

TEST_CASE("music: in-memory preview uses the audition bus and honours a later Stop") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual, .captureFrames = 4096});
    Rig r;
    constexpr auto audition =
        R"json({"source":"play(sine(pitch)*decay(.2),0,'A4',1)","play":true})json";
    CHECK(requireError(r.call("music.preview", audition)).code == "engine.stopped");
    REQUIRE(r.app->startEngine(backend, {.sampleRate = 44100, .blockSize = 256},
                               {.anticipative = false}));
    const auto old = r.app->head().version;
    const auto dir = r.app->rendersDir() / "auditions";
    auto result = r.run("music.preview", audition);
    CHECK_FALSE(result.find("path"));
    CHECK_FALSE(result.find("inline_audio"));
    CHECK(result["audition"].asString().starts_with("music:"));
    CHECK(r.app->auditionStatus().playing);
    CHECK(result["audition"].asString() == r.app->auditionStatus().path);
    backend.run(6);
    r.app->tick();
    CHECK(r.app->auditionStatus().position > 0);
    auto sound = backend.capture();
    REQUIRE(!sound.channels.empty());
    CHECK(*std::max_element(sound.channels[0].begin(), sound.channels[0].end()) > .1f);
    auto args = requireValue(json::parse(audition));
    args["job"] = true;
    auto job = requireValue(r.bus->execute({"music.preview", args, origin}));
    r.run("audition.stop");
    auto finished = r.run("job.wait", json::writeCompact(job));
    CHECK(finished["status"] == "failed");
    CHECK(finished["error"]["code"] == "music.superseded");
    CHECK_FALSE(r.app->auditionStatus().playing);
    CHECK(r.app->head().version == old);
    CHECK_FALSE(fs::exists(dir));
    r.app->stopEngine();
}

TEST_CASE("music: a failed check job keeps the editor's source location") {
    Rig r;
    auto job = r.run("music.check", R"json({"job":true,"source":"\n\nwhile true do end"})json");
    auto status = r.run("job.wait", json::writeCompact(job));
    CHECK(status["status"] == "failed");
    CHECK(status["error"]["line"].asInt() == 3);
}

TEST_CASE("music: a check or preview job can opt into a larger profile, writes cannot") {
    Rig r;
    // 260 s at the default 120 BPM and 48 kHz: past the 12000000-frame item.
    constexpr auto kLong = R"json({"source":"play(sine(pitch)*decay(.2),0,'A4',1)",)json"
                           R"json("length":520,"preview":false,"job":true)json";
    const auto args = [&](std::string_view extra) {
        return std::string(kLong) + std::string(extra) + "}";
    };
    const auto wait = [&](const Value& job) { return r.run("job.wait", json::writeCompact(job)); };
    // The default is unchanged, and naming it needs no job.
    auto plain = wait(r.run("music.preview", args("")));
    CHECK(plain["status"] == "failed");
    CHECK(plain["error"]["code"] == "music.length");
    auto named = wait(r.run("music.preview", args(R"(,"profile":"interactive")")));
    CHECK(named["error"]["code"] == "music.length");
    CHECK(
        r.call("music.check", R"json({"source":"emit(sine(220),0,1)","profile":"interactive"})json")
            .ok());
    auto background = wait(r.run("music.preview", args(R"(,"profile":"background")")));
    CHECK(background["status"] == "failed");
    CHECK(background["error"]["code"] == "music.length");
    auto extended = wait(r.run("music.preview", args(R"(,"profile":"extended")")));
    REQUIRE(extended["status"] == "done");
    CHECK(extended["result"]["frames"].asInt() == 12480000);
    CHECK(extended["result"]["seconds"].asDouble() == 260);
    auto checked = wait(
        r.run("music.check",
              R"json({"source":"play(sine(pitch)*decay(.2),0,'A4',1)","length":520,"job":true,)json"
              R"json("profile":"extended"})json"));
    REQUIRE(checked["status"] == "done");
    // The check still reports what an interactive write could render.
    CHECK(checked["result"]["renderable"] == false);
    // ...and that a write job under its profile renders it (ADR-0154).
    CHECK(checked["result"]["profile_renderable"] == true);
    CHECK(checked["result"]["profile_render_budget"].asInt() == 64000000000LL);
    CHECK_FALSE(checked["result"].find("profile_refusal"));
    // ...and why, under the profile it echoes.
    CHECK(checked["result"]["profile"] == "extended");
    CHECK(checked["result"]["refusal"]["code"] == "music.length");
    CHECK(checked["result"]["refusal"]["message"].asString().find("12000000") != std::string::npos);
    CHECK_FALSE(checked["result"]["refusal"]["hint"].asString().empty());

    // More Lua than Interactive allows: a background check accepts the score
    // but does not call it renderable, and a write still refuses it.
    constexpr auto kBusy =
        R"json("source":"local n=0 for i=1,3000000 do n=n+i end emit(sine(220),0,1)")json";
    const auto busy = [&](std::string_view extra) {
        return "{" + std::string(kBusy) + std::string(extra) + "}";
    };
    CHECK(requireError(r.call("music.check", busy(""))).code == "music.limit");
    auto heavy = wait(r.run("music.check", busy(R"(,"job":true,"profile":"background")")));
    REQUIRE(heavy["status"] == "done");
    CHECK(heavy["result"]["renderable"] == false);
    CHECK(heavy["result"]["profile"] == "background");
    CHECK(heavy["result"]["profile_renderable"] == true);
    CHECK(heavy["result"]["profile_render_budget"].asInt() == 16000000000LL);
    auto& lua = heavy["result"]["refusal"];
    CHECK(lua["code"] == "music.limit");
    CHECK_FALSE(lua["message"].asString().empty());
    CHECK_FALSE(lua["hint"].asString().empty());
    auto light = wait(r.run(
        "music.check",
        R"json({"source":"local x=buffer.ones(2) emit(sine(220),0,1)","job":true,"profile":"background"})json"));
    REQUIRE(light["status"] == "done");
    CHECK(light["result"]["renderable"] == true);
    CHECK(light["result"]["profile"] == "background");
    CHECK_FALSE(light["result"].find("refusal"));
    CHECK(light["result"]["buffers"]["work_limit"].asInt() == 12000000000LL);
    CHECK(light["result"]["buffers"]["memory_limit"].asInt() == 512 * 1024 * 1024);
    CHECK(requireError(r.call("music.write", busy(R"(,"track":"tr_1")"))).code == "music.limit");

    // Over the interactive render work, which a check evaluates anyway: the
    // refusal names the write's error and the busiest voice's line.
    constexpr auto kWork =
        R"json("source":"for i=0,63 do\nplay(sine(pitch)*sine(3)*decay(9),0,'A4',200)\nend","length":200)json";
    const auto work = [&](std::string_view extra) {
        return "{" + std::string(kWork) + std::string(extra) + "}";
    };
    auto quick = requireValue(r.call("music.check", work("")));
    CHECK(quick["renderable"] == false);
    // An interactive check's reply is unchanged: no profile and no refusal.
    CHECK_FALSE(quick.find("profile"));
    CHECK_FALSE(quick.find("refusal"));
    REQUIRE(quick["node_samples"].asInt() > quick["render_budget"].asInt());
    auto costly = wait(r.run("music.check", work(R"(,"job":true,"profile":"background")")));
    REQUIRE(costly["status"] == "done");
    CHECK(costly["result"]["renderable"] == false);
    CHECK(costly["result"]["node_samples"] == quick["node_samples"]);
    auto& budget = costly["result"]["refusal"];
    CHECK(budget["code"] == "music.limit");
    CHECK(budget["message"].asString().find("800000000") != std::string::npos);
    CHECK(budget["line"].asInt() == 2);
    CHECK_FALSE(budget["hint"].asString().empty());
    CHECK(requireError(r.call("music.write", work(R"(,"track":"tr_1")"))).code == "music.limit");

    // A report with no notes is checked but has nothing to render.
    auto analysis = wait(r.run(
        "music.check", R"json({"source":"report('x',1)","job":true,"profile":"extended"})json"));
    REQUIRE(analysis["status"] == "done");
    CHECK(analysis["result"]["renderable"] == false);
    CHECK(analysis["result"]["refusal"]["code"] == "music.empty");
    CHECK(analysis["result"]["profile_renderable"] == false);
    CHECK(analysis["result"]["profile_refusal"]["code"] == "music.empty");
    CHECK_FALSE(quick.find("profile_renderable"));

    // A larger profile needs a job, and does not apply to a mix preview or a
    // lane (always mixed, and written by music.automate under Interactive).
    CHECK(requireError(r.call("music.preview",
                              R"json({"source":"emit(sine(220),0,1)","profile":"extended"})json"))
              .code == "music.profile");
    CHECK(
        requireError(r.call("music.preview",
                            R"json({"track":"tr_1","source":"emit(sine(220),0,1)","mix":true,)json"
                            R"json("profile":"background","job":true})json"))
            .code == "music.profile");
    for (const auto* command : {"music.preview", "music.check"})
        CHECK(requireError(r.call(command,
                                  R"json({"env":"en_1","source":"curve(0,0)","length":4,)json"
                                  R"json("profile":"background","job":true})json"))
                  .code == "music.profile");
    CHECK(requireError(r.call("music.write",
                              R"json({"track":"tr_1","source":"emit(sine(220),0,1)",)json"
                              R"json("profile":"extended"})json"))
              .code == "music.profile");
    CHECK(requireError(r.call("music.automate",
                              R"json({"env":"en_1","source":"curve(0,0)","length":4,)json"
                              R"json("profile":"background","job":true})json"))
              .code == "command.invalid_args");
    const auto invalid = requireError(
        r.call("music.check", R"json({"source":"emit(sine(220),0,1)","profile":"fast"})json"));
    CHECK(invalid.code == "command.invalid_args");
    REQUIRE_FALSE(invalid.details.empty());
    CHECK(invalid.details.front().code == "schema.enum");
}

TEST_CASE("music: a write job records a larger profile, and the item regenerates under it") {
    Rig r;
    const auto wait = [&](const Value& job) {
        auto done = r.run("job.wait", json::writeCompact(job));
        REQUIRE_MESSAGE(done["status"] == "done", json::writeCompact(done));
        return done["result"];
    };
    // More Lua than Interactive allows.
    constexpr auto kBusy =
        R"json("source":"local n=0 for i=1,3000000 do n=n+i end play(sine(pitch)*decay(.2),0,'A4',1)")json";
    const auto busy = [&](std::string_view extra) {
        return "{" + std::string(kBusy) + std::string(extra) + "}";
    };
    // An interactive write is unchanged: it refuses the score, and records no profile.
    CHECK(requireError(r.call("music.write", busy(R"(,"track":"tr_1")"))).code == "music.limit");
    auto plain = r.run("music.write",
                       R"json({"track":"tr_1","position":8,"source":"emit(sine(220),0,1)"})json");
    auto plainGot = r.run("music.get", R"json({"item":")json" + plain["item"].asString() + "\"}");
    CHECK_FALSE(plainGot["recipe"].find("profile"));

    auto first =
        wait(r.run("music.write", busy(R"(,"track":"tr_1","job":true,"profile":"background")")));
    const auto item = first["item"].asString();
    const auto ref = R"json({"item":")json" + item + "\"";
    auto got = r.run("music.get", ref + "}");
    CHECK(got["recipe"]["profile"] == "background");
    const auto hash = got["recipe_hash"].asString();
    auto listed = r.run("music.list");
    bool found = false;
    for (auto& row : listed["scores"].asArray())
        if (row["item"] == item) {
            found = true;
            CHECK(row["profile"] == "background");
        } else
            CHECK_FALSE(row.find("profile"));
    CHECK(found);

    // A check of the item without a profile stays interactive; with one it describes a write job.
    CHECK(requireError(r.call("music.check", ref + "}")).code == "music.limit");
    auto checked = wait(r.run("music.check", ref + R"(,"job":true,"profile":"background"})"));
    CHECK(checked["renderable"] == false);
    CHECK(checked["profile_renderable"] == true);

    // Regenerating keeps the saved profile, which needs a job.
    auto sync = requireError(r.call("music.write", ref + R"(,"seed":3})"));
    CHECK(sync.code == "music.profile");
    CHECK(sync.path == "/args/item");
    CHECK(sync.message.find("background") != std::string::npos);
    CHECK_FALSE(sync.hint.empty());
    auto second = wait(r.run("music.write", ref + R"(,"seed":3,"job":true})"));
    CHECK(second["item"] == item);
    CHECK(second["take"] != first["take"]);
    got = r.run("music.get", ref + "}");
    CHECK(got["recipe"]["profile"] == "background");
    CHECK(got["recipe"]["seed"] == 3);
    // Naming interactive writes under its limits instead, which refuse this score.
    CHECK(requireError(r.call("music.write", ref + R"(,"profile":"interactive"})")).code ==
          "music.limit");
    // An extended write of the item records the new profile.
    wait(r.run("music.write", ref + R"(,"job":true,"profile":"extended"})"));
    CHECK(r.run("music.get", ref + "}")["recipe"]["profile"] == "extended");

    // A stale guard covers the profile too: the hash read before has changed.
    CHECK(
        requireError(r.call("music.write", ref + R"(,"job":true,"expect_hash":")" + hash + R"("})"))
            .code == "music.stale");

    // music.revise keeps each score's profile and needs a job for a larger one.
    got = r.run("music.get", ref + "}");
    const auto revise = [&](std::string_view extra) {
        return R"json({"scores":[{"item":")json" + item + R"json(","expect_hash":")json" +
               got["recipe_hash"].asString() +
               R"json("}],"patch":[{"old":"decay(.2)","new":"decay(.3)"}])json" +
               std::string(extra) + "}";
    };
    auto refused = r.run("music.revise", revise(""));
    CHECK(refused["ready"] == false);
    Value row = refused["scores"].at(0);
    CHECK(row["error"]["code"] == "music.profile");
    CHECK(row["error"]["path"] == "/scores/0/item");
    auto dry = wait(r.run("music.revise", revise(R"(,"job":true)")));
    CHECK(dry["ready"] == true);
    row = dry["scores"].at(0);
    CHECK(row["profile"] == "extended");
    auto revised = wait(r.run("music.revise", revise(R"(,"job":true,"dry_run":false)")));
    CHECK(revised["written"] == 1);
    got = r.run("music.get", ref + "}");
    CHECK(got["recipe"]["profile"] == "extended");
    CHECK(got["recipe"]["source"].asString().find("decay(.3)") != std::string::npos);
    row = revised["scores"].at(0);
    CHECK(got["recipe_hash"] == row["recipe_hash"]);
}

TEST_CASE("music: a staged take keeps a larger profile's pool share narrowed to its WAV") {
    Rig r;
    engine::music_code::Request work;
    work.snapshot = r.app->view();
    time::TimeMap tempo;
    for (const auto profile :
         {music::Profile::Interactive, music::Profile::Background, music::Profile::Extended}) {
        CAPTURE(music::profileName(profile));
        music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
        context.profile = profile;
        std::optional<music::Program> program =
            requireValue(music::compile("play(sine(pitch)*decay(.2),0,'A4',1)\n", context));
        auto staged = requireValue(engine::music_code::stageTake(work, *program, {}));
        REQUIRE(staged.edit.audio);
        REQUIRE(staged.bytes().size() > 96000 * 8);
        CHECK(staged.bytes().size() < engine::music_code::publicationMemory(96000));
        CHECK_FALSE(staged.samples);
        // The program's evaluation is gone; the WAV stays charged until the
        // take is published, and a copy shares the one hold.
        program.reset();
        if (profile == music::Profile::Interactive)
            CHECK(staged.hold.bytes() == 0);
        else
            CHECK(staged.hold.bytes() == staged.bytes().size());
        const auto copy = staged;
        CHECK(copy.bytes().data() == staged.bytes().data());
        CHECK(copy.hold.bytes() == staged.hold.bytes());
    }
    // Float output, interleaved payload, writer buffer and returned file.
    CHECK(engine::music_code::publicationMemory(57600000) ==
          4 * (std::size_t{57600000} * 8 + 4096));
}

TEST_CASE("music: a take saved under a profile this build does not know still plays") {
    Rig r;
    auto written = r.run("music.write", kBell);
    const auto item = written["item"].asString(), take = written["take"].asString();
    // As a later build might write it.
    auto open = requireValue(r.app->beginTransaction(origin, "Later build"));
    r.app->txn().modify<model::Take>(*model::Id::parse(take),
                                     [](model::Take& t) { t.music->profile = "overnight"; });
    REQUIRE(r.app->commitTransaction(open));
    const auto ref = R"json({"item":")json" + item + "\"";
    CHECK(r.run("music.get", ref + "}")["recipe"]["profile"] == "overnight");
    auto refused = requireError(r.call("music.write", ref + R"(,"job":true})"));
    CHECK(refused.code == "music.profile");
    CHECK(refused.path == "/args/item");
    // Naming a profile this build knows regenerates it.
    auto again = r.run("music.write", ref + R"(,"profile":"interactive"})");
    CHECK(r.run("music.get", ref + "}")["recipe"].find("profile") == nullptr);
    CHECK(again["take"] != take);
}

TEST_CASE("music: jobs on different tracks survive a fader move and one another") {
    music_fixture::PendingJobs queued{2};
    Rig r(queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    r.run("track.add", R"({"name":"More bells"})");
    std::vector<std::string> jobs;
    for (auto track : {"tr_1", "tr_2"}) {
        auto args = requireValue(json::parse(kBell));
        args["track"] = track;
        args["job"] = true;
        auto job = requireValue(r.bus->execute({"music.write", args, origin}));
        jobs.push_back(job["job"].asString());
    }
    r.run("track.set", R"({"track":"tr_1","volume_db":-6})");
    hold.finish();
    r.bus->flushJobEvents();
    for (auto& id : jobs) {
        auto state = requireValue(r.bus->jobs().status(id));
        INFO(json::writeCompact(state));
        CHECK(state["status"] == "done");
    }
    CHECK(r.app->head().items.size() == 2);
}

TEST_CASE("music: a queued performance publishes once, never after cancellation or a stale edit") {
    for (int which = 0; which < 4; ++which) {
        CAPTURE(which);
        music_fixture::PendingJobs queued;
        Rig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        auto args = requireValue(json::parse(kBell));
        args["job"] = true;
        auto result = requireValue(r.bus->execute({"music.write", args, origin}));
        const auto job = result["job"].asString();
        hold.finish();
        if (which == 1) REQUIRE(r.bus->jobs().cancel(job));
        if (which == 2) r.run("tempo.set", R"({"points":[{"beat":0,"bpm":117}]})");
        if (which == 3) r.run("branch.create", R"({"name":"fork","switch":true})");
        r.bus->flushJobEvents();
        auto state = requireValue(r.bus->jobs().status(job));
        if (!which) {
            REQUIRE(state["status"] == "done");
            CHECK(r.run("music.get", kItem)["name"] == "Glass");
        } else {
            CHECK(state["status"] == (which == 1 ? "cancelled" : "failed"));
            if (which != 1) CHECK(state["error"]["code"] == "music.stale");
            CHECK(r.app->head().items.empty());
            CHECK((!fs::exists(r.app->mediaDir()) || fs::is_empty(r.app->mediaDir())));
        }
    }
}
TEST_CASE("music material: listen to a note without creating a take and use it in MIDI") {
    Rig r;
    r.run("music.write", R"json({"track":"tr_1","source":"play(sine(pitch),0,'A3',2)"})json");
    auto args = Value::object({{"input", "it_1"}, {"source", "report('First',pitches(.02))"}});
    auto info = r.run("music.check", json::writeCompact(args));
    CHECK(info["kind"] == "analysis");
    CHECK_FALSE(info["renderable"].asBool());
    CHECK(info["events"].asInt() == 0);
    REQUIRE(info["report"]["First"].size() == 1);
    CHECK(info["report"]["First"].at(0).find("key")->asInt() == 57);
    CHECK(r.app->head().items.size() == 1);
    args["track"] = "tr_1";
    CHECK(requireError(r.call("music.write", json::writeCompact(args))).code == "music.empty");
    args["source"] = "note(0,pitches(.02)[1].key+12,1)";
    auto item = r.run("music.write", json::writeCompact(args));
    CHECK(item["kind"] == "midi");
    auto inspect = Value::object({{"item", item["item"]}, {"outline", true}});
    auto notes = r.run("music.check", json::writeCompact(inspect));
    REQUIRE(notes["outline"].size() == 1);
    CHECK(notes["outline"].at(0).find("pitch")->asInt() == 69);
}

TEST_CASE("music material: one trimmed source window can be played, measured, reused or replaced") {
    Rig r;
    r.run("music.write", R"json({"track":"tr_1","source":"emit(.3,0,1,1) emit(.7,1,1,1)"})json");
    auto original = r.run("music.get", kItem);
    r.run("item.split", R"({"item":"it_1","at":1})");
    const auto listen =
        R"json({"input":"it_2","source":"assert(input_seconds==1.5) emit(sample(t),0,2,1)","preview":false})json";
    auto result = r.run("music.preview", listen);
    CHECK(result["input"]["hash"] == original["recipe"]["output_hash"]);
    CHECK(result["input"]["first_frame"].asInt() == 24000);
    CHECK(result["input"]["frames"].asInt() == 72000);
    CHECK(result["input"]["sample_rate"].asDouble() == 48000);
    const auto material = requireValue(audio::readAudio(result["path"].asString()));
    CHECK(material.channels[0][300] == .7f);
    CHECK(material.channels[1][25500] == 0);
    auto args = requireValue(json::parse(listen));
    args.asObject().erase("preview");
    args["new_track"] = true;
    const auto v = requireValue(r.bus->execute({"music.write", args, origin}));
    auto what = Value::object({{"item", *v.find("item")}});
    auto saved = r.run("music.get", json::writeCompact(what));
    auto input = saved["recipe"]["input"];
    CHECK(input["first_frame"].asInt() == 24000);
    CHECK_FALSE(input.find("path"));
    auto preview = [&](Value a) {
        a["preview"] = false;
        auto played = r.run("music.preview", json::writeCompact(a));
        return requireValue(sha256File(played["path"].asString()));
    };
    // Neither moving nor regenerating the recording changes what was bound.
    r.run("music.write", R"json({"item":"it_2","source":"emit(.1,0,4)"})json");
    CHECK(preview(what) == saved["recipe"]["output_hash"].asString());
    args["input"] = "saved:" + saved["take"].asString();
    args.asObject().erase("new_track");
    CHECK(preview(args) == saved["recipe"]["output_hash"].asString());
    args["input"] = "it_2";
    CHECK(preview(args) != saved["recipe"]["output_hash"].asString());
    what["input"] = "none";
    what["source"] = "emit(sample(t),0,1)";
    CHECK(requireError(r.call("music.preview", json::writeCompact(what))).code == "music.input");
    what["source"] = "note(0,62,1)";
    r.run("music.write", json::writeCompact(what));
    CHECK_FALSE(r.run("music.get", R"({"item":"it_3"})")["recipe"].find("input"));
}

TEST_CASE("music material: a source crossing a repeat keeps the start of the recording") {
    Rig r;
    r.run(
        "music.write",
        R"json({"track":"tr_1","source":"emit(.12,0,1,1) emit(.25,1,1,1) emit(.5,2,1,1) emit(.75,3,1,1)"})json");
    r.run("item.set", R"({"item":"it_1","loop":true,"length":12})");
    r.run("item.split", R"({"item":"it_1","at":3})");
    std::int64_t size = 96000;
    SUBCASE("a whole rotated pass") {}
    SUBCASE("a slice straddling the end") {
        r.run("item.set", R"({"item":"it_2","length":1.5})");
        size = 36000;
    }
    const auto score =
        R"json({"input":"it_2","source":"emit(sample(t),0,4,1)","preview":false})json";
    auto result = r.run("music.preview", score);
    CHECK(result["input"]["first_frame"].asInt() == 72000);
    CHECK(result["input"]["frames"].asInt() == size);
    CHECK(result["input"]["wrap"].asBool());
    auto audio = requireValue(audio::readAudio(result["path"].asString()));
    CHECK(audio.channels[0][500] == .75f);
    CHECK(audio.channels[0][24500] == .12f);
    CHECK(audio.channels[0][50000] == (size == 36000 ? 0.f : .25f));
    r.run("music.write",
          R"json({"track":"tr_1","input":"it_2","source":"emit(sample(t),0,4,1)"})json");
    auto again = r.run("music.preview", R"({"item":"it_3","preview":false})");
    CHECK(again["path"] == result["path"]);
}

TEST_CASE("music material: transients drive an editable part after the recording is gone") {
    Rig r;
    auto a = r.run(
        "music.write",
        R"json({"track":"tr_1","source":"local h=noise()*decay(.006) emit(h,.25,.25,.3) emit(h,1.25,.25,.8)"})json");
    auto args = Value::object({{"input", "it_1"}, {"source", R"(
        for i,hit in ipairs(hits(.5)) do
            local rms, peak = level(hit.seconds, .02)
            assert(rms>0 and peak>=rms)
            note(hit.beat,56+i,.2,math.floor(100*hit.strength))
        end)"}});
    CHECK(r.run("music.check", json::writeCompact(args))["input"]["hits"].asInt() == 2);
    args["new_track"] = true;
    r.run("music.write", json::writeCompact(args));
    constexpr auto part = R"({"item":"it_2"})";
    auto notes = r.run("midi.notes", part);
    CHECK(notes["notes"].size() == 2);
    auto saved = r.run("music.get", part);
    const auto src = *model::Id::parse(a["source"].asString());
    const auto file = r.app->mediaDir() / r.app->head().media.find(src)->path;
    const auto bytes = requireValue(readFile(file));
    REQUIRE(writeFileAtomic(file, "not the recording"));
    CHECK(requireError(r.call("music.write", part)).code == "music.input");
    CHECK(r.run("music.get", part) == saved);
    REQUIRE(fs::remove(file));
    CHECK(requireError(r.call("music.check", part)).code == "music.input");
    CHECK(r.run("midi.notes", part) == notes);
    REQUIRE(writeFileAtomic(file, bytes));
    r.run("music.write", part);
    CHECK(r.run("music.get", part)["recipe"] == saved["recipe"]);
    CHECK(requireError(
              r.call("music.preview", R"json({"input":"it_2","source":"emit(sample(t),0,1)"})json"))
              .code == "music.input");
    CHECK(requireError(
              r.call("music.check", R"json({"input":"../raw.wav","source":"note(0,60,1)"})json"))
              .code == "music.input");
}

TEST_CASE("music material: a background write cannot adopt an input trimmed under it") {
    music_fixture::PendingJobs queued;
    Rig r(queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    r.run("music.write", kBell);
    auto job = r.run(
        "music.write",
        R"json({"input":"it_1","source":"emit(sample(t),0,2)","new_track":true,"job":true})json");
    hold.finish();
    r.run("item.set", R"({"item":"it_1","length":1})");
    auto result = r.run("job.wait", json::writeCompact(job));
    CHECK(result["status"] == "failed");
    CHECK(result["error"]["code"] == "music.stale");
    CHECK(r.app->head().items.size() == 1);
}

TEST_CASE("music automation: the mix dips inside a gesture and undo recovers every sample") {
    Rig r;
    r.run("music.write",
          R"json({"track":"tr_1","length":8,"source":"emit(sine(220),0,8,.1)"})json");
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-3}]})");
    auto mix = [&](const char* name) {
        auto a = Value::object({{"name", name}, {"end_beat", 8}});
        auto result = requireValue(r.bus->execute({"render.mix", std::move(a), origin}));
        return requireValue(audio::readAudio(result["path"].asString())).channels;
    };
    const auto before = mix("straight");
    auto args = Value::object(
        {{"env", "en_1"}, {"position", 2.0}, {"length", 4}, {"source", R"lua(curve(0,base(0),"slow")
curve(1, -15, "square")
curve(3, -15,"bezier",-.5)
curve(beats,base(beats)))lua"}});
    args["at"] = .5;
    auto trace = r.run("music.check", json::writeCompact(args));
    CHECK(trace["kind"] == "automation");
    CHECK(trace["lane"]["unit"] == "dB");
    CHECK_FALSE(trace["lane"]["covers"].asBool());
    CHECK(trace["at"]["line"].asInt() == 1);
    CHECK(trace["at"]["value"].asDouble() == doctest::Approx(-9));
    CHECK(trace["points"].at(2).find("tension")->asDouble() == -.5);
    CHECK_FALSE(trace.find("blocked"));
    args.asObject().erase("at");
    const auto version = r.app->head().version;
    auto preview = args;
    preview["preview"] = false;
    preview["include_audio"] = false;
    auto heard = r.run("music.preview", json::writeCompact(preview));
    REQUIRE(heard["mix"].asBool());
    CHECK(heard["frames"].asInt() == 96000);
    CHECK(r.app->head().version == version);
    CHECK(r.app->view().autoItems.empty());
    const auto made = r.run("music.automate", json::writeCompact(args));
    auto written = r.run("render.mix", R"({"name":"comparison","start_beat":2,"end_beat":6})");
    CHECK(requireValue(audio::readAudio(heard["path"].asString())).channels ==
          requireValue(audio::readAudio(written["path"].asString())).channels);
    CHECK(made.find("kind")->asString() == "automation");
    const auto after = mix("gesture");
    REQUIRE(after.size() == 2);
    REQUIRE(after[0].size() >= 192000);
    auto energy = [](const auto& samples, int beat) {
        double sum = 0.;
        for (int i = 0; i < 12000; ++i) {
            const auto s = static_cast<double>(samples[0][beat * 24000 + 6000 + i]);
            sum += s * s;
        }
        return sum;
    };
    CHECK(energy(before, 4) > .1);
    CHECK(energy(after, 4) < energy(before, 4) * .08);
    CHECK(energy(after, 4) > energy(before, 4) * .045);
    for (int beat : {0, 1, 6, 7})
        CHECK(energy(after, beat) == doctest::Approx(energy(before, beat)));
    r.run("history.undo");
    CHECK(mix("undone") == before);
    r.run("history.redo");
    CHECK(mix("redone") == after);
    r.run("autoitem.remove", R"({"item":"ai_1"})");
    CHECK(mix("removed") == before);
}

TEST_CASE("music automation: a ramp across a blank span needs permission and keeps its points") {
    Rig r;
    r.run(
        "env.add",
        R"({"track":"tr_1","param":"pan","points":[{"beat":0,"value":-75},{"beat":12,"value":75}]})");
    auto args = Value::object(
        {{"env", "en_1"},
         {"position", 4},
         {"length", 4},
         {"source", "assert(target_unit=='%') curve(0,base(0)) curve(beats,base(beats))"}});
    auto info = r.run("music.check", json::writeCompact(args));
    CHECK(info["blocked"]["code"] == "music.cover");
    CHECK(info["lane"]["start"].asDouble() == doctest::Approx(-25));
    CHECK(info["lane"]["end"].asDouble() == doctest::Approx(25));
    CHECK(requireError(r.call("music.automate", json::writeCompact(args))).code == "music.cover");
    args["cover"] = true;
    auto inserted = r.run("music.automate", json::writeCompact(args));
    CHECK(inserted["automation_item"] == "ai_1");
    CHECK(r.app->head().envelopes.begin()->value->points.size() == 2);
    CHECK(requireError(r.call("music.automate", json::writeCompact(args))).code == "music.overlap");
    auto checkTarget = [&](std::string_view expected) {
        auto result = r.run("music.check", R"({"automation_item":"ai_1"})");
        CHECK(result["blocked"]["code"] == expected);
        CHECK(requireError(r.call("music.automate", R"({"automation_item":"ai_1"})")).code ==
              expected);
    };
    r.run("env.set", R"({"env":"en_1","mode":"touch"})");
    checkTarget("music.mode");
    r.run("env.set", R"({"env":"en_1","mode":"read","active":false})");
    checkTarget("music.mode");
    r.run("env.set", R"({"env":"en_1","active":true})");
    r.run("autoitem.set", R"({"item":"ai_1","source_length":2})");
    checkTarget("music.modified");
}

TEST_CASE("music automation: invalid destinations, source and scaled points leave no edit") {
    Rig r;
    r.run("env.add", R"({"track":"tr_1","param":"pan"})");
    r.run("env.add", R"({"track":"tr_1","param":"mute","points":[{"beat":0,"value":0}]})");
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
    const auto head = r.app->head().version;
    for (auto a :
         {R"json({"source":"curve(0,1)"})json", R"json({"env":"en_1","source":"curve(0,0)"})json",
          R"json({"env":"en_2","source":"curve(0,0)"})json",
          R"json({"env":"en_3","source":"note(0,64,1)"})json",
          R"json({"env":"en_3","source":"curve(0,13)"})json",
          R"json({"env":"en_3","source":"curve(0,1) curve(0,2)"})json",
          R"json({"env":"en_3","automation_item":"ai_1","source":"curve(0,1)"})json"}) {
        CAPTURE(a);
        CHECK_FALSE(r.call("music.automate", a));
        CHECK(r.app->head().version == head);
    }
    r.run("music.automate", R"json({"env":"en_3","source":"curve(0,0)"})json");
    r.run("autoitem.set", R"({"item":"ai_1","amplitude":2})");
    auto bad = requireError(
        r.call("music.automate", R"json({"automation_item":"ai_1","source":"curve(1,8)"})json"));
    CHECK(bad.code == "music.automation");
    REQUIRE(bad.loc);
    CHECK(bad.loc->line == 1);
}

TEST_CASE("music mix: auditioning a prospective take is a private render of the arrangement") {
    for (const std::string mode : {"audio", "midi", "new", "loop", "muted", "silent"}) {
        CAPTURE(mode);
        Rig r;
        r.run("track.add", R"({"type":"buss"})");
        r.run("fx.add", R"({"track":"tr_2","plugin":"Test Gain","patch":{"params":{"gain":-6}}})");
        r.run("route.add", R"({"from":"tr_1","to":"tr_2"})");
        r.run("track.set", R"({"track":"tr_1","volume_db":-9,"pan":-25})");
        auto args = requireValue(json::parse(kBell));
        double start = 0, end = 2;
        if (mode == "loop") {
            r.run("music.write", kBell);
            r.run("item.set", R"({"item":"it_1","length":8,"loop":true})");
            r.run("item.split", R"({"item":"it_1","at":0.5})");
            args = requireValue(json::parse(R"({"item":"it_2","controls":{"Decay":0.6}})"));
            start = .5;
            end = 8;
        } else if (mode == "midi" || mode == "silent") {
            if (mode == "midi") r.run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
            args["source"] = "note(0,69,1.5,97)";
        } else if (mode == "new") {
            args.asObject().erase("track");
            args["new_track"] = true;
            args["position"] = 3.25;
            start = 3.25;
            end = start + 2;
        } else if (mode == "muted") {
            r.run("track.set", R"({"track":"tr_1","mute":true})");
        }
        auto media = [&] {
            std::vector<std::string> content;
            if (fs::exists(r.app->mediaDir()))
                for (const auto& e : fs::recursive_directory_iterator(r.app->mediaDir()))
                    content.push_back(e.path().string());
            return content;
        };
        const auto files = media();
        const auto version = r.app->head().version;
        const auto nTracks = r.app->head().tracks.size();
        auto audition = args;
        audition["mix"] = true;
        audition["preview"] = false;
        audition["include_audio"] = false;
        auto heard = r.run("music.preview", json::writeCompact(audition));
        CHECK(heard["mix"].asBool());
        CHECK_FALSE(heard["reference_voice"].asBool());
        CHECK(heard["position"].asDouble() == start);
        CHECK(heard["length"].asDouble() == end - start);
        CHECK(heard["frames"].asInt() == static_cast<std::int64_t>((end - start) * 24000));
        if (mode == "silent" || mode == "muted")
            CHECK(heard["peak"].asDouble() == 0);
        else
            CHECK(heard["peak"].asDouble() > 0.001);
        CHECK(media() == files);
        CHECK(r.app->head().version == version);
        CHECK(r.app->head().tracks.size() == nTracks);
        r.run("music.write", json::writeCompact(args));
        auto bounds =
            Value::object({{"name", "written"}, {"start_beat", start}, {"end_beat", end}});
        auto result = r.run("render.mix", json::writeCompact(bounds));
        auto a = requireValue(audio::readAudio(heard["path"].asString()));
        auto b = requireValue(audio::readAudio(result["path"].asString()));
        CHECK(a.channels == b.channels);
        r.run("history.undo");
        CHECK(r.app->head().version == version);
    }
}

TEST_CASE("music mix: ambiguous or unwritable targets fail before rendering") {
    Rig r;
    r.run("music.write", kBell);
    for (auto a : {kBell, R"({"item":"it_1","event":1,"mix":true})",
                   R"json({"mix":true,"source":"emit(sine(400),0,1)"})json",
                   R"({"mix":true,"item":"it_1","new_track":true})",
                   R"({"mix":true,"env":"en_1","track":"tr_1"})"}) {
        CAPTURE(a);
        CHECK_FALSE(r.call("music.preview", a));
    }
    r.run("item.set", R"({"item":"it_1","locked":true})");
    CHECK_FALSE(r.call("music.preview", R"({"item":"it_1","mix":true})"));
    CHECK(r.call("music.preview", kItem));
}

TEST_CASE("music automation: the lane and span are checked again at publication") {
    for (const std::string edit : {"mixer", "lane", "overlap", "abutting", "cancel", "hand"}) {
        CAPTURE(edit);
        music_fixture::PendingJobs queued;
        Rig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-3}]})");
        auto a = Value::object({{"env", "en_1"}, {"length", 4}, {"source", "curve(0,base(0)-1)"}});
        if (edit == "hand") {
            r.run("music.automate", json::writeCompact(a));
            a = Value::object({{"automation_item", "ai_1"}, {"source", "curve(0,-7)"}});
        }
        a["job"] = true;
        const auto before = r.app->head().version;
        const auto job = r.run("music.automate", json::writeCompact(a))["job"].asString();
        hold.finish();
        if (edit == "cancel") REQUIRE(r.bus->jobs().cancel(job));
        if (edit == "mixer") r.run("track.set", R"({"track":"tr_1","pan":24})");
        if (edit == "lane")
            r.run("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-6}]})");
        if (edit == "overlap" || edit == "abutting") {
            auto other = requireValue(json::parse(
                R"({"env":"en_1","position":4,"length":2,"points":[{"beat":0,"value":-5}]})"));
            if (edit == "overlap") other["position"] = 3.75;
            r.run("autoitem.add", json::writeCompact(other));
        }
        if (edit == "hand")
            r.run("autoitem.set", R"({"item":"ai_1","points":[{"beat":0,"value":-10}]})");
        r.bus->flushJobEvents();
        auto state = requireValue(r.bus->jobs().status(job));
        INFO(json::writeCompact(state));
        if (edit == "mixer" || edit == "abutting") {
            CHECK(state["status"] == "done");
            CHECK(r.app->head().autoItems.size() == (edit == "mixer" ? 1U : 2U));
            CHECK(r.app->head().version == before + 2);
        } else {
            CHECK(state["status"] == (edit == "cancel" ? "cancelled" : "failed"));
            if (edit != "cancel")
                CHECK(state["error"]["code"] ==
                      (edit == "overlap" ? "music.overlap" : "music.stale"));
            CHECK(r.app->head().version == before + (edit != "cancel"));
            if (edit == "hand")
                CHECK(r.run("music.get", R"({"automation_item":"ai_1"})")["modified"].asBool());
        }
    }
}

TEST_CASE("music automation: a saved gesture can lend its material or its code independently") {
    Rig r;
    r.run("music.write", kBell);
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-2}]})");
    const char* source = "local x=control('Depth',4,0,16) curve(0,base(0)-x*level(.13,.2))";
    auto args = Value::object({{"input", "it_1"},
                               {"env", "en_1"},
                               {"length", 2},
                               {"source", source},
                               {"controls", Value::object({{"Depth", 6}})}});
    r.run("music.automate", json::writeCompact(args));
    r.run("item.remove", kItem);
    auto first = r.run("music.check", R"({"automation_item":"ai_1"})");
    r.run("music.library.save", R"({"name":"Duck","automation_item":"ai_1"})");
    auto entry = r.run("music.library.get", R"({"name":"Duck"})");
    CHECK(entry["material"].asBool());
    CHECK(entry["controls"]["Depth"].asInt() == 6);
    CHECK(entry["source"] == source);
    CHECK_FALSE(entry.find("input"));
    auto copy = r.run("music.check",
                      R"({"library":"Duck","env":"en_1","position":2,"input":"saved:ai_1"})");
    CHECK(copy["points"] == first["points"]);
    CHECK(copy["points"].at(0).find("value")->asDouble() < -2.1);
    CHECK_FALSE(r.call("music.check", R"({"library":"Duck","env":"en_1","position":2})"));
}

TEST_CASE("music automation: the original mix is sample-identical outside a drawing") {
    for (const char* shape : {"square", "linear", "fast_start", "fast_end", "slow", "bezier"}) {
        CAPTURE(shape);
        Rig r;
        r.run("tempo.set", R"({"points":[{"beat":0,"bpm":240},{"beat":4,"bpm":60}]})");
        r.run("music.write",
              R"lua({"track":"tr_1","length":8,"source":"emit(sine(220),0,8,.1)"})lua");
        auto first = Value::object({{"beat", 0}, {"value", 0}, {"shape", shape}});
        if (std::string_view(shape) == "bezier") first["tension"] = .9;
        auto env = requireValue(
            json::parse(R"({"track":"tr_1","param":"volume","points":[{"beat":8,"value":-20}]})"));
        env["points"].asArray().insert(env["points"].asArray().begin(), first);
        r.run("env.add", json::writeCompact(env));
        auto mix = [&](std::string name) {
            auto result = r.run(
                "render.mix", json::writeCompact(Value::object({{"name", name}, {"end_beat", 8}})));
            return requireValue(audio::readAudio(result["path"].asString())).channels;
        };
        const auto before = mix("original");
        if (std::string_view(shape) == "linear") {
            auto trace = r.run(
                "music.check",
                R"lua({"env":"en_1","length":8,"at":4,"source":"curve(0,0) curve(8,-20)"})lua");
            CHECK(trace["at"]["base"].asDouble() == doctest::Approx(-4));
            CHECK(trace["at"]["value"].asDouble() == doctest::Approx(-4));
        }
        auto a = Value::object({{"env", "en_1"},
                                {"position", 2},
                                {"length", 2},
                                {"cover", true},
                                {"source", "curve(0,-30) curve(beats,-30)"}});
        if (std::string_view(shape) == "square") a["cover"] = false;
        r.run("music.automate", json::writeCompact(a));
        const auto after = mix("masked");
        REQUIRE(after[0].size() == before[0].size());
        REQUIRE(after[0].size() >= 240000);
        auto equal = [&](const auto& actual, int start, int end) {
            return std::equal(before[0].begin() + start, before[0].begin() + end,
                              actual[0].begin() + start);
        };
        CHECK(equal(after, 0, 24000));
        CHECK_FALSE(equal(after, 24000, 48000));
        CHECK(equal(after, 48000, 240000));
        a["position"] = 5;
        r.run("music.automate", json::writeCompact(a));
        const auto twice = mix("twice");
        CHECK(equal(twice, 0, 24000));
        CHECK(equal(twice, 48000, 96000));
        CHECK_FALSE(equal(twice, 96000, 192000));
        CHECK(equal(twice, 192000, 240000));
    }
}

TEST_CASE("music automation: exact step ends and rounded abutting spans are free") {
    Rig r;
    r.run(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0,"shape":"square"},{"beat":4,"value":-6}]})");
    auto check = r.run("music.check", R"lua({"env":"en_1","length":4,"source":"curve(0,0)"})lua");
    CHECK_FALSE(check["lane"]["covers"].asBool());
    r.run("music.automate",
          R"lua({"env":"en_1","position":0.1,"length":0.2,"source":"curve(0,-5)"})lua");
    r.run("music.automate",
          R"lua({"env":"en_1","position":0.3,"length":0.5,"source":"curve(0,-4)"})lua");
    r.run("autoitem.set", R"({"item":"ai_2","amplitude":2,"length":1.5})");
    auto v = r.run("music.check", R"({"automation_item":"ai_2","at":0.75})");
    CHECK(v["at"]["source_beat"].asDouble() == .25);
    CHECK(v["at"]["scaled"].asDouble() == -8);
    auto exceeds =
        r.run("music.check", R"lua({"automation_item":"ai_2","source":"curve(0,10)"})lua");
    CHECK(exceeds["blocked"]["code"] == "music.automation");
}

TEST_CASE("music automation: a frozen channel's post-print fader remains editable") {
    Rig r;
    r.run("music.write", kBell);
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-3}]})");
    r.run("track.freeze", R"({"track":"tr_1"})");
    CHECK_FALSE(r.call("music.preview", R"({"item":"it_1","mix":true})"));
    auto a = R"lua({"env":"en_1","length":2,"source":"curve(0,-12)"})lua";
    auto heard = r.run("music.preview", a);
    CHECK(heard["peak"].asDouble() > 0);
    r.run("music.automate", a);
    r.run("music.detach", R"({"automation_item":"ai_1"})");
    r.run("track.unfreeze", R"({"track":"tr_1"})");
}

TEST_CASE("music automation: an editor can guard a revision even if the points are identical") {
    Rig r;
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
    auto a = r.run("music.automate", R"lua({"env":"en_1","source":"curve(0,-3)"})lua");
    auto first = r.run("music.get", R"({"automation_item":"ai_1"})");
    REQUIRE(a["recipe_hash"].isString());
    CHECK(a["recipe_hash"] == first["recipe_hash"]);
    auto edit = Value::object({{"automation_item", "ai_1"},
                               {"expect_hash", a["recipe_hash"]},
                               {"source", "curve(0,-3) -- revision"}});
    auto b = r.run("music.automate", json::writeCompact(edit));
    CHECK(b["recipe_hash"] != a["recipe_hash"]);
    auto second = r.run("music.get", R"({"automation_item":"ai_1"})");
    CHECK(second["recipe"]["output_hash"] == first["recipe"]["output_hash"]);
    edit["source"] = "curve(0,-8)";
    CHECK(requireError(r.call("music.automate", json::writeCompact(edit))).code == "music.stale");
    CHECK(r.run("music.get", R"({"automation_item":"ai_1"})") == second);
}

TEST_CASE("music automation: capturing part of an interrupted fade preserves the mix") {
    for (const char* shape : {"slow", "bezier", "fast_start", "fast_end", "square", "linear"}) {
        CAPTURE(shape);
        Rig r;
        r.run("tempo.set", R"({"points":[{"beat":0,"bpm":120},{"beat":5,"bpm":90}]})");
        r.run("music.write",
              R"lua({"track":"tr_1","length":8,"source":"emit(sine(220),0,8,.6)"})lua");
        auto args = requireValue(json::parse(
            R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0},{"beat":8,"value":-24}]})"));
        auto& p = args["points"].asArray().front();
        p["shape"] = shape;
        if (std::string_view(shape) == "bezier") p["tension"] = .87;
        r.run("env.add", json::writeCompact(args));
        r.run(
            "music.automate",
            R"lua({"env":"en_1","position":1,"length":2,"cover":true,"source":"curve(0,-6)"})lua");
        auto hear = [&](const char* name) {
            auto rendered = r.run(
                "render.mix", json::writeCompact(Value::object({{"name", name}, {"end_beat", 8}})));
            return requireValue(audio::readAudio(rendered["path"].asString())).channels[0];
        };
        auto before = hear("before");
        auto captured = r.run("autoitem.add", R"({"env":"en_1","position":4,"length":2})");
        auto after = hear("after");
        REQUIRE(before.size() == after.size());
        double error = 0;
        for (std::size_t i = 0; i < before.size(); ++i)
            error = std::max(error, std::abs(double(before[i] - after[i])));
        CAPTURE(error);
        if (std::string_view(shape) == "slow") {
            CHECK(captured["points"].size() > 2);
            CHECK(error < .00001);
        } else {
            CHECK(captured["points"].size() == 2);
            CHECK(error < .0000005);
        }
    }
}

TEST_CASE("music automation: a captured span outside the lane holds the nearest point") {
    Rig r;
    r.run(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":3,"value":-5},{"beat":6,"value":-15}]})");
    for (auto [start, expected] : {std::pair{0, -5}, std::pair{7, -15}}) {
        auto a = r.run("autoitem.add", json::writeCompact(Value::object(
                                           {{"env", "en_1"}, {"position", start}, {"length", 2}})));
        REQUIRE(a["points"].size() == 2);
        for (const auto& p : a["points"].asArray()) CHECK(p.find("value")->asDouble() == expected);
    }
}

TEST_CASE("music automation: at sees the clipped endpoint in a short final pass") {
    Rig r;
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
    r.run("music.automate",
          R"lua({"env":"en_1","length":4,"source":"curve(0,0,'slow') curve(4,-12)"})lua");
    for (int beat : {1, 5}) {
        r.run("autoitem.set", json::writeCompact(Value::object(
                                  {{"item", "ai_1"}, {"length", beat + 1}, {"amplitude", .5}})));
        auto trace =
            r.run("music.check",
                  json::writeCompact(Value::object({{"automation_item", "ai_1"}, {"at", beat}})));
        const auto& s = r.app->head();
        auto pts = model::effectivePoints(s, *model::Id::parse("en_1"));
        CHECK(trace["at"]["source_beat"].asDouble() == 1.);
        CHECK(trace["at"]["value"].asDouble() == -3.);
        CHECK(trace["at"]["scaled"].asDouble() ==
              model::mixerValueAt(pts, *s.timeMap, model::Timebase::Beats, 48000, beat, 0));
    }
}

TEST_CASE(
    "music: the preview cursor follows the heard source through trims, repeats and master rate") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual, .captureFrames = 65536});
    Rig r;
    auto cursor = [&] {
        const auto status = r.app->auditionStatus();
        REQUIRE(status.playing);
        REQUIRE(status.scoreBeat);
        auto api = r.run("audition.get");
        REQUIRE(api.find("score_beat"));
        CHECK(api["score_beat"].asDouble() == *status.scoreBeat);
        return *status.scoreBeat;
    };
    auto run = [&](int cycles) {
        backend.run(cycles);
        r.app->tick();
        return cursor();
    };
    SUBCASE("split audio, faster master, resampled for the device") {
        r.run("music.write", kBell);
        r.run("item.set", R"({"item":"it_1","length":8,"loop":true})");
        r.run("item.split", R"({"item":"it_1","at":1})");
        r.run("transport.playrate.set", R"({"rate":2,"preserve_pitch":false})");
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 44100, .blockSize = 256},
                                   {.anticipative = false}));
        r.run("music.preview", R"({"item":"it_2","mix":true,"play":true})");
        CHECK(cursor() == doctest::Approx(1.));
        CHECK(run(50) == doctest::Approx(1. + 50 * 256 * 4. / 44100. - 2.).epsilon(.0005));
        // The tail of the note starts one beat in. After the wrap the next
        // note strikes at source beat .25.
        const auto& samples = backend.capture().channels[0];
        backend.run(15);
        r.app->tick();
        CHECK(*std::max_element(samples.begin() + 11900, samples.begin() + 13600) < .01f);
        CHECK(*std::max_element(samples.begin() + 14000, samples.begin() + 15700) > .05f);
        r.run("music.preview", R"({"item":"it_2","event":1,"play":true})");
        CHECK(cursor() == doctest::Approx(.25));
        CHECK(run(5) == doctest::Approx(.25 + 5 * 256 * 2. / 44100.));
    }
    SUBCASE("a looped drawing, with a rate step inside the first pass") {
        r.run("music.write", kBell);
        r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
        r.run("music.automate",
              R"lua({"env":"en_1","position":1,"length":1,"source":"curve(0,-4)"})lua");
        r.run("autoitem.set", R"({"item":"ai_1","length":5})");
        r.run(
            "env.add",
            R"({"track":"tr_0","param":"playrate","points":[{"beat":0,"value":1,"shape":"square"},{"beat":1.5,"value":2}]})");
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                                   {.anticipative = false}));
        r.run("music.preview", R"({"automation_item":"ai_1","play":true})");
        CHECK(cursor() == doctest::Approx(0));
        CHECK(run(75) == doctest::Approx(.1).epsilon(.001));
        CHECK(run(10) == doctest::Approx(.1 + 10 * 256 * 4. / 48000.).epsilon(.001));
    }
    r.run("audition.stop");
    CHECK_FALSE(r.run("audition.get").find("score_beat"));
    r.app->stopEngine();
}
TEST_CASE("music: preview a single mapped key without a phrase or a library write") {
    Rig r;
    const auto version = r.app->head().version;
    const auto source = "instrument('Tiles',by_key({F2=.33,C2=.5})*velocity*oneshot(.18))";
    auto args = Value::object({{"source", source}});
    auto info = r.run("music.check", json::writeCompact(args));
    const auto& keys = info["instrument_keys"]["Tiles"].asArray();
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].asInt() == 36);
    CHECK(keys[1].asInt() == 41);
    args["key"] = 36;
    args["hold"] = .05;
    args["velocity"] = .5;
    args["preview"] = false;
    auto solo = r.run("music.preview", json::writeCompact(args));
    CHECK(solo["instrument"].asString() == "Tiles");
    CHECK(solo["key"].asInt() == 36);
    CHECK(solo["hold"].asDouble() == .05);
    CHECK(solo["velocity"].asDouble() == .5);
    CHECK(solo["peak"].asDouble() == doctest::Approx(.03125));
    CHECK(solo["seconds"].asDouble() == doctest::Approx(.18));
    CHECK(solo["frames"].asInt() == 8640);
    CHECK(solo["inline_audio"].size() == 1);
    CHECK_FALSE(solo["reference_voice"].asBool());
    for (const auto key : {"event", "mix", "env", "instrument", "key"}) {
        auto invalid = args;
        if (std::string_view(key) == "event")
            invalid[key] = 1;
        else if (std::string_view(key) == "mix")
            invalid[key] = true;
        else if (std::string_view(key) == "env")
            invalid[key] = "en_1";
        else if (std::string_view(key) == "instrument")
            invalid[key] = "Missing";
        else
            invalid[key] = 37;
        const auto e = requireError(r.call("music.preview", json::writeCompact(invalid)));
        CHECK(e.code == (std::string_view(key) == "instrument" ? "music.instrument" : "music.key"));
    }
    args.asObject().erase("key");
    CHECK(requireError(r.call("music.preview", json::writeCompact(args))).code == "music.key");
    CHECK(r.app->head().version == version);
}
TEST_CASE("music: trace pages and key comparisons share the audition path without a take") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual, .captureFrames = 4096});
    Rig r;
    REQUIRE(r.app->startEngine(backend, {.sampleRate = 44100, .blockSize = 256},
                               {.anticipative = false}));
    const auto version = r.app->head().version;
    auto call = [&](std::string name, Value args) {
        return requireValue(r.bus->execute({std::move(name), std::move(args), origin}));
    };
    const auto key =
        Value::object({{"source", "local v=instrument('Horn',highpass(saw(pitch),120))"},
                       {"key", 69},
                       {"hold", .2},
                       {"velocity", .8}});
    auto request = key;
    request["limit"] = 1;
    request["bins"] = 32;
    auto page = call("music.trace", request);
    CHECK(page["instrument"] == "Horn");
    CHECK(page["key"].asInt() == 69);
    CHECK(page["total"].asInt() == 3);
    CHECK(page["next"].asInt() == 2);
    const auto& pitch = page["stages"].at(0);
    CHECK(pitch.find("op")->asString() == "pitch");
    CHECK(pitch.find("value")->asDouble() == 440);
    CHECK_FALSE(pitch.find("listen")->asBool());
    CHECK_FALSE(r.app->auditionStatus().playing);
    request["first"] = 2;
    request["limit"] = 2;
    request["job"] = true;
    auto job = call("music.trace", request);
    auto result = call("job.wait", job);
    REQUIRE(result["status"] == "done");
    const auto& path = result["result"];
    CHECK_FALSE(path.find("next"));
    REQUIRE(path.find("stages")->size() == 2);
    const auto& filter = path.find("stages")->at(1);
    CHECK(filter.find("op")->asString() == "highpass");
    CHECK(filter.find("bins")->size() == 32);
    REQUIRE(filter.find("bypass")->asBool());
    CHECK_FALSE(path.find("window"));
    request["seconds"] = .1;
    request["window_seconds"] = .001;
    auto zoom = call("job.wait", call("music.trace", request));
    REQUIRE(zoom["status"] == "done");
    auto& measured = zoom["result"];
    CHECK(measured["seconds"] == *path.find("seconds"));
    CHECK(measured["peak"] == *path.find("peak"));
    CHECK(measured["window"]["first_frame"].asInt() == 4776);
    CHECK(measured["window"]["frames"].asInt() == 48);
    const auto& close = measured["stages"].at(1);
    CHECK(*close.find("id") == *filter.find("id"));
    CHECK(*close.find("peak") == *filter.find("peak"));
    CHECK(close.find("bins")->at(16).at(2) == *close.find("value"));
    auto audition = key;
    audition["play"] = true;
    audition["tap"] = *pitch.find("id");
    CHECK(requireError(r.bus->execute({"music.preview", audition, origin})).code ==
          "music.trace.control");
    CHECK_FALSE(r.app->auditionStatus().playing);
    audition.asObject().erase("tap");
    audition["without"] = *filter.find("id");
    auto bypass = call("music.preview", audition);
    CHECK(bypass["peak"].asDouble() > .1);
    CHECK(bypass["listen_gain_db"].asDouble() == 0);
    CHECK(bypass["audition"].asString() == r.app->auditionStatus().path);
    backend.run(4);
    CHECK(r.app->auditionStatus().playing);
    auto bad = audition;
    bad["source"] = key.find("source")->asString() + " -- a revision";
    CHECK(requireError(r.bus->execute({"music.preview", bad, origin})).code == "music.trace.stale");
    CHECK(r.app->auditionStatus().path == bypass["audition"].asString());
    CHECK(r.app->head().version == version);
    CHECK_FALSE(fs::exists(r.app->rendersDir() / "auditions"));
    r.app->stopEngine();
}

TEST_CASE("music: a saved strike traces the source that actually played") {
    Rig r;
    r.run("music.write", kBell);
    const auto saved = r.run("music.get", kItem);
    const auto version = r.app->head().version;
    auto path = r.run("music.trace", R"({"item":"it_1","event":1,"detail":true,"seconds":0.1})");
    CHECK(path["solo"]["event"].asInt() == 1);
    CHECK(path["solo"]["line"].asInt() == 3);
    CHECK(path["instrument"] == "Glass");
    CHECK(path["cursor"].asDouble() == doctest::Approx(.1));
    auto strike = Value::object(
        {{"item", "it_1"}, {"event", 1}, {"preview", false}, {"include_audio", false}});
    for (const auto& row : path["stages"].asArray())
        if (row.find("op")->asString() == "sine") strike["tap"] = *row.find("id");
    REQUIRE(strike.find("tap"));
    const auto tapped = r.run("music.preview", json::writeCompact(strike));
    CHECK(fs::is_regular_file(tapped.find("path")->asString()));
    CHECK(tapped.find("peak")->asDouble() > .01);
    CHECK(tapped.find("frames")->asInt() == path["frames"].asInt());
    for (const auto* args :
         {R"({"item":"it_1"})", R"({"item":"it_1","key":60,"event":1})",
          R"({"item":"it_1","event":2})", R"({"item":"it_1","event":1,"seconds":80})",
          R"json({"source":"note(0,60,1)","event":1})json"}) {
        CAPTURE(args);
        CHECK_FALSE(r.call("music.trace", args));
    }
    strike["without"] = *strike.find("tap");
    CHECK_FALSE(r.call("music.preview", json::writeCompact(strike)));
    strike.asObject().erase("without");
    strike["mix"] = true;
    CHECK_FALSE(r.call("music.preview", json::writeCompact(strike)));
    CHECK(r.run("music.get", kItem) == saved);
    CHECK(r.app->head().version == version);
}

TEST_CASE("music patch: try a change on the heard note and keep the player's settings") {
    Rig r;
    r.run("music.write", kBell);
    r.run("music.write", R"({"item":"it_1","controls":{"Decay":0.61}})");
    const auto version = r.app->head().version;
    auto saved = r.run("music.get", kItem);
    auto path = r.run("music.trace", R"({"item":"it_1","event":1})");
    CHECK(path["recipe_hash"] == saved["recipe_hash"]);
    CHECK(path["lines"]["2"] == "local g=instrument('Glass',sine(pitch)*decay(x))");
    auto edits = requireValue(
        json::parse(R"([{"old":"sine","new":"triangle","line":2},{"old":"'D5'","new":"'A4'"}])"));
    auto change =
        Value::object({{"item", "it_1"}, {"expect_hash", path["recipe_hash"]}, {"patch", edits}});
    auto check = change;
    check["include_source"] = true;
    check["outline"] = true;
    auto preview = change;
    preview["preview"] = false;
    auto proposed = r.run("music.check", json::writeCompact(check));
    CHECK(proposed["controls"].at(0).find("value")->asDouble() == .61);
    CHECK(proposed["outline"].at(0).find("pitch")->asInt() == 69);
    CHECK(proposed["source"].asString().find("triangle(pitch)") != std::string::npos);
    auto audio = r.run("music.preview", json::writeCompact(preview));
    CHECK(audio["recipe_hash"] == saved["recipe_hash"]);
    CHECK(r.app->head().version == version);
    CHECK(r.run("music.get", kItem) == saved);
    auto made = r.run("music.write", json::writeCompact(change));
    CHECK(made["take"] == "tk_3");
    auto now = r.run("music.get", kItem);
    CHECK(now["recipe"]["source"] == proposed["source"]);
    CHECK(now["recipe"]["seed"] == 71);
    CHECK(now["recipe"]["output_hash"] == requireValue(sha256File(audio["path"].asString())));
    CHECK(now["recipe_hash"] != saved["recipe_hash"]);
    for (const auto* action : {"music.check", "music.preview", "music.instrument", "music.write"}) {
        const auto stale = requireError(r.call(action, json::writeCompact(change)));
        CHECK(stale.code == "music.stale");
        CHECK(stale.path == "/args/expect_hash");
    }
    CHECK(r.app->head().version == version + 1);
    r.run("history.undo");
    CHECK(r.run("music.get", kItem) == saved);
    r.run("history.redo");
    CHECK(r.run("music.get", kItem) == now);
}

TEST_CASE("music patch: address a repeated token, including overlaps and paired newlines") {
    Rig r;
    const std::string before = "-- café\r\n-- ababa\n\rnote(0,60,1) note(2,60,1)\rnote(3,60,1)";
    auto args = Value::object({{"source", before}, {"include_source", true}});
    auto change = [&](const char* replacements) {
        args["patch"] = requireValue(json::parse(replacements));
        return r.call("music.check", json::writeCompact(args));
    };
    auto repeated = requireError(change(R"([{"old":"60","new":"65","line":3}])"));
    CHECK(repeated.path == "/args/patch/0/old");
    CHECK(repeated.message.find("line 3, column 8") != std::string::npos);
    CHECK(repeated.message.find("line 3, column 21") != std::string::npos);
    CHECK(requireError(change(R"([{"old":"aba","new":"t"}])")).code == "music.patch");
    auto ok = requireValue(change(R"([{"old":"60","new":"68","line":4},
        {"old":"60","new":"66","line":3,"column":21},{"old":"-- café\r\n","new":""}])"));
    CHECK(ok["source"] == "-- ababa\n\rnote(0,60,1) note(2,66,1)\rnote(3,68,1)");
    // All coordinates refer to the text the musician saw. Replacing one
    // pitch cannot make a second search ambiguous.
    args["source"] = "note(0,60,1) note(1,65,1)";
    auto swapped = requireValue(change(R"([{"old":"60","new":"65"},{"old":"65","new":"60"}])"));
    CHECK(swapped["source"] == "note(0,65,1) note(1,60,1)");
    for (const auto* bad :
         {R"([{"old":"60","new":"65"},{"old":"0,60","new":"0,24"}])",
          R"([{"old":"65","new":"64","column":4}])", R"([{"old":"65","new":"64","line":44}])",
          R"([{"old":"65","new":"64","line":1,"column":3}])",
          R"([{"old":"60","new":"90"},{"old":"90","new":"80"}])"}) {
        auto e = requireError(change(bad));
        CHECK(e.code == "music.patch");
        CHECK_FALSE(e.hint.empty());
        CHECK(e.path.starts_with("/args/patch/"));
    }
}

TEST_CASE(
    "music patch: a changed default follows the text, a new range drops incompatible recall") {
    Rig r;
    r.run("music.write", kBell);
    auto read = [&](std::string_view text) {
        auto result = r.run("music.check", text);
        return result["controls"].at(0).find("value")->asDouble();
    };
    CHECK(read(R"({"item":"it_1","patch":[{"old":".25,.1","new":".32,.1"}]})") == .32);
    r.run("music.write", R"({"item":"it_1","controls":{"Decay":0.7}})");
    CHECK(read(R"({"item":"it_1","patch":[{"old":".25,.1","new":".32,.1"}]})") == .7);
    CHECK(read(R"({"item":"it_1","patch":[{"old":".8","new":".5"}]})") == .25);
    CHECK(read(R"({"item":"it_1","patch":[{"old":"Decay","new":"Length"}]})") == .25);
    CHECK(
        read(
            R"({"item":"it_1","patch":[{"old":"Decay","new":"Length"}],"controls":{"Length":0.44}})") ==
        .44);
    const auto bad = requireError(r.call(
        "music.write",
        R"({"item":"it_1","patch":[{"old":"Decay","new":"Length"}],"controls":{"Decay":0.2}})"));
    CHECK(bad.code == "music.control");
    CHECK(r.run("music.get", kItem)["take"] == "tk_2");
}

TEST_CASE("music patch: refuse a broken change or oversized result before any project edit") {
    Rig r;
    r.run("music.write", kBell);
    const auto version = r.app->head().version;
    const auto bad = requireError(
        r.call("music.write", R"({"item":"it_1","patch":[{"old":"sine","new":"missing"}]})"));
    REQUIRE(bad.loc);
    CHECK(bad.loc->line == 2);
    auto args = Value::object(
        {{"item", "it_1"},
         {"patch",
          json::Array{Value::object({{"old", "sine"}, {"new", std::string(65536, ' ')}})}}});
    CHECK(requireError(r.call("music.write", json::writeCompact(args))).code == "music.patch");
    const auto source = "emit(sine(240),0,1) --" + std::string(9000, ' ');
    auto path =
        r.run("music.trace", json::writeCompact(Value::object({{"source", source}, {"event", 1}})));
    CHECK(path["lines_omitted"] == true);
    CHECK(path["lines"].size() == 0);
    CHECK(r.app->head().version == version);
}

TEST_CASE("music patch: library programs stay independent of the instruments played from them") {
    Rig r;
    r.run("music.write", kBell);
    r.run("music.library.save", R"({"name":"Bell","item":"it_1"})");
    auto original = r.run("music.library.get", R"({"name":"Bell"})");
    auto score = Value::object(
        {{"library", "Bell"},
         {"library_hash", original["hash"]},
         {"patch", json::Array{Value::object({{"old", "sine"}, {"new", "triangle"}})}}});
    auto modified = r.run("music.instrument", json::writeCompact(score));
    auto clean = r.run("music.instrument", R"({"library":"Bell"})");
    CHECK(modified["source"] != clean["source"]);
    auto play = score;
    play["new_track"] = true;
    auto result = r.run("music.write", json::writeCompact(play));
    CHECK(r.run("music.get",
                json::writeCompact(Value::object({{"item", result["item"]}})))["recipe"]["source"]
              .asString()
              .find("triangle(pitch)") != std::string::npos);
    CHECK(r.run("music.library.get", R"({"name":"Bell"})") == original);
}

TEST_CASE("music patch: audition a revised drawing off the model thread") {
    Rig r;
    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
    auto a = r.run("music.automate", R"lua({"env":"en_1","source":"curve(0,-3)"})lua");
    auto changes =
        Value::object({{"automation_item", "ai_1"},
                       {"expect_hash", a["recipe_hash"]},
                       {"patch", json::Array{Value::object({{"old", "-3"}, {"new", "-6"}})}}});
    auto check = changes;
    check["job"] = true;
    auto job = r.run("music.check", json::writeCompact(check));
    auto done = r.run("job.wait", json::writeCompact(job));
    CHECK(done["status"] == "done");
    CHECK(done["result"]["points"].at(0).find("value")->asDouble() == -6);
    CHECK(done["result"]["recipe_hash"] == a["recipe_hash"]);
    auto b = r.run("music.automate", json::writeCompact(changes));
    CHECK(b["recipe_hash"] != a["recipe_hash"]);
    CHECK(requireError(r.call("music.check", json::writeCompact(changes))).code == "music.stale");
    auto current = r.run("music.get", R"({"automation_item":"ai_1"})");
    CHECK(current["recipe"]["source"] == "curve(0,-6)");
}

TEST_CASE("music patch: flag the settings a replacement cannot carry") {
    Rig r;
    r.run("music.write", kBell);
    r.run("music.write", R"({"item":"it_1","controls":{"Decay":0.61}})");
    for (const auto* op :
         {"music.check", "music.preview", "music.trace", "music.instrument", "music.write"}) {
        INFO(op);
        auto data =
            requireValue(json::parse(R"({"item":"it_1","patch":[{"old":".8","new":".4"}]})"));
        if (std::string_view(op) == "music.trace") data["event"] = 1;
        const auto result = r.run(op, json::writeCompact(data));
        const auto* dropped = result.find("controls_dropped");
        REQUIRE(dropped);
        CHECK(*dropped == requireValue(json::parse(R"([{"name":"Decay","value":0.61}])")));
    }
    const auto rename =
        r.run("music.check", R"({"item":"it_1","patch":[{"old":"Decay","new":"Fall"}]})");
    CHECK_FALSE(rename.find("controls_dropped"));
    r.run("history.undo");
    const auto renamed =
        r.run("music.check", R"({"item":"it_1","patch":[{"old":"Decay","new":"Fall"}]})");
    REQUIRE(renamed.find("controls_dropped"));
    const auto explicitValue =
        r.run("music.check",
              R"({"item":"it_1","patch":[{"old":".8","new":".4"}],"controls":{"Decay":0.37}})");
    CHECK_FALSE(explicitValue.find("controls_dropped"));
}

TEST_CASE("music edits: a piano-roll change wins against an outstanding write") {
    for (const bool keep : {true, false}) {
        music_fixture::PendingJobs queued;
        Rig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        r.run("music.write", R"json({"track":"tr_1","source":"note(0,60,1) note(2,67,1)"})json");
        auto args =
            Value::object({{"item", "it_1"}, {"job", true}, {"edits", keep ? "keep" : "leave"}});
        const auto job = r.run("music.write", json::writeCompact(args))["job"].asString();
        hold.finish();
        r.run("midi.edit",
              R"({"item":"it_1","ops":[{"op":"velocity","notes":[0],"velocity":44}]})");
        const auto version = r.app->head().version;
        r.bus->flushJobEvents();
        auto done = requireValue(r.bus->jobs().status(job));
        CHECK(done["status"] == "failed");
        CHECK(done["error"]["code"] == "music.stale");
        CHECK(r.app->head().version == version);
        CHECK(r.run("music.get", kItem)["take"] == "tk_1");
    }
}

TEST_CASE("music edits: a loop with an edited pickup previews the written mix exactly") {
    Rig r;
    r.run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
    r.run("music.write", R"json({"track":"tr_1","source":"note(0,60,.5) note(2,67,1)"})json");
    r.run(
        "midi.edit",
        R"({"item":"it_1","ops":[{"op":"add","pitch":72,"velocity":86,"start":3.75,"length":0.25}]})");
    r.run("item.set", R"({"item":"it_1","length":12,"loop":true})");
    r.run("item.split", R"({"item":"it_1","at":3.5})");
    const auto version = r.app->head().version;
    auto edit = Value::object(
        {{"item", "it_2"}, {"edits", "keep"}, {"source", "note(0,64,.5) note(2,67,1)"}});
    auto check = edit;
    check["at"] = .375;
    auto traced = r.run("music.check", json::writeCompact(check));
    REQUIRE(traced["active_count"].asInt() == 1);
    REQUIRE(traced["active"].at(0).find("by_hand"));
    CHECK(traced["active"].at(0).find("pitch")->asInt() == 72);
    auto preview = edit;
    preview["mix"] = true;
    preview["preview"] = false;
    preview["include_audio"] = false;
    auto heard = r.run("music.preview", json::writeCompact(preview));
    REQUIRE(heard["peak"].asDouble() > .001);
    CHECK(heard["edits"] == traced["edits"]);
    CHECK(r.app->head().version == version);
    auto made = r.run("music.write", json::writeCompact(edit));
    CHECK(made["edits"] == traced["edits"]);
    auto actual = r.run("render.mix", R"({"name":"loop","start_beat":3.5,"end_beat":12})");
    CHECK(requireValue(audio::readAudio(heard["path"].asString())).channels ==
          requireValue(audio::readAudio(actual["path"].asString())).channels);
    r.run("history.undo");
    CHECK(r.app->head().version == version);
}

TEST_CASE("music edits: each scheduled event addresses its note in the resulting piano roll") {
    Rig r;
    auto a = Value::object(
        {{"source", "note(2,72,.25,94,2) note(0,60,.35) note(0,60,.35) note(2,67,.25)"}});
    a["outline"] = true;
    auto before = r.run("music.check", json::writeCompact(a));
    REQUIRE(before["outline"].size() == 4);
    for (size_t i = 0; i < 4; ++i) {
        auto expected = std::array{2, 0, 0, 1};
        CHECK(before["outline"].at(i).find("note_index")->asInt() == expected[i]);
    }
    auto created =
        r.run("music.write",
              json::writeCompact(Value::object({{"source", a["source"]}, {"new_track", true}})));
    auto item = created["item"];
    auto op = Value::object({{"op", "velocity"},
                             {"notes", json::Array{*before["outline"].at(0).find("note_index")}},
                             {"velocity", 50}});
    r.run("midi.edit",
          json::writeCompact(Value::object({{"item", item}, {"ops", json::Array{op}}})));
    auto after = r.run(
        "music.check",
        json::writeCompact(Value::object({{"item", item}, {"edits", "keep"}, {"outline", true}})));
    REQUIRE(after["outline"].size() == 3);
    const auto& note = after["outline"].at(2);
    CHECK(note.find("note_index")->asInt() == 2);
    CHECK(note.find("pitch")->asInt() == 72);
    CHECK(note.find("by_hand")->asBool());
    CHECK(note.find("velocity")->asDouble() == doctest::Approx(50. / 127));
}
TEST_CASE("music: strike turns stay visible in a saved score and an isolated audition") {
    Rig r;
    auto made = r.run("music.write", R"json({
        "track":"tr_1",
        "source":"local a=knob('Open',.5,0,1)\nlocal v=instrument('Horn',sine(pitch)*a)\nplay(v,0,'C3',1,{turn={Open=.6}})\nplay(v,2,'C5',1)"
    })json");
    REQUIRE(made.find("turns"));
    CHECK(made["turns"]["events"].asInt() == 1);
    CHECK(made["turns"]["clamped"].asInt() == 1);
    auto head = r.app->head().version;
    auto checked = r.run("music.check", R"({"item":"it_1","outline":true,"at":0})");
    CHECK(checked["turns"] == made["turns"]);
    auto first = checked["outline"].at(0);
    CHECK(first == checked["active"].at(0));
    CHECK_FALSE(checked["outline"].at(1).find("turn"));
    const auto change = first["turn"]["Open"];
    CHECK(change.find("base")->asDouble() == .5);
    CHECK(change.find("amount")->asDouble() == .6);
    CHECK(change.find("value")->asDouble() == 1);
    CHECK(change.find("clamped")->asBool());
    auto path = r.run("music.trace", R"({"item":"it_1","event":1,"detail":true})");
    CHECK(path["solo"] == first);
    bool seen = false;
    for (const auto& stage : path["stages"].asArray()) {
        if (*stage.find("op") != "knob") continue;
        REQUIRE(stage.find("turn"));
        CHECK(*stage.find("turn") == change);
        CHECK(stage.find("value")->asDouble() == 1);
        seen = true;
    }
    REQUIRE(seen);
    auto key = r.run("music.trace", R"({"item":"it_1","key":48,"detail":true})");
    for (const auto& stage : key["stages"].asArray()) {
        CHECK_FALSE(stage.find("turn"));
        if (*stage.find("op") == "knob") CHECK(stage.find("value")->asDouble() == .5);
    }
    auto played = r.run("music.preview",
                        R"({"item":"it_1","event":1,"preview":false,"include_audio":false})");
    CHECK(played["solo"] == first);
    auto changed =
        r.run("music.check", R"({"item":"it_1","controls":{"Open":0.2},"outline":true})");
    CHECK(changed["turns"]["clamped"].asInt() == 0);
    auto shifted = changed["outline"].at(0);
    CHECK(shifted["turn"]["Open"]["value"].asDouble() == doctest::Approx(.8));
    CHECK(r.app->head().version == head);
    auto again = r.run("music.write", kItem);
    CHECK(again["turns"] == made["turns"]);
    CHECK_FALSE(r.run("music.get", kItem)["modified"].asBool());
}
TEST_CASE("music: locate a strike in recorded audio before remapping it to today's tempo") {
    Rig r;
    r.run(
        "music.write",
        R"json({"track":"tr_1","position":4,"length":4,"source":"local v=instrument('Rod',sine(pitch)*decay(.1))\nplay(v,0,60,.5)\nplay(v,1,62,.5)\nplay(v,2,64,.5)\nplay(v,3,65,.5)"})json");
    r.run("tempo.set", R"({"points":[{"beat":0,"bpm":60}]})");
    const auto point = [&](double beat) {
        return requireValue(r.bus->execute(
            {"music.check", Value::object({{"item", "it_1"}, {"at", beat}}), origin}));
    };
    auto check = point(1.1);
    REQUIRE(check["active_count"].asInt() == 1);
    CHECK(check["source_beat"].asDouble() == doctest::Approx(2.2));
    CHECK(check["source_frame"].asInt() == 105600);
    CHECK(check["active"].at(0).find("pitch")->asInt() == 64);
    check = point(2.1);
    CHECK(check["active_count"].asInt() == 0);
    CHECK(check["source_beat"].asDouble() == -1);
    r.run("item.set", R"({"item":"it_1","loop":true})");
    check = point(3.1);
    CHECK(check["source_beat"].asDouble() == doctest::Approx(2.2));
    REQUIRE(check["active_count"].asInt() == 1);
    CHECK(check["active"].at(0).find("pitch")->asInt() == 64);
    r.run("music.write", kItem);
    check = point(1.1);
    CHECK(check["source_beat"].asDouble() == doctest::Approx(1.1));
    REQUIRE(check["active_count"].asInt() == 1);
    CHECK(check["active"].at(0).find("pitch")->asInt() == 62);
}

// Computed buffers (ADR-0150) appear in music.check and music.preview only
// when the score uses them, as finite JSON that repeats exactly.
Value withSource(const std::string& source, bool preview = false) {
    auto args = Value::object({{"source", source}, {"length", 2}, {"seed", 5}});
    if (preview) args["preview"] = false;
    return args;
}
// The limits of docs/specs/music-buffers.md.
void checkBufferLimits(Value buffers) {
    CHECK(buffers["work_limit"].asInt() == 600000000);
    CHECK(buffers["memory_limit"].asInt() == 128 * 1024 * 1024);
    CHECK(buffers["play_limit"].asInt() == 64);
    CHECK(buffers["work"].asInt() > 0);
    CHECK(buffers["work"].asInt() <= buffers["work_limit"].asInt());
    CHECK(buffers["created"].asInt() > 0);
    CHECK_FALSE(buffers.find("peak_bytes"));
    CHECK_FALSE(buffers.find("collections"));
    CHECK(json::write(buffers));
}

TEST_CASE("music buffers: a score that only computes reports its work but plays nothing") {
    Rig r;
    // Garbage from the loop exercises the collector without changing the answer.
    const std::string source =
        "local x = buffer.linspace(0, 1, 4096)\n"
        "for i = 1, 40 do x = (x * 0.5 + 0.25):sqrt() end\n"
        "report('mean', x:mean())\n"
        "emit(sine(440) * decay(.1), 0, 1, .5)";
    auto check = r.run("music.check", json::writeCompact(withSource(source)));
    REQUIRE(check.find("buffers"));
    auto buffers = check["buffers"];
    checkBufferLimits(buffers);
    CHECK(buffers["played"].size() == 0);
    CHECK_FALSE(buffers["offline_only"].asBool());
    CHECK_FALSE(buffers.find("live"));
    for (int i = 0; i < 3; ++i)
        CHECK(json::identical(r.run("music.check", json::writeCompact(withSource(source))), check));
    auto preview = r.run("music.preview", json::writeCompact(withSource(source, true)));
    CHECK(json::identical(preview["buffers"], buffers));
}

TEST_CASE("music buffers: played buffers are described, repeat exactly and replay as a take") {
    Rig r;
    const std::string source =
        "local span = buffer.time(0.3)\n"
        "local hit = (span * (2 * pi * 220)):sin() * buffer.linspace(1, 0, #span)\n"
        "emit(hit:play(t), 0, beat_at(hit:seconds()), 0.8)";
    auto check = r.run("music.check", json::writeCompact(withSource(source)));
    REQUIRE(check.find("buffers"));
    auto buffers = check["buffers"];
    checkBufferLimits(buffers);
    CHECK(buffers["offline_only"].asBool());
    CHECK(buffers["live"].asString().find("music.instrument") != std::string::npos);
    REQUIRE(buffers["played"].size() == 1);
    auto use = buffers["played"].at(0);
    CHECK(use["line"].asInt() == 3);
    const double rate = check["sample_rate"].asDouble();
    CHECK(use["sample_rate"].asDouble() == rate);
    CHECK(use["frames"].asInt() == static_cast<std::int64_t>(std::llround(0.3 * rate)));
    CHECK(use["seconds"].asDouble() == doctest::Approx(0.3));
    CHECK(use["peak"].asDouble() > 0.5);
    CHECK(use["peak"].asDouble() <= 1);
    CHECK(use["rms"].asDouble() > 0);
    CHECK(use["rms"].asDouble() < use["peak"].asDouble());
    for (int i = 0; i < 3; ++i)
        CHECK(json::identical(r.run("music.check", json::writeCompact(withSource(source))), check));
    auto preview = r.run("music.preview", json::writeCompact(withSource(source, true)));
    CHECK(json::identical(preview["buffers"], buffers));
    CHECK(preview["peak"].asDouble() > 0);
    auto again = r.run("music.preview", json::writeCompact(withSource(source, true)));
    CHECK(json::identical(again["buffers"], buffers));
    CHECK(json::identical(again["peak"], preview["peak"]));
    auto args = withSource(source);
    args["track"] = "tr_1";
    auto made = r.run("music.write", json::writeCompact(args));
    CHECK(made["take"] == "tk_1");
    auto take = r.run("music.preview", R"({"item":"it_1","preview":false})");
    CHECK(json::identical(take["buffers"], buffers));
    CHECK(requireValue(sha256File(take["path"].asString())) ==
          r.run("music.get", kItem)["recipe"]["output_hash"]);
}

TEST_CASE("music buffers: scores without buffers keep their answers unchanged") {
    Rig r;
    r.run("music.write", kBell);
    CHECK_FALSE(r.run("music.check", kItem).find("buffers"));
    CHECK_FALSE(r.run("music.check", R"({"item":"it_1","at":0.5})").find("buffers"));
    CHECK_FALSE(r.run("music.preview", R"({"item":"it_1","preview":false})").find("buffers"));
    // A table named buffer is just a variable when the namespace goes unused.
    const std::string shadow = "local buffers = {1, 2}\nemit(sine(110 * #buffers), 0, 1, .5)";
    CHECK_FALSE(r.run("music.check", json::writeCompact(withSource(shadow))).find("buffers"));
}

TEST_CASE("music buffers: only the voice that plays a buffer is refused as a live instrument") {
    Rig r;
    const std::string source =
        "local span = buffer.time(0.25)\n"
        "local hit = (span * (2 * pi * 330)):sin() * buffer.linspace(1, 0, #span)\n"
        "local tape = instrument('Tape', hit:play(t))\n"
        "local glass = instrument('Glass', sine(pitch) * decay(.2))\n"
        "play(tape, 0, 'C4', .5)\n"
        "play(glass, .5, 'E4', .5)";
    auto check = r.run("music.check", json::writeCompact(withSource(source)));
    REQUIRE(check.find("buffers"));
    CHECK(check["buffers"]["offline_only"].asBool());
    REQUIRE(check["buffers"]["played"].size() == 1);
    CHECK(check["buffers"]["played"].at(0).find("line")->asInt() == 3);
    CHECK(check["instruments"].size() == 2);
    CHECK(check["instrument_nodes"].find("Tape"));
    CHECK(check["instrument_nodes"].find("Glass"));
    const auto before = r.app->head().version;
    const auto live = [&](const char* name) {
        auto args = withSource(source);
        args["target"] = "source";
        args["instrument"] = name;
        return r.call("music.instrument", json::writeCompact(args));
    };
    const auto refused = requireError(live("Tape"));
    CHECK(refused.code == "music.buffer");
    CHECK(refused.path == "/args/source");
    CHECK_FALSE(refused.hint.empty());
    auto glass = requireValue(live("Glass"));
    CHECK(glass["source"].asString().find("voiceHz(") != std::string::npos);
    CHECK(r.app->head().version == before);
}

TEST_CASE("music: each score command takes its own members and names their choices") {
    Rig r;
    const auto members = [&](std::string_view command) {
        std::set<std::string> out;
        for (const auto& m : r.registry.find(command)->argsSchema.find("properties")->asObject())
            out.insert(m.key);
        return out;
    };
    const auto check = members("music.check"), trace = members("music.trace"),
               preview = members("music.preview"), write = members("music.write"),
               instrument = members("music.instrument"), automate = members("music.automate");
    for (const auto* shared : {"source", "library", "patch", "input", "part", "controls", "job"})
        for (const auto& command : {check, trace, preview, write, instrument, automate})
            CHECK(command.contains(shared));
    CHECK(check.contains("at"));
    for (const auto* other : {"key", "event", "track", "mix", "tap", "name", "bins", "target"})
        CHECK_FALSE(check.contains(other));
    for (const auto* other : {"env", "automation_item", "mix", "track", "at", "edits", "tap"})
        CHECK_FALSE(trace.contains(other));
    for (const auto* other : {"item", "fx", "voice_file", "key", "track", "edits"})
        CHECK_FALSE(automate.contains(other));
    CHECK(write.contains("new_track"));
    CHECK_FALSE(write.contains("env"));
    CHECK(instrument.contains("copy_notes"));
    CHECK_FALSE(instrument.contains("key"));
    CHECK(preview.contains("swap"));
    const auto description = [&](std::string_view command) {
        return r.registry.find(command)->argsSchema.find("description")->asString();
    };
    CHECK(description("music.check").find("at most one of item, env and automation_item") !=
          std::string::npos);
    CHECK(description("music.write").find("new_track") != std::string::npos);
    CHECK(description("music.preview").find("loop needs play") != std::string::npos);
    CHECK(description("music.trace").find("needs a strike") != std::string::npos);
    CHECK(description("music.automate").find("fx") == std::string::npos);
    // A member of another score command says where it belongs.
    const auto e =
        requireError(r.call("music.check", R"json({"source":"note(0,'C4',1)","key":60})json"));
    CHECK(e.code == "command.invalid_args");
    CHECK(e.hint.find("key belongs to music.trace or music.preview") != std::string::npos);
}

TEST_CASE("music: invalid combinations keep their errors and valid ones still run") {
    Rig r;
    r.run("music.write", kBell);
    const auto version = r.app->head().version;
    constexpr auto kSource = R"json("source":"play(sine(pitch)*decay(.1),0,'C4',1)")json";
    struct Case {
        std::string command, args, code, path;
    };
    const std::vector<Case> cases{
        {"music.check", R"("library":"x")", "music.source", "/library"},
        {"music.check", R"("library_hash":"sha256:)" + std::string(64, 'a') + R"(")",
         "music.library.name", "/library"},
        {"music.check", R"("fx_hash":"sha256:)" + std::string(64, 'a') + R"(")", "music.instrument",
         "/fx_hash"},
        {"music.check", R"("voice_file":"/x.instrument","library":"x")", "music.voice",
         "/voice_file"},
        {"music.check", R"("code_lanes":["ch1:cc64"])", "music.edits", "/code_lanes"},
        {"music.check", R"("env":"en_1","automation_item":"ai_1")", "music.destination", "/env"},
        {"music.check", R"("cover":true)", "music.destination", "/env"},
        {"music.check", R"("item":"it_1","position":1)", "music.destination", "/item"},
        {"music.check", R"("expect_hash":"sha256:)" + std::string(64, 'a') + R"(")",
         "music.destination", "/expect_hash"},
        {"music.trace", "", "music.trace", "/event"},
        {"music.trace", R"("event":1,"key":60)", "music.key", "/key"},
        {"music.trace", R"("velocity":0.5,"event":1)", "music.key", "/key"},
        {"music.preview", R"("tap":"s1")", "music.trace", "/event"},
        {"music.preview", R"("event":1,"tap":"s1","without":"s2")", "music.trace", "/event"},
        {"music.preview", R"("swap":{"stage":"s1","op":"saw"})", "music.trace", "/swap"},
        {"music.preview", R"("event":1,"swap":{"stage":"s1","op":"harmonics"})", "music.harmonics",
         "/swap/levels"},
        {"music.preview", R"("track":"tr_1")", "music.destination", "/mix"},
        {"music.preview", R"("mix":true)", "music.destination", "/track"},
        {"music.preview", R"("item":"it_1","mix":true,"event":1)", "music.event", "/event"},
        {"music.preview", R"("loop":true)", "music.preview", "/loop"},
        {"music.preview", R"("play":true,"include_audio":true)", "music.preview", "/include_audio"},
        {"music.preview", R"("job":true,"include_audio":true)", "music.job", "/job"},
        {"music.write", "", "music.destination", "/track"},
        {"music.write", R"("track":"tr_1","position":1,"bar":2)", "music.position", "/position"},
        {"music.write", R"("new_track":true,"track":"tr_1")", "music.destination", "/new_track"},
        {"music.instrument", R"("path":"/x.instrument")", "music.target", "/path"},
        {"music.instrument", R"("copy_notes":true)", "music.target", "/target"},
        {"music.instrument", R"("target":"fx")", "music.target", "/fx"},
        {"music.automate", "", "music.destination", "/env"},
    };
    for (const auto& c : cases) {
        const auto args = std::string("{") + kSource + (c.args.empty() ? "" : ",") + c.args + "}";
        CAPTURE(c.command);
        CAPTURE(args);
        const auto e = requireError(r.call(c.command, args));
        CHECK(e.code == c.code);
        CHECK(e.path == "/args" + c.path);
    }
    // Without source, a score needs an item, a drawing or a voice.
    CHECK(requireError(r.call("music.check", "{}")).path == "/args/source");
    // Explicit source on an existing item is a revision, not two sources.
    auto revised = r.run("music.check", std::string(R"({"item":"it_1",)") + kSource + "}");
    CHECK(revised["events"].asInt() == 1);
    auto heard = r.run("music.preview", R"({"item":"it_1","event":1,"preview":false})");
    CHECK(heard["solo"]["event"].asInt() == 1);
    CHECK(r.app->head().version == version);
}
}  // namespace
