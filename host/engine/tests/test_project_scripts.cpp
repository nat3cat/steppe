// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The DSP scripts kept beside a project play when it is opened (docs/specs/project-transfer.md):
// in <folder>/scripts and in <media>/scripts, after the user's library, and only while it is open.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/commands/script_library.h>
#include <supple/engine/realtime.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
using Sound = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

struct Folder {
    fs::path path = test::uniqueTempDir("supple-project-scripts-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

// One app whose libraries are all in a folder of its own.
struct Studio {
    Folder root;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Studio() {
        AppOptions options;
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.pluginPath = {kPlayer};
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> reply(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "scripts", {}}});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(reply(name, std::move(args)), at);
    }
    // Opening and saving warn of the scripts; the messages, one a line.
    std::string project(const std::string& name, const fs::path& path) {
        std::vector<schema::Warning> warnings;
        const Status done =
            name == "open" ? app->open(path, &warnings) : app->save(path, &warnings);
        REQUIRE_MESSAGE(done, (done ? "" : done.error().toString()));
        std::string out;
        for (const auto& w : warnings)
            if (w.code == "project.scripts") out += w.message + "\n";
        return out;
    }
    bool lists(const std::string& id) { return bool(app->plugins().find(id)); }
    Sound mix(const std::string& name) {
        auto made = run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}));
        return requireValue(audio::readAudio(fs::path(made["path"].asString()))).channels;
    }
};

bool heard(const Sound& sound) {
    for (const auto& channel : sound)
        for (float v : channel)
            if (std::abs(v) > .01f) return true;
    return false;
}

std::string trim(const std::string& id, const std::string& factor) {
    return "#include <supple/script.h>\n\nstruct Trim : Effect {\n"
           "    static constexpr Info info = {.name = \"Trim\", .id = \"" +
           id +
           "\"};\n    void process(Block& io) {\n"
           "        for (int c = 0; c < io.channels; ++c)\n"
           "            for (int i = 0; i < io.frames; ++i) io[c][i] *= " +
           factor + ";\n    }\n};\n";
}
const std::string kTrim = "com.example.trim";
const std::string kSea = R"lua(
local sea = instrument("Sea", (noise()*.3 + sine(pitch)*.7) * decay(.2) * adsr(.002,0,1,.02))
play(sea, 0, 57, .25, .4)
)lua";
const std::string kTape = R"lua(
local shape = knob("Shape", .1, .05, .5)
instrument("Tape", sample(shape + t*pitch/440) * velocity * adsr(.002,.04,.6,.02))
)lua";

void write(const fs::path& scripts, const std::string& name, const std::string& source) {
    REQUIRE(writeFileAtomic(scripts / name / (name + ".cpp"), source));
}

// A song that needs three scripts, with all of them beside it and none in a library any more: a
// written effect, a generated voice, and a generated voice that plays a recording.
struct Song {
    Folder root;
    fs::path file = root.path / "song" / "song.json", scripts = root.path / "song" / "scripts";
    std::string sea, tape;
    Sound sound;
    Song() {
        Studio s;
        s.run("project.save", Value::object({{"path", file.string()}}));
        REQUIRE(s.run("dsp.write",
                      Value::object({{"name", "trim"}, {"source", trim(kTrim, "0.25f")}}))["ok"] ==
                true);
        auto voice = s.run("music.instrument", Value::object({{"source", kSea},
                                                              {"seed", 7},
                                                              {"length", 2},
                                                              {"copy_notes", true},
                                                              {"target", "track"}}));
        sea = voice["plugin"].asString();
        s.run("fx.add", Value::object({{"track", voice["track"]}, {"plugin", kTrim}}));
        auto recording = s.run("music.write", Value::object({{"source", "emit(sine(220),0,1,.3)"},
                                                             {"length", 2},
                                                             {"new_track", true}}));
        auto sampler = s.run(
            "music.instrument",
            Value::object({{"source", kTape}, {"input", recording["item"]}, {"target", "track"}}));
        tape = sampler["plugin"].asString();
        s.run("item.remove", Value::object({{"item", recording["item"]}}));
        s.run("music.write",
              Value::object({{"track", sampler["track"]}, {"source", "note(.8,69,.2,100)"}}));
        s.run("project.save");
        sound = s.mix("reference");
        REQUIRE(heard(sound));
        fs::rename(s.app->scriptDir(), scripts);
    }
};
}  // namespace

