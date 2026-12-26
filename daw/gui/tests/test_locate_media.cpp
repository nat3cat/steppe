// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio files that are not where the project names them: what the window says
// and marks, and the ways to point at them.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/json/write.h"
#include "supple/ui/list.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"
#include "supple/views/launcher.h"

using namespace supple;
using gui::test::WholeApp;
namespace fs = std::filesystem;

namespace {

// A saved song that plays a kick and a snare, whose files were moved to
// another folder since.
struct Song {
    WholeApp a{"locate-media"};
    fs::path file = a.scratch.path / "Song" / "Song.json", samples = a.scratch.path / "Samples",
             moved = a.scratch.path / "Moved";

    Song() {
        if (!a) return;
        fs::create_directories(samples);
        fs::create_directories(moved);
        a.exec("track.add", R"({"name":"Beat"})");
        a.exec("scene.add");
        use("kick.wav", 0.5f, 0);
        use("snare.wav", 0.25f, 2);
        a.exec("clip.add", json::writeCompact(json::Value::object(
                               {{"track", "tr_1"},
                                {"scene", "sc_1"},
                                {"audio_file", (samples / "kick.wav").string()}})));
        a.exec("project.save", json::writeCompact(json::Value::object({{"path", file.string()}})));
        for (const char* name : {"kick.wav", "snare.wav"}) fs::rename(samples / name, moved / name);
        a->files.openPath(file);
        a.frame();
    }
    static void write(const fs::path& at, float level, std::size_t frames = 48000) {
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(1, std::vector<float>(frames, level));
        REQUIRE(audio::writeWav(at, tone));
    }
    void use(const std::string& name, float level, double beat) {
        write(samples / name, level);
        a->app->setCopyImportedMedia(false);
        a.exec("item.add", json::writeCompact(
                               json::Value::object({{"track", "tr_1"},
                                                    {"position", beat},
                                                    {"audio_file", (samples / name).string()}})));
    }
    // The next of the system's dialogs answers `path`.
    void answer(const fs::path& path) {
        a->dialogs.onShow = [path](const auto&, auto done) { done(std::vector<fs::path>{path}); };
    }
    void finish() {
        a.frame();
        while (a->files.locate.running()) a.frame();
        a.frame();
    }
    std::string text(const std::string& id) {
        const auto* node = dynamic_cast<const ui::TextBlock*>(a->root.find(id + ".text"));
        return node ? node->text() : std::string();
    }
    std::size_t missing() { return a->arrange().lanes().stats().missing; }
    int cells() { return a->arrange().launcherPane().stats.missing; }
};

}  // namespace

TEST_CASE("missing audio is said at opening, marked where it plays, and found in a folder") {
    Song s;
    WholeApp& a = s.a;
    if (!a) return;
    CHECK(s.text("file.opened") ==
          "2 audio files are missing: kick.wav, snare.wav. What plays them is silent.");
    CHECK(s.missing() == 2);
    CHECK(s.cells() == 1);
    REQUIRE(a->root.find("file.opened.find"));
    gui::test::snapshot(a->root, "locate-opened.png");

    // A folder that holds one of them, and another file with the other's name.
    fs::create_directories(a.scratch.path / "Half" / "deeper");
    fs::copy_file(s.moved / "kick.wav", a.scratch.path / "Half" / "deeper" / "kick.wav");
    Song::write(a.scratch.path / "Half" / "snare.wav", 0.125f, 9600);
    s.answer(a.scratch.path / "Half");
    a.click("file.opened.find");
    a.click("file.locate.folder");
    s.finish();
    CHECK(a.note() == "Found 1 audio file, which plays again. Save the project to keep where.");
    CHECK(s.missing() == 1);
    CHECK(s.cells() == 0);
    const std::string left = s.text("file.locate");
    CHECK(left.find("holds other audio:\nsnare.wav") != std::string::npos);
    gui::test::snapshot(a->root, "locate-left.png");

    // The person takes the other audio all the same.
    a.click("file.locate.use");
    s.finish();
    CHECK(s.missing() == 0);
    CHECK_FALSE(a->root.popupOpen());
    a.exec("history.undo");
    CHECK(s.missing() == 1);

    // From the menu, the list of what is missing comes first.
    REQUIRE(a->actions.tryRun("ui.file.find_media"));
    a.frame();
    CHECK(s.text("file.locate").find("snare.wav, in " + s.samples.string()) != std::string::npos);
    s.answer(s.moved);
    a.click("file.locate.folder");
    s.finish();
    CHECK(s.missing() == 0);
    CHECK_FALSE(a->root.popupOpen());
    REQUIRE(a->actions.tryRun("ui.file.find_media"));
    a.frame();
    CHECK(s.text("file.locate").find("Every audio file") == 0);
}

