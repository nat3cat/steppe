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

#include "music/music_jobs.h"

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
    CHECK_FALSE(bool(k.app->plugins().find(sea["plugin"].asString())));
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

    CHECK(k.version() == version);
    const auto present = k.effects();
    CHECK(present == missing);
    for (const auto& [made, hash] : {std::pair{&low, &lowHash}, std::pair{&high, &highHash}}) {
        const auto id = (*made)["fx"].asString();
        CAPTURE(id);
        REQUIRE(present.contains(id));
        REQUIRE(present.at(id).patch);
        auto patch = *present.at(id).patch;
        CHECK(patch["properties"]["material"] == (*made)["sample_input"]);
        const auto& plugin = present.at(id).plugin.id;
        const auto file = k.app->scriptDir() / ("music_" + plugin.substr(plugin.size() - 32)) /
                          ("material-" + hash->substr(7) + ".wav");
        REQUIRE(fs::is_regular_file(file));
        CHECK(requireValue(sha256File(file)) == *hash);
    }
    CHECK(k.mix("arrived") == reference);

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

TEST_CASE(
    "music transfer: one instrument file takes its response to finger pressure to a fresh studio") {
    if (!fs::exists(kPlayer)) return;
    Folder shared;
    const auto a = shared.path / "Wind.instrument", b = shared.path / "Again.instrument";
    const auto play = [&](Studio& k, const Value& args, const fs::path& out) {
        auto made = k.run("music.instrument", args);
        REQUIRE(made["keyboard"]["pressure"] == true);
        k.run("music.write", Value::object({{"track", made["track"]}, {"length", 2}, {"source", R"(
note(0,64,1.9,100)
note(0,69,1.9,100)
midi_control({kind="poly",beat=.25,number=69,value=65})
midi_control({kind="poly",beat=.75,number=69,value=0})
midi_control({kind="poly",beat=1,number=64,value=127})
midi_control({kind="pressure",beat=1.25,value=0})
midi_control({kind="poly",beat=1.5,number=64,value=0})
)"}}));
        k.run("music.instrument",
              Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", out.string()}}));
        return k.mix("air");
    };
    Sound recorded;
    {
        Studio k;
        recorded = play(k, Value::object({{"target", "track"}, {"source", R"(
local x=pressure*sine(pitch)
instrument("Wind",stereo(x*by_key({E4=1},0),x*by_key({A4=1},0)),{gain=.25})
)"}}),
                        a);
        // E is only on the left. A is only on the right.
        auto at = [&](int side, double beat) {
            auto frame = static_cast<std::size_t>(beat * kSecond / 2);
            double peak = 0;
            for (std::size_t i = frame; i < frame + 1800; ++i)
                peak = std::max(peak, std::abs(double(recorded[side][i])));
            return peak;
        };
        REQUIRE(recorded.size() == 2);
        REQUIRE(recorded[0].size() == kSecond);
        REQUIRE(recorded[1].size() == kSecond);
        CHECK(loudest(recorded, 0, 5900) < 1e-6);
        CHECK(at(0, .4) < 1e-6);
        CHECK(at(1, .4) == doctest::Approx(.25 * 100. / 127. * 65. / 127.).epsilon(.001));
        CHECK(loudest(recorded, 18500, 23500) < 1e-6);
        CHECK(at(0, 1.3) == doctest::Approx(.25 * 100. / 127.).epsilon(.001));
        CHECK(at(1, 1.3) < 1e-6);
        CHECK(loudest(recorded, 36500, 45000) < 1e-6);
    }
    Studio fresh;
    CHECK(play(fresh, Value::object({{"target", "track"}, {"voice_file", a.string()}}), b) ==
          recorded);
    CHECK(requireValue(sha256File(a)) == requireValue(sha256File(b)));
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
        CHECK(k.version() == version);
        CHECK(imported["recordings"] == (tape ? 2 : 0));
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
        auto packed = k.run("music.collect");
        CHECK(packed["existing"] == 2);
        CHECK(packed["recordings"] == 1);
        CHECK(packed["recording_seconds"] == 1.);
        CHECK(packed["new_recordings"] == 0);
        CHECK(packed["new_recording_seconds"] == 0.);
        CHECK(k.run("music.collect", publication(packed))["written"] == 0);
        for (const auto& keys :
             {json::Array{synth["key"], synth["key"]}, json::Array{Value("missing")}})
            CHECK(requireError(k.call("music.collect", Value::object({{"only", keys}}))).path ==
                  "/args/only");
    }
    Studio k;
    k.file("project.open", song);
    auto main = check(k, "music.bring", folder.path);
    REQUIRE(rows(main).size() == 2);
    CHECK(*main.find("scope") == "branch_heads");
    CHECK(*main.find("create") == 2);
    k.run("music.bring", publication(main));
    const auto files = k.installed();
    k.run("branch.switch", Value::object({{"name", "tape"}}));
    const auto fork = check(k, "music.bring", folder.path);
    REQUIRE(rows(fork).size() == 2);
    CHECK(*fork.find("existing") == 2);
    CHECK(*fork.find("create") == 0);
    CHECK(k.installed() == files);
    k.run("music.bring", publication(fork));
    CHECK(k.installed() == files);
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
        const auto ref = material.asString();
        material = "D:\\Music\\Old Studio\\music_" + ref.substr(7, 32) + "\\material-" +
                   ref.substr(40) + ".wav";
    });
    REQUIRE(k.app->commitTransaction(edit));
    auto before = k.effects();
    k.run("branch.create", Value::object({{"name", "here"}}));
    k.run("music.bring", publication(k.run("music.bring")));
    CHECK(k.mix("received") == reference);
    REQUIRE(k.effects() == before);
    auto first = k.run("music.check", Value::object({{"fx", sampler["fx"]}}));
    turnKnob(k, sampler["fx"], "shape", .21);
    auto current = k.effects();
    REQUIRE(current != before);
    auto moved = *current.at(id.str()).patch;
    auto original = *before.at(id.str()).patch;
    CHECK(moved["properties"] == original["properties"]);
    k.run("branch.switch", Value::object({{"name", "main"}}));
    CHECK(k.effects() == before);
    CHECK(k.run("music.check", Value::object({{"fx", sampler["fx"]}}))["fx_hash"] ==
          first["fx_hash"]);
    k.run("track.set", Value::object({{"track", sampler["track"]}, {"name", "Reed"}}));
    CHECK(k.run("music.collect")["existing"] == 1);
    auto path = k.app->mediaDir() / "instruments";
    fs::remove_all(path);
    auto local = k.run("music.bring");
    REQUIRE(local["ready"] == true);
    CHECK(*local["instruments"].at(0).find("local_only") == true);
    CHECK(k.run("music.bring", publication(local))["written"] == 0);
    CHECK(k.effects() == before);
    // An edit to one knob can merge across studios. No relink competes for
    // the patch field, and the stored Windows spelling still hasn't changed.
    k.run("branch.merge", Value::object({{"from", "here"}}));
    CHECK(k.effects() == current);
    CHECK_FALSE(fs::exists(path));
    k.run("history.undo");
    CHECK(k.effects() == before);
    CHECK(k.mix("restored") == reference);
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

TEST_CASE("music transfer: collected files wait out of sight until the edit names them") {
    if (!fs::exists(kPlayer)) return;
    for (const bool cancel : {false, true}) {
        CAPTURE(cancel);
        Folder folder;
        music_fixture::PendingJobs queue;
        Studio k(true, queue.options());
        music_fixture::PendingJobs::Hold hold{queue};
        installSea(k);
        k.file("project.save", folder.path / "song.json");
        auto args = publication(k.run("music.collect"));
        args["job"] = true;
        const auto job = k.run("music.collect", args)["job"].asString();
        hold.finish();
        const auto media = k.app->mediaDir(), pending = media / ".pending";
        CHECK_FALSE(fs::exists(media / "instruments"));
        CHECK(contents(pending).size() == 1);
        if (cancel) REQUIRE(k.bus->jobs().cancel(job));
        k.bus->flushJobEvents();
        CHECK(contents(media / "instruments").size() == (cancel ? 0 : 1));
        CHECK_FALSE(fs::exists(pending));
        // The files of a job are not among the media that a check counts.
        fs::create_directories(pending / "7-1");
        REQUIRE(writeFileAtomic(pending / "7-1" / "1", "unfinished"));
        CHECK(k.run("music.collect")["media_files"] == 0);
    }
}

TEST_CASE("music transfer: a frozen sampler arrives before it is unfrozen") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "frozen.json";
    Sound reference;
    Value player;
    {
        Studio donor;
        player = installTape(donor, "emit(sine(330),0,2,.3)", "note(0,69,1)");
        turnKnob(donor, player["fx"], "shape", .23);
        reference = donor.mix("live");
        REQUIRE(loudest(reference, 0, 8192) > .001);
        donor.run("track.freeze", Value::object({{"track", player["track"]}}));
        pack(donor, song);
        CHECK(donor.mix("frozen") == reference);
    }

    Studio k;
    k.file("project.open", song);
    auto before = k.effects();
    const auto version = k.version();
    CHECK(k.mix("without-player") == reference);
    auto plan = k.run("music.bring");
    REQUIRE(plan["ready"] == true);
    CHECK(plan["create"] == 1);
    CHECK(k.run("music.bring", publication(plan))["written"] == 1);
    CHECK(k.effects() == before);
    CHECK(k.version() == version);
    k.run("track.unfreeze", Value::object({{"track", player["track"]}}));
    CHECK(k.mix("thawed") == reference);
    auto patch = k.run("fx.patch.get", Value::object({{"fx", player["fx"]}}))["patch"];
    CHECK(patch["properties"]["material"] == player["sample_input"]);
}

TEST_CASE("music transfer: a revised sampler on another branch needs no studio edits to merge") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "branches.json";
    Sound reference, changed;
    Value player, revised;
    {
        Studio donor;
        player = installTape(donor, "emit(sine(220),0,2,.2)", "note(0,69,1)");
        reference = donor.mix("old");
        donor.run("branch.create", Value::object({{"name", "slower"}}));
        auto checked = donor.run("music.check", Value::object({{"fx", player["fx"]}}));
        revised = donor.run(
            "music.instrument",
            Value::object(
                {{"target", "fx"},
                 {"fx", player["fx"]},
                 {"fx_hash", checked["fx_hash"]},
                 {"patch", json::Array{Value::object({{"old", "/ 440"}, {"new", "/ 880"}})}}}));
        REQUIRE(revised["plugin"] != player["plugin"]);
        changed = donor.mix("slow");
        REQUIRE(changed != reference);
        donor.run("branch.switch", Value::object({{"name", "main"}}));
        donor.run("project.save", Value::object({{"path", song.string()}, {"history", true}}));
        auto args = publication(donor.run("music.collect"));
        args["include_recordings"] = true;
        CHECK(donor.run("music.collect", args)["written"] == 2);
    }
    Studio k;
    k.file("project.open", song);
    auto heads = k.app->versions().heads();
    CHECK(k.run("music.bring", publication(k.run("music.bring")))["written"] == 2);
    CHECK(k.app->versions().heads() == heads);
    CHECK(k.mix("received") == reference);
    CHECK(k.run("music.collect")["existing"] == 2);
    k.run("branch.switch", Value::object({{"name", "slower"}}));
    CHECK(k.mix("other") == changed);
    CHECK(k.run("music.bring", publication(k.run("music.bring")))["written"] == 0);
    k.run("branch.switch", Value::object({{"name", "main"}}));
    k.run("track.set", Value::object({{"track", player["track"]}, {"name", "Slow tape"}}));
    k.run("branch.merge", Value::object({{"from", "slower"}}));
    CHECK(k.mix("merged") == changed);
    auto patch = k.run("fx.patch.get", Value::object({{"fx", player["fx"]}}))["patch"];
    CHECK(patch["properties"]["material"] == revised["sample_input"]);
    k.run("history.undo");
    CHECK(k.mix("original") == reference);
}

TEST_CASE("music transfer: a collected recording is still shared on the next handoff") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    auto song = k.root.path / "project" / "song.json";
    k.file("project.save", song);
    auto tape = installTape(k, "emit(sine(220),0,2,.2)", "note(0,69,1)");
    auto draft = k.run("music.collect");
    CHECK(draft["unsaved"] == true);
    CHECK(draft["new_recordings"] == 1);
    CHECK(draft["recordings"] == 1);
    REQUIRE(draft["media_files"].asDouble() >= 1);
    auto result = pack(k, song);
    CHECK(result["unsaved"] == false);
    auto checkAgain = k.run("music.collect");
    CHECK(checkAgain["new_recordings"] == 0);
    CHECK(checkAgain["recordings"] == 1);
    CHECK(checkAgain["recording_seconds"] == 1.);
    CHECK(checkAgain["new_recording_seconds"] == 0.);
    CHECK(k.run("music.collect", publication(checkAgain))["written"] == 0);
    turnKnob(k, tape["fx"], "shape", .4);
    CHECK(k.run("music.collect")["unsaved"] == true);
    k.run("history.undo");
    CHECK(k.run("music.collect")["unsaved"] == false);
}

TEST_CASE("music transfer: a ready plan identifies other plug-ins and missing dependencies") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "other.json";
    {
        Studio donor(false);
        auto track = donor.run("track.add")["track"];
        donor.run("fx.add", Value::object({{"track", track}, {"plugin", "Test Gain"}}));
        auto report = pack(donor, song);
        REQUIRE(report["other_plugins"].size() == 1);
        REQUIRE(report["other_plugins"].at(0).find("listed"));
        CHECK(*report["other_plugins"].at(0).find("listed") == true);
        CHECK(report["missing_plugins"].size() == 0);
    }
    Studio k;
    k.file("project.open", song);
    // Script Player without installed scripts lists nothing. The absence
    // of a catalogue must not be interpreted as a clean bill of health.
    REQUIRE(k.app->plugins().catalogue(host::Rescan::Changed));
    auto unknown = k.run("music.bring");
    CHECK(unknown["catalogue_empty"] == true);
    REQUIRE(unknown["other_plugins"].size() == 1);
    CHECK_FALSE(unknown["other_plugins"].at(0).find("listed"));
    installSea(k);
    auto report = k.run("music.bring");
    CHECK(report["ready"] == true);
    REQUIRE(report["other_plugins"].size() == 1);
    REQUIRE(report["other_plugins"].at(0).find("listed"));
    CHECK(*report["other_plugins"].at(0).find("listed") == false);
    REQUIRE(report["missing_plugins"].size() == 1);
    CHECK(report["missing_plugins"].at(0) == *report["other_plugins"].at(0).find("plugin"));
}

