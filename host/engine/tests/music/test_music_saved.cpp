// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// saved_music/ is a collected project written by an earlier build (schema
// 2.29, commit 66ec7c8ba): takes and a drawing with their programs, four
// installed voices and a rack voice, one take saved with the
// limits it needed (recipe.profile), a custom module, a library program and mix.flac, how it
// sounded. Never save it again with a newer build: it stands for the songs people have.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/product.h>
#include <supple/test/result.h>

#include <cmath>
#include <source_location>

#include "music/music_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using Value = json::Value;
using Sound = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

struct Song {
    engine_fixture::ProcessTempDir dir{"supple-saved-music-", true};
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Song() {
        fs::copy(SAVED_MUSIC_DIR, dir.path / "song", fs::copy_options::recursive);
        AppOptions options;
        options.workdir = dir.path / "work";
        options.scratchDir = dir.path / "unsaved";
        options.musicDir = dir.path / "song" / "library";
        options.pluginPath = {kPlayer};
        app = engine_fixture::createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("project.open", Value::object({{"path", (dir.path / "song" / "song.json").string()}}));
        const auto plan = run("music.bring", Value::object());
        INFO(json::writeCompact(plan));
        REQUIRE(*plan.find("ready") == true);
        run("music.bring",
            Value::object({{"dry_run", false}, {"expect_hash", *plan.find("plan_hash")}}));
    }
    Value run(const std::string& name, Value args,
              std::source_location at = std::source_location::current()) {
        INFO(name << " " << json::writeCompact(args));
        return requireValue(
            bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "saved", {}}}), at);
    }
    Value job(const std::string& name, Value args) {
        args["job"] = true;
        auto done = run("job.wait", run(name, std::move(args)));
        INFO(json::writeCompact(done));
        REQUIRE(done["status"] == "done");
        return done["result"];
    }
    const model::Take& take(const char* item) const {
        const auto& s = app->head();
        return *s.takes.find(*s.items.find(*model::Id::parse(item))->activeTake);
    }
    Sound recording(const char* item) const {
        const auto& media = *app->head().media.find(*take(item).source);
        return requireValue(audio::readAudio(app->mediaDir() / media.path)).channels;
    }
};

// The same up to the last places of a platform's own sin and exp.
void checkSame(const Sound& a, const Sound& b, double tolerance) {
    REQUIRE(a.size() == b.size());
    double wrong = 0, power = 0;
    for (std::size_t c = 0; c < a.size(); ++c) {
        REQUIRE(a[c].size() == b[c].size());
        for (std::size_t i = 0; i < a[c].size(); ++i) {
            const auto x = static_cast<double>(a[c][i]), y = static_cast<double>(b[c][i]);
            wrong += (x - y) * (x - y);
            power += y * y;
        }
    }
    REQUIRE(power > 0);
    CHECK(std::sqrt(wrong / power) < tolerance);
}

bool hasPlayer() {
    if (fs::exists(kPlayer)) return true;
    MESSAGE("no Script Player in this configuration");
    return false;
}

TEST_CASE("saved music: a collected song installs its voices and sounds as it did") {
    if (!hasPlayer()) return;
    Song k;
    // The scripts are written again from the voices' code, so the ids the
    // song asks for prove that they came out byte for byte.
    CHECK(k.app->head().fx.size() == 5);
    for (const auto& row : k.app->head().fx) CHECK(k.app->plugins().find(row.value->plugin.id));
    const auto mix =
        k.run("render.mix", Value::object({{"name", "Again"}, {"start_beat", 0}, {"end_beat", 2}}));
    const auto now = requireValue(audio::readAudio(fs::path(mix.find("path")->asString())));
    const auto then = requireValue(audio::readAudio(fs::path(SAVED_MUSIC_DIR) / "mix.flac"));
    checkSame(now.channels, then.channels, .002);  // mix.flac holds 16 bits
}

TEST_CASE("saved music: takes and drawings regenerate from their programs") {
    if (!hasPlayer()) return;
    Song k;
    // it_2 needs the job budget; it_4 reads both others.
    for (const char* item : {"it_1", "it_2", "it_4"}) {
        CAPTURE(item);
        const auto before = k.recording(item);
        const auto source = k.take(item).music->source;
        const auto saved = k.run("music.get", Value::object({{"item", item}}));
        k.job("music.write",
              Value::object({{"item", item}, {"expect_hash", *saved.find("recipe_hash")}}));
        CHECK(k.take(item).music->source == source);
        checkSame(k.recording(item), before, 1e-5);
    }
    // The player's added note survives a change to the program.
    const auto edited =
        k.run("music.write",
              Value::object(
                  {{"item", "it_3"},
                   {"edits", "keep"},
                   {"patch", json::Array{Value::object({{"old", "\"G4\""}, {"new", "\"A4\""}})}}}));
    CHECK(edited.find("edits")->find("added")->asInt() == 1);
    CHECK(k.app->head().midi.find(*k.take("it_3").source)->sequence.notes.size() == 4);
    // Notes written for a rack, and a drawing on a lane.
    k.run("music.write", Value::object({{"item", "it_9"}}));
    k.run("music.automate",
          Value::object({{"automation_item", "ai_1"}, {"controls", Value::object({{"Top", -9}})}}));
    const auto points = k.app->head().autoItems.find(*model::Id::parse("ai_1"))->points;
    REQUIRE(points.size() == 3);
    CHECK(points[1].value == -9);
}

TEST_CASE("saved music: installed and portable voices stay editable") {
    if (!hasPlayer()) return;
    Song k;
    // Comb, Tail, Vowel, Grab and the rack's Comb.
    for (const char* fx : {"fx_1", "fx_2", "fx_3", "fx_4", "fx_5"}) {
        CAPTURE(fx);
        const auto id = *model::Id::parse(fx);
        const auto before = k.app->head().fx.find(id)->plugin.id;
        const auto voice =
            k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
        CHECK(voice.find("source")->asString().find("instrument(") != std::string::npos);
        k.run("music.instrument",
              Value::object({{"fx", fx},
                             {"fx_hash", *voice.find("fx_hash")},
                             {"target", "fx"},
                             {"source", "local unused = 1\n" + voice.find("source")->asString()}}));
        // A local that plays nothing leaves the voice, and so the script, as it was.
        CHECK(k.app->head().fx.find(id)->plugin.id == before);
        const auto quieter = k.run("music.check", Value::object({{"fx", fx}}));
        CHECK(*quieter.find("instruments") == *voice.find("instruments"));
    }
    for (const auto& file : fs::directory_iterator(k.dir.path / "song" / "media" / "instruments")) {
        CAPTURE(file.path().filename().string());
        const auto made =
            k.run("music.instrument", Value::object({{"voice_file", file.path().string()}}));
        CHECK(file.path().filename().string().starts_with(
            made.find("script")->asString().substr(std::string_view("music_").size())));
    }
}

TEST_CASE("saved music: library programs and exported modules still load") {
    if (!hasPlayer()) return;
    Song k;
    const auto program = k.run("music.library.get", Value::object({{"name", "Saved phrase"}}));
    CHECK(program.find("controls")->find("Lift")->asDouble() == 1.25);
    const auto checked = k.run("music.check", Value::object({{"library", "Saved phrase"}}));
    CHECK(*checked.find("kind") == "midi");
    CHECK(checked.find("events")->asInt() == 3);
    const auto bend =
        k.run("module.describe",
              Value::object({{"type", std::string(product::kVendorId) + ".music-module.bend"}}));
    CHECK(json::writeCompact(bend).find("Bend") != std::string::npos);
}
}  // namespace
