// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// File > Collect recordings…: what it asks, what it copies and what it says
// about the files it cannot copy.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "app_rig.h"
#include "shell/file_actions.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/app.h"
#include "supple/json/value.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
using gui::test::Paths;
namespace fs = std::filesystem;

namespace {
constexpr const char* kAction = "ui.file.collect_media";

struct Fixture {
    App a;
    gui::FileActions files{*a.root, *a.actions, a.dialogs, a.post};
    std::vector<std::string> said, refused;
    fs::path samples = a.dir / "samples", file = a.dir / "Song" / "Song.json";

    Fixture() {
        a.notices.onSay = [this](const std::string& text) { said.push_back(text); };
        a.notices.onError = [this](const std::string& text) { refused.push_back(text); };
        fs::create_directories(samples);
    }
    // A file outside the project, and an item that plays it where it lies.
    void use(const std::string& name, float level, std::string track = "Samples") {
        audio::AudioData tone;
        tone.channels.assign(1, std::vector<float>(4800, level));
        REQUIRE(audio::writeWav(samples / name, tone));
        auto made = a.exec("track.add", R"({"name":")" + track + R"("})");
        auto args = json::Value::object(
            {{"track", made["track"]}, {"position", 0}, {"audio_file", (samples / name).string()}});
        REQUIRE(a.dispatcher->execute({"item.add", std::move(args), {}}));
    }
    void save() {
        REQUIRE(a.dispatcher->execute(
            {"project.save", json::Value::object({{"path", file.string()}}), {}}));
    }
    void finish() {
        while (files.collect.running()) {
            a.dispatcher->flushJobEvents();
            files.poll();
        }
        a.root->frame(false);
    }
    void collect() {
        REQUIRE(a.actions->run(kAction));
        finish();
    }
    std::string text(const std::string& id) const {
        const auto* node = dynamic_cast<const ui::TextBlock*>(a.root->find(id + ".text"));
        return node ? node->text() : std::string();
    }
    std::vector<std::string> paths() const {
        std::vector<std::string> out;
        for (const auto& row : a.app->head().media) out.push_back(row.value->path);
        std::ranges::sort(out);
        return out;
    }
};
}  // namespace

TEST_CASE("collecting recordings says what it will copy, copies it and is one undo step") {
    Fixture f;
    if (!f.a.ok) return;
    f.use("kick.wav", 0.5f);
    f.use("snare.wav", 0.25f);
    f.save();
    const auto before = f.paths();
    REQUIRE(before.size() == 2);
    REQUIRE(fs::path(before[0]).is_absolute());

    f.collect();
    REQUIRE(f.a.root->find("file.collect.copy"));
    const std::string asked = f.text("file.collect");
    CHECK(asked.find("2 recordings are outside the project's folder.") != std::string::npos);
    CHECK(asked.find(f.a.app->mediaDir().string()) != std::string::npos);
    CHECK(asked.find("behind") == std::string::npos);
    CHECK(f.paths() == before);  // it only checked
    f.a.snapshot("file-collect.png");

    REQUIRE(f.a.root->click("file.collect.copy"));
    f.finish();
    CHECK(f.refused.empty());
    CHECK(f.paths() == std::vector<std::string>{"kick.wav", "snare.wav"});
    for (const std::string& name : f.paths()) CHECK(fs::exists(f.a.app->mediaDir() / name));
    CHECK(fs::exists(f.samples / "kick.wav"));
    REQUIRE(f.said.size() == 1);
    CHECK(f.said[0] == "Collected 2 recordings. Save the project before you send its folder.");
    REQUIRE(f.a.dispatcher->execute({"history.undo", json::Value::object(), {}}));
    CHECK(f.paths() == before);
    REQUIRE(f.a.dispatcher->execute({"history.redo", json::Value::object(), {}}));

    // The next one has nothing to do, and says so.
    f.collect();
    CHECK_FALSE(f.a.root->find("file.collect.copy"));
    REQUIRE(f.a.root->find("file.collect.ok"));
    CHECK(f.text("file.collect").find(f.a.app->mediaDir().string()) != std::string::npos);
}