TEST_CASE("music transfer: a missing WAV can be brought to a player already in the running plan") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "silence.json";
    Sound reference;
    Value player;
    {
        Studio donor;
        player = installTape(donor, "emit(sine(330),0,2,.3)", "note(0,69,1)");
        pack(donor, song);
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 8192) > .005);
    }
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 54016}};
    Studio k;
    auto existing = installTape(k, "emit(sine(880),0,2,.3)", "note(0,69,1)");
    REQUIRE(existing["plugin"] == player["plugin"]);
    REQUIRE(existing["sample_input"] != player["sample_input"]);
    k.file("project.open", song);
    REQUIRE(k.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto version = k.version();
    auto fx = Value::object({{"fx", player["fx"]}});
    CHECK(requireError(k.call("fx.patch.get", fx)).code == "music.material");
    CHECK(k.run("music.bring", publication(k.run("music.bring")))["written"] == 1);
    CHECK(k.version() == version);
    CHECK(k.run("fx.patch.get", fx)["patch"]["properties"]["material"] == player["sample_input"]);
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
}

TEST_CASE("music transfer: a recording reference survives live capture, presets and both bridges") {
    if (!fs::exists(kPlayer)) return;
    host::setBridgeExecutable(BRIDGE_PATH);
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    Studio k;
    auto tape = installTape(k, "emit(sine(440),0,2,.2)", "note(0,69,1)");
    auto where = Value::object({{"fx", tape["fx"]}});
    auto full = k.run("fx.patch.get", where)["patch"];
    REQUIRE(full["properties"]["material"] == tape["sample_input"]);
    const auto reference = k.mix("reference");
    for (const char* isolation : {"in_process", "shared_bridge", "dedicated"}) {
        CAPTURE(isolation);
        k.run("fx.set", Value::object({{"fx", tape["fx"]}, {"isolation", isolation}}));
        REQUIRE(k.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false}));
        REQUIRE(k.app->instanceOf(*model::Id::parse(tape["fx"].asString())));
        auto check = k.run("music.check", where);
        CHECK(check["input"]["selector"] == tape["sample_input"]);
        k.run("fx.patch.merge",
              Value::object(
                  {{"fx", tape["fx"]},
                   {"patch", Value::object({{"params", Value::object({{"shape", .32}})}})}}));
        auto changed = k.run("fx.patch.get",
                             Value::object({{"fx", tape["fx"]}, {"changed_only", true}}))["patch"];
        CHECK(changed["properties"]["material"] == tape["sample_input"]);
        CHECK(changed["params"]["shape"].asDouble() == doctest::Approx(.32));
        k.run("fx.patch.set", Value::object({{"fx", tape["fx"]}, {"patch", full}}));
        CHECK(k.run("fx.patch.get", where)["patch"] == full);
        for (const std::string command :
             {"fx.preset.save", "fx.chain.save", "track.template.save"}) {
            CAPTURE(command);
            auto args = Value::object();
            if (command == "fx.preset.save")
                args = where;
            else
                args["track"] = tape["track"];
            args["name"] = std::string("Player-") + isolation;
            auto saved = k.run(command, args);
            auto text = requireValue(readTextFile(fs::path(saved["path"].asString())));
            CHECK(text.find(tape["sample_input"].asString()) != std::string::npos);
            CHECK(text.find("material-") == std::string::npos);
        }
        k.app->stopEngine();
        CHECK(k.mix(std::string("studio-") + isolation) == reference);
    }
}

