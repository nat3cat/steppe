// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A named voice saved as one .instrument file (music.instrument, target "file") and played
// from it (voice_file on the music actions). The file has to stand alone: most tests move
// it to another app and delete what it came from.
#include <supple/test/result.h>

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <source_location>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "music/music_voice_file.h"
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
    fs::path path = test::uniqueTempDir("supple-voice-file-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

std::set<std::string> tree(const fs::path& root) {
    std::set<std::string> out;
    if (!fs::exists(root)) return out;
    for (const auto& file : fs::recursive_directory_iterator(root))
        if (file.is_regular_file())
            out.insert(file.path().lexically_relative(root).generic_string());
    return out;
}

// One running app with a project and folders of its own. No plug-ins.
struct Desk {
    Folder root;
    EngineRegistry registry;
    std::unique_ptr<engine::EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Desk() {
        engine::AppOptions options;
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.musicDir = root.path / "library";
        options.pluginPath = {root.path / "no-plugins"};
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "voice", {}}});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(call(name, std::move(args)), at);
    }
    // A refusal says what to do next and leaves the project and its media alone.
    Error refuse(const std::string& name, Value args,
                 std::source_location at = std::source_location::current()) {
        INFO(name);
        const auto version = app->head().version;
        const auto files = media();
        auto error = requireError(call(name, std::move(args)), at);
        INFO(error.code << ": " << error.message);
        CHECK_FALSE(error.hint.empty());
        CHECK(app->head().version == version);
        CHECK(media() == files);
        CHECK_FALSE(fs::exists(app->scriptDir()));
        return error;
    }
    std::set<std::string> media() const { return tree(app->mediaDir()); }
    int sources(const std::string& hash) const {
        int count = 0;
        for (const auto& entry : app->head().media) count += entry.value->hash == hash;
        return count;
    }
    Value recipe(const Value& item) {
        return run("music.get", Value::object({{"item", item}}))["recipe"];
    }
    // Run the saved score again and return the digest of the new take.
    std::string regenerate(const Value& item) {
        run("music.write", Value::object({{"item", item}}));
        return recipe(item)["output_hash"].asString();
    }
    void tempo(double bpm) {
        auto points = Value::array();
        points.push_back(Value::object({{"beat", 0}, {"bpm", bpm}}));
        run("tempo.set", Value::object({{"points", std::move(points)}}));
    }
};

// The voice is "Grain". Nothing marked PRIVATE belongs to it.
const std::string kSampled = R"lua(-- PRIVATE working title
local PRIVATE_steps = control("PRIVATE control", 2, 1, 8)
local ring = knob("Ring", .25, .05, .8)
local other = knob("PRIVATE knob", .5, 0, 1)
local grain = instrument("Grain",
    (sample(t * pitch / 440, 1) + sample(t, 2) * .3 + noise() * .05) * velocity * decay(ring))
local pad = instrument("PRIVATE pad", saw(pitch) * other)
for i = 0, PRIVATE_steps - 1 do play(grain, i * .5, 69 + i, .25, .5) end
play(pad, 1, "C3", .5, .1)
)lua";
const std::string kPlain = R"lua(local ring = knob("Ring", .25, .05, .8)
local glass = instrument("Glass", (sine(pitch) + noise() * .1) * decay(ring))
play(glass, 0, "D5", 1, .3)
)lua";
const std::string kPlay = "\nplay(voice,0,60,.4)";
constexpr int kGrainFrames = 24000;  // one beat at 120 bpm and 48 kHz

// A stereo recording split in two. Its second half, louder and higher, is it_2.
Value record(Desk& desk) {
    auto made =
        desk.run("music.write",
                 Value::object({{"source", "emit(sine(333),0,1,.3,-.4) emit(sine(555),1,1,.7,.4)"},
                                {"length", 2},
                                {"new_track", true}}));
    desk.run("item.split", Value::object({{"item", made["item"]}, {"at", 1}}));
    return made;
}

// A finished song that uses the voice, with its knob away from the default.
Value song(Desk& desk) {
    record(desk);
    return desk.run("music.write", Value::object({{"source", kSampled},
                                                  {"input", "it_2"},
                                                  {"length", 2},
                                                  {"seed", 71},
                                                  {"controls", Value::object({{"Ring", .4}})},
                                                  {"new_track", true}}))["item"];
}

Value toFile(Value args, const fs::path& path) {
    args["target"] = "file";
    args["path"] = path.string();
    return args;
}
Value grain(const Value& item) { return Value::object({{"item", item}, {"instrument", "Grain"}}); }
Value from(const fs::path& file) { return Value::object({{"voice_file", file.string()}}); }
Value with(Value args, const std::string& key, Value value) {
    args[key] = std::move(value);
    return args;
}
std::string text(const fs::path& file) { return requireValue(readTextFile(file)); }

