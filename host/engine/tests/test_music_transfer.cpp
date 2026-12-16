// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A song's generated instruments handed to another studio: music.collect puts their
// installed definitions in the project's media folder and music.bring installs them where
// the song is opened. Only one studio exists at a time, since the script library belongs
// to the process, and the donor's folders are gone before the receiver starts.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "music_jobs.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
using Sound = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
constexpr std::size_t kSecond = 48000;  // two beats, the length of every song here

struct Folder {
    fs::path path = test::uniqueTempDir("supple-music-transfer-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

// Every file under `root` with the digest of its contents. The app holds the
// lock of its unsaved session, which Windows then refuses to read.
std::map<std::string, std::string> contents(const fs::path& root) {
    std::map<std::string, std::string> out;
    if (!fs::exists(root)) return out;
    for (const auto& file : fs::recursive_directory_iterator(root))
        if (file.is_regular_file() && file.path().filename() != "session.lock")
            out[file.path().lexically_relative(root).generic_string()] =
                requireValue(sha256File(file.path()));
    return out;
}

// One app whose libraries are all in a folder of its own, removed with it.
struct Studio {
    Folder root;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Studio(bool player = true, AppOptions options = {}) {
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.pluginPath = {player ? kPlayer : fs::path(FIXTURE_CLAP_PATH)};
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "transfer", {}}});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(call(name, std::move(args)), at);
    }
    Value file(const std::string& command, const fs::path& path) {
        return run(command, Value::object({{"path", path.string()}}));
    }
    Sound mix(const std::string& name) {
        auto made = run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}));
        return requireValue(audio::readAudio(fs::path(made["path"].asString()))).channels;
    }
    std::uint64_t version() const { return app->head().version; }
    std::map<std::string, model::FxInstance> effects() const {
        std::map<std::string, model::FxInstance> out;
        for (const auto& row : app->head().fx) out.emplace(row.id.str(), *row.value);
        return out;
    }
    // The definitions that music code installs, whatever else the library keeps.
    std::map<std::string, std::string> installed() const {
        auto out = contents(app->scriptDir());
        std::erase_if(out, [](const auto& file) {
            const fs::path path = file.first;
            return !file.first.starts_with("music_") ||
                   (path.extension() != ".cpp" && path.extension() != ".wav" &&
                    path.filename() != "voice.lua");
        });
        return out;
    }
};

double loudest(const Sound& sound, std::size_t from, std::size_t to) {
    REQUIRE(sound.size() == 2);
    double peak = 0;
    for (const auto& channel : sound) {
        REQUIRE(to <= channel.size());
        for (auto i = from; i < to; ++i)
            peak = std::max(peak, std::abs(static_cast<double>(channel[i])));
    }
    return peak;
}

bool digest(const Value& value) {
    return value.isString() && value.asString().size() == 71 &&
           value.asString().starts_with("sha256:");
}

// A check is the default. It reports a plan and leaves the project, the studio
// and the song's folder exactly as they were.
Value check(Studio& k, const std::string& command, const fs::path& song,
            std::source_location at = std::source_location::current()) {
    INFO(command);
    const auto version = k.version();
    const auto studio = contents(k.root.path), folder = contents(song);
    auto plan = k.run(command, Value::object(), at);
    INFO(json::writeCompact(plan));
    REQUIRE(plan.find("ready"));
    REQUIRE(plan.find("instruments"));
    CHECK(k.version() == version);
    CHECK(contents(k.root.path) == studio);
    CHECK(contents(song) == folder);
    return plan;
}

Value publication(Value plan) {
    INFO(json::writeCompact(plan));
    REQUIRE(plan["ready"] == true);
    REQUIRE(digest(plan["plan_hash"]));
    return Value::object({{"dry_run", false}, {"expect_hash", plan["plan_hash"]}});
}

