// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The score library (music.library.*, and `library` on the music actions): one
// portable Lua file per score, shared by every project. Each test names its own
// folders, so the user's library is never read.
#include <supple/test/result.h>

#include <atomic>
#include <set>
#include <source_location>

#include "engine_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/json/json.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace engine_fixture;
namespace {
using Value = json::Value;
namespace fs = std::filesystem;

struct Folder {
    fs::path path = test::uniqueTempDir("supple-music-library-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

// One running app with its own project. Several can share a library.
struct Desk {
    fs::path work;
    EngineRegistry registry;
    std::unique_ptr<engine::EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Desk(const fs::path& folder, const fs::path& library = {},
                  engine::AppOptions options = {})
        : work(folder) {
        fs::create_directories(work);
        options.workdir = work;
        options.scratchDir = work / "unsaved";
        options.chainDir = work / "chains";
        options.presetDir = work / "presets";
        options.templateDir = work / "track-templates";
        options.projectTemplateDir = work / "templates";
        options.pluginPath = {work / "no-plugins"};
        options.musicDir = library;
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "library", {}}});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(call(name, std::move(args)), at);
    }
    // Codes are not part of these tests. A refusal has to say what to do next.
    void refuse(const std::string& name, Value args,
                std::source_location at = std::source_location::current()) {
        INFO(name);
        const auto error = requireError(call(name, std::move(args)), at);
        INFO(error.code << ": " << error.message);
        CHECK_FALSE(error.hint.empty());
    }
    Value get(const std::string& name, std::source_location at = std::source_location::current()) {
        return run("music.library.get", Value::object({{"name", name}}), at);
    }
    std::vector<std::vector<float>> mix(const std::string& name) {
        auto made = run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}));
        return requireValue(audio::readAudio(made["path"].asString())).channels;
    }
};

Value score(const std::string& name, const std::string& source) {
    return Value::object({{"name", name}, {"source", source}});
}
Value from(const std::string& library) { return Value::object({{"library", library}}); }

// Null when the list has no such score.
const Value* entry(const Value& list, std::string_view name) {
    for (const auto& item : list.find("entries")->asArray())
        if (item.find("name")->asString() == name) return &item;
    return nullptr;
}
const Value* entry(Value&&, std::string_view) = delete;  // the result points into the list

double control(const Value& report, std::string_view name) {
    for (const auto& item : report.find("controls")->asArray())
        if (item.find("name")->asString() == name) return item.find("value")->asDouble();
    FAIL("no control named " << name);
    return 0;
}

std::string text(const fs::path& file) { return requireValue(readTextFile(file)); }

int scores(const fs::path& library) {
    if (!fs::exists(library)) return 0;
    int count = 0;
    for (const auto& file : fs::directory_iterator(library))
        if (file.path().extension() == ".lua") ++count;
    return count;
}

std::set<std::string> tree(const fs::path& root) {
    std::set<std::string> out;
    for (const auto& file : fs::recursive_directory_iterator(root))
        out.insert(file.path().lexically_relative(root).generic_string());
    return out;
}

// Seeded, with a live knob, a compile-time control and one named voice.
const std::string kGlass = R"lua(local ring=knob('Ring',.25,.1,.8)
local gain=control('Gain',.2,.05,.5)
local glass=instrument('Glass',sine(pitch)*decay(ring))
play(glass,rand(0,.5),'D5',1,gain))lua";

Value glass(const std::string& name = "Glass") {
    auto args = score(name, kGlass);
    args["length"] = 2;
    args["seed"] = 71;
    args["controls"] = Value::object({{"Ring", .5}, {"Gain", .3}});
    return args;
}

TEST_CASE("music library: a score keeps its text and settings in every project") {
    Folder root;
    const auto library = root.path / "library";
    Desk first(root.path / "first", library);
    Desk second(root.path / "second", library);
    // Mixed line endings, no final newline and accented control names.
    const std::string source =
        "-- Près du lac, 湖のそば\r\nlocal x=knob('Résonance',.25,.1,.8)\n\n"
        "play(sine(pitch)*decay(x),0,'A4',1) -- 終わり";
    auto args = score("Lake", source);
    args["about"] = "Une cloche “douce” \\ 鐘";
    args["length"] = 2.5;
    args["seed"] = 71;
    args["controls"] = Value::object({{"Résonance", .1 + .2}});
    auto saved = first.run("music.library.save", args);
    CHECK(saved["name"] == "Lake");

    auto read = second.get("Lake");
    CHECK(read["name"] == "Lake");
    CHECK(read["source"].asString() == source);
    CHECK(read["about"] == args["about"]);
    CHECK(read["length"].asDouble() == 2.5);
    CHECK(read["seed"].asInt() == 71);
    REQUIRE(read["controls"].isObject());
    REQUIRE(read["controls"].size() == 1);
    CHECK(read["controls"]["Résonance"].asDouble() == .1 + .2);
    CHECK(read["hash"] == saved["hash"]);
    CHECK(read["language"] == "lua/1");
    CHECK_FALSE(read["material"].asBool());
    CHECK_FALSE(read["has_functions"].asBool());
    CHECK(first.get("Lake") == read);

    auto list = second.run("music.library.list");
    CHECK(list["entries"].size() == 1);
    CHECK(list["skipped"].size() == 0);
    const auto* item = entry(list, "Lake");
    REQUIRE(item);
    CHECK(*item->find("hash") == saved["hash"]);
    CHECK(*item->find("about") == args["about"]);
    CHECK_FALSE(item->find("material")->asBool());
    CHECK_FALSE(item->find("has_functions")->asBool());
    CHECK(control(second.run("music.check", from("Lake")), "Résonance") == .1 + .2);
}

