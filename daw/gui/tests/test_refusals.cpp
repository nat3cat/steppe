// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A key or an action that finds nothing to act on changes nothing, and the status line says what
// it needs.
#include <doctest/doctest.h>

#include <string>
#include <utility>
#include <vector>

#include "app_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/views/launcher.h"

using namespace supple;

namespace {

using Needs = std::vector<std::pair<const char*, const char*>>;

model::Id id(const std::string& text) { return *model::Id::parse(text); }

// The track Keys with one MIDI item (two seconds of the song), the scenes A, B and C with a clip
// in A, and a volume and a pan curve.
struct Song : gui::test::WholeApp {
    Song() : WholeApp("refusals") {
        if (!*this) return;
        exec("track.add", R"({"name":"Keys"})");
        exec("item.add", R"({"track":"tr_1","bar":1,"notation":"1: C4:q r:*"})");
        for (const char* scene : {"A", "B", "C"})
            exec("scene.add", R"({"name":")" + std::string(scene) + "\"}");
        exec("clip.add", R"({"track":"tr_1","scene":"sc_1","notation":"1: C4:w"})");
        for (const char* param : {"volume", "pan"})
            exec("env.add", R"({"track":"tr_1","param":")" + std::string(param) +
                                R"(","points":[{"beat":0,"value":0},{"beat":1,"value":-3}]})");
    }
    const model::Session& head() { return gui->app->head(); }
    // Runs each action, which says what it needs and changes nothing.
    void refuses(const Needs& actions) {
        const auto before = head().version;
        for (const auto& [action, needs] : actions) {
            CAPTURE(action);
            gui->notices.say("");
            gui->actions.invoke(action);
            frame();
            CHECK_MESSAGE(note().ends_with(needs), note());
        }
        CHECK(head().version == before);
    }
    std::size_t points(const char* env) { return head().envelopes.find(id(env))->points.size(); }
};

}  // namespace

TEST_CASE("the arrange view's commands say what they need where nothing is selected or copied") {
    Song a;
    if (!a) return;
    a.refuses({{"ui.item.copy", "select items first"},
               {"ui.item.cut", "select items first"},
               {"ui.item.paste", "no items are copied"},
               {"ui.item.duplicate", "select items first"},
               {"edit.delete", "select items first"},
               {"item.split:playhead", "select items first"},
               {"ui.item.split-zero", "select items first"},
               {"ui.item.heal", "select the items on both sides of a split first"},
               {"ui.item.consolidate", "select items first"},
               {"ui.item.takes", "select items first"},
               {"ui.item.cancel", "nothing runs in the background"},
               {"ui.env.points.copy", "select automation points first"},
               {"ui.env.points.cut", "select automation points first"},
               {"ui.env.points.delete", "select automation points first"},
               {"ui.env.points.paste", "no automation points are copied"},
               {"ui.region.add", "draw a loop range on the ruler first"},
               {"ui.marker.next", "No marker or region starts after the playhead"},
               {"ui.marker.prev", "No marker or region starts before the playhead"}});
    // The playhead is elsewhere.
    a.exec("transport.seek", R"({"seconds":60})");
    a->gestures().select({id("it_1")});
    a.refuses({{"item.split:playhead", "the playhead is not inside a selected item"},
               {"ui.item.split-zero", "the playhead is not inside a selected audio item"}});
    // The keys go where the actions do.
    a.key("S");
    CHECK(a.note().ends_with("the playhead is not inside a selected item"));
}

TEST_CASE("copied automation points without a lane to go to are asked for one") {
    Song a;
    if (!a) return;
    auto& gestures = a->gestures();
    const auto copy = [&](const views::ItemGestures::PointSelection& points) {
        gestures.selectPoints(points, id("en_1"));
        a->selection.focusEnvelope(true);
        a.key("Ctrl+C");
        // A press beside the lanes leaves them.
        gestures.clearPoints();
        a->selection.focusEnvelope(false);
        a.exec("transport.seek", R"({"seconds":4})");
    };
    const auto volume = a.head().envelopes.find(id("en_1"))->points;
    const auto pan = a.head().envelopes.find(id("en_2"))->points;
    SUBCASE("one lane's") {
        copy({{id("en_1"), volume}});
        a.refuses({{"ui.item.paste", "select an automation lane for the copied points"},
                   {"ui.env.points.paste", "select an automation lane for the copied points"}});
        gestures.selectPoints({}, id("en_2"));
        a->selection.focusEnvelope(true);
        a.key("Ctrl+V");
        CHECK(a.points("en_1") == 2);
        CHECK(a.points("en_2") == 4);
    }
    SUBCASE("those of several know theirs") {
        copy({{id("en_1"), volume}, {id("en_2"), pan}});
        a.key("Ctrl+V");
        CHECK(a.points("en_1") == 4);
        CHECK(a.points("en_2") == 4);
    }
}