// The rows of a reply by what identifies them: the script and its recording.
std::map<std::pair<std::string, std::string>, fs::path> rows(const Value& reply) {
    std::map<std::pair<std::string, std::string>, fs::path> out;
    for (const auto& row : reply.find("instruments")->asArray()) {
        INFO(json::writeCompact(row));
        CHECK_FALSE(row.find("error"));
        const auto* hash = row.find("material_hash");
        if (hash) CHECK(digest(*hash));
        const auto key =
            std::pair{row.find("plugin")->asString(), hash ? hash->asString() : std::string()};
        CHECK(out.emplace(key, fs::path(row.find("path")->asString())).second);
    }
    return out;
}

void checkFiles(const Studio& k, const Value& reply) {
    std::set<fs::path> distinct;
    for (const auto& row : rows(reply)) {
        const fs::path path = row.second;
        CAPTURE(path.string());
        CHECK(path.is_absolute());
        CHECK(path.extension() == ".instrument");
        REQUIRE(fs::is_regular_file(path));
        CHECK(fs::equivalent(path.parent_path(), k.app->mediaDir() / "instruments"));
        CHECK(distinct.insert(path).second);
    }
}

// The noise depends on the seed. The second strike turns the knob.
const std::string kSea = R"lua(
local ring = knob("Ring", .25, .05, .8)
local sea = instrument("Sea", (noise()*.3 + sine(pitch)*.7) * decay(ring) * adsr(.002,0,1,.02))
play(sea, 0, 57, .25, .4)
play(sea, .375, 64, .25, {gain=.4, turn={Ring=.3}})
)lua";
const std::string kTape = R"lua(
local shape = knob("Shape", .1, .05, .5)
instrument("Tape", sample(shape + t*pitch/440) * velocity * adsr(.002,.04,.6,.02))
)lua";

Value installSea(Studio& k) {
    return k.run("music.instrument", Value::object({{"source", kSea},
                                                    {"seed", 1977},
                                                    {"length", 2},
                                                    {"copy_notes", true},
                                                    {"target", "track"}}));
}

void turnKnob(Studio& k, const Value& fx, const std::string& knob, double value) {
    auto values = Value::object();
    values[knob] = value;
    k.run("fx.param.set", Value::object({{"fx", fx}, {"values", std::move(values)}}));
}

// A Tape of its own recording, playing `notes`. The recording's item is
// removed, so that only the studio's library still has the sound.
Value installTape(Studio& k, const std::string& recording, const std::string& notes) {
    auto sound = k.run("music.write",
                       Value::object({{"source", recording}, {"length", 2}, {"new_track", true}}));
    auto made =
        k.run("music.instrument",
              Value::object({{"source", kTape}, {"input", sound["item"]}, {"target", "track"}}));
    k.run("item.remove", Value::object({{"item", sound["item"]}}));
    k.run("music.write", Value::object({{"track", made["track"]}, {"source", notes}}));
    return made;
}