TEST_CASE(
    "music transfer: a wrong library file or another player's reference is never substituted") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    auto tape = installTape(k, "emit(sine(440),0,2,.2)", "note(0,69,1)");
    auto where = Value::object({{"fx", tape["fx"]}});
    auto version = k.version();
    const auto file = fs::path(tape["properties"]["material"].asString());
    auto full = k.run("fx.patch.get", where)["patch"];
    REQUIRE(full["properties"]["material"] == tape["sample_input"]);
    SUBCASE("same name, size and modification time, changed audio bytes") {
        auto bytes = requireValue(readFile(file));
        auto when = fs::last_write_time(file);
        REQUIRE(bytes.size() > 1024);
        bytes[1024] ^= 1;
        REQUIRE(writeFileAtomic(file, bytes));
        fs::last_write_time(file, when);
        CHECK(requireError(k.call("fx.patch.get", where)).code == "music.material");
    }
    SUBCASE("a missing file leaves no ordinary recording to use") {
        REQUIRE(fs::remove(file));
        CHECK(requireError(k.call("fx.patch.get", where)).code == "music.material");
    }
    SUBCASE("a selector for a different generated script cannot be assigned") {
        auto ref = tape["sample_input"].asString();
        ref[7] = ref[7] == '0' ? '1' : '0';
        full["properties"]["material"] = ref;
        CHECK(requireError(
                  k.call("fx.patch.set", Value::object({{"fx", tape["fx"]}, {"patch", full}})))
                  .code == "music.material");
    }