TEST_CASE("music library: one Lua file per score beside the work folder by default") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    auto empty = desk.run("music.library.list");
    CHECK(empty["entries"].size() == 0);
    CHECK(empty["skipped"].size() == 0);
    CHECK_FALSE(fs::exists(library));  // reading creates nothing

    auto saved = desk.run("music.library.save", glass());
    const auto file = library / "Glass.lua";
    REQUIRE(fs::exists(file));
    CHECK(scores(library) == 1);
    CHECK(saved["hash"].asString() == requireValue(sha256File(file)));
    const auto bytes = text(file);
    CHECK(bytes.starts_with("-- @music "));
    CHECK(bytes.substr(bytes.find('\n') + 1) == kGlass);

    // Defaults of a score saved without settings are those of a new score.
    desk.run("music.library.save", score("Plain", "note(0,60,1)"));
    auto plain = desk.get("Plain");
    CHECK(plain["length"].asDouble() == 4);
    CHECK(plain["seed"].asInt() == 1);
    CHECK(plain["controls"].size() == 0);
}

TEST_CASE("music library: unfinished and broken code is kept, and never run by the library") {
    Folder root;
    Desk desk(root.path / "work");
    const std::vector<std::pair<std::string, std::string>> drafts{
        {"Syntax", "for i=1, do play(\n"},
        {"Endless", "while true do end"},
        {"Silent", "local unfinished = 1\n"},
        {"Fails", "error('not yet')"}};
    for (const auto& draft : drafts) {
        const auto& name = draft.first;
        const auto& source = draft.second;
        CAPTURE(name);
        desk.run("music.library.save", score(name, source));
        CHECK(desk.get(name)["source"].asString() == source);
        desk.refuse("music.check", from(name));
    }
    CHECK(desk.run("music.library.list")["entries"].size() == drafts.size());

    // Only the library's own line is metadata, even above one that looks like it.
    const std::string lookalike = "-- @music is my favourite\nnote(0,60,1)";
    desk.run("music.library.save", score("Lookalike", lookalike));
    CHECK(desk.get("Lookalike")["source"].asString() == lookalike);
    CHECK(desk.run("music.check", from("Lookalike"))["events"].asInt() == 1);
}

TEST_CASE("music library: a description cannot spill into the program") {
    Folder root;
    Desk desk(root.path / "work");
    auto args = score("Bell", "note(0,60,1)");
    args["about"] = "First line\n-- @example\nerror('spilled')";
    auto saved = desk.call("music.library.save", args);
    if (saved) {
        auto read = desk.get("Bell");
        CHECK(read["about"] == args["about"]);
        CHECK(read["source"] == "note(0,60,1)");
        CHECK_FALSE(read["has_functions"].asBool());
    } else {
        CHECK_FALSE(saved.error().hint.empty());
        CHECK(scores(desk.app->options().workdir / "music-code") == 0);
    }
}