TEST_CASE("music transfer: a song's voices and recordings play the same in an empty studio") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Folder handoff;
    const auto song = handoff.path / "song.json";
    Value sea, low, high;
    std::string lowHash, highHash;
    Sound reference;
    std::map<std::string, std::string> definitions;
    std::map<std::string, model::FxInstance> donated;
    std::map<std::pair<std::string, std::string>, fs::path> collected;
    fs::path donorScripts;
    {
        Studio donor;
        const auto folder = donor.root.path / "project";
        donor.file("project.save", folder / "song.json");
        sea = installSea(donor);
        turnKnob(donor, sea["fx"], "ring", .12);
        low = installTape(donor, "emit(sine(220),0,1,.3) emit(sine(660),1,1,.5)",
                          "note(.8,69,.2,100)");
        turnKnob(donor, low["fx"], "shape", .42);
        high = installTape(donor, "emit(triangle(330),0,2,.4)",
                           "note(1.3,69,.2,40) note(1.6,72,.2,120)");
        auto route = Value::object({{"velocity>shape", Value::object({{"amount", .4}})}});
        donor.run("fx.patch.merge",
                  Value::object({{"fx", high["fx"]},
                                 {"patch", Value::object({{"routes", std::move(route)}})}}));

        // One script, two recordings.
        REQUIRE(low["plugin"] == high["plugin"]);
        lowHash = requireValue(sha256File(fs::path(low["properties"]["material"].asString())));
        highHash = requireValue(sha256File(fs::path(high["properties"]["material"].asString())));
        REQUIRE(lowHash != highHash);
        donor.run("project.save");
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 12000) > .01);
        REQUIRE(loudest(reference, 19200, 24000) > .01);
        REQUIRE(loudest(reference, 31200, 43200) > .01);
        definitions = donor.installed();
        donated = donor.effects();
        donorScripts = donor.app->scriptDir();

        auto plan = check(donor, "music.collect", folder);
        const auto planned = rows(plan);
        REQUIRE(planned.size() == 3);
        CHECK(planned.contains({sea["plugin"].asString(), ""}));
        CHECK(planned.contains({low["plugin"].asString(), lowHash}));
        CHECK(planned.contains({low["plugin"].asString(), highHash}));
        for (const auto& row : plan["instruments"].asArray())
            CHECK(*row.find("name") == (*row.find("plugin") == sea["plugin"] ? "Sea" : "Tape"));

        // Recordings leave the studio only when that is asked for.
        auto publish = publication(plan);
        const auto version = donor.version();
        const auto before = contents(folder);
        CHECK_FALSE(requireError(donor.call("music.collect", publish)).hint.empty());
        CHECK(contents(folder) == before);
        publish["include_recordings"] = true;
        auto made = donor.run("music.collect", publish);
        collected = rows(made);
        CHECK(collected == planned);
        checkFiles(donor, made);
        // It only adds files: nothing in the song or the library changes.
        CHECK(donor.version() == version);
        CHECK(donor.effects() == donated);
        CHECK(donor.installed() == definitions);

        donor.file("project.save", song);
        for (const auto& [key, path] : collected)
            CHECK(fs::is_regular_file(donor.app->mediaDir() / "instruments" / path.filename()));
    }
    REQUIRE_FALSE(fs::exists(donorScripts));

    Studio k;
    k.file("project.open", song);
    // Opening shows what is missing. It neither installs nor changes anything.
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    CHECK_FALSE(bool(k.app->findPlugin(sea["plugin"].asString())));
    const auto missing = k.effects();
    REQUIRE(missing.size() == donated.size());
    for (const auto& [id, fx] : donated) {
        REQUIRE(missing.contains(id));
        CHECK(missing.at(id).plugin.id == fx.plugin.id);
    }
    // A render may refuse the song or leave its voices out. It can't play them.
    if (auto lost = k.call("render.mix", Value::object({{"name", "missing"}, {"end_beat", 2}}))) {
        const fs::path file = (*lost)["path"].asString();
        CHECK(loudest(requireValue(audio::readAudio(file)).channels, 0, kSecond) == 0);
    }

    auto plan = check(k, "music.bring", handoff.path);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    const auto version = k.version();
    auto brought = k.run("music.bring", publication(plan));
    checkFiles(k, brought);
    const auto arrived = rows(brought);
    REQUIRE(arrived.size() == collected.size());
    for (const auto& [key, path] : collected) CHECK(arrived.contains(key));
    // The definitions are the donor's own, not exports of the adjusted knobs.
    CHECK(k.installed() == definitions);

    // One edit, and the only thing in it is where each recording is now.
    CHECK(k.version() == version + 1);
    const auto present = k.effects();
    auto expected = missing;
    for (const auto& [made, hash] : {std::pair{&low, &lowHash}, std::pair{&high, &highHash}}) {
        const auto id = (*made)["fx"].asString();
        CAPTURE(id);
        REQUIRE(present.contains(id));
        REQUIRE(present.at(id).patch);
        auto patch = *present.at(id).patch;
        const auto material = patch["properties"]["material"];
        const fs::path file = material.asString();
        REQUIRE(fs::is_regular_file(file));
        CHECK(fs::equivalent(file.parent_path().parent_path(), k.app->scriptDir()));
        CHECK(requireValue(sha256File(file)) == *hash);
        REQUIRE(expected.at(id).patch);
        (*expected.at(id).patch)["properties"]["material"] = material;
    }
    CHECK(present == expected);
    CHECK(k.mix("arrived") == reference);

    k.run("history.undo");
    CHECK(k.effects() == missing);
    CHECK(k.installed() == definitions);
    k.run("history.redo");
    CHECK(k.effects() == present);
    CHECK(k.mix("redone") == reference);

    // The voices can be read and changed here without the donor.
    auto tape = k.run("music.check", Value::object({{"fx", low["fx"]}}));
    CHECK(tape["input"]["hash"] == lowHash);
    auto voice = k.run("music.check", Value::object({{"fx", sea["fx"]}, {"include_source", true}}));
    CHECK(voice["seed"] == 1977);
    CHECK(voice["controls"].at(0).find("value")->asDouble() == doctest::Approx(.12));
    auto edit = Value::object({{"old", "sine("}, {"new", "triangle("}});
    auto revised = k.run("music.instrument", Value::object({{"target", "fx"},
                                                            {"fx", sea["fx"]},
                                                            {"fx_hash", voice["fx_hash"]},
                                                            {"patch", json::Array{edit}}}));
    CHECK(revised["plugin"] != sea["plugin"]);
    auto others = k.effects(), untouched = present;
    others.erase(sea["fx"].asString());
    untouched.erase(sea["fx"].asString());
    CHECK(others == untouched);
    CHECK(k.mix("revised") != reference);
    k.run("history.undo");
    CHECK(k.mix("restored") == reference);

    // Saved here, the song needs nothing more, and bringing again says so.
    k.run("project.save");
    k.file("project.open", song);
    CHECK(k.mix("reopened") == reference);
    const auto settled = k.version();
    const auto library = k.installed();
    k.run("music.bring", publication(check(k, "music.bring", handoff.path)));
    CHECK(k.version() == settled);
    CHECK(k.installed() == library);
}