#if !defined(_WIN32)
    SUBCASE("a link to the original bytes is still a link") {
        auto moved = k.root.path / "other.wav";
        fs::rename(file, moved);
        fs::create_symlink(moved, file);
        CHECK(requireError(k.call("fx.patch.get", where)).code == "music.material");
    }
#endif
    CHECK(k.version() == version);
}

// One pass of a test song: settling cycles after an edit, then playback. A capture
// has room for three passes, since it only starts again with the engine.
constexpr std::int64_t kSettle = 100, kPlay = 420, kBlock = 128;
constexpr std::int64_t kPasses = 3 * (kSettle + kPlay) * kBlock;

Status start(Studio& k, DummyBackend& backend, double rate = 48000) {
    // Compare repeated starts to the same offline render, without the device's
    // fade-in after a transport stop.
    return k.app->startEngine(backend, {.sampleRate = rate, .blockSize = kBlock},
                              {.anticipative = false, .smoothTransport = false});
}

// The song from its beginning, as the running engine plays it now.
Sound hear(Studio& k, DummyBackend& backend) {
    backend.run(kSettle);
    auto from = static_cast<std::size_t>(backend.cycles() * kBlock);
    k.run("transport.play");
    backend.run(kPlay);
    from += k.app->engine()->outputLatency();
    const auto& heard = backend.capture().channels;
    REQUIRE(heard.size() == 2);
    Sound out;
    for (const auto& channel : heard) {
        REQUIRE(channel.size() >= from + kSecond);
        const auto first = channel.begin() + static_cast<std::ptrdiff_t>(from);
        out.emplace_back(first, first + static_cast<std::ptrdiff_t>(kSecond));
    }
    k.run("transport.stop");
    return out;
}

