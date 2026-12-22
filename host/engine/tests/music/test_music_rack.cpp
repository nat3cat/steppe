// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.write {rack}: generated notes for a rack's Notes module, on the channel it plays or on a
// new channel routed into it, through a reusable rack preset, with undo, save and reopen
// (docs/specs/music-racks.md#write-notes-for-a-rack).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <limits>
#include <memory>
#include <source_location>
#include <string>

#include "engine_fixture.h"
#include "music/music_rack_destination.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;

namespace {

// A short line with a control, so a revision has something to recall.
constexpr const char* kLine = R"lua(local touch = math.floor(control("Touch", 100, 1, 127))
note(0, 48, 1, touch)
note(1, 55, 1, touch)
note(2, 60, 2, touch))lua";
constexpr const char* kAudio = "play(sine(pitch)*decay(.2),0,'C4',1)";
constexpr double kSilentDbfs = -50.0;

json::Value j(const char* text) { return json::parse(text).value(); }

struct RackRig {
    std::unique_ptr<EngineApp> setup() {
        AppOptions o;
        o.workdir = root.path / "work";
        o.scratchDir = root.path / "scratch";
        o.chainDir = root.path / "chains";
        o.presetDir = root.path / "presets";
        o.rackPresetDir = root.path / "rack-presets";
        o.templateDir = root.path / "templates";
        o.projectTemplateDir = root.path / "project-templates";
        o.pluginPath = {root.path / "no-plugins"};
        return engine_fixture::createApp(std::move(o), model::Project::linear());
    }

    engine_fixture::ProcessTempDir root{"supple-music-rack-"};
    std::unique_ptr<EngineApp> app = setup();
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus{registry, *app};

    static cmd::Origin origin() { return {cmd::Origin::Type::Test, "music-rack", ""}; }
    json::Value run(const std::string& command, json::Value args = json::Value::object(),
                    std::source_location at = std::source_location::current()) {
        INFO(command, " ", json::writeCompact(args));
        return requireValue(bus.execute({command, std::move(args), origin()}), at);
    }
    // A refusal leaves the session exactly as it was.
    Error refused(const std::string& command, json::Value args,
                  std::source_location at = std::source_location::current()) {
        const auto before = app->head().version;
        auto error = requireError(bus.execute({command, std::move(args), origin()}), at);
        CHECK(app->head().version == before);
        return error;
    }
    std::string channel(const char* name) {
        return run("track.add", json::Value::object({{"name", name}}))["track"].asString();
    }

    // Ink Wash, saved as a user preset and loaded into a fresh rack on a new channel: the
    // reusable instrument the notes play through. Returns the rack; sets `home` and `notes`.
    std::string home, notes;
    std::string instrument() {
        const auto scratch = channel("Workbench");
        auto first = run("rack.add", json::Value::object({{"track", scratch}}));
        run("rack.preset.load",
            json::Value::object({{"rack", first["rack"]}, {"name", "Ink Wash"}}));
        run("rack.preset.save",
            json::Value::object({{"rack", first["rack"]}, {"name", "Bridge voice"}}));
        run("rack.remove", json::Value::object({{"rack", first["rack"]}}));
        home = channel("Synth");
        const auto rack = run("rack.add", json::Value::object({{"track", home}}))["rack"];
        auto loaded = run("rack.preset.load",
                          json::Value::object({{"rack", rack}, {"name", "Bridge voice"}}));
        CHECK_FALSE(loaded.find("warnings"));
        notes = notesIn(rack.asString());
        REQUIRE_FALSE(notes.empty());
        return rack.asString();
    }
    std::string notesIn(const std::string& rack) const {
        const auto id = *model::Id::parse(rack);
        for (const auto& m : app->head().modules)
            if (m.value->rack == id && m.value->type == model::kNotesModule) return m.id.str();
        return {};
    }
    json::Value write(json::Value args) {
        args["source"] = kLine;
        args["length"] = 4;
        args["position"] = 0;
        return run("music.write", std::move(args));
    }
    double peak(const std::string& track) {
        auto report =
            run("analyze.track", json::Value::object({{"track", track}, {"end_beat", 8}}));
        // Silence has no peak in decibels.
        const auto& peak = report["loudness"]["sample_peak_dbfs"];
        return peak.isNumber() ? peak.asDouble() : -std::numeric_limits<double>::infinity();
    }
    std::string song() const { return (root.path / "song" / "song.json").string(); }
    void reopen() {
        run("project.save", json::Value::object({{"path", song()}}));
        auto opened = run("project.open", json::Value::object({{"path", song()}}));
        CHECK_FALSE(opened.find("warnings"));
    }
    std::size_t count(auto member) const { return (app->head().*member).size(); }
};