TEST_CASE("music transfer: synth voices arrive by job without an edit") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Folder bare, handoff;
    Value first, second;
    Sound reference;
    std::map<std::string, std::string> definitions;
    const auto finish = [](Studio& k, const std::string& command, Value args) {
        args["job"] = true;
        auto done = k.run("job.wait", k.run(command, std::move(args)));
        INFO(json::writeCompact(done));
        REQUIRE(done["status"] == "done");
        return done["result"];
    };
    {
        Studio donor;
        donor.file("project.save", handoff.path / "song.json");
        // Two channels of one voice, the second still at its authored settings.
        first = installSea(donor);
        second = installSea(donor);
        REQUIRE(first["plugin"] == second["plugin"]);
        REQUIRE(first["fx"] != second["fx"]);
        turnKnob(donor, first["fx"], "ring", .6);
        donor.run("project.save");
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 12000) > .01);
        definitions = donor.installed();
        // A copy of the song that is sent without its instruments.
        fs::copy_file(handoff.path / "song.json", bare.path / "song.json");

        auto plan = check(donor, "music.collect", handoff.path);
        REQUIRE(rows(plan).size() == 1);
        CHECK_FALSE(plan["instruments"].at(0).find("material_hash"));
        checkFiles(donor, finish(donor, "music.collect", publication(plan)));
        // The same files serve a second collection.
        const auto files = contents(handoff.path);
        donor.run("music.collect", publication(check(donor, "music.collect", handoff.path)));
        CHECK(contents(handoff.path) == files);
    }

    Studio k;
    k.file("project.open", bare.path / "song.json");
    auto absent = check(k, "music.bring", bare.path);
    CHECK(absent["ready"] == false);
    REQUIRE(absent["instruments"].size() == 1);
    const auto& row = absent["instruments"].at(0);
    CHECK(*row.find("plugin") == first["plugin"]);
    const auto* error = row.find("error");
    REQUIRE(error);
    for (const char* field : {"code", "message", "hint"}) {
        CAPTURE(field);
        REQUIRE(error->find(field));
        CHECK_FALSE(error->find(field)->asString().empty());
    }
    const auto* planned = absent.find("plan_hash");
    const auto hash =
        planned && planned->isString() ? planned->asString() : "sha256:" + std::string(64, '0');
    const auto unprepared = k.version();
    auto refused = requireError(
        k.call("music.bring", Value::object({{"dry_run", false}, {"expect_hash", hash}})));
    CHECK_FALSE(refused.hint.empty());
    CHECK(k.version() == unprepared);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));

    k.file("project.open", handoff.path / "song.json");
    const auto before = k.version();
    const auto effects = k.effects();
    auto brought = finish(k, "music.bring", publication(check(k, "music.bring", handoff.path)));
    CHECK(rows(brought).size() == 1);
    CHECK(k.installed() == definitions);
    CHECK(k.version() == before);
    CHECK(k.effects() == effects);
    CHECK(k.mix("arrived") == reference);
}