// The sampling voice, from a song that is gone by the time this returns.
fs::path sampledFile(const fs::path& folder) {
    const auto path = folder / "grain.instrument";
    Desk desk;
    const auto item = song(desk);
    desk.run("music.instrument", toFile(grain(item), path));
    return path;
}

std::string trimmed(std::string value) {
    while (!value.empty() && value.back() == '\n') value.pop_back();
    return value;
}
// Change the JSON and keep the file's own formatting.
std::string rewritten(const std::string& original, const std::function<void(Value&)>& edit) {
    auto value = requireValue(json::parse(original));
    edit(value);
    return trimmed(json::writeCanonical(value)) + original.substr(trimmed(original).size());
}
std::set<std::string> members(const Value& object) {
    std::set<std::string> out;
    for (const auto& member : object.asObject()) out.insert(member.key);
    return out;
}

Value strike(Value args) {
    args["key"] = 57;
    args["hold"] = .1;
    args["velocity"] = .6;
    args["preview"] = false;
    args["include_audio"] = false;
    return args;
}
std::string heard(Desk& desk, Value args) {
    args["preview"] = false;
    args["include_audio"] = false;
    return requireValue(sha256File(desk.run("music.preview", std::move(args))["path"].asString()));
}

TEST_CASE("music harmonics: an imprint travels without the source song or its recording") {
    Folder shared;
    const auto path = shared.path / "Etching.instrument";
    std::string key, plugin;
    {
        Desk desk;
        record(desk);
        auto args = Value::object({{"input", "it_2"}, {"source", R"lua(
local a=cycle(.043,1/555,32,1)
local b=cycle(.061,1/555,32,2)
local turn=knob("Move",.22,0,1)
instrument("Etching",harmonics(pitch,a)*(1-turn)+harmonics(pitch,b)*turn)
)lua"}});
        auto saved = desk.run("music.instrument", toFile(args, path));
        CHECK_FALSE(saved.find("requires_material"));
        CHECK(fs::file_size(path) < 8192);
        plugin = saved["plugin"].asString();
        args["key"] = 65;
        key = heard(desk, args);
    }
    Desk other;
    const auto empty = other.media();
    auto voice = Value::object({{"voice_file", path.string()}});
    auto loaded = other.run("music.instrument", voice);
    CHECK(loaded["plugin"] == plugin);
    CHECK_FALSE(loaded.find("requires_material"));
    CHECK(loaded["source"].asString().find("AudioFile material") == std::string::npos);
    voice["key"] = 65;
    CHECK(heard(other, voice) == key);
    CHECK(other.media() == empty);
}

TEST_CASE("music voice file: one canonical file holds the voice and its sound, nothing else") {
    Folder shared;
    Desk desk;
    const auto item = song(desk);
    desk.run("track.add", Value::object({{"name", "Undone"}}));
    desk.run("history.undo");
    const auto version = desk.app->head().version;
    const auto media = desk.media();
    const auto path = shared.path / "grain.instrument";

    auto made = desk.run("music.instrument", toFile(grain(item), path));
    CHECK(made["instrument"] == "Grain");
    CHECK(made["path"] == path.string());
    CHECK(made["voice_hash"] == requireValue(sha256File(path)));
    CHECK(made["plugin"] == desk.run("music.instrument", grain(item))["plugin"]);
    CHECK(tree(shared.path) == std::set<std::string>{"grain.instrument"});

    // The session has not moved, and its redo is still there.
    CHECK(desk.app->head().version == version);
    CHECK(desk.media() == media);
    CHECK_FALSE(fs::exists(desk.app->scriptDir()));
    desk.run("history.redo");
    CHECK(desk.app->head().version != version);

    const auto saved = text(path);
    CHECK(json::writeCanonical(requireValue(json::parse(saved))) == saved);
    CHECK(saved.find("PRIVATE") == std::string::npos);
    CHECK(saved.find(desk.root.path.filename().string()) == std::string::npos);
    auto file = requireValue(json::parse(saved));
    CHECK(members(file) ==
          std::set<std::string>{"instrument", "language", "material", "schema", "seed", "source"});
    CHECK(file["schema"] == "supple.instrument/1.0");
    CHECK(file["instrument"] == "Grain");
    CHECK(file["language"] == "lua/1");
    CHECK(file["seed"].asInt() == 71);
    const auto& source = file["source"].asString();
    CHECK(source.find("local voice = instrument(\"Grain\"") != std::string::npos);
    CHECK(source.find("play(") == std::string::npos);

    // Only the selected half of the recording is in the file, sample for sample.
    auto& material = file["material"];
    CHECK(members(material) ==
          std::set<std::string>{"channels", "frames", "hash", "sample_rate", "wav_base64"});
    const auto wav = requireValue(base64Decode(material["wav_base64"].asString()));
    CHECK(material["hash"].asString().ends_with(sha256Hex(wav)));
    CHECK(material["frames"].asInt() == kGrainFrames);
    CHECK(material["channels"].asInt() == 2);
    CHECK(material["sample_rate"].asDouble() == 48000);
    const auto sound = requireValue(audio::readAudio(wav));
    // it_2 still names the interval that was bound.
    const auto* take = desk.app->head().takes.find(
        *desk.app->head().items.find(*model::Id::parse("it_2"))->activeTake);
    REQUIRE(take);
    fs::path recording = desk.app->head().media.find(*take->source)->path;
    if (recording.is_relative()) recording = desk.app->mediaDir() / recording;
    const auto whole = requireValue(audio::readAudio(recording));
    REQUIRE(sound.channelCount() == 2);
    REQUIRE(sound.frames() == kGrainFrames);
    REQUIRE(whole.frames() == 2 * kGrainFrames);
    for (int c = 0; c < 2; ++c)
        CHECK(std::equal(sound.channels[c].begin(), sound.channels[c].end(),
                         whole.channels[c].begin() + kGrainFrames));
}

TEST_CASE("music voice file: the same voice in two different songs is the same file") {
    Folder shared;
    Desk first, second;
    const auto a = shared.path / "a.instrument", b = shared.path / "b.instrument";
    const auto hash =
        first.run("music.instrument",
                  toFile(Value::object({{"source", kPlain}, {"seed", 5}}), a))["voice_hash"];

    // Another tempo, place, phrase and length, a second voice and a recording it never reads.
    second.tempo(97);
    record(second);
    const auto busy = "-- a comment\nlocal extra = control('Extra', 1, 0, 2)\n" + kPlain +
                      "local low = instrument('Low', saw(pitch) * knob('Dark', .2, 0, 1))\n"
                      "play(low, 1, 'C2', 1) master(.5) room(.3, .5)\n";
    const auto item = second.run("music.write", Value::object({{"source", busy},
                                                               {"input", "it_2"},
                                                               {"seed", 5},
                                                               {"length", 3},
                                                               {"position", 8},
                                                               {"new_track", true}}))["item"];
    auto args = Value::object({{"item", item}, {"instrument", "Glass"}});
    CHECK(second.run("music.instrument", toFile(args, b))["voice_hash"] == hash);
    CHECK(text(a) == text(b));
    CHECK_FALSE(requireValue(json::parse(text(a))).find("material"));

    // A knob setting is part of the voice.
    args["controls"] = Value::object({{"Ring", .5}});
    const auto c = shared.path / "c.instrument";
    CHECK(second.run("music.instrument", toFile(args, c))["voice_hash"] != hash);
}

TEST_CASE("music voice file: an empty project plays the voice as the song did") {
    Folder shared;
    const auto path = shared.path / "grain.instrument";
    Value plugin;
    std::string sound;
    {
        Desk donor;
        const auto item = song(donor);
        plugin = donor.run("music.instrument", grain(item));
        sound = heard(donor, strike(grain(item)));
        donor.run("music.instrument", toFile(grain(item), path));
    }
    Desk desk;
    desk.tempo(151);
    const auto version = desk.app->head().version;
    auto check = desk.run("music.check", with(from(path), "include_source", true));
    auto file = requireValue(json::parse(text(path)));
    CHECK(check["source"] == file["source"]);
    CHECK(check["voice_hash"] == requireValue(sha256File(path)));
    CHECK(check["seed"].asInt() == 71);
    CHECK(check["events"].asInt() == 0);
    CHECK(check["instruments"] == Value(json::Array{"Grain"}));
    CHECK(check["input"]["frames"].asInt() == kGrainFrames);
    CHECK(check["input"]["sample_rate"].asDouble() == 48000);
    CHECK(check["input"]["channels"].asInt() == 2);
    REQUIRE(check["controls"].size() == 1);
    CHECK(check["controls"].at(0).find("name")->asString() == "Ring");
    CHECK(check["controls"].at(0).find("initial")->asDouble() == .4);
    CHECK_FALSE(desk.run("music.check", from(path)).find("source"));

    CHECK(heard(desk, strike(from(path))) == sound);
    CHECK(heard(desk, strike(with(from(path), "instrument", "Grain"))) == sound);
    desk.run("music.trace", Value::object({{"voice_file", path.string()}, {"key", 57}}));

    auto same = desk.run("music.instrument", from(path));
    for (const char* key : {"plugin", "script", "source", "parameters", "requires_material",
                            "material_seconds", "material_rate"}) {
        CAPTURE(key);
        CHECK(same[key] == plugin[key]);
    }
    const auto again = shared.path / "again.instrument";
    desk.run("music.instrument", toFile(from(path), again));
    CHECK(text(again) == text(path));

    CHECK(desk.app->head().version == version);
    CHECK(desk.app->head().media.empty());
    CHECK(desk.media().empty());
    CHECK_FALSE(fs::exists(desk.app->scriptDir()));

    // What a Script Player would load is the recording in the file.
    auto installed = desk.run("music.instrument", with(from(path), "target", "library"));
    CHECK(installed["plugin"] == plugin["plugin"]);
    const fs::path material = installed["properties"]["material"].asString();
    CHECK(requireValue(readFile(material)) ==
          requireValue(base64Decode(file["material"]["wav_base64"].asString())));
}

TEST_CASE("music voice file: a take keeps the recording when the file is gone") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    desk.tempo(90);
    auto args = with(from(path), "length", 2);
    const auto voice =
        desk.run("music.check", with(args, "include_source", true))["source"].asString();
    SUBCASE("the extracted source with a phrase") { args["source"] = voice + kPlay; }
    SUBCASE("a patch to the file's source") {
        const auto root = trimmed(voice.substr(voice.rfind("local voice = ")));
        auto edits = Value::array();
        edits.push_back(Value::object({{"old", root}, {"new", root + kPlay}}));
        args["patch"] = std::move(edits);
    }
    const auto sound = heard(desk, args);
    args["voice_hash"] = requireValue(sha256File(path));
    args["new_track"] = true;
    const auto version = desk.app->head().version;
    const auto tracks = desk.app->head().tracks.size();
    const auto item = desk.run("music.write", args)["item"];
    CHECK(desk.app->head().version == version + 1);
    CHECK(desk.app->head().items.size() == 1);
    CHECK(desk.app->head().takes.size() == 1);
    CHECK(desk.app->head().media.size() == 2);  // the recording and the performance
    auto recipe = desk.recipe(item);
    CHECK(recipe["output_hash"] == sound);
    CHECK(recipe["seed"].asInt() == 71);
    CHECK(recipe["input"]["first_frame"].asInt() == 0);
    CHECK(recipe["input"]["frames"].asInt() == kGrainFrames);
    const auto material = recipe["input"]["hash"].asString();
    CHECK(desk.sources(material) == 1);
    CHECK(json::writeCompact(recipe).find(shared.path.filename().string()) == std::string::npos);

    const auto donorFile = text(path);
    REQUIRE(fs::remove(path));
    CHECK(desk.regenerate(item) == sound);
    const auto back = shared.path / "back.instrument";
    desk.run("music.instrument", toFile(Value::object({{"item", item}}), back));
    CHECK(text(back) == donorFile);

    desk.run("history.undo");
    desk.run("history.undo");
    CHECK(desk.app->head().items.empty());
    CHECK(desk.app->head().media.empty());
    CHECK(desk.app->head().tracks.size() == tracks);
    desk.run("history.redo");
    CHECK(desk.recipe(item) == recipe);
    CHECK(desk.regenerate(item) == sound);

    const auto copy = desk.run("item.duplicate", Value::object({{"item", item}}))["id"];
    desk.run("item.remove", Value::object({{"item", item}}));
    const auto project =
        Value::object({{"path", (desk.root.path / "song" / "song.json").string()}});
    desk.run("project.save", project);
    desk.run("project.open", project);
    CHECK(desk.regenerate(copy) == sound);
    CHECK(desk.sources(material) == 1);
}

TEST_CASE("music voice file: the recording follows a take through a merge or a paste") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    const auto target = desk.run("track.add", Value::object({{"name", "Target"}}))["track"];
    auto args = with(from(path), "length", 2);
    args["source"] =
        desk.run("music.check", with(args, "include_source", true))["source"].asString() + kPlay;
    args["new_track"] = true;
    Value item;
    std::string sound;
    const auto write = [&] {
        item = desk.run("music.write", args)["item"];
        sound = desk.recipe(item)["output_hash"].asString();
    };
    SUBCASE("a branch merged into a song that moved on") {
        desk.run("branch.create", Value::object({{"name", "agent/grain"}}));
        write();
        desk.run("branch.switch", Value::object({{"name", "main"}}));
        CHECK(desk.app->head().media.empty());
        desk.run("music.write", Value::object({{"source", kPlain}, {"new_track", true}}));
        REQUIRE(fs::remove(path));
        auto merged = desk.run("branch.merge", Value::object({{"from", "agent/grain"}}));
        REQUIRE_FALSE(merged["fast_forward"].asBool());
        if (const auto* fresh = merged["remapped"].find(item.asString())) item = *fresh;
    }
    SUBCASE("a paste from a version that was undone") {
        write();
        const auto copied = static_cast<std::int64_t>(desk.app->head().version);
        desk.run("history.undo");
        REQUIRE(desk.app->head().media.empty());
        REQUIRE(fs::remove(path));
        auto items = Value::array();
        items.push_back(Value::object({{"item", item}, {"track", target}, {"position", 4}}));
        item = desk.run("item.paste",
                        Value::object({{"version", copied}, {"items", std::move(items)}}))["items"]
                   .at(0);
    }
    const auto recipe = desk.recipe(item);
    CHECK(recipe.find("output_hash")->asString() == sound);
    CHECK(desk.sources(recipe.find("input")->find("hash")->asString()) == 1);
    CHECK(desk.regenerate(item) == sound);
}