TEST_CASE("project scripts: a project plays the scripts and recordings beside it") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    const Song song;
    Studio s;
    REQUIRE(s.app->plugins().catalogue());  // read before the project names its folder
    CHECK_FALSE(s.lists(kTrim));
    CHECK(s.project("open", song.file).empty());
    for (const auto& id : {kTrim, song.sea, song.tape}) CHECK(s.lists(id));
    CHECK(s.mix("beside") == song.sound);

    // Nothing is copied to the library, and the commands read the scripts where they are.
    CHECK_FALSE(fs::exists(s.app->scriptDir()));
    auto got = s.run("dsp.get", Value::object({{"name", "trim"}}));
    CHECK(fs::equivalent(got["path"].asString(), song.scripts / "trim" / "trim.cpp"));
    CHECK(s.run("dsp.list")["scripts"].asArray().size() == 3);
    const auto fx = [&](const std::string& plugin) {
        for (const auto& row : s.app->head().fx)
            if (row.value->plugin.id == plugin) return row.id.str();
        FAIL("the song has no " << plugin);
        return std::string();
    };
    auto read = s.run("music.check", Value::object({{"fx", fx(song.tape)}}));
    CHECK(read["input"]["selector"].isString());

    // A bridge process started now finds them too.
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const auto& id : {kTrim, song.tape})
        s.run("fx.set", Value::object({{"fx", fx(id)}, {"isolation", "dedicated"}}));
    CHECK(s.mix("bridged") == song.sound);

    // Another project does not have them, whichever way the first one goes.
    s.run("project.new");
    for (const auto& id : {kTrim, song.sea, song.tape}) CHECK_FALSE(s.lists(id));
}

TEST_CASE("project scripts: the library's version of a script plays") {
    if (!fs::exists(kPlayer)) return;
    const Song song;
    Studio s;
    // The same source under any name is no news.
    write(s.app->scriptDir(), "mine", trim(kTrim, "0.25f"));
    CHECK(s.project("open", song.file).empty());
    CHECK(s.mix("same") == song.sound);
    s.run("project.new");

    write(s.app->scriptDir(), "mine", trim(kTrim, "0.5f"));
    const auto warned = s.project("open", song.file);
    CHECK(warned.find(kTrim) != std::string::npos);
    CHECK(warned.find(song.sea) == std::string::npos);
    CHECK(s.mix("louder") != song.sound);

    // An edit of the project's script is saved to the library, and plays from there.
    fs::remove_all(s.app->scriptDir());
    s.run("project.new");
    CHECK(s.project("open", song.file).empty());
    auto edits = Value::array();
    edits.push_back(Value::object({{"old", "0.25f"}, {"new", "0.5f"}}));
    auto edited = s.run("dsp.edit", Value::object({{"name", "trim"}, {"edits", std::move(edits)}}));
    CHECK(fs::equivalent(edited["path"].asString(), s.app->scriptDir() / "trim" / "trim.cpp"));
    CHECK(requireValue(readTextFile(song.scripts / "trim" / "trim.cpp")) == trim(kTrim, "0.25f"));
    CHECK(s.mix("edited") != song.sound);
}