TEST_CASE("music transfer: a song without generated instruments has nothing to carry") {
    Studio k(false);
    auto track = k.run("track.add", Value::object({{"name", "Sine"}}));
    k.run("fx.add",
          Value::object({{"track", track["track"]}, {"plugin", "com.suppleaudio.test.sine"}}));
    for (const char* command : {"music.collect", "music.bring"}) {
        CAPTURE(command);
        CHECK_FALSE(requireError(k.call(command)).hint.empty());  // the song has no folder yet
    }
    Folder folder;
    k.file("project.save", folder.path / "song.json");
    const auto version = k.version();
    const auto files = contents(folder.path);
    for (const char* command : {"music.collect", "music.bring"}) {
        CAPTURE(command);
        auto plan = check(k, command, folder.path);
        CHECK(plan["instruments"].size() == 0);
        auto done = k.run(command, publication(plan));
        CHECK(done["instruments"].size() == 0);
        CHECK(k.version() == version);
        CHECK(contents(folder.path) == files);
        CHECK_FALSE(fs::exists(k.app->scriptDir()));
    }
}

Value pack(Studio& k, const fs::path& song) {
    k.file("project.save", song);
    auto args = publication(k.run("music.collect"));
    args["include_recordings"] = true;
    return k.run("music.collect", args);
}

TEST_CASE("music transfer: a running studio picks up all the missing players without reopening") {
    if (!fs::exists(kPlayer)) return;
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const bool tape : {false, true}) {
        CAPTURE(tape);
        Folder folder;
        const auto song = folder.path / "song.json";
        Sound reference;
        std::vector<std::string> effects;
        {
            Studio donor;
            auto sea = installSea(donor);
            effects.push_back(sea["fx"].asString());
            if (tape) {
                for (const auto& recording : {"emit(sine(330),0,2,.3)", "emit(sine(220),0,2,.2)"})
                    effects.push_back(
                        installTape(donor, recording, "note(.8,69,.7,90)")["fx"].asString());
            }
            pack(donor, song);
            reference = donor.mix("reference");
            REQUIRE(loudest(reference, 0, 12000) > .01);
            if (tape) REQUIRE(loudest(reference, 19200, 24000) > .01);
        }
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 54016}};
        Studio k;
        k.file("project.open", song);
        auto start = [&] {
            REQUIRE(k.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                       {.anticipative = false}));
        };
        start();
        for (const auto& id : effects) REQUIRE_FALSE(k.app->instanceOf(*model::Id::parse(id)));
        const auto version = k.version();
        auto imported = k.run("music.bring", publication(k.run("music.bring")));
        CHECK(k.version() == version + (tape ? 1 : 0));
        CHECK(imported["relink"] == (tape ? 2 : 0));
        for (const auto& id : effects) REQUIRE(k.app->instanceOf(*model::Id::parse(id)));
        k.run("transport.play");
        backend.run(420);
        const auto offset = k.app->engine()->outputLatency();
        k.app->stopEngine();
        const auto& heard = backend.capture().channels;
        REQUIRE(heard.size() == 2);
        for (std::size_t c = 0; c < 2; ++c) {
            REQUIRE(heard[c].size() >= kSecond + offset);
            CHECK(std::equal(reference[c].begin(), reference[c].begin() + kSecond,
                             heard[c].begin() + offset));
        }
        for (const auto& id : effects)
            k.run("fx.set", Value::object({{"fx", id}, {"isolation", "dedicated"}}));
        CHECK(k.mix("bridged") == reference);
        start();
        for (const auto& id : effects) {
            auto* instance = k.app->instanceOf(*model::Id::parse(id));
            REQUIRE(instance);
            CHECK(instance->isolated());
        }
        k.app->stopEngine();
    }
}

