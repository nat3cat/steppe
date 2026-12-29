// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A merge gives objects other ids, and others theirs, while a window, a field, a prompt or a
// clipboard holds on to one: what follows is about the object it was begun for.
#include <doctest/doctest.h>

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "midi/midi_event_list.h"
#include "mixer/strip_learn.h"
#include "rack/rack_space.h"
#include "rack/rack_tabs.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/json/get.h"
#include "supple/test/result.h"
#include "supple/test/smf_files.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/views/launcher.h"
#include "ui_driver.h"

namespace {

using namespace supple;
namespace fs = std::filesystem;
using Paths = std::vector<fs::path>;

model::Id id(const std::string& text) { return *model::Id::parse(text); }

// The track Keys on main and the track Idea on the branch, and what is on them, have the same ids.
// The branch has main's in its history already, so main takes over its line when it takes the
// branch over: Keys and all that is on it get other ids, and Idea's things have those. The branch
// "other" has nothing of either.
struct Renumbering : gui::test::UiDriver {
    gui::test::WholeApp a{"ids", 1500, 1200};
    json::Value renumbered;
    ui::Root* hand = nullptr;

    explicit Renumbering(const std::function<void(Renumbering&)>& more = {}) {
        if (!a) return;
        hand = &a->root;
        a.exec("track.add", R"({"name":"Both"})");
        a.exec("scene.add", R"({"name":"Both"})");
        a.exec("branch.create", R"({"name":"other","switch":false})");
        a.exec("branch.create", R"({"name":"idea"})");
        fill("Idea", more);
        a.exec("branch.switch", R"({"name":"main"})");
        fill("Keys", more);
        a.exec("branch.merge", R"({"from":"main","into":"idea"})");
    }
    explicit operator bool() const { return static_cast<bool>(a); }

    void merge() { renumbered = a.exec("branch.merge", R"({"from":"idea"})")["renumbered"]; }
    // As a client's command or a click in the history does it: no window has heard of it yet.
    json::Value unheard(const std::string& command, json::Value args) {
        return requireValue(a->dispatcher.execute(
            {command, std::move(args), {cmd::Origin::Type::Test, "ids", {}}}));
    }
    void mergeUnheard() {
        renumbered = unheard("branch.merge", json::Value::object({{"from", "idea"}}))["renumbered"];
    }
    // What the object that was called so when the branches were made is called now.
    model::Id now(const std::string& was) const {
        const auto* to = renumbered.find(was);
        REQUIRE_MESSAGE(to, was);
        return id(to->asString());
    }
    const model::Session& head() const { return a->app->head(); }
    const std::string& trackName(model::Id track) const { return head().tracks.find(track)->name; }

    template <class Field>
    Field& field(ui::Node* node) {
        auto* found = dynamic_cast<Field*>(node);
        REQUIRE(found);
        return *found;
    }
    // Types over what a field shows, without leaving it.
    void type(ui::Root& root, ui::Node* node, const std::string& text) {
        root.focus(&field<ui::TextField>(node));
        root.key(SDLK_A, ui::kCtrl);
        root.text(text);
    }
    ui::Root& openRack() {
        a->racks.open(id("rk_1"));
        a.frame();
        hand = &a->rackPanel.root();
        hand->frame(false);
        return *hand;
    }
    void enter(ui::Root& root) {
        root.key(SDLK_RETURN);
        a.frame();
    }
    // The launcher's clip on Keys.
    ui::Point clip() {
        const auto scenes = views::scenesInOrder(head());
        const auto column = std::ranges::find(scenes, id("sc_2")) - scenes.begin();
        const auto& rows = a->arrange().trackLayout().rows();
        const auto row =
            std::ranges::find(rows, id("tr_2"), &views::TrackRow::track) - rows.begin();
        return centre(views::LauncherPane::bodyRect(a->arrange().launcherPane().cellRect(
            static_cast<std::size_t>(row), static_cast<std::size_t>(column))));
    }
    // Until what the item edits and imports started in the background is there.
    void finish() {
        a.frame();
        while (!a->audioEdit.underway().empty()) a.frame();
        a.frame();
    }
    // The items on a track.
    int items(model::Id track) const {
        return static_cast<int>(std::ranges::count_if(
            head().items, [&](const auto& e) { return e.value->track == track; }));
    }
    // An audio file that one of the items plays, beside the project.
    static fs::path tone(const fs::path& at, float level) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(1, std::vector<float>(24000, level));
        for (std::size_t i = 0; i < 24000; i += 6000)  // hits to find
            std::fill_n(sound.channels[0].begin() + static_cast<std::ptrdiff_t>(i), 200, 0.9f);
        REQUIRE(audio::writeWav(at, sound));
        return at;
    }
    // The buss Room, and a send to it from the track that the branch adds: sd_2, as the rack
    // has the first.
    static void addSend(Renumbering& r) {
        r.a.exec("track.add", R"({"type":"buss","name":"Room"})");
        REQUIRE(r.a.exec("route.add", R"({"from":"tr_2","to":"tr_3"})")["id"].asString() == "sd_2");
    }
#ifdef SUPPLE_GUI_TEST_STOCK_PLUGINS
    static void addHickory(Renumbering& r) {
        const auto listed = r.a.exec("plugin.list", R"({"filter":"Hickory"})");
        r.a.exec("fx.add", R"({"track":"tr_2","plugin":")" +
                               json::text(json::items(listed, "plugins").front(), "id") + "\"}");
    }