// The route into `module`, and its id.
const model::Route* routeInto(const model::Session& s, const std::string& module,
                              std::string* id = nullptr) {
    for (const auto& r : s.routes)
        if (r.value->to.module && r.value->to.module->str() == module) {
            if (id) *id = r.id.str();
            return &*r.value;
        }
    return nullptr;
}

}  // namespace

TEST_CASE_FIXTURE(RackRig, "music rack: a preset's Notes module plays notes on its home channel") {
    const auto rack = instrument();
    CHECK(peak(home) < kSilentDbfs);
    const auto before = app->head().version;
    const auto tracks = count(&model::Session::tracks);
    auto made = write(json::Value::object({{"rack", rack}, {"name", "Line"}}));
    CHECK(made["track"].asString() == home);
    CHECK(made["kind"].asString() == "midi");
    REQUIRE(made.find("rack"));
    CHECK(made["rack"]["rack"].asString() == rack);
    CHECK(made["rack"]["module"].asString() == notes);
    CHECK(made["rack"]["wiring"].asString() == "home");
    CHECK_FALSE(made["rack"].find("route"));
    CHECK(count(&model::Session::tracks) == tracks);
    const double heard = peak(home);
    CHECK(heard > kSilentDbfs);

    // One undo step, redone whole.
    run("history.undo");
    CHECK(app->head().version == before);
    CHECK(peak(home) < kSilentDbfs);
    run("history.redo");
    CHECK(peak(home) == doctest::Approx(heard));

    // The preset's patch, the notes and their sound survive the file.
    const auto item = made["item"].asString();
    reopen();
    CHECK(app->head().items.find(*model::Id::parse(item)));
    CHECK(notesIn(rack) == notes);
    CHECK(peak(home) == doctest::Approx(heard));
}

TEST_CASE_FIXTURE(RackRig, "music rack: notes go on the channel the Notes module plays") {
    const auto rack = instrument();
    const auto keys = channel("Keys");
    run("module.set", json::Value::object({{"module", notes}, {"source", keys}}));
    auto made = write(json::Value::object({{"rack", notes}}));
    CHECK(made["track"].asString() == keys);
    CHECK(made["rack"]["wiring"].asString() == "source");
    CHECK(made["rack"]["rack"].asString() == rack);
    CHECK(peak(home) > kSilentDbfs);
    // The source channel has no instrument of its own.
    CHECK(peak(keys) < kSilentDbfs);
}

TEST_CASE_FIXTURE(RackRig, "music rack: a Notes module that plays no channel gets a routed one") {
    const auto rack = instrument();
    run("module.set", json::Value::object({{"module", notes}, {"source", "none"}}));
    const auto before = app->head().version;
    const auto tracks = count(&model::Session::tracks);
    const auto routes = count(&model::Session::routes);
    auto made = write(json::Value::object({{"rack", rack}, {"name", "Fed"}}));
    REQUIRE(made.find("rack"));
    CHECK(made["rack"]["wiring"].asString() == "route");
    const auto fed = made["track"].asString();
    CHECK(fed != home);
    CHECK(app->head().tracks.find(*model::Id::parse(fed))->name == "Fed");
    CHECK(count(&model::Session::tracks) == tracks + 1);
    CHECK(count(&model::Session::routes) == routes + 1);
    std::string routeId;
    const auto* route = routeInto(app->head(), notes, &routeId);
    REQUIRE(route);
    CHECK(route->midi.has_value());
    CHECK(route->from.track->str() == fed);
    CHECK(made["rack"]["route"].asString() == routeId);
    // The module itself is left as it was: source none still holds.
    CHECK(app->head().modules.find(*model::Id::parse(notes))->sourceOff);
    const double heard = peak(home);
    CHECK(heard > kSilentDbfs);

    // Channel, route and notes are one undo step.
    run("history.undo");
    CHECK(app->head().version == before);
    CHECK(count(&model::Session::tracks) == tracks);
    CHECK(count(&model::Session::routes) == routes);
    CHECK(peak(home) < kSilentDbfs);
    run("history.redo");
    CHECK(count(&model::Session::routes) == routes + 1);

    reopen();
    REQUIRE(routeInto(app->head(), notes));
    CHECK(peak(home) == doctest::Approx(heard));
}

TEST_CASE_FIXTURE(RackRig, "music rack: new_track routes a new channel and leaves the source") {
    const auto rack = instrument();
    auto first = write(json::Value::object({{"rack", rack}}));
    CHECK(first["rack"]["wiring"].asString() == "home");
    auto second = write(json::Value::object({{"rack", rack}, {"new_track", true}}));
    CHECK(second["rack"]["wiring"].asString() == "route");
    CHECK(second["track"].asString() != home);
    CHECK_FALSE(app->head().modules.find(*model::Id::parse(notes))->source.has_value());
    CHECK(app->head().items.find(*model::Id::parse(first["item"].asString()))->track.str() == home);
    REQUIRE(routeInto(app->head(), notes));
}