// The largest difference. A patch set on a running player may glide to its
// value, so live sound is compared within a tolerance.
double apart(const Sound& a, const Sound& b) {
    REQUIRE(a.size() == b.size());
    double most = 0;
    for (std::size_t c = 0; c < a.size(); ++c) {
        REQUIRE(a[c].size() == b[c].size());
        for (std::size_t i = 0; i < a[c].size(); ++i)
            most = std::max(most,
                            std::abs(static_cast<double>(a[c][i]) - static_cast<double>(b[c][i])));
    }
    return most;
}

Value withRecording(const Value& selector) {
    return Value::object({{"properties", Value::object({{"material", selector}})}});
}

// Where a Tape's library keeps the recording that `selector` names.
fs::path recordingFile(Value tape, const Value& selector) {
    return fs::path(tape["properties"]["material"].asString()).parent_path() /
           ("material-" + selector.asString().substr(40) + ".wav");
}

// A player whose recording is missing holds some other sound, or none. A command that
// reads its settings must refuse, or write the song's own reference and knobs.
void captureMissing(Studio& k, Value player, const std::string& command) {
    CAPTURE(command);
    const auto before = k.effects();
    const auto version = k.version();
    const auto media = contents(k.app->mediaDir());
    const auto presets = contents(k.root.path / "presets");
    const auto id = player["fx"].asString();
    REQUIRE(before.contains(id));
    REQUIRE(before.at(id).patch);
    auto stored = *before.at(id).patch;
    REQUIRE(stored["properties"]["material"].isString());
    REQUIRE(stored["params"]["shape"].asDouble() == doctest::Approx(.23));
    const auto kept = [&](Value patch) {
        INFO(json::writeCompact(patch));
        CHECK(patch["properties"]["material"] == stored["properties"]["material"]);
        CHECK(patch["params"]["shape"] == stored["params"]["shape"]);
    };

    auto args = Value::object();
    if (command == "track.duplicate")
        args["tracks"] = json::Array{player["track"]};
    else if (command == "track.freeze")
        args["track"] = player["track"];
    else
        args["fx"] = player["fx"];
    if (command == "fx.copy") args["track"] = player["track"];
    if (command == "fx.preset.save") args["name"] = "Kept";
    auto done = k.call(command, args);

    if (command == "track.freeze") CHECK_FALSE(done);
    if (!done) {
        CHECK_FALSE(done.error().hint.empty());
        CHECK(k.version() == version);
        CHECK(k.effects() == before);
        CHECK(contents(k.app->mediaDir()) == media);
        CHECK(contents(k.root.path / "presets") == presets);
        return;
    }
    if (command == "fx.preset.save") {
        CHECK(k.version() == version);
        auto saved =
            requireValue(json::parse(requireValue(readTextFile((*done)["path"].asString()))));
        kept(saved["patch"]);
        return;
    }
    const auto after = k.effects();
    if (command != "track.freeze") CHECK(after.size() == before.size() + 1);
    for (const auto& [key, fx] : after) {
        if (before.contains(key)) {
            CHECK(fx == before.at(key));
            continue;
        }
        CHECK(fx.plugin == before.at(id).plugin);
        REQUIRE(fx.patch);
        kept(*fx.patch);
    }
    k.run("history.undo");
    CHECK(k.effects() == before);
}