#endif
    // What a menu's row called so does.
    void pick(ui::Root& root, const std::string& menu, const std::string& label) {
        const ui::Node* open = root.find(menu);
        REQUIRE_MESSAGE(open, menu);
        const auto& rows = ui::menuItems(*open);
        const auto row = std::ranges::find(rows, label, &ui::MenuItem::label);
        REQUIRE_MESSAGE(row != rows.end(), label);
        const auto run = row->run;
        root.closePopups();
        run();
        a.frame();
    }

  protected:
    ui::Root& handRoot() override { return *hand; }
    void afterAction() override {
        a.frame();
        hand->frame(false);  // a floating window has a root of its own
    }

  private:
    void fill(const std::string& name, const std::function<void(Renumbering&)>& more) {
        a.exec("track.add", R"({"name":")" + name + "\"}");
        a.exec("item.add", R"({"track":"tr_2","bar":1,"notation":"1: C4:q E4:q G4:h"})");
        a.exec("scene.add", R"({"name":")" + name + "\"}");
        a.exec("clip.add", R"({"track":"tr_2","scene":"sc_2","name":")" + name + "\"}");
        a.exec("marker.add", R"({"pos":8,"name":")" + name + "\"}");
        a.exec("rack.add", R"({"track":"tr_2"})");
        a.exec("module.add", R"({"rack":"rk_1","type":"lfo"})");
        if (more) more(*this);
    }
};

}  // namespace

TEST_CASE("typing in the inspector goes on when a merge gives its track another id") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    f.a->side.show("inspector");
    f.a->selection.selectTracks({id("tr_2")});
    f.a.frame();

    SUBCASE("in a field") {
        auto& name = f.field<ui::TextField>(&f.a.node("inspector.track.name"));
        f.type(root, &name, "Grand");
        f.merge();
        CHECK(f.trackName(f.now("tr_2")) == "Keys");  // not entered yet
        CHECK(root.focused() == &name);
        CHECK(name.text() == "Grand");
        f.enter(root);
        CHECK(f.trackName(f.now("tr_2")) == "Grand");
    }
    SUBCASE("in the notes") {
        auto& notes = f.field<ui::TextArea>(&f.a.node("inspector.track.notes"));
        root.focus(&notes);
        root.text("the good piano");
        f.merge();
        CHECK(root.focused() == &notes);
        root.key(SDLK_RETURN, ui::kCtrl);
        f.a.frame();
        CHECK(f.head().tracks.find(f.now("tr_2"))->notes == "the good piano");
    }
    CHECK(f.trackName(id("tr_2")) == "Idea");
    CHECK(f.head().tracks.find(id("tr_2"))->notes.empty());
}

TEST_CASE("a track's name being typed stays with the track that gets another id or row") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    const auto names = [&](const std::string& keys) {
        CHECK(f.trackName(id("tr_2")) == "Idea");
        CHECK(f.trackName(f.now("tr_2")) == keys);
    };
    SUBCASE("in the track panel") {
        auto& tcp = f.a->arrange().tcpPanel();
        REQUIRE(tcp.rename(id("tr_2")));
        root.key(SDLK_A, ui::kCtrl);
        root.text("Grand");
        SUBCASE("in its row") {}
        SUBCASE("in the row below, as a track was added above") {
            f.a.exec("track.add", R"({"name":"First","index":0})");
        }
        f.merge();
        names("Keys");
        auto& field = f.field<ui::TextField>(tcp.controlNode(f.now("tr_2"), "rename"));
        CHECK(field.visible);
        CHECK(root.focused() == &field);
        CHECK(field.text() == "Grand");
        f.enter(root);
        names("Grand");
    }
    SUBCASE("in the mixer") {
        f.a->mixer.setVisible(true);
        f.a.frame();
        const auto name = f.centre(&f.a.node("mixer.name.tr_2"));
        f.click(name);
        f.click(name, {.clicks = 2});
        root.key(SDLK_A, ui::kCtrl);
        root.text("Grand");
        f.merge();
        names("Keys");
        auto& field = f.field<ui::TextField>(&f.a.node("mixer.rename." + f.now("tr_2").str()));
        CHECK(field.visible);
        CHECK(root.focused() == &field);
        CHECK(field.text() == "Grand");
        f.enter(root);
        names("Grand");
    }
}

#ifdef SUPPLE_GUI_TEST_STOCK_PLUGINS
TEST_CASE("a parameter's value being typed goes to the effect that gets another id") {
    Renumbering f(Renumbering::addHickory);
    if (!f) return;
    const auto gain = [&](model::Id fx) {
        const auto& patch = f.head().fx.find(fx)->patch;
        const auto* params = patch ? patch->find("params") : nullptr;
        const auto* value = params ? params->find("gain") : nullptr;
        return value ? std::optional(value->asDouble()) : std::nullopt;
    };
    REQUIRE(f.a->fx.open(id("tr_2")));
    f.a->fx.select(id("fx_1"));
    f.a->fx.showParamsTab();
    f.a.frame();
    auto& root = f.a->fxPanel.root();
    const auto before = gain(id("fx_1"));
    f.type(root, root.find("fx.param.text.gain"), "-6");
    f.merge();
    CHECK(gain(id("fx_1")) == before);
    CHECK(gain(f.now("fx_1")) == before);
    f.enter(root);
    CHECK(gain(id("fx_1")) == before);
    CHECK(gain(f.now("fx_1")) == doctest::Approx(-6));
}
#endif