TEST_CASE_FIXTURE(RackRig, "music rack: a revision keeps hand edits, controls and the rack") {
    const auto rack = instrument();
    auto made = write(json::Value::object({{"rack", rack}, {"controls", j(R"({"Touch":80})")}}));
    const auto item = made["item"].asString();
    run("midi.edit",
        json::Value::object(
            {{"item", item}, {"ops", j(R"([{"op":"velocity","notes":[1],"velocity":30}])")}}));
    const auto modules = app->head().modules;
    const auto routes = app->head().routes;

    // A patch to the code keeps the adjusted control and the hand edit.
    auto args = json::Value::object({{"item", item}, {"edits", "keep"}});
    args["patch"] = j(R"j([{"old":"note(2, 60, 2, touch)","new":"note(2, 62, 2, touch)"}])j");
    auto revised = run("music.write", std::move(args));
    CHECK(revised["item"].asString() == item);
    CHECK_FALSE(revised.find("rack"));
    auto got = run("music.get", json::Value::object({{"item", item}}));
    CHECK(got.find("modified")->asBool());
    CHECK(got["recipe"]["source"].asString().find("note(2, 62, 2, touch)") != std::string::npos);
    const auto& take =
        *app->head().takes.find(*app->head().items.find(*model::Id::parse(item))->activeTake);
    const auto& midi = *app->head().midi.find(*take.source);
    REQUIRE(midi.sequence.notes.size() == 3);
    CHECK(midi.sequence.notes[0].velocity == 80);
    CHECK(midi.sequence.notes[1].velocity == 30);
    CHECK(midi.sequence.notes[2].pitch == 62);
    // The rack and its wiring are not the recipe's business.
    const auto equal = [](model::Id, const auto& a, const auto& b) { return a == b; };
    CHECK(model::entriesMatch(app->head().modules, modules, equal));
    CHECK(model::entriesMatch(app->head().routes, routes, equal));
    CHECK(peak(home) > kSilentDbfs);
}

TEST_CASE_FIXTURE(RackRig, "music rack: refusals") {
    const auto rack = instrument();
    // An audio score has no notes to play.
    auto audio = json::Value::object({{"rack", rack}, {"source", kAudio}});
    CHECK(refused("music.write", audio).code == "music.rack");
    // The rack chooses its channel.
    auto both = json::Value::object({{"rack", rack}, {"track", home}, {"source", kLine}});
    CHECK(refused("music.write", both).code == "music.destination");
    // An Out is no Notes module.
    std::string out;
    for (const auto& m : app->head().modules)
        if (m.value->type == "com.suppleaudio.rack.out") out = m.id.str();
    REQUIRE_FALSE(out.empty());
    auto notNotes = refused("music.write", json::Value::object({{"rack", out}, {"source", kLine}}));
    CHECK(notNotes.code == "music.rack");
    CHECK(notNotes.path == "/args/rack");
    // A rack without one, and a rack with two, ask for a module.
    auto bare = run("rack.add", json::Value::object({{"track", channel("Bare")}}))["rack"];
    CHECK(refused("music.write", json::Value::object({{"rack", bare}, {"source", kLine}})).code ==
          "music.rack");
    run("module.add", json::Value::object({{"rack", rack}, {"type", "notes"}}));
    auto two = refused("music.write", json::Value::object({{"rack", rack}, {"source", kLine}}));
    CHECK(two.code == "music.rack");
    CHECK(two.hint.find(notes) != std::string::npos);
    // Naming the module still works.
    CHECK(write(json::Value::object({{"rack", notes}}))["rack"]["wiring"].asString() == "home");
    CHECK(
        refused("music.write", json::Value::object({{"rack", "rk_99"}, {"source", kLine}})).path ==
        "/args/rack");
}

TEST_CASE_FIXTURE(RackRig, "music rack: publication refuses a module rewired meanwhile") {
    const auto rack = instrument();
    music_code::Request work;
    work.snapshot = app->view();
    REQUIRE(music_code::bindRack(work, rack, false));
    CHECK(work.track->str() == home);
    CHECK(music_code::rackCurrent(app->view(), work));
    // A knob turn is not a rewiring.
    run("module.set", json::Value::object({{"module", notes}, {"label", "Keys in"}}));
    CHECK(music_code::rackCurrent(app->view(), work));
    run("module.set", json::Value::object({{"module", notes}, {"source", "none"}}));
    const auto stale = music_code::rackCurrent(app->view(), work);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().code == "music.stale");
}