TEST_CASE("music voice file: two phrases share one recording in the project") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    auto args = with(from(path), "new_track", true);
    const auto voice =
        desk.run("music.check", with(from(path), "include_source", true))["source"].asString();
    args["source"] = voice + kPlay;
    const auto first = desk.run("music.write", args)["item"];
    const auto files = desk.media();
    args["source"] = voice + "\nplay(voice,1,64,.4)";
    args["job"] = true;
    auto done = desk.run("job.wait", desk.run("music.write", args));
    INFO(json::writeCompact(done));
    REQUIRE(done["status"] == "done");
    const auto second = done["result"]["item"];

    auto recipe = desk.recipe(second);
    CHECK(recipe["input"] == desk.recipe(first)["input"]);
    CHECK(desk.sources(recipe["input"]["hash"].asString()) == 1);
    CHECK(desk.app->head().items.size() == 2);
    CHECK(desk.app->head().media.size() == 3);
    CHECK(desk.media().size() == files.size() + 1);
    // Neither write owns the recording.
    desk.run("item.remove", Value::object({{"item", first}}));
    REQUIRE(fs::remove(path));
    CHECK(desk.regenerate(second) == recipe["output_hash"].asString());
}

TEST_CASE("music voice file: other code and settings can use the file's recording") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    auto args = from(path);
    auto check =
        desk.run("music.check", with(args, "controls", Value::object({{"Ring", .1}})))["controls"];
    CHECK(check.at(0).find("value")->asDouble() == .1);
    CHECK(check.at(0).find("initial")->asDouble() == .4);

    args["source"] = "assert(input_seconds == .5) emit(sample(t),0,1,1)";
    CHECK(desk.run("music.check", args)["input"]["frames"].asInt() == kGrainFrames);
    const auto sound = heard(desk, args);
    const auto item = desk.run("music.write", with(args, "new_track", true))["item"];
    CHECK(desk.recipe(item)["output_hash"] == sound);

    // A voice that samples nothing brings no recording for other code to read.
    const auto plain = shared.path / "glass.instrument";
    desk.run("music.instrument", toFile(Value::object({{"source", kPlain}}), plain));
    CHECK_FALSE(desk.run("music.check", from(plain)).find("input"));
    desk.refuse("music.preview", with(from(plain), "source", "emit(sample(t),0,1)"));
}