TEST_CASE("the MIDI editor writes what is being typed to the item that gets another id") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    REQUIRE(f.a->midi.open("it_1"));
    f.a.frame();
    const auto notes = [&](model::Id item) {
        return f.a.exec("midi.notes", R"({"item":")" + item.str() + "\"}")["notes"];
    };
    // Both items hold the same notes: nothing but the id tells them apart.
    const json::Value before = notes(id("it_1"));
    SUBCASE("as notation") {
        root.focus(f.a->midi.notation());
        root.key(SDLK_A, ui::kCtrl);
        root.text("1: D4:w");
        f.merge();
        CHECK(notes(id("it_1")) == before);
        CHECK(root.focused() == f.a->midi.notation());
        CHECK(f.a->midi.notation()->text() == "1: D4:w");
        root.key(SDLK_RETURN, ui::kCtrl);
        root.focus(nullptr);
        f.a.frame();
        CHECK(notes(f.now("it_1")).size() == 1);
    }
    SUBCASE("in the event list") {
        f.a.click("midi.list.toggle");
        const auto rows = f.a.node("midi.list.rows").bounds();
        f.click({rows.x + 30, rows.y + 8}, {.clicks = 2});
        auto& cell = f.field<ui::TextField>(&f.a.node("midi.list.edit"));
        REQUIRE(cell.visible);
        root.key(SDLK_A, ui::kCtrl);
        const std::string second = f.a->midi.eventList()->rowText(1)[0];
        root.text(second);
        f.merge();
        CHECK(notes(id("it_1")) == before);
        CHECK(cell.visible);
        CHECK(cell.text() == second);
        f.enter(root);
        CHECK(notes(f.now("it_1")) != before);
    }
    CHECK(notes(id("it_1")) == before);
}

TEST_CASE("a prompt open over a merge asks about the object it was opened for") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    auto& view = f.a->arrange();
    const auto answer = [&](ui::Root& where, const std::string& prompt) {
        REQUIRE_MESSAGE(where.find(prompt), prompt);
        where.key(SDLK_A, ui::kCtrl);
        where.text("Grand");
        f.merge();
        REQUIRE_MESSAGE(where.find(prompt), prompt);  // what was typed isn't thrown away
        f.enter(where);
        CHECK_FALSE(where.find(prompt));
    };
    SUBCASE("a marker's name") {
        const auto& s = f.head();
        const ui::Rect ruler = view.ruler().bounds();
        const ui::Point flag{view.xAt(s.timeMap->secondsAt(8)) + 3,
                             ruler.bottom() - view.rulerRows().marker / 2};
        f.rightClick(flag);
        f.pick(root, "ruler.menu", "Rename marker…");
        answer(root, "ruler-name");
        CHECK(f.head().markers.find(f.now("mk_1"))->name == "Grand");
        CHECK(f.head().markers.find(id("mk_1"))->name == "Idea");
    }
    SUBCASE("a clip's name") {
        view.setLauncherShown(true);
        f.a.frame();
        f.rightClick(f.clip());
        f.pick(root, "launcher.clip.menu", "Rename…");
        answer(root, "launcher-name");
        CHECK(f.head().clips.find(f.now("cl_1"))->name == "Grand");
        CHECK(f.head().clips.find(id("cl_1"))->name == "Idea");
    }
    SUBCASE("a module's name") {
        auto& racks = f.openRack();
        f.rightClick(*f.a->racks.space()->bodyAt(id("mo_1")));
        f.pick(racks, "rack.module.menu", "Rename…");
        answer(racks, "rack.rename");
        CHECK(f.head().modules.find(f.now("mo_1"))->label == "Grand");
        CHECK(f.head().modules.find(id("mo_1"))->label.empty());
    }
    SUBCASE("a rack's name") {
        auto& racks = f.openRack();
        const auto& tabs = f.field<gui::RackTabs>(racks.find("rack.tabs"));
        f.rightClick(f.centre(*tabs.tabRect(id("rk_1"))));
        f.pick(racks, "rack.tab.menu", "Rename…");
        answer(racks, "rack.tab.rename");
        CHECK(f.head().racks.find(f.now("rk_1"))->name == "Grand");
        CHECK(f.head().racks.find(id("rk_1"))->name != "Grand");
    }
}

TEST_CASE("a preset's name that is taken stays while a merge gives its rack another id") {
    // The rack of Keys has a module more than Idea's.
    Renumbering f([filled = 0](Renumbering& r) mutable {
        if (++filled == 2) r.a.exec("module.add", R"({"rack":"rk_1","type":"lfo"})");
    });
    if (!f) return;
    auto& racks = f.openRack();
    f.a.exec("rack.preset.save", R"({"rack":"rk_1","name":"Grand","modules":["mo_1"]})");
    const auto modules = [&] {
        const auto listed = f.a.exec("rack.preset.list", R"({"factory":false})");
        return json::integer(json::items(listed, "presets").front(), "modules");
    };
    REQUIRE(modules() == 1);
    const auto typed = [&] {
        const auto* field = dynamic_cast<ui::TextField*>(racks.find("rack.preset.name"));
        return field ? field->text() : "no field";
    };
    f.a->racks.savePreset(std::nullopt);
    racks.key(SDLK_A, ui::kCtrl);
    racks.text("Grand");
    f.enter(racks);
    REQUIRE(racks.find("rack.preset.replace"));
    SUBCASE("which ends the question, asked again of the rack by its id then") {
        f.merge();
        CHECK_FALSE(racks.find("rack.preset.replace"));
        CHECK(typed() == "Grand");
        f.enter(racks);
        racks.key(SDLK_HOME);  // Replace
        f.enter(racks);
        CHECK(modules() == 3);  // with its Out
        CHECK(typed() == "no field");
    }
    SUBCASE("and when the answer is no") {
        racks.key(SDLK_ESCAPE);
        CHECK_FALSE(racks.find("rack.preset.replace"));
        CHECK(typed() == "Grand");
        racks.key(SDLK_END);
        racks.text(" 2");
        f.enter(racks);
        CHECK(typed() == "no field");
        CHECK(modules() == 1);
        CHECK(json::items(f.a.exec("rack.preset.list", R"({"factory":false})"), "presets").size() ==
              2);
    }
}