TEST_CASE("music transfer: all branch heads travel and a selection leaves the other files alone") {
    if (!fs::exists(kPlayer)) return;
    Folder folder;
    const auto song = folder.path / "song.json";
    Value tape, sea;
    {
        Studio k;
        sea = installSea(k);
        k.run("branch.create", Value::object({{"name", "tape"}}));
        tape = installTape(k, "emit(sine(220),0,2,.2)", "note(0,69,1)");
        k.run("branch.switch", Value::object({{"name", "main"}}));
        k.run("project.save", Value::object({{"path", song.string()}, {"history", true}}));
        const auto plan = check(k, "music.collect", folder.path);
        REQUIRE(rows(plan).size() == 2);
        CHECK(*plan.find("recordings") == 1);
        CHECK(*plan.find("recording_seconds") == 1.);
        Value synth, recording;
        for (const auto& row : plan.find("instruments")->asArray()) {
            if (row.find("material_hash"))
                recording = row;
            else
                synth = row;
        }
        REQUIRE(synth["uses"].size() == 2);
        REQUIRE(recording["uses"].size() == 1);
        CHECK(*recording["uses"].at(0).find("branch") == "tape");
        const auto selected = Value::object({{"only", json::Array{synth["key"]}}});
        auto first = publication(k.run("music.collect", selected));
        CHECK(requireError(k.call("music.collect", first)).code == "music.stale");
        first["only"] = *selected.find("only");
        CHECK(k.run("music.collect", first)["written"] == 1);
        CHECK(fs::is_regular_file(fs::path(synth["path"].asString())));
        CHECK_FALSE(fs::exists(fs::path(recording["path"].asString())));
        auto rest = Value::object({{"only", json::Array{recording["key"]}}});
        auto second = k.run("music.collect", rest);
        CHECK(second["other_files"] == 1);
        auto last = publication(second);
        last["only"] = rest["only"];
        last["include_recordings"] = true;
        CHECK(k.run("music.collect", last)["written"] == 1);
        CHECK(k.run("music.collect")["existing"] == 2);
        for (const auto& keys :
             {json::Array{synth["key"], synth["key"]}, json::Array{Value("missing")}})
            CHECK(requireError(k.call("music.collect", Value::object({{"only", keys}}))).path ==
                  "/args/only");
    }
    Studio k;
    k.file("project.open", song);
    auto main = check(k, "music.bring", folder.path);
    REQUIRE(rows(main).size() == 1);
    CHECK(*main["instruments"].at(0).find("plugin") == sea["plugin"]);
    k.run("music.bring", publication(main));
    const auto files = k.installed();
    k.run("branch.switch", Value::object({{"name", "tape"}}));
    const auto fork = check(k, "music.bring", folder.path);
    REQUIRE(rows(fork).size() == 2);
    CHECK(*fork.find("existing") == 1);
    CHECK(*fork.find("create") == 1);
    CHECK(*fork.find("relink") == 1);
    CHECK(k.installed() == files);
    k.run("music.bring", publication(fork));
    CHECK(k.installed() != files);
}