const std::vector<std::string> kCaptures{"track.freeze", "fx.copy", "track.duplicate",
                                         "fx.preset.save"};

// The sending side of the tests below: a 330 Hz Tape with its knob turned.
Value packTurnedTape(const fs::path& song, Sound* reference = nullptr,
                     std::vector<std::uint8_t>* recording = nullptr) {
    Studio donor;
    auto player = installTape(donor, "emit(sine(330),0,2,.3)", "note(0,69,1)");
    turnKnob(donor, player["fx"], "shape", .23);
    pack(donor, song);
    if (reference) *reference = donor.mix("reference");
    if (recording)
        *recording = requireValue(readFile(recordingFile(player, player["sample_input"])));
    return player;
}

TEST_CASE("music transfer: a live player without its recording never replaces the song's sound") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "missing.json";
    const auto player = packTurnedTape(song);
    // Each command meets the player just as the engine started it.
    for (const auto& command : kCaptures) {
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
        Studio k;
        auto existing = installTape(k, "emit(sine(880),0,2,.3)", "note(0,69,1)");
        REQUIRE(existing["plugin"] == *player.find("plugin"));
        REQUIRE(existing["sample_input"] != *player.find("sample_input"));
        k.file("project.open", song);
        REQUIRE(start(k, backend));
        captureMissing(k, player, command);
        k.app->stopEngine();
    }
}

TEST_CASE("music transfer: a branch without its recording never borrows the last branch's") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "branches.json";
    Sound low, high;
    Value player, other;
    {
        Studio donor;
        player = installTape(donor, "emit(sine(330),0,2,.3)", "note(0,69,1)");
        turnKnob(donor, player["fx"], "shape", .23);
        other = installTape(donor, "emit(sine(880),0,2,.3)", "note(0,69,1)");
        REQUIRE(other["plugin"] == player["plugin"]);
        REQUIRE(other["sample_input"] != player["sample_input"]);
        donor.run("track.remove", Value::object({{"track", other["track"]}}));
        low = donor.mix("low");
        donor.run("branch.create", Value::object({{"name", "alt"}}));
        donor.run(
            "fx.patch.merge",
            Value::object({{"fx", player["fx"]}, {"patch", withRecording(other["sample_input"])}}));
        high = donor.mix("high");
        REQUIRE(loudest(low, 0, 8192) > .005);
        REQUIRE(loudest(high, 0, 8192) > .005);
        REQUIRE(apart(low, high) > .005);
        donor.run("branch.switch", Value::object({{"name", "main"}}));
        donor.run("project.save", Value::object({{"path", song.string()}, {"history", true}}));
        auto args = publication(donor.run("music.collect"));
        args["include_recordings"] = true;
        CHECK(donor.run("music.collect", args)["written"] == 2);
    }

    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kPasses}};
    Studio k;
    k.file("project.open", song);
    Value only;
    const auto wanted = "sha256:" + player["sample_input"].asString().substr(40);
    const auto plan = k.run("music.bring");
    for (const auto& row : plan.find("instruments")->asArray())
        if (*row.find("material_hash") == wanted) only = json::Array{*row.find("key")};
    REQUIRE(only.isArray());
    auto args = publication(k.run("music.bring", Value::object({{"only", only}})));
    args["only"] = only;
    REQUIRE(k.run("music.bring", args)["written"] == 1);
    REQUIRE(fs::exists(k.app->scriptDir()));

    // The player has the 330 Hz recording loaded when its patch asks for the other.
    REQUIRE(start(k, backend));
    k.run("branch.switch", Value::object({{"name", "alt"}}));
    CHECK(loudest(hear(k, backend), 0, kSecond) == 0);
    for (const auto& command : kCaptures) captureMissing(k, player, command);
    auto stored = *k.effects().at(player["fx"].asString()).patch;
    CHECK(stored["properties"]["material"] == other["sample_input"]);

    // The first branch still has its own sound, and the other one gets its
    // recording without stopping the engine.
    k.run("branch.switch", Value::object({{"name", "main"}}));
    CHECK(apart(hear(k, backend), low) < 1e-4);
    k.run("branch.switch", Value::object({{"name", "alt"}}));
    CHECK(k.run("music.bring", publication(k.run("music.bring")))["written"] == 1);
    CHECK(apart(hear(k, backend), high) < 1e-4);
    k.app->stopEngine();
}