TEST_CASE("a prompt about an object that isn't here any more says so and writes nothing") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    auto& view = f.a->arrange();
    view.setLauncherShown(true);
    f.a.frame();
    f.rightClick(f.clip());
    f.pick(root, "launcher.clip.menu", "Rename…");
    root.text("Grand");
    // Where something else is called cl_1.
    f.a.exec("branch.switch", R"({"name":"other"})");
    f.a.exec("track.add", R"({"name":"Bells"})");
    f.a.exec("clip.add", R"({"track":"tr_2","scene":"sc_1","name":"Bells"})");
    const auto steps = f.head().version;
    REQUIRE(root.find("launcher-name"));
    f.enter(root);
    CHECK_FALSE(root.find("launcher-name"));
    CHECK(f.head().version == steps);
    CHECK(f.head().clips.find(id("cl_1"))->name == "Bells");
    CHECK(f.a.note() == views::Selection::kNotHere);
}

TEST_CASE("menus and drags about objects end when a merge gives them other ids") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    SUBCASE("a track's menu") {
        f.rightClick(f.centre(f.a->arrange().tcpPanel().controlNode(id("tr_2"), "name")));
        REQUIRE(root.popupOpen());
        f.merge();
        CHECK_FALSE(root.popupOpen());
    }
    SUBCASE("a menu in the middle of the window") {
        f.a->selection.selectTracks({id("tr_2")});
        f.a->actions.invoke("ui.track.channels");
        f.a.frame();
        REQUIRE(root.find("track.channels.tr_2"));
        f.merge();
        CHECK_FALSE(root.popupOpen());
    }
    SUBCASE("an item in hand") {
        auto& view = f.a->arrange();
        const auto item = [&](model::Id it) { return f.head().items.find(it)->position; };
        const auto row = view.tcpPanel().rowNode(id("tr_2"))->bounds();
        const ui::Point from{view.xAtBeat(1), row.y + row.h / 2};
        f.hold(from, {view.xAtBeat(9), from.y});
        f.merge();
        f.pointer(Renumbering::Pointer::Up, {view.xAtBeat(9), from.y});
        f.a.frame();
        CHECK(item(id("it_1")) == 0);
        CHECK(item(f.now("it_1")) == 0);
    }
}

TEST_CASE("a cut or copied launcher clip is pasted by the id it has by then") {
    Renumbering f;
    if (!f) return;
    f.a->arrange().setLauncherShown(true);
    f.a.frame();
    f.click(f.clip());
    REQUIRE(f.a->selection.clips() == std::vector{id("cl_1")});
    bool cut = false;
    SUBCASE("cut") { cut = true; }
    SUBCASE("copied") {}
    CAPTURE(cut);
    f.a->actions.invoke(cut ? "ui.item.cut" : "ui.item.copy");
    f.merge();
    const auto track = f.now("tr_2");
    const auto clips = f.head().clips.size();
    f.a->arrange().selectCell({track, id("sc_1")});
    f.a->actions.invoke("ui.item.paste");
    f.a.frame();
    const auto pasted = views::LauncherGrid(f.head()).clip(track, id("sc_1"));
    REQUIRE(pasted);
    CHECK(f.head().clips.find(*pasted)->name == "Keys");
    CHECK((*pasted == f.now("cl_1")) == cut);
    CHECK(f.head().clips.size() == clips + (cut ? 0 : 1));
    CHECK(f.head().clips.find(id("cl_1"))->track == id("tr_2"));
    CHECK(f.head().clips.find(id("cl_1"))->scene != id("sc_1"));
}

TEST_CASE("a copied item and its automation are pasted onto the track that got another id") {
    Renumbering f([](Renumbering& r) {
        Renumbering::addSend(r);
        r.a.exec("env.add", R"({"route":"sd_2","param":"volume",)"
                            R"("points":[{"beat":0,"value":-3},{"beat":4,"value":-9}]})");
        r.a.exec("env.add", R"({"track":"tr_2","param":"pan",)"
                            R"("points":[{"beat":0,"value":10},{"beat":4,"value":20}]})");
    });
    if (!f) return;
    const auto points = [&](model::Id env) { return f.head().envelopes.find(env)->points.size(); };
    f.a->selection.selectItems({id("it_1")});
    f.a.frame();
    f.a->actions.invoke("ui.item.copy");
    f.merge();
    const auto idea = std::pair(points(id("en_1")), points(id("en_2")));
    const auto keys = std::pair(points(f.now("en_1")), points(f.now("en_2")));
    f.a->selection.selectItems({});
    SUBCASE("where it was") { f.a->selection.selectTracks({}); }
    SUBCASE("on its track, selected") { f.a->selection.selectTracks({f.now("tr_2")}); }
    REQUIRE(f.a->gestures().paste(8, f.a->selection.tracks().empty()
                                         ? std::nullopt
                                         : std::optional(f.a->selection.tracks().front())));
    f.a.frame();
    CHECK(f.items(id("tr_2")) == 1);
    CHECK(f.items(f.now("tr_2")) == 2);
    CHECK(std::pair(points(id("en_1")), points(id("en_2"))) == idea);
    CHECK(points(f.now("en_1")) > keys.first);
    CHECK(points(f.now("en_2")) > keys.second);
}