TEST_CASE("project scripts: a save elsewhere says what stays behind") {
    if (!fs::exists(kPlayer)) return;
    const Song song;
    Studio s;
    CHECK(s.project("open", song.file).empty());
    CHECK(s.project("save", song.file.parent_path() / "again.json").empty());
    const auto elsewhere = song.root.path / "elsewhere" / "song.json";
    const auto warned = s.project("save", elsewhere);
    for (const auto& id : {kTrim, song.sea, song.tape}) CHECK(warned.find(id) != std::string::npos);
    CHECK(s.project("save", elsewhere).empty());
    CHECK(s.mix("still open") == song.sound);

    SUBCASE("it plays there with the folder copied beside it") {
        s.run("project.new");
        s.project("open", elsewhere);
        CHECK_FALSE(s.lists(kTrim));
        fs::copy(song.scripts, elsewhere.parent_path() / "scripts", fs::copy_options::recursive);
        CHECK(s.project("open", elsewhere).empty());
        CHECK(s.mix("copied") == song.sound);
    }
    SUBCASE("collecting takes them along") {
        auto plan = s.run("project.collect");
        INFO(json::writeCompact(plan));
        CHECK(*plan["scripts"]["rows"].at(0).find("status") == "collect");
        s.run("project.collect", Value::object({{"dry_run", false},
                                                {"include_recordings", true},
                                                {"expect_hash", plan["plan_hash"]}}));
        s.run("project.new");
        CHECK(s.project("open", elsewhere).empty());
        CHECK(s.lists(kTrim));
    }
}

TEST_CASE("project scripts: what project.collect copied plays in another studio") {
    if (!fs::exists(kPlayer)) return;
    Folder root;
    const auto file = root.path / "song" / "song.json";
    Sound sound;
    const auto collect = [&](Studio& s) {
        auto plan = s.run("project.collect");
        s.run("project.collect",
              Value::object({{"dry_run", false}, {"expect_hash", plan["plan_hash"]}}));
        return plan["scripts"]["rows"].at(0).find("status")->asString();
    };
    {
        Studio s;
        s.run("project.save", Value::object({{"path", file.string()}}));
        write(s.app->scriptDir(), "trim", trim(kTrim, "0.25f"));
        auto track = s.run("track.add");
        auto wave = s.run("music.write", Value::object({{"source", "emit(sine(220),0,1,.3)"},
                                                        {"length", 2},
                                                        {"track", track["track"]}}));
        s.run("fx.add", Value::object({{"track", track["track"]}, {"plugin", kTrim}}));
        s.run("project.save");
        sound = s.mix("reference");
        REQUIRE(heard(sound));
        CHECK(collect(s) == "collect");
        CHECK(fs::exists(s.app->mediaDir() / "scripts" / "trim" / "trim.cpp"));
    }
    Studio s;
    CHECK(s.project("open", file).empty());
    CHECK(s.mix("arrived") == sound);
    // It can be handed on: the copy is there already.
    CHECK(collect(s) == "collected");
    // A copy that would play differently there blocks it instead.
    write(s.app->scriptDir(), "trim", trim(kTrim, "0.5f"));
    CHECK_FALSE(s.project("open", file).empty());
    auto plan = s.run("project.collect");
    CHECK(plan["ready"] == false);
    CHECK(*plan["scripts"]["rows"].at(0).find("status") == "blocked");
}

TEST_CASE("project scripts: a background scan that began before the project opened") {
    if (!fs::exists(kPlayer)) return;
    const Song song;
    Studio s;
    auto before = requireValue(s.app->plugins().catalogue());
    std::vector<host::PluginInfo> stale(before.begin(), before.end());
    s.app->plugins().scanJob() = "job_1";
    CHECK(s.project("open", song.file).empty());
    s.app->plugins().install(std::move(stale), {});
    CHECK(s.lists(kTrim));
}

TEST_CASE("project scripts: a folder the player's list cannot hold is said") {
    if (!fs::exists(kPlayer)) return;
    const Song song;
    const auto odd =
        song.root.path / ("take" + std::string(1, dsp_commands::kFolderSeparator) + "2");
    fs::rename(song.scripts.parent_path(), odd);
    Studio s;
    CHECK_FALSE(s.project("open", odd / "song.json").empty());
    CHECK_FALSE(s.lists(kTrim));
}