TEST_CASE("collecting recordings names the files that stay behind, also those of other branches") {
    Fixture f;
    if (!f.a.ok) return;
    f.use("kick.wav", 0.5f);
    f.use("lost.wav", 0.25f);
    f.save();
    f.a.exec("branch.create", R"({"name":"solo"})");
    f.a.exec("branch.switch", R"({"name":"solo"})");
    f.use("only here.wav", 0.125f);
    f.a.exec("branch.switch", R"({"name":"main"})");
    fs::remove(f.samples / "lost.wav");

    f.collect();
    REQUIRE(f.a.root->find("file.collect.copy"));
    std::string asked = f.text("file.collect");
    CHECK(asked.find("1 recording is outside") != std::string::npos);
    CHECK(asked.find("lost.wav: the file is missing") != std::string::npos);
    CHECK(asked.find("only here.wav: used on branch solo") != std::string::npos);
    REQUIRE(f.a.root->click("file.collect.copy"));
    f.finish();
    // Nothing can be copied now, and what is wrong is still said.
    f.collect();
    CHECK_FALSE(f.a.root->find("file.collect.copy"));
    CHECK(f.text("file.collect").find("lost.wav: the file is missing") != std::string::npos);
}

TEST_CASE("collecting recordings asks again when they changed since the question") {
    Fixture f;
    if (!f.a.ok) return;
    f.use("kick.wav", 0.5f);
    f.save();
    f.collect();
    REQUIRE(f.a.root->find("file.collect.copy"));
    f.use("late.wav", 0.25f);
    REQUIRE(f.a.root->click("file.collect.copy"));
    f.finish();  // the copy finds it stale, and the check runs once more
    REQUIRE(f.a.root->find("file.collect.copy"));
    CHECK(f.refused.empty());
    CHECK(f.text("file.collect").find("2 recordings are outside") != std::string::npos);
    CHECK(fs::path(f.paths()[0]).is_absolute());
    REQUIRE(f.a.root->click("file.collect.copy"));
    f.finish();
    CHECK(f.paths() == std::vector<std::string>{"kick.wav", "late.wav"});
}

TEST_CASE("collecting recordings: a project without a file is saved first") {
    Fixture f;
    if (!f.a.ok) return;
    f.use("kick.wav", 0.5f);
    f.collect();
    REQUIRE(f.a.root->find("file.collect.save.ok"));
    f.a.dialogs.onShow = [&](const auto&, auto answer) { answer(Paths{f.file}); };
    REQUIRE(f.a.root->click("file.collect.save.ok"));
    f.a.releaseJobs();
    REQUIRE(f.a.app->finishSave());
    f.files.poll();
    f.finish();
    CHECK(f.a.app->projectPath() == f.file);
    CHECK(f.a.root->find("file.collect.copy"));
}

TEST_CASE("collecting recordings is cancelled, and ends with the project it was for") {
    Fixture f;
    if (!f.a.ok) return;
    f.use("kick.wav", 0.5f);
    f.save();
    f.a.holdJobs = true;
    REQUIRE(f.a.actions->run(kAction));
    CHECK(f.files.collect.underway().starts_with("Checking recordings…"));
    const auto* action = f.a.actions->registry().find(kAction);
    REQUIRE(action);
    CHECK_FALSE(action->enabled(f.a.actions->context()));  // one at a time
    REQUIRE(f.a.actions->run("ui.file.collect_cancel"));
    f.a.releaseJobs();
    f.finish();
    CHECK(f.said == std::vector<std::string>{"Collecting recordings was cancelled"});
    CHECK_FALSE(f.a.root->popupOpen());
    CHECK(f.files.collect.underway().empty());

    f.collect();
    REQUIRE(f.a.root->find("file.collect.copy"));
    REQUIRE(f.a.actions->run("ui.file.new"));
    if (f.a.root->find("file.confirm.discard")) REQUIRE(f.a.root->click("file.confirm.discard"));
    f.a.root->frame(false);
    CHECK_FALSE(f.a.root->find("file.collect.copy"));
}