TEST_CASE("music transfer: bringing nothing new still revives a player whose WAV was restored") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "restored.json";
    Sound reference;
    std::vector<std::uint8_t> recording;
    auto player = packTurnedTape(song, &reference, &recording);
    REQUIRE(loudest(reference, 0, 8192) > .005);

    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kPasses}};
    Studio k;
    auto existing = installTape(k, "emit(sine(880),0,2,.3)", "note(0,69,1)");
    REQUIRE(existing["plugin"] == player["plugin"]);
    k.file("project.open", song);
    REQUIRE(start(k, backend));
    CHECK(loudest(hear(k, backend), 0, kSecond) == 0);

    const auto file = recordingFile(existing, player["sample_input"]);
    REQUIRE_FALSE(fs::exists(file));
    REQUIRE(writeFileAtomic(file, recording));
    const auto version = k.version();
    const auto effects = k.effects();
    auto plan = k.run("music.bring");
    CHECK(plan["create"] == 0);
    CHECK(k.run("music.bring", publication(plan))["written"] == 0);
    CHECK(k.version() == version);
    CHECK(k.effects() == effects);
    CHECK(apart(hear(k, backend), reference) < 1e-4);
    k.app->stopEngine();
}

TEST_CASE("music transfer: a recording replaced while stopped is not played at another rate") {
    if (!fs::exists(kPlayer)) return;
    // The untouched file shows that the second rate plays at all.
    for (const bool replaced : {false, true}) {
        CAPTURE(replaced);
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kPasses}};
        Studio k;
        auto player = installTape(k, "emit(sine(330),0,2,.3)", "note(0,69,1)");
        auto other = installTape(k, "emit(sine(880),0,2,.3)", "note(0,69,1)");
        REQUIRE(other["plugin"] == player["plugin"]);
        k.run("track.remove", Value::object({{"track", other["track"]}}));
        const auto file = recordingFile(player, player["sample_input"]);
        const auto foreign = recordingFile(other, other["sample_input"]);
        REQUIRE(file != foreign);
        REQUIRE(fs::exists(file));

        REQUIRE(start(k, backend, 48000));
        CHECK(loudest(hear(k, backend), 0, 8192) > .005);
        k.app->stopEngine();
        if (replaced) REQUIRE(writeFileAtomic(file, requireValue(readFile(foreign))));

        const auto effects = k.effects();
        if (auto started = start(k, backend, 44100); !started) {
            CHECK(replaced);
            CHECK_FALSE(started.error().hint.empty());
        } else {
            const auto heard = hear(k, backend);
            k.app->stopEngine();
            if (replaced)
                CHECK(loudest(heard, 0, kSecond) == 0);
            else
                CHECK(loudest(heard, 0, 8192) > .005);
        }
        CHECK(k.effects() == effects);
    }
}

TEST_CASE("music transfer: another recording can be chosen for a player that lost its own") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "choose.json";
    auto player = packTurnedTape(song);
    const auto id = player["fx"].asString();
    for (const std::string command : {"fx.patch.set", "fx.patch.merge"}) {
        CAPTURE(command);
        const bool merge = command == "fx.patch.merge";
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kPasses}};
        Studio k;
        auto existing = installTape(k, "emit(sine(880),0,2,.3)", "note(0,69,1)");
        REQUIRE(existing["plugin"] == player["plugin"]);
        // A merge keeps the song's knob. A whole patch brings its own.
        turnKnob(k, existing["fx"], "shape", merge ? .23 : .31);
        const auto whole = k.run("fx.patch.get", Value::object({{"fx", existing["fx"]}}))["patch"];
        const auto reference = k.mix("reference");
        REQUIRE(loudest(reference, 0, 8192) > .005);

        k.file("project.open", song);
        REQUIRE(start(k, backend));
        CHECK(loudest(hear(k, backend), 0, kSecond) == 0);
        const auto before = k.effects();
        REQUIRE(before.at(id).patch);
        auto stored = *before.at(id).patch;
        REQUIRE(stored["properties"]["material"] == player["sample_input"]);
        k.run(command, Value::object({{"fx", player["fx"]},
                                      {"patch", merge ? withRecording(existing["sample_input"])
                                                      : Value(whole)}}));
        auto chosen = *k.effects().at(id).patch;
        CHECK(chosen["properties"]["material"] == existing["sample_input"]);
        CHECK(chosen["params"]["shape"].asDouble() == doctest::Approx(merge ? .23 : .31));
        CHECK(apart(hear(k, backend), reference) < 1e-4);
        CHECK(k.mix("chosen") == reference);
        // One undo step returns the song's own reference, still missing here.
        k.run("history.undo");
        CHECK(k.effects() == before);
        CHECK(loudest(hear(k, backend), 0, kSecond) == 0);
        k.app->stopEngine();
    }
}