TEST_CASE("the browser's Media page marks a missing file and asks for it in Add's place") {
    Song s;
    WholeApp& a = s.a;
    if (!a) return;
    a->root.closePopups();
    a->actions.run("ui.browser");
    a->browser.show("media");
    a.frame();
    gui::BrowserPage& page = a->browser.page("media");
    REQUIRE(page.rowCount() == 2);
    CHECK(page.row(0).detail == "missing");
    auto* list = dynamic_cast<ui::List*>(a->root.find("side.browser.media.results"));
    REQUIRE(list);
    list->select(0, true);
    a.frame();
    auto* add = dynamic_cast<ui::Button*>(a->root.find("side.browser.media.add"));
    REQUIRE(add);
    CHECK(add->valueText() == "Find…");
    CHECK_FALSE(a->root.find("side.browser.media.play")->enabled);
    gui::test::snapshot(a->root, "locate-browser.png");
    s.answer(s.moved / "kick.wav");
    a.click("side.browser.media.add");
    s.finish();
    CHECK(page.row(0).detail != "missing");
    CHECK(page.row(1).detail == "missing");
    CHECK(add->valueText() == "Add");
    CHECK(s.missing() == 1);
    CHECK_FALSE(a->root.popupOpen());

    // The wrong file is not taken without a word.
    list->select(1, true);
    s.answer(s.moved / "kick.wav");
    a.click("side.browser.media.add");
    s.finish();
    CHECK(s.missing() == 1);
    CHECK(s.text("file.locate").find("kick.wav holds other audio than the missing\nsnare.wav") ==
          0);
}

TEST_CASE("a file of the project's own folder that comes back plays and draws without an edit") {
    WholeApp a("locate-own");
    if (!a) return;
    const fs::path file = a.scratch.path / "Song" / "Song.json", tone = a.scratch.path / "tone.wav";
    Song::write(tone, 0.5f);
    a.exec("track.add", R"({"name":"Beat"})");
    a.exec("project.save", json::writeCompact(json::Value::object({{"path", file.string()}})));
    a.exec("item.add", json::writeCompact(json::Value::object(
                           {{"track", "tr_1"}, {"position", 0}, {"audio_file", tone.string()}})));
    a.exec("project.save");
    const fs::path own = a->app->mediaDir() / a->app->head().media.begin()->value->path;
    REQUIRE(fs::exists(own));
    fs::remove(own);
    a->files.openPath(file);
    a.frame();
    CHECK(a->arrange().lanes().stats().missing == 1);
    const auto version = a->app->head().version;
    a->dialogs.onShow = [&](const auto&, auto done) {
        done(std::vector<fs::path>{a.scratch.path});
    };
    a.click("file.opened.find");
    a.click("file.locate.folder");
    while (a->files.locate.running()) a.frame();
    a.frame();
    CHECK(fs::exists(own));
    CHECK(a->app->head().version == version);
    CHECK(a->arrange().lanes().stats().missing == 0);
    CHECK(a.note() == "Found 1 audio file, which plays again.");
}
