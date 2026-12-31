// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.import and clip.import: a worker reads and copies the files, and what the project then has
// is what item.add and clip.add would have given it.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/importable.h>
#include <supple/midi/midi.h>
#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app_test_support.h"
#include "declared_errors.h"
#include "job_gate.h"
#include "supple/model/launcher.h"
#include "supple/model/schemas.h"

using namespace app_test;
using namespace engine_fixture;

namespace {

using Names = std::vector<std::string>;

struct Rig {
    Rig() {
        AppOptions o;
        o.workdir = root.path / "work";
        o.jobStartedHook = gate.hook();
        o.jobFinishedHook = [this] {
            finished.fetch_add(1);
            finished.notify_all();
        };
        app = engine_fixture::createApp(o);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        app->setCopyImportedMedia(true);
        run("track.add", R"({"name": "Keys"})");
        run("project.save", json::Value::object({{"path", song.string()}}));
    }
    ~Rig() { gate.open(); }  // the app waits for its workers
    json::Value run(const std::string& command, json::Value args) {
        return requireValue(bus->execute({command, std::move(args), kTest}));
    }
    json::Value run(const std::string& command, const char* args = "{}") {
        return run(command, j(args));
    }
    // A WAV beside the project; as long as the others of its `frames`.
    std::string sound(const std::string& name, float level, std::size_t frames = 480) {
        audio::AudioData audio;
        audio.sampleRate = 48000;
        audio.channels.assign(1, std::vector<float>(frames, level));
        const fs::path file = (root.path / name).make_preferred();
        fs::create_directories(file.parent_path());
        REQUIRE(audio::writeWav(file, audio));
        return file.string();
    }
    static json::Value args(const Names& files, const char* others = "{}") {
        auto out = j(others);
        out["files"] = json::Value::array();
        for (const auto& file : files) out["files"].push_back(file);
        return out;
    }
    std::string start(const Names& files, const char* others = "{}") {
        return run("item.import", args(files, others))["job"].asString();
    }
    // One whose worker is held before it begins.
    std::string startHeld(const Names& files, const char* others = "{}") {
        gate.close();
        const std::string job = start(files, others);
        gate.awaitHeld();
        return job;
    }
    json::Value wait(const std::string& job) {
        return run("job.wait", json::Value::object({{"job", job}, {"timeout_s", 30}}));
    }
    json::Value done(const std::string& job) {
        json::Value ended = wait(job);
        INFO(requireValue(json::write(ended)));
        REQUIRE(ended["status"].asString() == "done");
        return std::move(ended["result"]);
    }
    std::string failed(const std::string& job) {
        json::Value ended = wait(job);
        REQUIRE(ended["status"].asString() == "failed");
        return ended["error"]["code"].asString() + " " +
               (ended["error"].find("path") ? ended["error"]["path"].asString() : "");
    }
    void awaitFinished(int workers) {
        for (int n = finished; n < workers; n = finished) finished.wait(n);
    }
    // What the project's media folder holds, unfinished files included.
    Names copies() const {
        Names out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(app->mediaDir(), ec), end; !ec && it != end;
             it.increment(ec))
            if (it->is_regular_file())
                out.push_back(it->path().lexically_relative(app->mediaDir()).generic_string());
        std::sort(out.begin(), out.end());
        return out;
    }
    std::string steps() const { return app->versions().history(1).front()->txn.label; }

    Root root;
    engine_fixture::JobGate gate;
    std::atomic<int> finished{0};
    const fs::path song = root.path / "song/song.json";
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
};

json::Value contents(const model::Session& s) {
    auto out = json::Value::object();
    for (auto& [key, value] : {std::pair<const char*, json::Value>{"media", json::Value::array()},
                               {"items", json::Value::array()},
                               {"tracks", json::Value::array()}})
        out[key] = value;
    for (const auto& e : s.media) out["media"].push_back(model::toJson(*e.value));
    for (const auto& e : s.items) out["items"].push_back(model::toJson(*e.value));
    for (const auto& e : s.tracks) out["tracks"].push_back(e.value->name);
    return out;
}

}  // namespace

