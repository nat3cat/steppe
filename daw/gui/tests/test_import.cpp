// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files that come into a project: what a MIDI file of several parts asks, and
// where a file lands that is dropped on the launcher, a strip or beside both.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <supple/test/smf_files.h>

#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/ui/forms.h"
#include "supple/ui/scroll_view.h"
#include "supple/views/launcher.h"

using namespace supple;
using gui::test::WholeApp;
namespace fs = std::filesystem;

namespace {

struct Rig : WholeApp {
    Rig() : WholeApp("import") {
        if (!*this) return;
        REQUIRE(writeFileAtomic(band, smf_files::band()));
        for (const char* name : {"verse.wav", "chorus.wav", "bridge.wav"}) {
            audio::AudioData tone;
            tone.sampleRate = 48000;
            tone.channels.assign(1, std::vector<float>(24000, 0.25f));
            REQUIRE(audio::writeWav(scratch.path / name, tone));
        }
    }
    gui::Application& app() { return **this; }
    const model::Session& song() { return app().app->head(); }
    void finish() {
        frame();
        while (!app().audioEdit.underway().empty()) frame();
        frame();
    }
    fs::path file(const char* name) const { return scratch.path / name; }
    // As a file manager drops them.
    void drop(const std::vector<fs::path>& files, ui::Point at) {
        std::vector<std::string> names;
        for (const fs::path& each : files) names.push_back(each.string());
        const float scale = app().mainWindow.window->inputScale();
        SDL_Event e{};
        e.type = SDL_EVENT_DROP_FILE;
        e.drop.x = at.x * scale;
        e.drop.y = at.y * scale;
        for (const std::string& name : names) {
            e.drop.data = name.c_str();
            app().loop.onEvent(e);
        }
        e = {};
        e.type = SDL_EVENT_DROP_COMPLETE;
        app().loop.onEvent(e);
        finish();
    }
    std::string text(const char* id) {
        const auto* node = dynamic_cast<const ui::TextBlock*>(app().root.find(id));
        return node ? node->text() : std::string();
    }
    // "Keys: 0, 4; Bass: 0": the channels with where their items begin.
    std::string items() {
        std::string out;
        for (const auto& track : song().tracks) {
            if (track.value->type != model::StripType::Channel) continue;
            std::string at;
            for (const auto& item : song().items)
                if (item.value->track == track.id)
                    at += (at.empty() ? " " : ", ") +
                          std::to_string(static_cast<int>(item.value->position));
            out += (out.empty() ? "" : "; ") + track.value->name + ":" + at;
        }
        return out;
    }
    std::string clips() {
        std::string out;
        for (const auto& clip : song().clips)
            out += (out.empty() ? "" : ", ") + clip.value->track.str() + "/" +
                   clip.value->scene.str() + " " + clip.value->name;
        return out;
    }
    ui::Point cell(std::size_t row, std::size_t column) {
        const ui::Rect r = app().arrange().launcherPane().cellRect(row, column);
        return {r.x + r.w / 2, r.y + r.h - 8};
    }
    fs::path band = scratch.path / "band.mid";
};

}  // namespace

TEST_CASE("a MIDI file of several parts asks once: a track for each, with its tempo, or one") {
    Rig a;
    if (!a) return;
    a->files.import({a.band});
    a.frame();
    const std::string asked = a.text("file.import.text");
    CHECK(asked ==
          "It holds 2 parts: Bass, Drums.\n"
          "Its tempo is 93 BPM in 3/4, with changes. The project's is 120 BPM in 4/4.");
    const auto* tempo = dynamic_cast<const ui::Checkbox*>(a->root.find("file.import.tempo"));
    REQUIRE(tempo);
    CHECK(tempo->checked());  // nobody has set the project's
    gui::test::snapshot(a->root, "import-parts.png");
    CHECK(a.song().items.empty());

    SUBCASE("a track for each part") {
        a.click("file.import.parts");
        a.finish();
        CHECK(a.items() == "Bass: 0; Drums: 0");
        CHECK(a.song().timeMap->bpmAt(0) == doctest::Approx(93).epsilon(1e-6));
        CHECK(a.song().timeMap->meterAt(1).numerator == 3);
        CHECK(a.note() == "Imported band.mid");
        a.exec("history.undo");
        CHECK(a.items() == "");
        CHECK(a.song().timeMap->bpmAt(0) == 120);
        // Later in the song its tempo is no longer offered.
        a.exec("track.add", R"({"name":"Keys"})");
        a.exec("item.add", R"({"track":"tr_3","bar":1,"notation":"1: C4:w"})");
        a->files.import({a.band});
        a.frame();
        CHECK_FALSE(a->root.find("file.import.tempo"));
        a.click("file.import.parts");
        a.finish();
        CHECK(a.items() == "Keys: 0; Bass: 0; Drums: 0");
        CHECK(a.note() ==
              "Imported band.mid. The file's tempo (93 BPM) is not applied: its notes follow the "
              "project's tempo. The file's metre (3/4) is not applied: the bars stay the "
              "project's");
    }
    SUBCASE("one track, in the project's tempo") {
        a.click("file.import.tempo");
        a.click("file.import.one");
        a.finish();
        CHECK(a.items() == "band: 0");
        CHECK(a.song().timeMap->bpmAt(0) == 120);
    }
    SUBCASE("closing the question imports nothing") {
        a.key("Escape");
        a.finish();
        CHECK(a.items() == "");
        CHECK(a.note() == "Import cancelled");
    }
}

TEST_CASE("a MIDI file with nothing to choose is imported without a question") {
    Rig a;
    if (!a) return;
    using smf_files::Track;
    REQUIRE(writeFileAtomic(a.band, smf_files::file({Track("Bass").note(0, 1, 40)})));
    a->files.import({a.band});
    CHECK_FALSE(a->root.popupOpen());
    a.finish();
    CHECK(a.items() == "band: 0");
}
