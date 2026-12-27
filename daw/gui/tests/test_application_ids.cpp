// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A merge gives objects other ids, and others theirs, while a window, a field, a prompt or a
// clipboard holds on to one: what follows is about the object it was begun for.
#include <doctest/doctest.h>

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app_fixture.h"
#include "midi/midi_event_list.h"
#include "rack/rack_tabs.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/views/launcher.h"
#include "ui_driver.h"

namespace {

using namespace supple;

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
    std::string plugin;
    Renumbering f([&](Renumbering& r) {
        const auto listed = r.a.exec("plugin.list", R"({"filter":"Hickory"})");
        plugin = json::text(json::items(listed, "plugins").front(), "id");
        r.a.exec("fx.add", R"({"track":"tr_2","plugin":")" + plugin + "\"}");
    });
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
        r.a.exec("track.add", R"({"type":"buss","name":"Room"})");
        const auto send = r.a.exec("route.add", R"({"from":"tr_2","to":"tr_3"})")["id"];
        r.a.exec("env.add", R"({"route":")" + send.asString() +
                                R"(","param":"volume",)"
                                R"("points":[{"beat":0,"value":-3},{"beat":4,"value":-9}]})");
        r.a.exec("env.add", R"({"track":"tr_2","param":"pan",)"
                            R"("points":[{"beat":0,"value":10},{"beat":4,"value":20}]})");
    });
    if (!f) return;
    const auto items = [&](model::Id track) {
        return std::ranges::count_if(f.head().items,
                                     [&](const auto& e) { return e.value->track == track; });
    };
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
    CHECK(items(id("tr_2")) == 1);
    CHECK(items(f.now("tr_2")) == 2);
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
    gestures.copyPoints();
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