TEST_CASE("files that are imported are what item.add makes of them, in one undo step") {
    Rig r;
    const Names files{r.sound("in/drums.wav", .1f), r.sound("in/bass.wav", .2f, 960)};
    const auto before = contents(r.app->head());

    r.run("item.add",
          json::Value::object({{"track", "tr_1"}, {"position", 2.0}, {"audio_file", files[0]}}));
    r.run("track.add", R"({"name": "bass"})");
    r.run("item.add",
          json::Value::object({{"track", "tr_2"}, {"position", 2.0}, {"audio_file", files[1]}}));
    const auto added = contents(r.app->head());
    const Names media = r.copies();
    CHECK(media == Names{"bass.wav", "drums.wav"});
    for (int i = 0; i < 3; ++i) r.run("history.undo");
    REQUIRE(contents(r.app->head()) == before);
    for (const auto& file : media) fs::remove(r.app->mediaDir() / file);

    auto made = r.done(r.start(files, R"({"track": "tr_1", "position": 2})"));
    REQUIRE(made["items"].size() == 2);
    CHECK(made["items"].at(0).find("track")->asString() == "tr_1");
    CHECK(made["items"].at(0).find("position")->asDouble() == 2.0);
    CHECK(made["items"].at(1).find("file")->asString() == files[1]);
    const auto& s = r.app->head();
    REQUIRE(s.media.size() == 2);
    for (const auto& source : s.media) {
        CHECK(fs::path(source.value->path).is_relative());
        CHECK(requireValue(sha256File(r.app->mediaDir() / source.value->path)) ==
              source.value->hash);
    }
    CHECK(r.copies() == media);
    // Ids go on counting after an undo; everything else is the same.
    const auto now = contents(s);
    CHECK(*now.find("media") == *added.find("media"));
    CHECK(*now.find("tracks") == *added.find("tracks"));
    CHECK(s.items.size() == 2);

    CHECK(r.steps() == "Import files");
    r.run("history.undo");
    CHECK(contents(r.app->head()) == before);
    r.run("history.redo");
    CHECK(contents(r.app->head()) == now);
}

TEST_CASE("the same bytes are one source and one file, however they are imported") {
    Rig r;
    const std::string loop = r.sound("in/loop.wav", .1f), again = r.sound("in/again.wav", .1f),
                      other = r.sound("in/other/loop.wav", .2f);
    r.done(r.start({loop, again, other}));
    CHECK(r.app->head().media.size() == 2);
    CHECK(r.app->head().items.size() == 3);
    CHECK(r.copies() == Names{"loop-2.wav", "loop.wav"});
    // Now the project has them, or its folder has.
    r.done(r.start({again, other}));
    CHECK(r.app->head().media.size() == 2);
    CHECK(r.app->head().items.size() == 5);
    for (int i = 0; i < 2; ++i) r.run("history.undo");
    REQUIRE(r.app->head().media.size() == 0);
    r.done(r.start({other}));
    CHECK(r.app->head().media.begin()->value->path == "loop-2.wav");
    CHECK(r.copies() == Names{"loop-2.wav", "loop.wav"});
}

TEST_CASE("an imported file is not read again on the model thread") {
    Rig r;
    const std::string loop = r.sound("in/loop.wav", .1f);
    r.done(r.start({loop}));
    // Other bytes that size and time do not tell from the ones the worker read: whoever reads the
    // file now finds another hash.
    const auto time = fs::last_write_time(loop);
    r.sound("in/loop.wav", .2f);
    fs::last_write_time(loop, time);
    r.run("item.add", json::Value::object({{"track", "tr_1"}, {"audio_file", loop}}));
    CHECK(r.app->head().items.size() == 2);
    CHECK(r.app->head().media.size() == 1);
}

TEST_CASE("an import that does not come to its end leaves nothing behind") {
    Rig r;
    const std::string loop = r.sound("in/loop.wav", .1f);
    const auto before = contents(r.app->head());
    SUBCASE("cancelled") {
        const std::string job = r.startHeld({loop});
        r.run("job.cancel", json::Value::object({{"job", job}}));
        r.gate.open();
        CHECK(r.wait(job)["status"].asString() == "cancelled");
        r.awaitFinished(1);
        r.app->tick();
        CHECK(contents(r.app->head()) == before);
    }
    SUBCASE("one of the files is no audio") {
        REQUIRE(writeFileAtomic(r.root.path / "notes.wav", "not audio"));
        CHECK(r.failed(r.start({loop, (r.root.path / "notes.wav").string()})) ==
              "audio.format /files/1");
        CHECK(contents(r.app->head()) == before);
    }
    SUBCASE("its track is gone") {
        const std::string job = r.startHeld({loop}, R"({"track": "tr_1"})");
        r.run("track.remove", R"({"track": "tr_1"})");
        r.gate.open();
        CHECK(r.failed(job) == "track.unknown /track");
        CHECK(r.app->head().items.size() == 0);
    }
    SUBCASE("a file is still written to") {
        const std::string job = r.start({loop});
        r.awaitFinished(1);
        r.sound("in/loop.wav", .1f, 960);
        CHECK(r.failed(job).starts_with("media.changed"));
        CHECK(contents(r.app->head()) == before);
    }
    SUBCASE("another project is open by then") {
        const std::string job = r.startHeld({loop});
        r.gate.openDuring([&] { r.run("project.new"); });
        CHECK(r.wait(job)["status"].asString() == "cancelled");
        CHECK(r.app->head().media.size() == 0);
        CHECK_FALSE(fs::exists(r.root.path / "song/media/loop.wav"));
    }
    CHECK(r.copies().empty());
}