TEST_CASE("music voice file: a guard refuses a file that has changed") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    const auto other = shared.path / "glass.instrument";
    const auto made = shared.path / "made.instrument";
    Desk desk;
    desk.run("music.instrument", toFile(Value::object({{"source", kPlain}}), other));
    const auto hash = desk.run("music.check", from(path))["voice_hash"];
    const std::vector<std::pair<const char*, Value>> actions{
        {"music.check", from(path)},
        {"music.preview", strike(from(path))},
        {"music.trace", with(from(path), "key", 57)},
        {"music.instrument", toFile(from(path), made)},
        {"music.write",
         with(with(from(path), "source", "emit(sine(220),0,1)"), "new_track", true)}};

    // The new voice arrives under the old name, after this app has read the old one.
    REQUIRE(writeFileAtomic(path, text(other)));
    for (const auto& action : actions) {
        const std::string name = action.first;
        const auto& args = action.second;
        CAPTURE(name);
        CHECK(desk.refuse(name, with(args, "voice_hash", hash)).code == "music.stale");
    }
    CHECK_FALSE(fs::exists(made));
    auto check = desk.run("music.check", from(path));
    CHECK(check["voice_hash"] != hash);
    CHECK(check["instruments"] == Value(json::Array{"Glass"}));
    for (const auto& action : actions) {
        const std::string name = action.first;
        const auto& args = action.second;
        CAPTURE(name);
        desk.run(name, with(args, "voice_hash", check["voice_hash"]));
    }
    CHECK(text(made) == text(other));
}