TEST_CASE("music library: a different score never replaces one without its current hash") {
    Folder root;
    const auto library = root.path / "library";
    Desk desk(root.path / "work", library);
    Desk other(root.path / "other", library);
    const auto file = library / "Glass.lua";
    const auto first = desk.run("music.library.save", glass()).find("hash")->asString();
    const auto bytes = text(file);

    // Saving the same thing again is not a conflict, from any project.
    CHECK(desk.run("music.library.save", glass())["hash"].asString() == first);
    CHECK(other.run("music.library.save", glass())["hash"].asString() == first);
    CHECK(text(file) == bytes);

    auto changed = glass();
    SUBCASE("another program") { changed["source"] = "note(0,60,1)"; }
    SUBCASE("only another seed") { changed["seed"] = 72; }
    SUBCASE("only another control value") { changed["controls"]["Ring"] = .6; }
    SUBCASE("only another description") { changed["about"] = "softer"; }
    other.refuse("music.library.save", changed);
    CHECK(text(file) == bytes);
    for (const auto& hash : {std::string("sha256:") + std::string(64, '0'), std::string("latest"),
                             first.substr(7, 12)}) {
        CAPTURE(hash);
        changed["expect_hash"] = hash;
        other.refuse("music.library.save", changed);
        CHECK(text(file) == bytes);
    }
    changed["expect_hash"] = first;
    const auto second = other.run("music.library.save", changed).find("hash")->asString();
    CHECK(second != first);
    CHECK(second == requireValue(sha256File(file)));
    CHECK(desk.get("Glass")["source"] == changed["source"]);

    // The first project still holds the old hash.
    const auto current = text(file);
    auto late = glass();
    late["about"] = "written from a stale copy";
    late["expect_hash"] = first;
    desk.refuse("music.library.save", late);
    CHECK(text(file) == current);
    CHECK(scores(library) == 1);
}

TEST_CASE("music library: names that differ only in case are one score on every system") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    desk.run("music.library.save", glass("Glass"));
    const auto bytes = text(library / "Glass.lua");
    for (auto name : {"glass", "GLASS", "gLaSs"}) {
        CAPTURE(name);
        desk.refuse("music.library.save", score(name, "note(0,60,1)"));
        CHECK(scores(library) == 1);
        CHECK(text(library / "Glass.lua") == bytes);
    }
}

TEST_CASE("music library: an edit made in another program is read and protected") {
    Folder root;
    Desk desk(root.path / "work");
    const auto file = desk.work / "music-code" / "Glass.lua";
    const auto old = desk.run("music.library.save", glass()).find("hash")->asString();
    const auto edited = text(file) + "\n-- tuned by hand";
    REQUIRE(writeFileAtomic(file, edited));

    auto read = desk.get("Glass");
    CHECK(read["source"].asString() == kGlass + "\n-- tuned by hand");
    CHECK(read["seed"].asInt() == 71);
    CHECK(read["controls"]["Ring"].asDouble() == .5);
    CHECK(read["hash"].asString() != old);
    CHECK(read["hash"].asString() == requireValue(sha256File(file)));

    auto args = glass();
    desk.refuse("music.library.save", args);  // no longer the same content
    args["expect_hash"] = old;
    args["about"] = "mine";
    desk.refuse("music.library.save", args);
    CHECK(text(file) == edited);
    args["expect_hash"] = read["hash"];
    desk.run("music.library.save", args);
    CHECK(desk.get("Glass")["source"].asString() == kGlass);
}

TEST_CASE("music library: plain Lua files work, and broken files do not hide good ones") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    auto args = glass();
    args["about"] = "a description long enough to cut in half";
    desk.run("music.library.save", args);
    const auto bytes = text(library / "Glass.lua");

    const std::string plain = "-- @musical ideas, not metadata\nnote(0,60,1)\n";
    REQUIRE(writeFileAtomic(library / "Plain.lua", plain));
    REQUIRE(writeFileAtomic(library / "notes.txt", "not a score"));
    fs::create_directories(library / "Folder.lua");
    const std::vector<std::pair<std::string, std::string>> broken{
        {"Cut", bytes.substr(0, bytes.find('\n') / 2) + "\n" + kGlass},
        {"Open", "-- @music {\nnote(0,60,1)"},
        {"List", "-- @music [1,2]\nnote(0,60,1)"},
        {"Words", "-- @music by someone\nnote(0,60,1)"},
        {"Bytes", "-- \xff\xfe\nnote(0,60,1)"},
        {"Huge", std::string(2 << 20, '-')}};
    for (const auto& [name, data] : broken)
        REQUIRE(writeFileAtomic(library / (name + ".lua"), data));

    auto read = desk.get("Plain");
    CHECK(read["source"].asString() == plain);
    CHECK(read["length"].asDouble() == 4);
    CHECK(read["seed"].asInt() == 1);
    CHECK(read["controls"].size() == 0);
    CHECK_FALSE(read["material"].asBool());
    CHECK(read["hash"].asString() == requireValue(sha256File(library / "Plain.lua")));
    CHECK(desk.run("music.check", from("Plain"))["events"].asInt() == 1);

    auto list = desk.run("music.library.list");
    CHECK(list["entries"].size() == 2);
    CHECK(entry(list, "Glass"));
    CHECK(entry(list, "Plain"));
    const auto skipped = json::writeCompact(list["skipped"]);
    INFO(skipped);
    for (const auto& file : broken) {
        const auto& name = file.first;
        const auto& data = file.second;
        CAPTURE(name);
        CHECK(skipped.find(name) != std::string::npos);
        desk.refuse("music.library.get", Value::object({{"name", name}}));
        desk.refuse("music.check", from(name));
        desk.refuse("music.library.save", score(name, "note(0,62,1)"));
        CHECK(text(library / (name + ".lua")) == data);
    }
    desk.refuse("music.library.get", Value::object({{"name", "Folder"}}));
    desk.refuse("music.library.get", Value::object({{"name", "Missing"}}));
}