TEST_CASE("a project saved elsewhere during an import has the files in its new folder") {
    Rig r;
    const std::string loop = r.sound("in/loop.wav", .1f);
    const std::string job = r.startHeld({loop});
    const fs::path other = r.root.path / "other/other.json";
    r.run("project.save", json::Value::object({{"path", other.string()}}));
    r.gate.open();
    r.done(job);
    CHECK(r.app->mediaDir() == other.parent_path() / "media");
    CHECK(r.copies() == Names{"loop.wav"});
    CHECK(r.app->head().media.begin()->value->path == "loop.wav");
    CHECK_FALSE(fs::exists(r.song.parent_path() / "media/loop.wav"));
}

TEST_CASE("a project that does not copy imports names the file where it is") {
    Rig r;
    r.app->setCopyImportedMedia(false);
    const std::string loop = r.sound("in/loop.wav", .1f);
    r.done(r.start({loop}));
    CHECK(r.app->head().media.begin()->value->path == loop);
    CHECK_FALSE(r.app->head().media.begin()->value->hash.empty());
    CHECK(r.copies().empty());
}

TEST_CASE("MIDI files are imported beside audio, and where they go is checked at once") {
    Rig r;
    midi::Sequence notes;
    notes.ppq = 480;
    notes.length = 960;
    notes.notes.push_back({.start = 0, .length = 480, .channel = 0, .pitch = 60, .velocity = 100});
    const fs::path tune = r.root.path / "in/tune.MID";
    const std::string loop = r.sound("in/loop.wav", .1f);
    REQUIRE(writeFileAtomic(tune, requireValue(midi::writeSmf(notes, {}, {}))));
    auto made = r.done(r.start({tune.string(), loop}, R"({"bar": 2})"));
    CHECK(made["items"].at(0).find("length")->asDouble() == 2.0);
    CHECK(made["items"].at(1).find("position")->asDouble() == 4.0);
    CHECK(r.app->head().midi.size() == 1);
    CHECK(r.app->head().media.size() == 1);

    const auto refused = [&](const char* others) {
        return requireError(r.bus->execute({"item.import", Rig::args({loop}, others), kTest})).code;
    };
    CHECK(refused(R"({"track": "tr_77"})") == "track.unknown");
    r.run("track.add", R"({"type": "buss", "name": "Sum"})");
    const auto& tracks = r.app->head().tracks;
    const auto buss = std::find_if(tracks.begin(), tracks.end(),
                                   [](const auto& e) { return e.value->name == "Sum"; });
    CHECK_FALSE(refused((R"({"track": ")" + (*buss).id.str() + R"("})").c_str()).empty());
}