TEST_CASE("copied automation points go back to their own envelopes only") {
    Renumbering f([](Renumbering& r) {
        for (const char* param : {"volume", "pan"})
            r.a.exec("env.add", R"({"track":"tr_2","param":")" + std::string(param) +
                                    R"(","points":[{"beat":0,"value":0},{"beat":1,"value":1}]})");
    });
    if (!f) return;
    const auto points = [&](model::Id env) { return f.head().envelopes.find(env)->points.size(); };
    auto& gestures = f.a->gestures();
    views::ItemGestures::PointSelection both;
    for (const char* env : {"en_1", "en_2"})
        both[id(env)] = f.head().envelopes.find(id(env))->points;
    gestures.selectPoints(both, id("en_1"));
    REQUIRE(gestures.copyPoints());
    SUBCASE("which got other ids") {
        f.merge();
        REQUIRE(gestures.pastePoints(8));
        f.a.frame();
        for (const char* env : {"en_1", "en_2"}) {
            CHECK(points(id(env)) == 2);
            CHECK(points(f.now(env)) == 4);
        }
    }
    SUBCASE("and not to those of another project") {
        f.a.exec("project.new");
        f.a.exec("track.add", R"({"name":"New"})");
        for (const char* param : {"volume", "pan"})
            f.a.exec("env.add", R"({"track":"tr_1","param":")" + std::string(param) +
                                    R"(","points":[{"beat":0,"value":0}]})");
        const auto before = f.head().version;
        CHECK_FALSE(gestures.pastePoints(8));
        CHECK(f.head().version == before);
        CHECK(points(id("en_1")) == 1);
    }
}

TEST_CASE("MIDI learn binds the control that it was opened for") {
    bool bound = false;
    SUBCASE("as the first") {}
    SUBCASE("and removes that one's") { bound = true; }
    CAPTURE(bound);
    const auto already = [&](Renumbering& r) {
        if (!bound) return;
        const std::string midi = R"(,"midi":{"kind":"cc","channel":1,"number":7}})";
        r.a.exec("track.learn.set", R"({"track":"tr_2","param":"volume")" + midi);
        r.a.exec("module.learn.set", R"({"module":"mo_1","param":"level")" + midi);
    };
    Renumbering f(already);
    if (!f) return;
    ui::Root* where = &f.a->root;
    const auto answer = [&] {
        REQUIRE(where->find("learn"));
        engine::EngineApp::ControlEvent knob;
        knob.midi.bytes[0] = 0xb0;
        knob.midi.bytes[1] = 21;
        knob.midi.bytes[2] = 64;
        f.a->actions.controls().hear({knob});
        f.merge();
        where->frame(false);
        REQUIRE(where->find("learn"));
        REQUIRE(where->click(bound ? "learn.remove" : "learn.ok"));
        f.a.frame();
    };
    // The controllers of what had the id and of what has it now.
    const auto check = [&](const auto& objects, const std::string& was) {
        CHECK(objects.find(id(was))->learn.size() == (bound ? 1 : 0));
        CHECK(objects.find(f.now(was))->learn.size() == (bound ? 0 : 1));
    };
    SUBCASE("a strip's fader") {
        gui::openStripLearn(*where, f.a->actions, {{id("tr_2")}, "volume"});
        answer();
        check(f.head().tracks, "tr_2");
    }
    SUBCASE("a rack's knob") {
        where = &f.openRack();
        const auto level = f.a->racks.space()->controlAt(id("mo_1"), "level");
        REQUIRE(level);
        f.rightClick(*level);
        f.pick(*where, "rack.param.menu", bound ? "MIDI learn… (CC 7 · ch 1)" : "MIDI learn…");
        answer();
        check(f.head().modules, "mo_1");
    }
}

TEST_CASE("MIDI learn leaves what has the id of a control that isn't here alone") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    gui::openStripLearn(root, f.a->actions, {{id("tr_2")}, "volume"});
    engine::EngineApp::ControlEvent knob;
    knob.midi.bytes[0] = 0xb0;
    knob.midi.bytes[1] = 21;
    f.a->actions.controls().hear({knob});
    f.a.exec("branch.switch", R"({"name":"other"})");
    f.a.exec("track.add", R"({"name":"Bells"})");
    REQUIRE(root.click("learn.ok"));
    CHECK(f.head().tracks.find(id("tr_2"))->learn.empty());
    CHECK(f.a.note() == views::Selection::kNotHere);
}

#ifdef SUPPLE_GUI_TEST_STOCK_PLUGINS
TEST_CASE("the FX window's MIDI learn and an open plug-in browser go to what they were for") {
    Renumbering f(Renumbering::addHickory);
    if (!f) return;
    SUBCASE("a parameter's MIDI button") {
        REQUIRE(f.a->fx.open(id("tr_2")));
        f.a->fx.select(id("fx_1"));
        f.a->fx.showParamsTab();
        f.a.frame();
        auto& root = f.a->fxPanel.root();
        root.frame(false);
        REQUIRE(root.click("fx.param.learn.gain"));
        engine::EngineApp::ControlEvent knob;
        knob.midi.bytes[0] = 0xb0;
        knob.midi.bytes[1] = 21;
        f.a->actions.controls().hear({knob});
        f.merge();
        REQUIRE(root.click("learn.ok"));
        CHECK(f.head().fx.find(id("fx_1"))->learn.empty());
        CHECK(f.head().fx.find(f.now("fx_1"))->learn.size() == 1);
    }
    SUBCASE("the browser of a strip's +") {
        auto& root = f.a->root;
        const auto effects = [&](model::Id track) {
            return f.head().tracks.find(track)->chain.size();
        };
        const auto before = effects(id("tr_2"));
        REQUIRE(f.a->fx.openToAdd(f.a->selection, "tr_2"));
        f.a.frame();
        root.text("Hickory");
        SUBCASE("whose track got another id") {
            f.merge();
            REQUIRE(root.find("browser.search"));
            f.enter(root);
            CHECK(effects(id("tr_2")) == before);
            CHECK(effects(f.now("tr_2")) == before + 1);
        }
        SUBCASE("whose track isn't here") {
            f.a.exec("branch.switch", R"({"name":"other"})");
            f.a.exec("track.add", R"({"name":"Bells"})");
            const auto steps = f.head().version;
            f.enter(root);
            CHECK(f.head().version == steps);
            CHECK(f.a.note() == views::Selection::kNotHere);
        }
    }
}
#endif