TEST_CASE("music library: a name cannot leave the folder or be unusable on another system") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    desk.run("music.library.save", glass());
    REQUIRE(writeFileAtomic(desk.work / "outside.lua", "note(0,60,1)"));
    const auto before = tree(root.path);
    const std::vector<std::string> names{"",
                                         ".",
                                         "..",
                                         "../outside",
                                         "..\\outside",
                                         "folder/score",
                                         "folder\\score",
                                         (root.path / "absolute").string(),
                                         "C:score",
                                         "score:stream",
                                         "what?",
                                         "star*",
                                         "pipe|",
                                         "two\nlines",
                                         "dot.",
                                         "space ",
                                         "CON",
                                         "nul",
                                         "Aux",
                                         "com1",
                                         "LPT9",
                                         std::string(300, 'a')};
    for (const auto& name : names) {
        CAPTURE(name);
        desk.refuse("music.library.save", score(name, "note(0,60,1)"));
        desk.refuse("music.library.get", Value::object({{"name", name}}));
        desk.refuse("music.check", from(name));
    }
    CHECK(tree(root.path) == before);
    CHECK(text(desk.work / "outside.lua") == "note(0,60,1)");
    CHECK(scores(library) == 1);
}

TEST_CASE("music library: links are neither followed nor replaced") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    desk.run("music.library.save", glass());
    const auto outside = root.path / "outside.lua";
    const auto missing = root.path / "missing.lua";
    REQUIRE(writeFileAtomic(outside, "note(0,60,1)"));
    std::error_code ec;
    fs::create_symlink(outside, library / "Alias.lua", ec);
    if (!ec) fs::create_symlink(missing, library / "Dangling.lua", ec);
    if (ec) {
        MESSAGE("symlinks unavailable: " << ec.message());
        return;
    }
    auto list = desk.run("music.library.list");
    CHECK(list["entries"].size() == 1);
    CHECK(entry(list, "Glass"));
    for (const std::string name : {"Alias", "Dangling"}) {
        CAPTURE(name);
        desk.refuse("music.library.get", Value::object({{"name", name}}));
        desk.refuse("music.check", from(name));
        auto args = score(name, "note(0,62,1)");
        desk.refuse("music.library.save", args);
        args["expect_hash"] = requireValue(sha256File(outside));
        desk.refuse("music.library.save", args);
        CHECK(fs::is_symlink(library / (name + ".lua")));
    }
    CHECK(text(outside) == "note(0,60,1)");
    CHECK_FALSE(fs::exists(missing));
}

TEST_CASE("music library: a save outside the limits writes nothing") {
    Folder root;
    Desk desk(root.path / "work");
    const auto library = desk.work / "music-code";
    const auto with = [](const char* key, Value value) {
        auto args = score("Edge", "note(0,60,1)");
        args[key] = std::move(value);
        return args;
    };
    auto many = Value::object();
    for (int i = 0; i < 65; ++i) many["c" + std::to_string(i)] = .5;
    desk.refuse("music.library.save", with("source", ""));
    desk.refuse("music.library.save", with("source", std::string(65537, ' ')));
    desk.refuse("music.library.save", with("length", 0));
    desk.refuse("music.library.save", with("length", -1));
    desk.refuse("music.library.save", with("length", 4097));
    desk.refuse("music.library.save", with("seed", -1));
    desk.refuse("music.library.save", with("controls", many));
    desk.refuse("music.library.save", with("controls", Value::object({{"Ring", "loud"}})));
    desk.refuse("music.library.save", with("item", "it_1"));  // source or item, not both
    desk.refuse("music.library.save", Value::object({{"name", "Edge"}}));
    desk.refuse("music.library.save", Value::object({{"name", "Edge"}, {"item", "it_1"}}));
    CHECK(scores(library) == 0);

    // The largest score still fits once its metadata line is added.
    many.asObject().erase("c64");
    auto args = with("source", "note(0,60,1)\n--" + std::string(65536 - 15, 'x'));
    REQUIRE(args["source"].asString().size() == 65536);
    args["length"] = 4096;
    args["controls"] = many;
    desk.run("music.library.save", args);
    auto read = desk.get("Edge");
    CHECK(read["source"] == args["source"]);
    CHECK(read["controls"] == many);
    CHECK(read["length"].asDouble() == 4096);
    CHECK(desk.run("music.library.list")["entries"].size() == 1);
}