TEST_CASE("the launcher's keys say what they need in an empty cell") {
    Song a;
    if (!a) return;
    a->gestures().select({id("it_1")});  // it was selected before, and isn't meant
    a->arrange().selectCell({id("tr_1"), id("sc_2")});
    a.refuses({{"ui.item.copy", "select clips first"},
               {"ui.item.cut", "select clips first"},
               {"ui.item.duplicate", "select clips first"},
               {"edit.delete", "select clips first"},
               {"ui.item.paste", "no clips are copied"}});
}

TEST_CASE("the launcher's Ctrl+D copies the selected clips into the next empty cells") {
    Song a;
    if (!a) return;
    const auto clips = [&](const std::string& scene) {
        const auto at = views::LauncherGrid(a.head()).clip(id("tr_1"), id(scene));
        return at ? a.head().clips.find(*at)->name : "none";
    };
    a.exec("clip.set", R"({"clip":"cl_1","name":"Verse"})");
    a.exec("scene.add", R"({"name":"D"})");
    a.exec("clip.add", R"({"track":"tr_1","scene":"sc_2","name":"Hook"})");
    a->gestures().select({id("it_1")});
    a->arrange().selectClips({id("cl_1"), id("cl_2")});
    a.key("Ctrl+D");
    CHECK(clips("sc_3") == "Verse");
    CHECK(clips("sc_4") == "Hook");
    CHECK(a.head().items.size() == 1);
    CHECK(a->selection.clips().size() == 2);
    CHECK_FALSE(a->selection.hasClip(id("cl_1")));
    // No cell is left: none is copied. One step takes both back.
    a.refuses({{"ui.item.duplicate", "no empty cell after this clip"}});
    a.exec("history.undo");
    CHECK(a.head().clips.size() == 2);
}

TEST_CASE("the piano roll's commands say what they need") {
    Song a;
    if (!a) return;
    const auto edits = [](const char* needs) {
        return Needs{{"ui.midi.notes.delete", needs},    {"ui.midi.notes.copy", needs},
                     {"ui.midi.notes.cut", needs},       {"ui.midi.notes.duplicate", needs},
                     {"ui.midi.notes.up", needs},        {"ui.midi.notes.down", needs},
                     {"ui.midi.notes.octave_up", needs}, {"ui.midi.notes.octave_down", needs},
                     {"ui.midi.notes.degree_up", needs}, {"ui.midi.notes.degree_down", needs},
                     {"ui.midi.notes.earlier", needs},   {"ui.midi.notes.later", needs}};
    };
    const auto open = [&](const char* what) { REQUIRE(a->midi.open(what)); };
    SUBCASE("without an item") {
        a.refuses(edits("open a MIDI item or clip first"));
        a.refuses({{"ui.midi.quantize", "open a MIDI item or clip first"},
                   {"ui.midi.notes.paste", "open a MIDI item or clip first"},
                   {"ui.midi.notes.select_all", "open a MIDI item or clip first"},
                   {"ui.midi.pressure", "open a MIDI item or clip first"}});
        a.exec("item.remove", R"({"item":"it_1"})");
        a.exec("clip.remove", R"({"clip":"cl_1"})");
        a.refuses({{"ui.midi.toggle", "there is no MIDI item or clip"}});
    }
    SUBCASE("without notes selected or copied") {
        open("it_1");
        a.refuses(edits("select notes first"));
        a.refuses({{"ui.midi.notes.paste", "no notes are copied"}});
        // The list beside the notes has controls to delete too.
        a.click("midi.list.toggle");
        a.refuses({{"ui.midi.notes.delete", "select notes or controls first"}});
    }
    SUBCASE("over an audio clip") {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(1, std::vector<float>(4800, 0.5f));
        const auto file = a.scratch.path / "tone.wav";
        REQUIRE(audio::writeWav(file, sound));
        a.exec("clip.add",
               R"({"track":"tr_1","scene":"sc_2","audio_file":")" + file.generic_string() + "\"}");
        open("cl_2");
        a.refuses(edits("an audio clip has no notes"));
        a.refuses({{"ui.midi.quantize", "an audio clip has no notes"},
                   {"ui.midi.notes.paste", "an audio clip has no notes"},
                   {"ui.midi.pressure", "an audio clip has no notes"}});
    }
}
