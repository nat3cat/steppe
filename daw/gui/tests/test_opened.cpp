// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the window says of a project that did not open as it was saved: from
// File > Open, from a template and as the program's argument.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "app_rig.h"
#include "generated_media.h"
#include "shell/file_actions.h"
#include "supple/base/files.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"
#include "supple/product.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
namespace fs = std::filesystem;

namespace {

// A project of one channel, in the shape its files had before pan laws.
constexpr const char* kLouder = R"({"schema":"supple.project/2.8",
    "project":{"name":"Mix","masters":["tr_0"],"next_ids":{"tp":2,"ts":2,"tr":2}},
    "tempo":{"points":{"tp_1":{"beat":0,"bpm":120}},
             "meters":{"ts_1":{"bar":1,"numerator":4,"denominator":4}}},
    "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
              "tr_1":{"name":"Kick","type":"channel","parent":"tr_0"}}})";
constexpr const char* kLouderText = "every strip on the way to the master now passes about 3.5 dB";

std::string text(ui::Root& root) {
    root.frame(false);
    const auto* node = dynamic_cast<const ui::TextBlock*>(root.find("file.opened.text"));
    return node ? node->text() : std::string();
}

struct Fixture {
    App a;
    gui::FileActions files{*a.root, *a.actions, a.dialogs, a.post};
    std::vector<std::string> said;
    fs::path file = a.dir / "Song" / "Song.json";

    Fixture() {
        a.notices.onSay = [this](const std::string& line) { said.push_back(line); };
        fs::create_directories(file.parent_path());
    }
    std::string open(const std::string& project) {
        REQUIRE(writeFileAtomic(file, project));
        files.openPath(file);
        REQUIRE(a.app->projectPath() == file);
        return text(*a.root);
    }
    // The open project's file, changed by `edit`.
    template <typename Edit>
    std::string edited(Edit edit) {
        REQUIRE(a.app->save(file));
        auto doc = json::parse(readTextFile(file).value()).value();
        edit(doc);
        return json::writeCanonical(doc);
    }
};

}  // namespace

TEST_CASE("opening a project of a newer version says once how much of it was left out") {
    Fixture f;
    if (!f.a.ok) return;
    f.a.exec("track.add", R"({"name":"Kick"})");
    const auto newer = [](json::Value& doc) {
        const std::string now(model::kProjectSchema);
        const auto minor = now.find('.', now.find('/')) + 1;
        doc["schema"] = now.substr(0, minor) + std::to_string(std::stoi(now.substr(minor)) + 1);
    };
    const std::string saved = f.edited([](json::Value&) {});
    CHECK(f.open(saved) == "");
    CHECK_FALSE(f.a.root->find("file.opened"));

    const std::string shown = f.open(f.edited([&](json::Value& doc) {
        newer(doc);
        doc["project"]["glow"] = 1;
        doc["tracks"]["tr_1"]["glow"] = 1;
        doc["tracks"]["tr_1"]["shine"] = "x";
    }));
    CHECK(shown == "The project was saved by a newer version of " + std::string(product::kName) +
                       ". 3 settings in the file are unknown to this version and were left out. "
                       "Saving over the file loses them.");
    f.a.snapshot("file-opened.png");
    REQUIRE(f.a.root->click("file.opened.ok"));
    f.a.root->frame(false);
    CHECK_FALSE(f.a.root->find("file.opened"));

    // Nothing was lost: one line is enough.
    f.said.clear();
    CHECK(f.open(f.edited(newer)) == "");
    REQUIRE(f.said.size() == 1);
    CHECK(f.said[0].find("newer version") != std::string::npos);
}

TEST_CASE("opening a project whose branches are damaged says that only main is there") {
    Fixture f;
    if (!f.a.ok) return;
    f.a.exec("track.add", R"({"name":"Kick"})");
    f.a.exec("branch.create", R"({"name":"solo"})");
    f.a.exec("branch.switch", R"({"name":"solo"})");
    f.a.exec("track.add", R"({"name":"Only here"})");
    f.a.exec("branch.switch", R"({"name":"main"})");
    // Another program changed main and kept the branches, which no longer fit.
    const std::string shown = f.open(
        f.edited([](json::Value& doc) { doc["tracks"]["tr_1"]["name"] = "Changed elsewhere"; }));
    CHECK(shown.find("Opened main alone: the saved branches could not be restored") == 0);
    CHECK(shown.find("Song.json.pre-branches.bak") != std::string::npos);
}

TEST_CASE("a project that sounds louder than it did says so, wherever it is opened") {
    Fixture f;
    if (!f.a.ok) return;
    CHECK(f.open(kLouder).find(kLouderText) != std::string::npos);

    SUBCASE("a template of it") {
        const fs::path folder = f.a.app->options().projectTemplateDir / "Old mix";
        fs::create_directories(folder);
        REQUIRE(writeFileAtomic(folder / "project.json", std::string(kLouder)));
        f.a.root->closePopups();
        REQUIRE(f.a.actions->run("ui.file.template.load"));
        f.a.root->frame(false);
        auto* list = f.a.root->find("file.template.list");
        REQUIRE(list);
        f.a.root->focus(list);
        f.a.key("Down");
        f.a.key("Return");
        CHECK(f.a.app->projectPath().empty());
        CHECK(text(*f.a.root).find(kLouderText) != std::string::npos);
    }
}

TEST_CASE("a project given to the program says what opening it changed") {
    gui::test::ScratchDir scratch("opened-app");
    const fs::path song = scratch.path / "Song.json";
    const auto started = [&](const std::string& project) {
        REQUIRE(writeFileAtomic(song, project));
        gui::Options options;
        options.offscreen = true;
        options.serve = false;
        options.audio = "none";
        options.workdir = scratch.path;
        options.pluginPath = {scratch.path};  // none to look for
        options.project = song;
        return gui::Application::create(std::move(options));
    };
    {
        auto app = started(kLouder);
        if (!gui::test::offscreenStarted(app)) return;
        (*app)->sayOpened();
        CHECK(text((*app)->root).find(kLouderText) != std::string::npos);
        (*app)->root.closePopups();
        (*app)->sayOpened();  // once
        CHECK(text((*app)->root) == "");
        REQUIRE((*app)->app->save(song));
    }
    auto again = started(readTextFile(song).value());
    REQUIRE(again);
    (*again)->sayOpened();
    CHECK_FALSE((*again)->root.popupOpen());
}