TEST_CASE("music library: functions are the part before a marker on its own line") {
    Folder root;
    Desk desk(root.path / "work");
    const std::string functions =
        "local function bell(ring) return sine(pitch)*decay(ring) end\n"
        "local name='-- @example' -- @example\n";
    const std::string source = functions + "-- @example\nplay(bell(.2),0,'A4',1)\n";
    desk.run("music.library.save", score("Bell", source));
    const auto part = [&](const char* name, const char* which) {
        return desk.run("music.library.get", Value::object({{"name", name}, {"part", which}}));
    };
    const auto trimmed = [](std::string value) {
        while (value.ends_with('\n')) value.pop_back();
        return value;
    };
    auto all = desk.get("Bell");
    CHECK(all["has_functions"].asBool());
    CHECK(all["source"].asString() == source);
    CHECK(part("Bell", "all") == all);
    CHECK(trimmed(part("Bell", "functions")["source"].asString()) == trimmed(functions));
    desk.refuse("music.library.get", Value::object({{"name", "Bell"}, {"part", "example"}}));

    auto list = desk.run("music.library.list");
    REQUIRE(entry(list, "Bell"));
    CHECK(entry(list, "Bell")->find("has_functions")->asBool());
    // Playing the score runs all of it, the example included.
    CHECK(desk.run("music.check", from("Bell"))["events"].asInt() == 1);

    // Even a whole marker line can be part of a literal or a disabled example.
    const auto quoted = functions +
                        "local words=[=[\n-- @example\n]=]\n"
                        "--[[\n-- @example\n]]\n"
                        "local more='a\\\n-- @example\\\nb'\n";
    desk.run("music.library.save", score("Long", quoted + "note(0,60,1)"));
    CHECK_FALSE(desk.get("Long")["has_functions"].asBool());
    desk.run("music.library.save", score("Spaced", quoted + "\t-- @example \t\r\nnote(0,60,1)"));
    CHECK(part("Spaced", "functions")["source"].asString() == quoted);
    // A marker inside a line splits nothing. A plain file can have a real one.
    desk.run("music.library.save", score("Inline", functions + "note(0,60,1)"));
    CHECK_FALSE(desk.get("Inline")["has_functions"].asBool());
    REQUIRE(writeFileAtomic(desk.work / "music-code" / "Plain.lua", source));
    CHECK(desk.get("Plain")["has_functions"].asBool());
    CHECK(trimmed(part("Plain", "functions")["source"].asString()) == trimmed(functions));
}

TEST_CASE("music library: saving, listing and reading leave the project and its redo alone") {
    Folder root;
    Desk desk(root.path / "work", root.path / "library");
    desk.run("track.add", Value::object({{"name", "Bells"}}));
    desk.run("track.add", Value::object({{"name", "More bells"}}));
    desk.run("history.undo");
    const auto version = desk.app->head().version;
    const auto project = model::serializeProject(desk.app->head());
    const auto history = desk.run("history.list");
    REQUIRE(history.find("can_redo")->asBool());
    const auto files = tree(desk.work);

    auto saved = desk.run("music.library.save", glass());
    auto args = glass();
    args["seed"] = 5;
    desk.refuse("music.library.save", args);
    args["expect_hash"] = saved["hash"];
    desk.run("music.library.save", args);
    desk.run("music.library.list");
    desk.get("Glass");

    CHECK(desk.app->head().version == version);
    CHECK(model::serializeProject(desk.app->head()) == project);
    CHECK(desk.run("history.list") == history);
    CHECK(tree(desk.work) == files);
    desk.run("history.redo");
    CHECK(desk.app->head().tracks.find(*model::Id::parse("tr_2")));
    desk.run("history.undo");
    CHECK(desk.get("Glass")["seed"].asInt() == 5);  // undo does not reach the library
}

