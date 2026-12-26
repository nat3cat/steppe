// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// UiCommands and Notices: a refusal is said once and in words, and what a
// committed edit did to modulation routes is said once it is committed.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "gui_fixture.h"
#include "supple/test/result.h"

using namespace supple;

namespace {

struct Fixture : gui::test::TestEngine {
    gui::test::ScratchDir dir{"ui-commands"};
    std::vector<std::string> said, refused, logged;

    Fixture() {
        engine::AppOptions options;
        options.workdir = dir.path;
        startEngine(std::move(options), gui::test::Attach::No);
        notices.onSay = [this](const std::string& text) { said.push_back(text); };
        notices.onError = [this](const std::string& text) { refused.push_back(text); };
        notices.onLog = [this](const std::string& text) { logged.push_back(text); };
    }
    std::string addTrack(const char* name) {
        auto made = requireValue(commands->tryRun(
            "track.add", json::Value::object({{"type", "channel"}, {"name", name}})));
        return made["track"].asString();
    }
    // An LFO on the track's volume, in a rack of another track.
    void modulate(const std::string& track) {
        auto target = json::Value::object({{"track", track}, {"param", "volume"}});
        REQUIRE(commands->tryRun(
            "modulate", json::Value::object({{"target", std::move(target)}, {"source", "lfo"}})));
    }
    static json::Value of(const std::string& track) {
        return json::Value::object({{"track", track}});
    }
};

}  // namespace

TEST_CASE("UI commands: a refusal is said once, named, and logged in full") {
    Fixture f;
    CHECK_FALSE(f.commands->run("track.remove", Fixture::of("tr_99"), "Delete"));
    REQUIRE(f.refused.size() == 1);
    CHECK(f.refused.front().starts_with("Delete: "));
    CHECK(f.refused.front().find(".unknown") == std::string::npos);
    REQUIRE(f.logged.size() == 1);
    CHECK(f.logged.front().starts_with("Delete: "));
    CHECK(f.logged.front().size() > f.refused.front().size());  // the code and the hint too
    // The try… form leaves it to the caller.
    CHECK_FALSE(f.commands->tryRun("track.remove", Fixture::of("tr_99")));
    CHECK(f.refused.size() == 1);
    CHECK(f.said.empty());
}

TEST_CASE("UI commands: a refused step rolls the whole edit back and is said once") {
    Fixture f;
    const auto version = f.app->head().version;
    CHECK_FALSE(f.commands->transact(
        "Two steps",
        [&]() -> Status {
            SUPPLE_TRY(f.commands->tryRun("track.add", json::Value::object({{"type", "buss"}})));
            SUPPLE_TRY(f.commands->tryRun("track.remove", Fixture::of("tr_99")));
            return {};
        },
        "Edit"));
    CHECK(f.app->head().version == version);
    REQUIRE(f.refused.size() == 1);
    CHECK(f.refused.front().starts_with("Edit: "));
}

TEST_CASE("UI commands: modulation routes that go with an edit are said when it commits") {
    Fixture f;
    const std::string a = f.addTrack("Bass"), b = f.addTrack("Lead");
    f.modulate(a);
    f.modulate(b);
    f.said.clear();
    SUBCASE("one command") {
        REQUIRE(f.commands->run("track.remove", Fixture::of(a)));
        REQUIRE(f.said.size() == 1);
        CHECK(f.said.front().find("modulation of Bass") != std::string::npos);
    }
    SUBCASE("several, in one note after the commit") {
        REQUIRE(f.commands->transact("Remove tracks", [&]() -> Status {
            for (const auto& track : {a, b})
                SUPPLE_TRY(f.commands->tryRun("track.remove", Fixture::of(track)));
            CHECK(f.said.empty());
            return {};
        }));
        REQUIRE(f.said.size() == 1);
        CHECK(f.said.front().find("Bass") != std::string::npos);
        CHECK(f.said.front().find("Lead") != std::string::npos);
    }
    SUBCASE("nothing when the edit is rolled back") {
        CHECK_FALSE(f.commands->transact("Remove tracks", [&]() -> Status {
            SUPPLE_TRY(f.commands->tryRun("track.remove", Fixture::of(a)));
            return Error("test.stop", "stop");
        }));
        CHECK(f.said.empty());
        REQUIRE(f.commands->run("track.remove", Fixture::of(b)));
        REQUIRE(f.said.size() == 1);
        CHECK(f.said.front().find("Bass") == std::string::npos);
    }
}

TEST_CASE("UI commands: what a copied track had to leave with the original is said") {
    Fixture f;
    const std::string synth = f.addTrack("Synth"), print = f.addTrack("Print");
    const auto rack = requireValue(f.commands->tryRun("rack.add", Fixture::of(synth)));
    const auto out = requireValue(f.commands->tryRun(
        "module.add", json::Value::object({{"rack", *rack.find("rack")}, {"type", "out"}})));
    const std::string module = out.find("module")->asString();
    REQUIRE(f.commands->tryRun("track.set",
                               json::Value::object({{"track", print}, {"record_rack", module}})));
    REQUIRE(f.said.empty());
    REQUIRE(f.commands->tryRun("track.duplicate",
                               json::Value::object({{"tracks", json::Array{synth}}})));
    CHECK(f.said == std::vector<std::string>{"The copy of " + module + " plays into no track: " +
                                             print + " has one input, and keeps the original."});
}

TEST_CASE("notices: settings that could not be used are logged, and said in one line") {
    gui::Notices notices;
    std::vector<std::string> logged;
    notices.onLog = [&](const std::string& text) { logged.push_back(text); };
    CHECK(notices.settings(json::Loaded<int>{4, {}, {}}) == 4);
    CHECK(notices.settingsNotice().empty());
    CHECK(notices.settings(json::Loaded<int>{
              5,
              {Error("keymap.key", "keymap.json: unknown key Ctrl+Nope", "/bind/0/keys"),
               Error("keymap.key", "keymap.json: unknown key Meow", "/bind/3/keys")},
              "/config/keymap.json.bak"}) == 5);
    CHECK(notices.settings(json::Loaded<int>{
              6, {Error("config.read", "mouse.json: cannot be opened")}, {}}) == 6);
    CHECK(notices.settingsNotice() ==
          "Settings not used: keymap.json: unknown key Ctrl+Nope, and 1 more. The file is kept as "
          "keymap.json.bak. Settings not used: mouse.json: cannot be opened.");
    REQUIRE(logged.size() == 3);
    CHECK(logged[1].find("/bind/3/keys") != std::string::npos);  // each in full
}