TEST_CASE("music transfer: a failed group check leaves no partial installation") {
    if (!fs::exists(kPlayer)) return;
    Folder folder;
    auto song = folder.path / "song.json";
    fs::path source, alternate;
    std::string name;
    {
        Studio k;
        auto sea = installSea(k);
        auto other =
            k.run("music.instrument",
                  Value::object(
                      {{"target", "track"}, {"source", kSea}, {"instrument", "Sea"}, {"seed", 8}}));
        REQUIRE(sea["plugin"] != other["plugin"]);
        for (const auto& [key, file] : rows(pack(k, song))) {
            if (key.first == sea["plugin"].asString()) {
                source = file;
                name = "music_" + file.stem().string();
            } else
                alternate = file;
        }
    }
    REQUIRE(fs::exists(source));
    REQUIRE(fs::exists(alternate));
    auto content = requireValue(readTextFile(source, 1u << 20));
    Studio k;
    k.file("project.open", song);
    const auto version = k.version();
    auto publish = publication(check(k, "music.bring", folder.path));
    auto blocked = [&] {
        auto result = check(k, "music.bring", folder.path);
        CHECK(result["ready"] == false);
        CHECK(std::count_if(result["instruments"].asArray().begin(),
                            result["instruments"].asArray().end(),
                            [](const auto& row) { return row.find("error") != nullptr; }) == 1);
        auto files = contents(k.app->scriptDir());
        CHECK(requireError(k.call("music.bring", publish)).code == "music.stale");
        CHECK(k.version() == version);
        CHECK(contents(k.app->scriptDir()) == files);
    };
    REQUIRE(writeFileAtomic(source, "{}"));
    blocked();
    // A valid file with another seed belongs to the other player.
    fs::copy_file(alternate, source, fs::copy_options::overwrite_existing);
    blocked();
    fs::remove(source);
    std::error_code ec;
    fs::create_symlink(alternate, source, ec);
    if (!ec) {
        blocked();
        fs::remove(source);
    }
    REQUIRE(writeFileAtomic(source, content));
    const auto script = k.app->scriptDir() / name / (name + ".cpp");
    fs::create_directories(script.parent_path());
    REQUIRE(writeFileAtomic(script, "// this studio's changes"));
    blocked();
    fs::remove(script);
    auto ready = k.run("music.bring", publish);
    CHECK(ready["written"] == 2);
    REQUIRE(writeFileAtomic(source, content + "\n"));
    CHECK(k.run("music.collect")["ready"] == false);
    CHECK(requireValue(readTextFile(source, 1u << 20)) == content + "\n");
}

TEST_CASE("music transfer: nothing is installed after cancellation or a late change") {
    if (!fs::exists(kPlayer)) return;
    Folder folder;
    const auto song = folder.path / "song.json";
    Value sea;
    {
        Studio donor;
        sea = installSea(donor);
        pack(donor, song);
    }
    for (const std::string change :
         {"cancel", "player", "branch", "document", "library", "fader"}) {
        CAPTURE(change);
        music_fixture::PendingJobs queue;
        Studio k(true, queue.options());
        music_fixture::PendingJobs::Hold hold{queue};
        k.file("project.open", song);
        auto plan = k.run("music.bring");
        auto args = publication(plan);
        const auto& row = plan["instruments"].at(0);
        const fs::path file = row.find("path")->asString();
        auto saved = requireValue(readTextFile(file, 1u << 20));
        args["job"] = true;
        auto job = k.run("music.bring", args)["job"].asString();
        hold.finish();
        if (change == "cancel") REQUIRE(k.bus->jobs().cancel(job));
        if (change == "player") k.run("fx.remove", Value::object({{"fx", sea["fx"]}}));
        if (change == "branch") k.run("branch.create", Value::object({{"name", "test"}}));
        if (change == "document") REQUIRE(writeFileAtomic(file, "{}"));
        if (change == "library") {
            auto dir = k.app->scriptDir() / ("music_" + row.find("key")->asString());
            fs::create_directories(dir);
            REQUIRE(writeFileAtomic(dir / "voice.lua", "-- changed here"));
        }
        if (change == "fader")
            k.run("track.set", Value::object({{"track", sea["track"]}, {"volume_db", -3}}));
        k.bus->flushJobEvents();
        auto state = requireValue(k.bus->jobs().status(job));
        INFO(json::writeCompact(state));
        if (change == "fader") {
            CHECK(state["status"] == "done");
            CHECK(k.installed().size() == 2);
        } else {
            CHECK(state["status"] == (change == "cancel" ? "cancelled" : "failed"));
            if (change != "cancel") CHECK(state["error"]["code"] == "music.stale");
            CHECK(k.installed().size() == (change == "library" ? 1 : 0));
        }
        if (change == "document") REQUIRE(writeFileAtomic(file, saved));
    }
}