TEST_CASE("music library: saving an item stores the settings of its active take") {
    Folder root;
    Desk desk(root.path / "work");
    desk.run("track.add", Value::object({{"name", "Bells"}}));
    auto args = glass();
    args.asObject().erase("name");
    args["track"] = "tr_1";
    desk.run("music.write", args);
    const auto item = [](const char* name) {
        return Value::object({{"name", name}, {"item", "it_1"}});
    };
    desk.run("music.write",
             Value::object({{"item", "it_1"}, {"controls", Value::object({{"Ring", .7}})}}));
    desk.run("music.library.save", item("Later"));
    desk.run("history.undo");
    desk.run("music.library.save", item("Earlier"));
    desk.run("item.set", Value::object({{"item", "it_1"}, {"length", 1}}));
    desk.run("music.library.save", item("Trimmed"));

    for (auto name : {"Later", "Earlier", "Trimmed"}) {
        CAPTURE(name);
        auto read = desk.get(name);
        CHECK(read["source"].asString() == kGlass);
        CHECK(read["seed"].asInt() == 71);
        CHECK(read["length"].asDouble() == 2);  // the whole source, however it is trimmed
        CHECK(read["controls"].size() == 2);
        CHECK(read["controls"]["Gain"].asDouble() == .3);
        CHECK(read["controls"]["Ring"].asDouble() == (name == std::string("Later") ? .7 : .5));
        CHECK_FALSE(read["material"].asBool());
    }
}

TEST_CASE("music library: a score for recorded material never names the recording") {
    Folder root;
    const auto library = root.path / "library";
    Desk desk(root.path / "work", library);
    desk.run("track.add", Value::object({{"name", "Tape"}}));
    const auto record = [](const char* source) {
        return Value::object({{"track", "tr_1"}, {"source", source}, {"length", 2}});
    };
    desk.run("music.write", record("emit(.3,0,1,1)"));
    auto made = desk.run("music.write", Value::object({{"input", "it_1"},
                                                       {"source", "emit(sample(t),0,1,1)"},
                                                       {"length", 1},
                                                       {"new_track", true}}));
    auto take = desk.run("music.get", Value::object({{"item", made["item"]}}));
    const auto hash = take["recipe"]["input"]["hash"].asString();
    REQUIRE(hash.size() > 7);
    desk.run("music.library.save", Value::object({{"name", "Grain"}, {"item", made["item"]}}));

    const auto bytes = text(library / "Grain.lua");
    CHECK(bytes.find(hash.substr(7)) == std::string::npos);
    CHECK(bytes.find("first_frame") == std::string::npos);
    auto read = desk.get("Grain");
    CHECK(read["material"].asBool());
    CHECK_FALSE(read.find("input"));
    auto list = desk.run("music.library.list");
    REQUIRE(entry(list, "Grain"));
    CHECK(entry(list, "Grain")->find("material")->asBool());

    // Another project supplies its own recording.
    Desk other(root.path / "other", library);
    other.run("track.add", Value::object({{"name", "Tape"}}));
    other.run("music.write", record("emit(.7,0,1,1)"));
    other.refuse("music.check", from("Grain"));
    auto args = from("Grain");
    args["input"] = "it_1";
    auto heard = other.run("music.check", args);
    CHECK(heard["events"].asInt() == 1);
    CHECK(heard["input"]["hash"].asString() != hash);

    auto flagged = score("Flagged", "emit(sample(t),0,1)");
    flagged["material"] = true;
    other.run("music.library.save", flagged);
    CHECK(other.get("Flagged")["material"].asBool());
}

TEST_CASE("music library: a take from another song's score outlives the library") {
    Folder root;
    const auto library = root.path / "library";
    Desk author(root.path / "author", library);
    auto saved = author.run("music.library.save", glass());
    Desk desk(root.path / "work", library);
    auto args = from("Glass");
    args["new_track"] = true;
    auto made = desk.run("music.write", args);
    CHECK(made["kind"] == "audio");
    const auto item = Value::object({{"item", made["item"]}});
    const auto take = desk.run("music.get", item);
    const auto& recipe = *take.find("recipe");
    CHECK(recipe.find("source")->asString() == kGlass);
    CHECK(recipe.find("seed")->asInt() == 71);
    CHECK(recipe.find("length")->asDouble() == 2);
    CHECK(control(recipe, "Ring") == .5);
    CHECK(control(recipe, "Gain") == .3);
    const auto sound = desk.mix("before");

    // Neither a newer version nor a missing library changes the song.
    auto newer = score("Glass", "note(0,60,1)");
    newer["expect_hash"] = saved["hash"];
    author.run("music.library.save", newer);
    CHECK(desk.run("music.get", item) == take);
    fs::remove_all(library);
    desk.refuse("music.write", args);
    CHECK(desk.run("music.get", item) == take);
    CHECK(desk.mix("without") == sound);
    desk.run("music.write", item);
    CHECK(*desk.run("music.get", item).find("recipe") == recipe);
    CHECK(desk.mix("again") == sound);

    const auto song = (desk.work / "song.json").string();
    desk.run("project.save", Value::object({{"path", song}}));
    Desk reopened(root.path / "reopened", root.path / "no-library");
    reopened.run("project.open", Value::object({{"path", song}}));
    CHECK(*reopened.run("music.get", item).find("recipe") == recipe);
    CHECK(reopened.mix("reopened") == sound);
}