TEST_CASE("music voice file: the voice has one unambiguous origin") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    const auto hash = requireValue(sha256File(path));
    desk.refuse("music.check", Value::object({{"source", kPlain}, {"voice_hash", hash}}));
    desk.refuse("music.check", from(path.filename()));
    desk.refuse("music.check", from(shared.path / "missing.instrument"));
    desk.refuse("music.check", from(shared.path));
    desk.run("music.library.save", Value::object({{"name", "Glass"}, {"source", kPlain}}));
    desk.refuse("music.check", with(from(path), "library", "Glass"));
    desk.refuse("music.write", with(from(path), "new_track", true));  // a voice, but no phrase
    const auto version = desk.app->head().version;
    CHECK_FALSE(desk.call("music.automate", with(from(path), "env", "en_1")));
    CHECK(desk.app->head().version == version);
}

TEST_CASE("music voice file: a refused export writes nothing and replaces nothing") {
    Folder shared;
    Desk desk;
    const auto path = shared.path / "voice.instrument";
    const auto plain = Value::object({{"source", kPlain}});
    const auto two = kPlain + "instrument('Second', saw(pitch))";
    desk.refuse("music.instrument", with(plain, "target", "file"));
    desk.refuse("music.instrument", toFile(plain, "voice.instrument"));
    desk.refuse("music.instrument", toFile(plain, shared.path / "voice.json"));
    desk.refuse("music.instrument", toFile(plain, shared.path / "voice"));
    desk.refuse("music.instrument", toFile(with(plain, "copy_notes", true), path));
    desk.refuse("music.instrument", toFile(with(plain, "instrument", "Missing"), path));
    desk.refuse("music.instrument", toFile(Value::object({{"source", two}}), path));
    desk.refuse("music.instrument",
                toFile(Value::object({{"source", "instrument('Bad', sine(pitch)/t)"}}), path));
    CHECK(tree(shared.path).empty());

    REQUIRE(writeFileAtomic(path, "keep"));
    desk.refuse("music.instrument", toFile(plain, path));
    CHECK(text(path) == "keep");
    // Not even by the same voice.
    REQUIRE(fs::remove(path));
    auto done =
        desk.run("job.wait", desk.run("music.instrument", with(toFile(plain, path), "job", true)));
    REQUIRE(done["status"] == "done");
    CHECK(done["result"]["voice_hash"] == requireValue(sha256File(path)));
    const auto saved = text(path);
    desk.refuse("music.instrument", toFile(plain, path));
    CHECK(text(path) == saved);
    CHECK(tree(shared.path) == std::set<std::string>{"voice.instrument"});
}