TEST_CASE("files become clips in the scenes from one on, as one undo step or not at all") {
    Rig r;
    for (int i = 0; i < 3; ++i) r.run("scene.add");
    const Names loops = {r.sound("verse.wav", 0.5f, 48000), r.sound("chorus.wav", 0.25f, 24000)};
    const auto import = [&](const Names& files, const char* others) {
        return r.bus->execute({"clip.import", Rig::args(files, others), kTest});
    };
    auto made = r.done(
        requireValue(import(loops, R"({"track": "tr_1", "scene": "sc_2"})"))["job"].asString());
    CHECK(r.app->head().items.empty());
    REQUIRE(made["clips"].size() == 2);
    const model::Session s = r.app->head();
    REQUIRE(s.clips.size() == 2);
    const std::vector<std::pair<std::string, double>> expected = {{"verse", 1}, {"chorus", 0.5}};
    for (std::uint32_t i = 0; i < 2; ++i) {
        const auto id = model::clipAt(s, {model::Kind::Track, 1}, {model::Kind::Scene, i + 2});
        REQUIRE(id);
        CHECK(id->str() == made["clips"].at(i).find("clip")->asString());
        const model::Clip& clip = *s.clips.find(*id);
        CHECK(clip.name == expected[i].first);
        CHECK(clip.length == expected[i].second);
    }
    CHECK(r.copies() == Names{"chorus.wav", "verse.wav"});
    CHECK(r.steps() == "Import files");

    // What does not fit is told before anything is read, and nothing of it is made.
    const auto refused = [&](const Names& files, const char* others) {
        const Error error = requireError(import(files, others));
        return error.code + " " + error.path;
    };
    CHECK(refused(loops, R"({"track": "tr_1", "scene": "sc_1"})") == "clip.occupied /args/files");
    CHECK(refused({loops[0]}, R"({"track": "tr_1", "scene": "sc_2"})") ==
          "clip.occupied /args/scene");
    r.run("track.add", R"({"name": "Bass"})");
    CHECK(refused(loops, R"({"track": "tr_2", "scene": "sc_3"})") == "import.scenes /args/files");
    CHECK(refused(loops, R"({"track": "tr_0", "scene": "sc_1"})") == "clip.track /args/track");
    CHECK(refused(loops, R"({"track": "tr_2", "scene": "sc_9"})") == "scene.unknown /args/scene");
    r.run("history.undo");
    r.run("history.undo");
    CHECK(r.app->head().clips.empty());

    // A cell that is taken while the files are read stops them all.
    r.gate.close();
    const std::string job =
        requireValue(import(loops, R"({"track": "tr_1", "scene": "sc_1"})"))["job"].asString();
    r.gate.awaitHeld();
    r.run("clip.add", R"({"track": "tr_1", "scene": "sc_2"})");
    r.gate.open();
    CHECK(r.failed(job) == "clip.occupied /files/1");
    CHECK(r.app->head().clips.size() == 1);
}

TEST_CASE("the commands that import a file declare what reading and copying it answers") {
    EngineRegistry registry;
    const std::set<std::string> others = {
        "file.cancelled",    // a job that is stopped, which has no error
        "audio.sequential",  // FrameReader's, not a file's description
        "render.nonfinite",  // new_media.cpp's float WAV, a render's
        "media.moved",       // a project saved elsewhere meanwhile, where the import begins again
        "media.conflict",    // media_files.cpp's copy of a whole folder
        "recover.outside",
        "recover.not_file",  // its files for a recovery
        "project.memory",
        "midi.smf_too_large",  // a file that is written
        "midi.channel_range",  // the arguments' own range keeps it out
        "import.tempo",
        "import.scenes",  // each of one of the two commands in the file
    };
    CHECK(declares(*registry.find("item.import"), "import.tempo"));
    CHECK(declares(*registry.find("clip.import"), "import.scenes"));
    std::string undeclared;
    const auto check = [&](const char* name, const std::map<std::string, std::string>& codes) {
        const cmd::CommandInfo* info = registry.find(name);
        REQUIRE(info);
        for (const auto& [code, file] : codes)
            if (!others.count(code) && !declares(*info, code))
                undeclared += std::string(name) + ": " + code + " (" + file + ")\n";
    };
    const auto read =
        codesIn({"libs/audio-file/src/decoder.cpp", "libs/midi/src/smf.cpp",
                 "host/engine/src/project/media_files.cpp", "libs/core-base/src/sha256.cpp"});
    CHECK(read.count("audio.format"));
    CHECK(read.count("midi.smf_invalid"));
    for (const char* name : {"item.add", "clip.add", "item.import", "clip.import"})
        check(name, read);
    for (const char* name : {"item.import", "clip.import"})
        check(name, codesIn({"host/engine/src/items/item_import_command.cpp",
                             "host/engine/src/project/media_import.cpp",
                             "host/engine/src/project/new_media.cpp"}));
    INFO("undeclared:\n" << undeclared);
    CHECK(undeclared.empty());
}

TEST_CASE("what can be imported is told by the extension, in any case") {
    for (const char* name : {"a.wav", "a.AIF", "a.aiff", "a.aifc", "a.flac", "a.mp3", "a.Ogg"}) {
        CAPTURE(name);
        REQUIRE(importType(name));
        CHECK_FALSE(importType(name)->midi);
    }
    CHECK(importType("b/a.b.MIDI")->midi);
    for (const char* name : {"notes.txt", "wav", ".wav", "a."}) CHECK_FALSE(importType(name));
}