TEST_CASE("what an import asks about goes to the track and the scene that it was for") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    const fs::path band = f.a.scratch.path / "band.mid";
    REQUIRE(writeFileAtomic(band, smf_files::band()));
    std::optional<Error> refused;
    bool ended = false;
    const auto hear = [&](const Status& status) {
        ended = true;
        if (!status) refused = status.error();
    };
    const auto clips = [&](model::Id track) {
        return std::ranges::count_if(f.head().clips,
                                     [&](const auto& e) { return e.value->track == track; });
    };
    SUBCASE("onto a track") {
        f.a->gestures().onImport({band}, id("tr_2"), 4, hear);
        REQUIRE(root.find("file.import"));
        SUBCASE("which got another id") {
            f.merge();
            REQUIRE(root.click("file.import.one"));
            f.finish();
            CHECK(ended);
            CHECK_FALSE(refused);
            CHECK(f.items(id("tr_2")) == 1);
            CHECK(f.items(f.now("tr_2")) == 2);
        }
        SUBCASE("which isn't here") {
            f.a.exec("branch.switch", R"({"name":"other"})");
            f.a.exec("track.add", R"({"name":"Bells"})");
            REQUIRE(root.click("file.import.one"));
            f.finish();
            CHECK(ended);
            REQUIRE(refused);
            CHECK(refused->message == views::Selection::kNotHere);
            CHECK(f.head().items.empty());
        }
    }
    SUBCASE("into the launcher") {
        f.a.exec("clip.remove", R"({"clip":"cl_1"})");
        f.a->gestures().onImportClips({band}, id("tr_2"), id("sc_2"), hear);
        REQUIRE(root.find("file.import"));
        f.merge();
        REQUIRE(root.click("file.import.one"));
        f.finish();
        CHECK(ended);
        CHECK_FALSE(refused);
        CHECK(clips(id("tr_2")) == 1);
        REQUIRE(clips(f.now("tr_2")) == 1);
        CHECK(views::LauncherGrid(f.head()).clip(f.now("tr_2"), f.now("sc_2")));
    }
}

TEST_CASE("the file chosen for an export gets the item that it was asked for") {
    Renumbering f;
    if (!f) return;
    f.a.exec("midi.write", R"({"item":"it_1","notation":"1: D4:w"})");
    std::function<void(Result<Paths>)> answer;
    f.a->dialogs.onShow = [&](const auto&, auto done) { answer = done; };
    f.a->gestures().onExport(id("it_1"));
    REQUIRE(answer);
    const fs::path to = f.a.scratch.path / "chosen.mid", expected = f.a.scratch.path / "keys.mid";
    SUBCASE("under another id") {
        f.merge();
        answer(Paths{to});
        f.finish();
        f.a.exec("item.export", json::writeCompact(json::Value::object(
                                    {{"item", f.now("it_1").str()}, {"path", expected.string()}})));
        CHECK(requireValue(readFile(to)) == requireValue(readFile(expected)));
    }
    SUBCASE("which isn't here") {
        f.a.exec("branch.switch", R"({"name":"other"})");
        f.a.exec("track.add", R"({"name":"Bells"})");
        f.a.exec("item.add", R"({"track":"tr_2","bar":1,"notation":"1: G4:w"})");
        answer(Paths{to});
        f.finish();
        CHECK_FALSE(fs::exists(to));
        CHECK(f.a.note() == views::Selection::kNotHere);
    }
}

TEST_CASE("Lay out scenes lays out the scenes that it lists") {
    Renumbering f;
    if (!f) return;
    auto& root = f.a->root;
    f.a->arrange().setLauncherShown(true);
    f.a.frame();
    const auto scenes = views::scenesInOrder(f.head());
    const auto column =
        static_cast<std::size_t>(std::ranges::find(scenes, id("sc_2")) - scenes.begin());
    f.rightClick(f.centre(f.a->arrange().launcherHeader().sceneRect(column)));
    f.pick(root, "launcher.scene.menu", "Lay out scenes…");
    for (std::size_t i = 0; i < scenes.size(); ++i)
        if (i != column) root.click("launcher.layout.use." + std::to_string(i));
    SUBCASE("under other ids") {
        f.merge();
        REQUIRE(root.click("launcher.layout.run"));
        f.a.frame();
        CHECK_FALSE(root.find("launcher.layout"));
        CHECK(f.items(id("tr_2")) == 1);
        CHECK(f.items(f.now("tr_2")) == 2);
    }
    SUBCASE("but not another that has the id of one") {
        f.a.exec("branch.switch", R"({"name":"other"})");
        f.a.exec("scene.add", R"({"name":"Bells"})");
        f.a.exec("track.add", R"({"name":"Bells"})");
        f.a.exec("clip.add", R"({"track":"tr_2","scene":"sc_2","name":"Bells"})");
        const auto steps = f.head().version;
        REQUIRE(root.click("launcher.layout.run"));
        f.a.frame();
        CHECK(f.head().version == steps);
        REQUIRE(root.find("launcher.layout"));
        CHECK(root.find("launcher.layout.status")->valueText() == "Keys isn't here any more");
    }
}