TEST_CASE("music voice file: a damaged or altered file is refused whole") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    const auto original = text(path);
    Desk desk;
    const auto hash = [](Value& file, const std::vector<std::uint8_t>& wav) {
        auto& material = file["material"];
        const bool prefixed = material["hash"].asString().starts_with("sha256:");
        material["hash"] = (prefixed ? "sha256:" : "") + sha256Hex(wav);
        material["wav_base64"] = base64Encode(wav);
    };
    const auto wav = [](Value& file) {
        return requireValue(base64Decode(file["material"]["wav_base64"].asString()));
    };
    const std::vector<std::pair<const char*, std::function<void(Value&)>>> edits{
        {"one sample differs",
         [&](Value& f) {
             auto bytes = wav(f);
             bytes[bytes.size() / 2] ^= 1;
             f["material"]["wav_base64"] = base64Encode(bytes);
         }},
        {"not finite, with a matching digest",
         [&](Value& f) {
             auto sound = requireValue(audio::readAudio(wav(f)));
             sound.channels[1][500] = std::numeric_limits<float>::quiet_NaN();
             hash(f, requireValue(audio::encodeWav(sound)));
         }},
        {"not audio, with a matching digest", [&](Value& f) { hash(f, {1, 2, 3, 4}); }},
        {"not base64", [](Value& f) { f["material"]["wav_base64"] = "!!!!"; }},
        {"frames", [](Value& f) { f["material"]["frames"] = kGrainFrames - 1; }},
        {"channels", [](Value& f) { f["material"]["channels"] = 1; }},
        {"sample rate", [](Value& f) { f["material"]["sample_rate"] = 44100; }},
        {"no digest", [](Value& f) { f["material"].asObject().erase("hash"); }},
        {"no recording", [](Value& f) { f.asObject().erase("material"); }},
        {"a path", [](Value& f) { f["material"]["path"] = "/tmp/raw.wav"; }},
        {"another schema", [](Value& f) { f["schema"] = "supple.instrument/2.0"; }},
        {"no schema", [](Value& f) { f.asObject().erase("schema"); }},
        {"another language", [](Value& f) { f["language"] = "lua/99"; }},
        {"no source", [](Value& f) { f.asObject().erase("source"); }},
        {"broken source", [](Value& f) { f["source"] = "local voice = instrument("; }},
        {"a second voice",
         [](Value& f) { f["source"] = f["source"].asString() + "\ninstrument('B', sine(pitch))"; }},
        {"a report",
         [](Value& f) { f["source"] = f["source"].asString() + "\nreport('extra',1)"; }},
        {"a score setting",
         [](Value& f) { f["source"] = f["source"].asString() + "\ncontrol('extra',1,0,2)"; }},
        {"a phrase", [](Value& f) { f["source"] = f["source"].asString() + kPlay; }},
        {"another voice's name", [](Value& f) { f["instrument"] = "Other"; }},
        {"a seed that is no number", [](Value& f) { f["seed"] = "71"; }}};
    const auto refused = [&] {
        desk.refuse("music.check", from(path));
        desk.refuse("music.preview", strike(from(path)));
        desk.refuse("music.instrument", toFile(from(path), shared.path / "out.instrument"));
        CHECK_FALSE(fs::exists(shared.path / "out.instrument"));
    };
    for (const auto& altered : edits) {
        const std::string what = altered.first;
        CAPTURE(what);
        REQUIRE(writeFileAtomic(path, rewritten(original, altered.second)));
        refused();
    }
    for (const auto& bytes : {std::string(), original.substr(0, original.size() / 2)}) {
        CAPTURE(bytes.size());
        REQUIRE(writeFileAtomic(path, bytes));
        refused();
    }
    // Writing the same JSON the same way is no change, so every refusal above was earned.
    REQUIRE(writeFileAtomic(path, rewritten(original, [](Value&) {})));
    desk.run("music.check", from(path));
}