TEST_CASE("music transfer: a folder of unused recordings is counted file by file") {
    Studio k(false);
    Folder folder;
    k.file("project.save", folder.path / "song.json");
    const auto media = k.app->mediaDir();
    const auto old = media / "instruments" / "old takes";
    fs::create_directories(old);
    for (int i = 0; i < 5; ++i)
        REQUIRE(writeFileAtomic(old / (std::to_string(i) + ".wav"), "unused take"));
    REQUIRE(writeFileAtomic(media / "another.wav", "unrelated"));
    auto report = k.run("music.collect");
    CHECK(report["other_files"] == 5);
    CHECK(report["media_files"] == 1);
    std::error_code ec;
    fs::create_symlink(media / "another.wav", old / "link.wav", ec);
    if (!ec) {
        report = k.run("music.collect");
        CHECK(report["other_files"].isNull());
        CHECK(report["media_files"] == 1);
    }
}
TEST_CASE("music transfer: a disabled instrument is blocked before its neighbours are installed") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    Studio k;
    auto sea = installSea(k);
    auto tape = installTape(k, "emit(sine(330),0,2,.3)", "note(0,69,1)");
    pack(k, handoff.path / "band.json");
    const auto file = recordingFile(tape, tape["sample_input"]);
    REQUIRE(fs::remove(file));
    REQUIRE(start(k, backend));
    const auto id = *model::Id::parse(tape["fx"].asString());
    REQUIRE_FALSE(k.app->instanceOf(id));
    const auto version = k.version();
    auto approval = publication(k.run("music.bring"));
    k.run("plugin.override", Value::object({{"plugin", sea["plugin"]}, {"mode", "disable"}}));
    CHECK(requireError(k.call("music.bring", approval)).code == "music.stale");
    REQUIRE_FALSE(fs::exists(file));
    auto check = k.run("music.bring");
    CHECK(check["ready"] == false);
    Value only = Value::array();
    REQUIRE(check["instruments"].size() == 2);
    for (const auto& row : check["instruments"].asArray()) {
        if (*row.find("plugin") == sea["plugin"]) {
            REQUIRE(row.find("error"));
            CHECK(*row.find("error")->find("code") == "plugin.disabled");
        } else {
            CHECK(*row.find("status") == "install");
            only.push_back(*row.find("key"));
        }
    }
    REQUIRE(only.size() == 1);
    auto fresh = publication(k.run("music.bring", Value::object({{"only", only}})));
    fresh["only"] = only;
    CHECK(k.run("music.bring", fresh)["written"] == 1);
    CHECK(fs::is_regular_file(file));
    CHECK(k.app->instanceOf(id));
    CHECK_FALSE(k.app->instanceOf(*model::Id::parse(sea["fx"].asString())));
    CHECK(k.version() == version);
    k.app->stopEngine();
}
TEST_CASE("music transfer: both bridges recover the same sampler performance as a local mix") {
    if (!fs::exists(kPlayer)) return;
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const char* isolation : {"in_process", "shared_bridge", "dedicated"}) {
        CAPTURE(isolation);
        Folder song;
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kPasses}};
        Studio k;
        auto tape = installTape(k, "emit(sine(330),0,2,.3)", "note(0,69,1)");
        turnKnob(k, tape["fx"], "shape", .23);
        const auto expected = k.mix("reference");
        REQUIRE(loudest(expected, 0, 8192) > .01);
        k.run("fx.set", Value::object({{"fx", tape["fx"]}, {"isolation", isolation}}));
        pack(k, song.path / "song.json");
        const auto id = *model::Id::parse(tape["fx"].asString());
        REQUIRE(k.app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock},
            {.anticipative = false, .liveBridgeDeadlineMs = 1000, .smoothTransport = false}));
        REQUIRE(k.app->instanceOf(id));
        CHECK(k.app->instanceOf(id)->isolated() == (std::string_view(isolation) != "in_process"));
        const auto before = hear(k, backend);
        CHECK(k.app->engine()->bridgeLateCycles() == 0);
        CHECK(apart(before, expected) < 1e-6);
        REQUIRE(fs::remove(recordingFile(tape, tape["sample_input"])));
        k.run("fx.restart", Value::object({{"fx", tape["fx"]}}));
        CHECK(loudest(hear(k, backend), 0, kSecond) == 0);
        k.run("music.bring", publication(k.run("music.bring")));
        REQUIRE(k.app->instanceOf(id));
        CHECK(apart(hear(k, backend), before) == 0);
        CHECK(k.app->engine()->bridgeLateCycles() == 0);
        k.app->stopEngine();
    }
}
TEST_CASE(
    "music transfer: inspecting a generated sampler explains when it still needs a recording") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    auto tape = installTape(k, "emit(sine(330),0,2,.3)", "note(0,69,1)");
    auto args = Value::object({{"plugin", tape["plugin"]}});
    auto blank = k.run("plugin.describe", args);
    REQUIRE(blank["requires_material"] == true);
    CHECK(blank["patch"]["properties"]["material"] == "");
    CHECK(blank["material_hint"].asString().find("sample_input") != std::string::npos);
    args["patch"] = withRecording(tape["sample_input"]);
    auto loaded = k.run("plugin.describe", args);
    CHECK(loaded["requires_material"] == true);
    CHECK_FALSE(loaded.find("material_hint"));
    CHECK(loaded["patch"]["properties"]["material"] == tape["sample_input"]);
}
}  // namespace