TEST_CASE("the audio file being looked for is the one that was missing") {
    Renumbering f([](Renumbering& r) {
        r.a->app->setCopyImportedMedia(false);
        const bool keys = r.head().tracks.find(id("tr_2"))->name == "Keys";
        const auto file = Renumbering::tone(r.a.scratch.path / (keys ? "keys.wav" : "idea.wav"),
                                            keys ? 0.1f : 0.2f);
        r.a.exec("item.add",
                 json::writeCompact(json::Value::object(
                     {{"track", "tr_2"}, {"position", 8}, {"audio_file", file.string()}})));
    });
    if (!f) return;
    auto& root = f.a->root;
    const fs::path folder = f.a.scratch.path, moved = folder / "moved";
    fs::create_directories(moved);
    f.a.exec(
        "project.save",
        json::writeCompact(json::Value::object({{"path", (folder / "Song.steppe").string()}})));
    for (const char* name : {"keys.wav", "idea.wav"}) fs::rename(folder / name, moved / name);
    const auto source = [&] {
        for (const auto& e : f.head().media)
            if (e.value->path.ends_with("keys.wav")) return e.id;
        FAIL("no media");
        return model::Id{};
    }();
    std::function<void(Result<Paths>)> answer;
    f.a->dialogs.onShow = [&](const auto&, auto done) { answer = done; };
    f.a->files.locate.chooseFile(source);
    REQUIRE(answer);
    const auto look = [&](const fs::path& file) {
        answer(Paths{file});
        f.a.frame();
        while (f.a->files.locate.running()) f.a.frame();
        f.a.frame();
    };
    SUBCASE("when the file is chosen") {
        f.merge();
        const auto idea = f.head().media.find(source)->path;
        look(moved / "keys.wav");
        CHECK_FALSE(root.find("file.locate"));
        CHECK(f.a.note().starts_with("Found 1 audio file"));
        CHECK(f.head().media.find(source)->path == idea);
    }
    SUBCASE("when another recording is taken for it") {
        look(Renumbering::tone(moved / "other.wav", 0.3f));
        REQUIRE(root.find("file.locate.use"));
        f.merge();
        const auto idea = f.head().media.find(source)->path;
        REQUIRE(root.click("file.locate.use"));
        f.a.frame();
        while (f.a->files.locate.running()) f.a.frame();
        f.a.frame();
        CHECK(f.a.note().starts_with("Found 1 audio file"));
        CHECK(f.head().media.find(source)->path == idea);
    }
}

TEST_CASE("the render dialog's tracks, regions and matrix stay those that were chosen") {
    Renumbering f([](Renumbering& r) {
        r.a.exec("region.add", R"({"start":0,"end":4,"name":"One"})");
        r.a.exec("region.add", R"({"start":4,"end":8,"name":"Two"})");
    });
    if (!f) return;
    auto& root = f.a->root;
    auto& render = f.a->render;
    render.open();
    const auto check = [&](const std::string& list, const std::string& one) {
        auto& boxes = f.field<ui::Checklist>(root.find(list));
        boxes.setChecked({one});
        boxes.onChange({one});
        f.a.frame();
    };
    const auto checked = [&](const std::string& list) {
        return f.field<ui::Checklist>(root.find(list)).checked();
    };
    const auto only = [&](const std::string& was) {
        return std::vector<std::string>{f.now(was).str()};
    };
    const auto one = [&](const std::string& was) {
        json::Value list = json::Value::array();
        list.push_back(f.now(was).str());
        return list;
    };
    SUBCASE("stems") {
        render.setSource(gui::RenderDialog::Source::Stems);
        check("render.stems.tracks", "tr_2");
        f.type(root, root.find("render.pattern"), "Take {track}");
        f.merge();
        CHECK(render.pattern() == "Take {track}");  // which was being typed
        CHECK(render.renderArguments()["stems"]["tracks"] == one("tr_2"));
        CHECK(checked("render.stems.tracks") == only("tr_2"));
    }
    SUBCASE("regions") {
        render.setSource(gui::RenderDialog::Source::Regions);
        check("render.regions.list", "rg_1");
        f.merge();
        CHECK(render.renderArguments()["regions"] == one("rg_1"));
        CHECK(checked("render.regions.list") == only("rg_1"));
    }
    SUBCASE("the matrix, open") {
        render.setSource(gui::RenderDialog::Source::Regions);
        f.a.frame();
        REQUIRE(root.click("render.matrix"));
        f.a.frame();
        REQUIRE(root.click("render.matrix.rg_1.tr_2"));
        f.merge();
        REQUIRE(root.find("render.matrix.panel"));
        const auto cell = [&](const std::string& region) {
            return "render.matrix." + f.now(region).str() + "." + f.now("tr_2").str();
        };
        CHECK(f.field<ui::Checkbox>(root.find(cell("rg_1"))).checked());
        CHECK_FALSE(f.field<ui::Checkbox>(root.find("render.matrix.rg_1.tr_2")).checked());
        REQUIRE(root.click(cell("rg_2")));
        json::Value matrix = *render.settings().find("matrix");
        CHECK(matrix.size() == 2);
        CHECK(matrix[f.now("rg_1").str()] == one("tr_2"));
        CHECK(matrix[f.now("rg_2").str()] == one("tr_2"));
        REQUIRE(root.click("render.matrix.close"));
        CHECK(render.isOpen());
    }
    SUBCASE("the cell of the matrix where the keyboard is") {
        render.setSource(gui::RenderDialog::Source::Regions);
        f.a.frame();
        REQUIRE(root.click("render.matrix"));
        f.a.frame();
        for (const auto key : {SDLK_DOWN, SDLK_DOWN, SDLK_HOME}) root.key(key);
        while (!root.find("render.matrix.status")->valueText().ends_with("Keys")) {
            const std::string before = root.find("render.matrix.status")->valueText();
            root.key(SDLK_RIGHT);
            REQUIRE(root.find("render.matrix.status")->valueText() != before);
        }
        f.merge();
        root.key(SDLK_SPACE);
        const json::Value& matrix = *render.settings().find("matrix");
        CHECK(matrix.size() == 1);
        CHECK(*matrix.find(f.now("rg_2").str()) == one("tr_2"));
    }
}