TEST_CASE(
    "music transfer: a recording is identified by its digest across systems and branch replay") {
    if (!fs::exists(kPlayer)) return;
    Folder folder;
    auto song = folder.path / "song.json";
    Value sampler;
    Sound reference;
    {
        Studio donor;
        sampler = installTape(donor, "emit(sine(440),0,2,.2)", "note(0,69,1)");
        pack(donor, song);
        reference = donor.mix("reference");
    }
    Studio k;
    k.file("project.open", song);
    const auto id = *model::Id::parse(sampler["fx"].asString());
    auto edit = requireValue(k.app->beginTransaction({cmd::Origin::Type::Test, "transfer", {}},
                                                     "moved from another studio"));
    k.app->txn().modify<model::FxInstance>(id, [](auto& target) {
        auto& material = (*target.patch)["properties"]["material"];
        auto name = fs::path(material.asString()).filename().string();
        material = "D:\\Music\\Old Studio\\" + name;
    });
    REQUIRE(k.app->commitTransaction(edit));
    auto before = k.effects();
    k.run("branch.create", Value::object({{"name", "here"}}));
    k.run("music.bring", publication(k.run("music.bring")));
    CHECK(k.mix("received") == reference);
    const auto current = k.effects();
    REQUIRE(current != before);
    k.run("branch.switch", Value::object({{"name", "main"}}));
    CHECK(k.effects() == before);
    k.run("track.set", Value::object({{"track", sampler["track"]}, {"name", "Reed"}}));
    auto path = k.app->mediaDir() / "instruments";
    fs::remove_all(path);
    auto local = k.run("music.bring");
    REQUIRE(local["ready"] == true);
    CHECK(*local["instruments"].at(0).find("local_only") == true);
    CHECK(local["relink"] == 1);
    fs::remove_all(k.app->scriptDir());
    // Merging the relink must work without access to the library or collected file.
    k.run("branch.merge", Value::object({{"from", "here"}}));
    CHECK(k.effects() == current);
    CHECK(k.installed().empty());
    CHECK_FALSE(fs::exists(path));
    k.run("history.undo");
    CHECK(k.effects() == before);
}

TEST_CASE("music transfer: the same id under a different library name blocks either direction") {
    if (!fs::exists(kPlayer)) return;
    Folder folder;
    Studio k;
    auto sound = installSea(k);
    auto packed = pack(k, folder.path / "song.json");
    const auto name = "music_" + packed["instruments"].at(0).find("key")->asString();
    const auto library = k.app->scriptDir(), other = library / "duplicate";
    fs::create_directories(other);
    fs::copy_file(library / name / (name + ".cpp"), other / "duplicate.cpp");
    for (const auto& command : {"music.collect", "music.bring"}) {
        auto plan = check(k, command, folder.path);
        CHECK(plan["ready"] == false);
        const auto& info = plan["instruments"].at(0);
        REQUIRE(info.find("error"));
        CHECK(*info.find("error")->find("code") == "dsp.id_taken");
        CHECK(*info.find("plugin") == sound["plugin"]);
    }
}

TEST_CASE("music transfer: grouped publication checks the instruments folder again") {
    if (!fs::exists(kPlayer)) return;
    Folder folder, external;
    music_fixture::PendingJobs queue;
    Studio k(true, queue.options());
    music_fixture::PendingJobs::Hold hold{queue};
    installSea(k);
    k.file("project.save", folder.path / "song.json");
    auto plan = k.run("music.collect");
    auto args = publication(plan);
    args["job"] = true;
    auto job = k.run("music.collect", args)["job"].asString();
    hold.finish();
    auto dir = fs::path(plan["folder"].asString());
    fs::create_directories(dir.parent_path());
    std::error_code ec;
    fs::create_directory_symlink(external.path, dir, ec);
    if (ec) REQUIRE(writeFileAtomic(dir, "do not replace this file"));
    k.bus->flushJobEvents();
    auto state = requireValue(k.bus->jobs().status(job));
    CHECK(state["status"] == "failed");
    CHECK(fs::is_empty(external.path));
    if (ec) CHECK(requireValue(readTextFile(dir, 100)) == "do not replace this file");
}

}  // namespace