TEST_CASE("music voice file: a failed write leaves neither a take nor the recording") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk desk;
    auto args = from(path);
    const auto voice =
        desk.run("music.check", with(args, "include_source", true))["source"].asString();
    args["new_track"] = true;
    desk.refuse("music.write", with(args, "source", voice + kPlay + " error('no')"));

    // The performance cannot be saved over a file that holds something else.
    args["source"] = voice + kPlay;
    auto listen = args;
    listen.asObject().erase("new_track");
    const auto sound = heard(desk, listen);
    const auto conflict = desk.app->mediaDir() / ("music-" + sound.substr(7) + ".wav");
    REQUIRE(writeFileAtomic(conflict, "preserve"));
    const auto version = desk.app->head().version;
    const auto files = desk.media();
    desk.refuse("music.write", args);
    CHECK(desk.app->head().version == version);
    CHECK(desk.media() == files);
    CHECK(text(conflict) == "preserve");
    CHECK(desk.app->head().media.empty());

    REQUIRE(fs::remove(conflict));
    const auto item = desk.run("music.write", args)["item"];
    CHECK(desk.recipe(item)["output_hash"] == sound);
}

TEST_CASE("music voice file: loading an instrument into another take and changing its recording") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk d;
    record(d);
    auto program = from(path);
    auto voice = d.run("music.check", with(program, "include_source", true))["source"].asString();
    auto first = with(program, "source", voice + kPlay);
    auto item = d.run("music.write", with(first, "new_track", true))["item"];
    auto old = d.recipe(item);
    auto own = d.run("music.check", with(program, "input", "it_1"));
    CHECK(own["input"]["hash"] != old["input"]["hash"]);
    auto replacement = with(with(first, "item", item), "input", "it_1");
    d.run("music.write", replacement);
    auto updated = d.recipe(item);
    CHECK(updated["input"]["hash"] == own["input"]["hash"]);
    CHECK(updated["output_hash"] != old["output_hash"]);
    d.run("music.write", with(first, "item", item));
    CHECK(d.recipe(item) == old);
    d.run("history.undo");
    REQUIRE(fs::remove(path));
    CHECK(d.regenerate(item) == updated["output_hash"].asString());
}

TEST_CASE("music voice file: two recordings of the keyboard submitted together use one sample") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk d;
    auto args = from(path);
    const auto code = d.run("music.check", with(args, "include_source", true))["source"].asString();
    args["new_track"] = true;
    args["job"] = true;
    const auto a = d.run("music.write", with(args, "source", code + kPlay));
    const auto b = d.run("music.write", with(args, "source", code + "\nplay(voice,0,64,.4)"));
    auto aDone = d.run("job.wait", a);
    auto bDone = d.run("job.wait", b);
    REQUIRE(aDone["status"] == "done");
    REQUIRE(bDone["status"] == "done");
    auto first = d.recipe(aDone["result"]["item"]);
    auto second = d.recipe(bDone["result"]["item"]);
    CHECK(first["output_hash"] != second["output_hash"]);
    CHECK(first["input"] == second["input"]);
    CHECK(d.sources(first["input"]["hash"].asString()) == 1);
    CHECK(d.app->head().media.size() == 3);
}