TEST_CASE("the knob of the send touched last moves that send") {
    Renumbering f(Renumbering::addSend);
    if (!f) return;
    auto& controls = f.a->actions.controls();
    gui::ActionControl binding;
    binding.action = "control.route.last";
    binding.control = {model::ControlKind::Cc, 1, 31, ""};
    binding.mode = model::ControlMode::Relative1;
    controls.map().bind(binding);
    controls.touchSend(id("sd_2"), "volume");
    const auto level = [&](model::Id send) { return f.head().routes.find(send)->volumeDb; };
    const double before = level(id("sd_2"));
    f.merge();
    engine::EngineApp::ControlEvent down;
    down.midi.bytes[0] = 0xb0;
    down.midi.bytes[1] = 31;
    down.midi.bytes[2] = 126;  // two steps
    controls.hear({down});
    f.a.frame();
    CHECK(level(id("sd_2")) == before);
    CHECK(level(f.now("sd_2")) < before);
}

TEST_CASE("a controller heard right after a merge moves the track that is selected") {
    Renumbering f;
    if (!f) return;
    auto& controls = f.a->actions.controls();
    gui::ActionControl binding;
    binding.action = "control.track.volume";
    binding.control = {model::ControlKind::Cc, 1, 31, ""};
    binding.mode = model::ControlMode::Relative1;
    controls.map().bind(binding);
    f.a->selection.selectTracks({id("tr_2")});
    f.a.frame();
    f.mergeUnheard();
    const auto level = [&](model::Id track) { return f.head().tracks.find(track)->volumeDb; };
    const double keys = level(f.now("tr_2")), idea = level(id("tr_2"));
    engine::EngineApp::ControlEvent down;
    down.midi.bytes[0] = 0xb0;
    down.midi.bytes[1] = 31;
    down.midi.bytes[2] = 126;  // two steps
    f.a->app->onControl({down});
    f.a.frame();
    CHECK(level(id("tr_2")) == idea);
    CHECK(level(f.now("tr_2")) < keys);
}

TEST_CASE("a click that waited while a merge ran leaves what has its item's id alone") {
    Renumbering f([](Renumbering& r) {
        if (r.trackName(id("tr_2")) == "Keys")
            r.a.exec("item.set", R"({"item":"it_1","position":16})");
    });
    if (!f) return;
    auto& view = f.a->arrange();
    view.setLauncherShown(false);  // it grows by the branch's scene, and the lanes move
    f.a.frame();
    const auto place = [&](const char* item) {
        const auto& it = *f.head().items.find(id(item));
        return Renumbering::centre(
            view.lanes().itemRect(*view.trackLayout().indexOf(it.track), it));
    };
    const ui::Point keys = place("it_1");
    f.click(keys);
    REQUIRE(f.a->selection.items() == std::vector{id("it_1")});
    f.mergeUnheard();
    f.a->loop.beforeInput();
    f.click(keys);  // Idea is there now, and has its item elsewhere
    REQUIRE(place("it_1").x < keys.x);
    CHECK(f.a->selection.items().empty());
}

TEST_CASE("an audio edit that waited for its item's hits leaves another item alone") {
    // The same file on both branches: only the track, and that Idea's hits are known, tell the
    // items apart.
    model::Id audio;
    Renumbering f([&](Renumbering& r) {
        r.a->app->setCopyImportedMedia(false);
        const fs::path file = r.a.scratch.path / "loop.wav";
        const bool idea = !fs::exists(file);
        if (idea) (void)Renumbering::tone(file, 0.1f);
        audio = id(r.a.exec("item.add", json::writeCompact(json::Value::object(
                                            {{"track", "tr_2"},
                                             {"position", 8},
                                             {"audio_file", file.string()}})))["item"]
                       .asString());
        if (!idea) return;
        const auto take = r.head().items.find(audio)->activeTake;
        const auto job = r.a.exec("take.hits.detect", R"({"takes":[")" + take->str() + "\"]}");
        r.a.exec("job.wait", json::writeCompact(job));
    });
    if (!f) return;
    f.a->audioEdit.run({audio}, "slice", .25);
    // The hits are known and the ids others before the window hears of either.
    const json::Value jobs = f.unheard("job.list", json::Value::object())["jobs"];
    REQUIRE(jobs.size() > 0);
    f.unheard("job.wait", json::Value::object({{"job", *jobs.asArray().back().find("job")}}));
    f.mergeUnheard();
    f.finish();
    CHECK(f.items(id("tr_2")) == 2);
    CHECK(f.items(f.now("tr_2")) == 2);
}