TEST_CASE("music library: creating from a score is one undo step and a refusal is none") {
    Folder root;
    Desk desk(root.path / "work");
    desk.run("music.library.save", glass());
    const auto start = desk.app->head().version;
    auto args = from("Glass");
    desk.refuse("music.write", args);  // still needs a destination
    CHECK(desk.app->head().version == start);
    args["new_track"] = true;
    desk.run("music.write", args);
    CHECK(desk.app->head().version == start + 1);
    desk.run("history.undo");
    CHECK(desk.app->head().items.empty());
    CHECK_FALSE(desk.app->head().tracks.find(*model::Id::parse("tr_1")));
    CHECK(desk.get("Glass")["source"].asString() == kGlass);
}

TEST_CASE("music library: check, preview and instrument use the saved settings unless told") {
    Folder root;
    Desk desk(root.path / "work");
    desk.run("music.library.save", glass());
    const auto version = desk.app->head().version;
    auto named = from("Glass");
    auto spelled = glass();  // the same score, written out
    spelled.asObject().erase("name");
    SUBCASE("as saved") {}
    SUBCASE("with the caller's own values") {
        for (auto* args : {&named, &spelled}) {
            (*args)["seed"] = 9;
            (*args)["length"] = 3;
        }
        // The control that is not named keeps its saved value.
        named["controls"] = Value::object({{"Ring", .7}});
        spelled["controls"]["Ring"] = .7;
    }
    auto inspect = [&](Value args) {
        args["outline"] = true;
        return desk.run("music.check", args);
    };
    auto report = inspect(named);
    auto expected = inspect(spelled);
    CHECK(report["seed"] == spelled["seed"]);
    CHECK(report["length"] == spelled["length"]);
    CHECK(control(report, "Ring") == spelled["controls"]["Ring"].asDouble());
    CHECK(control(report, "Gain") == .3);
    CHECK(report["outline"] == expected["outline"]);

    auto sound = [&](Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        return requireValue(sha256File(desk.run("music.preview", args)["path"].asString()));
    };
    CHECK(sound(named) == sound(spelled));
    auto voice = desk.run("music.instrument", named);
    auto written = desk.run("music.instrument", spelled);
    CHECK(voice["source"] == written["source"]);
    CHECK(voice["plugin"] == written["plugin"]);
    CHECK(desk.app->head().version == version);
}

TEST_CASE("music library: a score is named or given, never both") {
    Folder root;
    Desk desk(root.path / "work");
    desk.run("music.library.save", glass());
    const auto version = desk.app->head().version;
    for (auto command : {"music.check", "music.preview", "music.instrument", "music.write"}) {
        CAPTURE(command);
        auto args = from("Glass");
        args["source"] = kGlass;
        if (command == std::string("music.write")) args["new_track"] = true;
        desk.refuse(command, args);
        args.asObject().erase("source");
        args["library"] = "Missing";
        desk.refuse(command, args);
        args["library"] = "Glass";
        args["controls"] = Value::object({{"Unknown", .5}});
        desk.refuse(command, args);
    }
    CHECK(desk.app->head().version == version);
    CHECK(desk.app->head().items.empty());
}

TEST_CASE("music library: saved values that no longer fit the code give way to its defaults") {
    Folder root;
    Desk desk(root.path / "work");
    auto args = score("Bell", "play(sine(pitch)*decay(knob('Ring',.2,.1,.3)),0,'A4',1)");
    args["controls"] = Value::object({{"Ring", .6}, {"Removed", 4}});
    desk.run("music.library.save", args);
    CHECK(desk.get("Bell")["controls"] == args["controls"]);  // kept for the next edit
    CHECK(control(desk.run("music.check", from("Bell")), "Ring") == .2);
    // A value the caller asks for is still checked.
    auto loud = from("Bell");
    loud["controls"] = Value::object({{"Ring", .6}});
    desk.refuse("music.check", loud);
}