// Every voice that plays can be taken along: 12 million stereo frames are the longest recording one
// reads, 96 MB before the JSON.
TEST_CASE("music voice file: the longest recording a voice can read fits") {
    Folder shared;
    const auto path = (shared.path / "long.instrument").string();
    audio::AudioData recording;
    recording.sampleRate = 48000;
    recording.channels.assign(2, std::vector<float>(music::kMaterialFrames));
    for (std::size_t i = 0; i < recording.frames(); ++i) {
        recording.channels[0][i] = static_cast<float>(i % 4801) / 4801.f - .5f;
        recording.channels[1][i] = static_cast<float>(i % 317) / 317.f - .5f;
    }
    const auto wav =
        requireValue(audio::encodeWav(recording, {.format = audio::SampleFormat::Float32}));
    const time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    context.allowInstrumentOnly = true;
    context.input = std::make_shared<const audio::AudioData>(std::move(recording));
    const auto program =
        requireValue(music::compile("instrument(\"Long\", sample(t, 1) + sample(t, 2))", context));
    const auto voice = requireValue(music::instrument(program, "Long"));
    auto file = requireValue(engine::music_code::encodeVoiceFile(
        path, voice, requireValue(music::voiceSource(program, "Long")), 1, wav, {}));
    REQUIRE(writeFileAtomic(path, file.bytes));
    const auto cache = engine::music_code::makeVoiceCache();
    const auto read = requireValue(engine::music_code::readVoiceFile(*cache, path, file.hash, {}));
    CHECK(read->wav == wav);
    CHECK(read->sound->channels == context.input->channels);
}

TEST_CASE("music voice file: an oversized transfer is refused before reading or decoding") {
    Folder shared;
    const auto path = shared.path / "large.instrument";
    REQUIRE(writeFileAtomic(path, "{}"));
    fs::resize_file(path, 124u << 20);
    Desk d;
    auto error = d.refuse("music.check", from(path));
    CHECK(error.code == "music.voice");
    CHECK(error.message.find("123 MiB") != std::string::npos);
}

TEST_CASE("music voice file: an export cancelled before publication never creates the file") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    const auto other = shared.path / "cancelled.instrument";
    {
        Desk d;
        auto job = d.run("music.instrument", with(toFile(from(path), other), "job", true));
        d.run("job.cancel", job);
        CHECK(d.run("job.wait", job)["status"] == "cancelled");
    }
    CHECK_FALSE(fs::exists(other));
}

TEST_CASE("music voice file: reusing a file with the same score keeps the take's settings") {
    Folder shared;
    const auto path = sampledFile(shared.path);
    Desk d;
    auto args = from(path);
    auto code = d.run("music.check", with(args, "include_source", true));
    REQUIRE(code["instrument_material"].size() == 1);
    CHECK(code["instrument_material"].at(0) == "Grain");
    args["source"] = code["source"].asString() + kPlay;
    auto first = with(args, "new_track", true);
    first["seed"] = 5;
    first["controls"] = Value::object({{"Ring", .7}});
    const auto item = d.run("music.write", first)["item"];
    auto original = d.recipe(item);
    args["item"] = item;
    SUBCASE("a file without material leaves the current binding alone") {
        const auto synth = shared.path / "glass.instrument";
        d.run("music.instrument", toFile(Value::object({{"source", kPlain}}), synth));
        args["voice_file"] = synth.string();
    }
    auto info = d.run("music.check", args);
    CHECK(info["seed"].asInt() == 5);
    CHECK(info["controls"].at(0).find("value")->asDouble() == .7);
    d.run("music.write", args);
    CHECK(d.recipe(item) == original);
    // Choosing the file's program, as opposed to the take's, does load its own defaults.
    auto fresh = d.run("music.check", with(from(path), "item", item));
    CHECK(fresh["seed"].asInt() == 71);
    CHECK(fresh["controls"].at(0).find("value")->asDouble() == .4);
}

TEST_CASE("music voice file: a different Lua layout still imports as an isolated voice") {
    Folder shared;
    Desk d;
    const auto path = sampledFile(shared.path);
    auto code = d.run("music.check", with(from(path), "include_source", true));
    auto changed = rewritten(text(path), [](Value& doc) {
        doc["source"] = "-- annotation from a different writer\n\n   " + doc["source"].asString();
    });
    REQUIRE(writeFileAtomic(path, changed));
    auto newer = d.run("music.check", with(from(path), "include_source", true));
    CHECK(newer["source"] == code["source"]);
    CHECK(newer["voice_hash"] != code["voice_hash"]);
}
}  // namespace
