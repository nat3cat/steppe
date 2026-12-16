// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/test/result.h>
#include <condition_variable>
#include <mutex>
#include "engine_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace engine_fixture;
namespace {
using Value = json::Value;
namespace fs = std::filesystem;
const cmd::Origin origin{cmd::Origin::Type::Test, "music", {}};
struct Rig {
    ProcessTempDir dir{"supple-score-", true};
    EngineRegistry registry;
    std::unique_ptr<engine::EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Rig(engine::AppOptions options = {}) {
        options.workdir = dir.path;
        options.scratchDir = dir.path / "unsaved";
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Bells"})");
    }
    Result<Value> call(std::string name, std::string_view args = "{}") {
        return bus->execute({std::move(name), requireValue(json::parse(args)), origin});
    }
    Value run(std::string name, std::string_view args = "{}") {
        return requireValue(call(std::move(name), args));
    }
};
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

TEST_CASE("music: jobs on different tracks survive a fader move and one another") {
    std::mutex mutex;
    std::condition_variable cv;
    int finished = 0;
    engine::AppOptions options;
    options.jobFinishedHook = [&] {
        std::lock_guard lock(mutex);
        ++finished;
        cv.notify_all();
    };
    Rig r(options);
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
    {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return finished == 2; });
    }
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
        std::mutex mutex;
        std::condition_variable cv;
        bool finished = false;
        engine::AppOptions options;
        options.jobFinishedHook = [&] {
            std::lock_guard lock(mutex);
            finished = true;
            cv.notify_all();
        };
        Rig r(options);
        auto args = requireValue(json::parse(kBell));
        args["job"] = true;
        auto result = requireValue(r.bus->execute({"music.write", args, origin}));
        const auto job = result["job"].asString();
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return finished; });
        }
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
    std::mutex mutex;
    std::condition_variable cv;
    bool finished = false;
    engine::AppOptions options;
    options.jobFinishedHook = [&] {
        std::lock_guard lock(mutex);
        finished = true;
        cv.notify_all();
    };
    Rig r(options);
    r.run("music.write", kBell);
    auto job = r.run(
        "music.write",
        R"json({"input":"it_1","source":"emit(sample(t),0,2)","new_track":true,"job":true})json");
    {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return finished; });
    }
    r.run("item.set", R"({"item":"it_1","length":1})");
    auto result = r.run("job.wait", json::writeCompact(job));
    CHECK(result["status"] == "failed");
    CHECK(result["error"]["code"] == "music.stale");
    CHECK(r.app->head().items.size() == 1);
}

}  // namespace