TEST_CASE("music library: search pages and pin the exact source used for a new take") {
    Folder root;
    Desk d(root.path / "work");
    for (const auto* name : {"Blue grass", "Blue bells", "Blue sands", "Warm piano"})
        d.run("music.library.save", score(name, "note(0,60,1)"));
    auto args = Value::object({{"search", "bLUe"}, {"limit", 2}});
    auto list = d.run("music.library.list", args);
    REQUIRE(list["entries"].size() == 2);
    CHECK(list["entries"].at(0).find("name")->asString() == "Blue bells");
    CHECK(list["next"] == "Blue grass");
    args["after"] = list["next"];
    auto rest = d.run("music.library.list", args);
    REQUIRE(rest["entries"].size() == 1);
    CHECK(rest["entries"].at(0).find("name")->asString() == "Blue sands");
    CHECK_FALSE(rest.find("next"));
    auto first =
        d.run("music.write",
              Value::object({{"new_track", true}, {"length", 7}, {"source", "note(0,'C4',1)"}}));
    auto call = from("Blue bells");
    call["item"] = first["item"];
    const auto hash = d.run("music.check", call)["library_hash"];
    call["library_hash"] = hash;
    auto made = d.run("music.write", call);
    const auto take = d.run("music.get", Value::object({{"item", made["item"]}}));
    CHECK(take.find("recipe")->find("length")->asDouble() == 7);
    CHECK(made["take"] != first["take"]);
    auto update = score("Blue bells", "note(0,64,1)");
    update["expect_hash"] = hash;
    d.run("music.library.save", update);
    d.refuse("music.write", call);
    d.refuse("music.check", Value::object({{"source", "note(0,60,1)"}, {"library_hash", hash}}));
}

TEST_CASE("music library: preserve the previous source and keep compatible header fields") {
    Folder root;
    Desk d(root.path / "work");
    const auto dir = d.work / "music-code";
    const auto path = dir / "Song.lua";
    const std::string before =
        R"doc(-- @music {"schema":"supple.music-source/1.0","language":"lua/1","about":"From last night","material":true,"length":12,"seed":21,"future":{"theme":"Orange"}}
note(0,51,1))doc";
    REQUIRE(writeFileAtomic(path, before));
    const auto old = d.get("Song")["hash"].asString();
    auto replace = score("Song", "note(0,52,1)");
    replace["expect_hash"] = old;
    auto saved = d.run("music.library.save", replace);
    CHECK(saved["previous_hash"] == old);
    CHECK(text(dir / ".history" / (old.substr(7) + ".lua")) == before);
    CHECK(text(path).find("Orange") != std::string::npos);
    auto now = d.get("Song");
    CHECK(now["about"] == "From last night");
    CHECK(now["seed"].asInt() == 21);
    CHECK(now["length"].asDouble() == 12.);
    CHECK(now["material"].asBool());
    replace["expect_hash"] = saved["hash"];
    replace["material"] = false;
    replace["length"] = 4;
    replace["seed"] = 1;
    replace["about"] = "";
    d.run("music.library.save", replace);
    auto clear = d.get("Song");
    CHECK(clear["about"] == "");
    CHECK(clear["seed"].asInt() == 1);
    CHECK(clear["length"].asDouble() == 4.);
    CHECK_FALSE(clear["material"].asBool());
}

TEST_CASE("music library: a background write keeps the score it started with") {
    struct Gate {
        std::atomic<bool>& open;
        ~Gate() { release(); }
        void release() {
            open.store(true);
            open.notify_all();
        }
    };
    Folder root;
    std::atomic<bool> open{false};
    engine::AppOptions options;
    options.jobStartedHook = [&] { open.wait(false); };
    Desk desk(root.path / "work", {}, options);
    Gate gate{open};  // opens before the app joins its worker, even if a check fails
    desk.run("music.library.save", glass());
    auto args = from("Glass");
    args["new_track"] = true;
    args["job"] = true;
    auto job = desk.run("music.write", args);
    REQUIRE(writeFileAtomic(desk.work / "music-code" / "Glass.lua", "error('changed')"));
    gate.release();
    auto done = desk.run("job.wait", job);
    INFO(json::writeCompact(done));
    REQUIRE(done["status"] == "done");
    auto take = desk.run("music.get", Value::object({{"item", done["result"]["item"]}}));
    CHECK(take["recipe"]["source"].asString() == kGlass);
    CHECK(take["recipe"]["seed"].asInt() == 71);
}

#ifndef _WIN32
TEST_CASE("music library: report an unconfirmed checkpoint after a verified publication") {
    Folder root;
    Desk desk(root.path / "work");
    struct Reset {
        ~Reset() { setDurabilityHookForTesting({}); }
    } reset;
    setDurabilityHookForTesting([](const auto&, bool directory) { return !directory; });
    auto original = desk.run("music.library.save", score("Visible", "note(0,60,1)"));
    CHECK(original.find("warning"));
    CHECK(desk.get("Visible")["hash"] == original["hash"]);
    auto edit = score("Visible", "note(0,74,1)");
    edit["expect_hash"] = original["hash"];
    auto replaced = desk.run("music.library.save", edit);
    CHECK(replaced.find("warning"));
    CHECK(desk.get("Visible")["hash"] == replaced["hash"]);
    CHECK(desk.get("Visible")["source"] == edit["source"]);
}
#endif
}  // namespace
