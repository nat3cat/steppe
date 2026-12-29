// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The plug-in browsers and the side panel's browser: plug-ins, chains, files
// and media.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <fstream>
#include <thread>

#include "fx_fixture.h"
#include "generated_media.h"
#include "panels/browser_drag.h"
#include "panels/side_browser.h"
#include "panels/side_panel.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/png.h"
#include "supple/json/write.h"
#include "supple/ui/list.h"
#include "supple/ui/text_field.h"

using namespace supple;

namespace {

using Fixture = gui::test::FxFixture;
using gui::test::ids;

}  // namespace

TEST_CASE("plugin browser refresh after close does not retain destroyed labels") {
    Fixture f;
    if (!f.ok) return;
    f.fx->browser().open([](const std::string&) {});
    f.frame();
    f.fx->browser().close();
    f.fx->browser().refresh();
    f.fx->browser().tick();
    CHECK_FALSE(f.fx->browser().isOpen());
}

TEST_CASE("the plugin browser names the plugin's file and marks a shadowed copy") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    REQUIRE(f.fx->browser().isOpen());
    f.type("Hickory");
    // The detail line names the file the plugin would be loaded from.
    CHECK(f.fx->browser().detail().find("Hickory.clap") != std::string::npos);
    CHECK(f.fx->browser().detail().find("shadowed") == std::string::npos);
    CHECK(f.fx->browser().rowText(0).vendor == "stock");
    // A stock plugin's name does not say what it is; the row does.
    CHECK(f.fx->browser().rowText(0).name == "Hickory (utility)");
    f.key("Escape");

    // A copy of the same plugin earlier on the search path shadows the built
    // one; the browser says which copy wins and which is ignored.
    const std::filesystem::path dup = f.dir / "shadow";
    std::filesystem::create_directories(dup);
    std::filesystem::copy(std::filesystem::path(SUPPLE_SESSION_CLAP_DIR) / "Hickory.clap",
                          dup / "Hickory.clap",
                          std::filesystem::copy_options::overwrite_existing |
                              std::filesystem::copy_options::recursive);
    engine::AppOptions options;
    options.workdir = f.dir / "shadow-work";
    options.pluginPath = {dup, std::filesystem::path(SUPPLE_SESSION_CLAP_DIR)};
    options.identity = host::HostIdentity{gui::test::name(), "Supple Audio", "", "0"};
    auto app = requireValue(engine::EngineApp::create(options));
    auto registry = engine::engineCommands();
    cmd::Dispatcher bus(registry, *app);
    app->attachCommands(bus);
    gui::Notices notices;
    gui::UiCommands commands(*app, bus, notices);
    gui::PluginBrowser browser(commands, *f.root,
                               f.configDir / gui::test::slug() / "favourites.json");
    browser.open([](const std::string&) {});
    auto* search = dynamic_cast<ui::TextField*>(f.uiRoot().find("browser.search"));
    REQUIRE(search);
    f.uiRoot().focus(search);
    f.type("Hickory");
    auto* list = dynamic_cast<ui::List*>(f.uiRoot().find("browser.results"));
    REQUIRE(list);
    bool sawShadowed = false, sawWinner = false;
    std::optional<std::size_t> shadowedRow;
    for (std::size_t i = 0; i < browser.rowCount(); ++i) {
        const auto row = browser.rowText(i);
        if (row.id != "com.suppleaudio.hickory") continue;
        if (row.vendor == "shadowed") {
            sawShadowed = true;
            shadowedRow = i;
        } else {
            sawWinner = true;
        }
    }
    CHECK(sawWinner);
    CHECK(sawShadowed);
    REQUIRE(shadowedRow);
    list->select(*shadowedRow, true);  // as a click or the arrow keys would
    // The shadowed copy is the built one: its own file, and why it is ignored.
    CHECK(browser.detail().find("Hickory.clap") != std::string::npos);
    CHECK(browser.detail().find("shadowed") != std::string::npos);
    // The copy the loader would use is the one earlier on the search path.
    list->select(*shadowedRow == 0 ? 1 : 0, true);
    CHECK(browser.detail().find(std::filesystem::canonical(dup).string()) != std::string::npos);
    browser.close();
}

TEST_CASE("the plugin browser with no track given adds to every selected track") {
    Fixture f;
    if (!f.ok) return;
    const model::Id one = f.addTrack("One"), two = f.addTrack("Two");
    views::Selection selection;
    selection.selectTracks(ids({one.str(), two.str()}));
    const auto before = f.historyCount();
    REQUIRE(f.fx->openToAdd(selection, json::Value()));
    f.frame();
    CHECK(f.uiRoot().find("browser.title")->valueText() == "Add plugin to 2 tracks");
    f.type("Hickory");
    f.key("Return");
    CHECK(f.app->head().tracks.find(one)->chain.size() == 1);
    CHECK(f.app->head().tracks.find(two)->chain.size() == 1);
    CHECK(f.historyCount() == before + 1);
    // A strip's own "+" names its track: only that one.
    REQUIRE(f.fx->openToAdd(selection, json::Value(two.str())));
    f.frame();
    f.type("Hickory");
    f.key("Return");
    CHECK(f.app->head().tracks.find(one)->chain.size() == 1);
    CHECK(f.app->head().tracks.find(two)->chain.size() == 2);
}

TEST_CASE("the side panel's browser adds to the selected tracks, and stays") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id one = f.addTrack("One"), two = f.addTrack("Two");
    gui::SidePanel side(*f.root);
    int shown = 0;
    struct Dragged {
        std::string plugin, name;
        ui::DragPhase phase;
    };
    std::vector<Dragged> dragged;
    auto hear = [&](const std::string& plugin, const std::string& name, ui::DragPhase phase,
                    ui::Point) { dragged.push_back({plugin, name, phase}); };
    side.addTab("browser", "Browser", ui::Icon::Browser, f.fx->buildSideBrowser(f.selection, hear),
                [&](bool on) {
                    if (on) {
                        ++shown;
                        f.fx->sideBrowser().reload();
                    }
                });
    f.root->find("window")->add(side.build());
    side.show("browser");
    f.root->frame(false);
    CHECK(shown == 1);
    auto* search = dynamic_cast<ui::TextField*>(f.root->find("side.browser.plugins.search"));
    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.plugins.results"));
    auto* status = f.root->find("side.browser.plugins.status");
    REQUIRE(search);
    REQUIRE(list);
    REQUIRE(status);
    CHECK(search->visibleInTree());
    // A panel has its own tab and Close: the browser brings no title.
    CHECK_FALSE(f.root->find("side.browser.plugins.title"));
    CHECK_FALSE(f.root->find("side.browser.plugins.close"));
    CHECK(f.fx->sideBrowser().rowCount() > 0);
    // A row says which format it is when it is not CLAP.
    {
        std::size_t vst3 = 0, marked = 0;
        auto listed = requireValue(f.run("plugin.list", json::Value::object()));
        for (const json::Value& p : listed["plugins"].asArray())
            if (const json::Value* format = p.find("format")) vst3 += format->asString() == "vst3";
        for (std::size_t i = 0; i < f.fx->sideBrowser().rowCount(); ++i)
            marked += f.fx->sideBrowser().rowText(i).format == "VST3";
        CHECK(marked == vst3);
    }
    // It fits the panel: nothing is wider than it.
    const ui::Rect panel = f.root->find("side")->bounds();
    for (const char* id : {"side.browser.plugins.search", "side.browser.plugins.results",
                           "side.browser.plugins.footer", "side.browser.plugins.add"}) {
        const ui::Rect r = f.root->find(id)->bounds();
        CHECK_MESSAGE(r.x >= panel.x, id);
        CHECK_MESSAGE(r.right() <= panel.right(), id);
    }

    // Add waits for a chosen row: here it goes to every selected track, so a
    // stray click must not put the list's first plug-in on all of them.
    {
        ui::Node* add = f.root->find("side.browser.plugins.add");
        CHECK_FALSE(list->selected());
        CHECK_FALSE(add->enabled);
        f.selection.selectTracks(ids({one.str(), two.str()}));
        CHECK_FALSE(f.root->click("side.browser.plugins.add"));
        f.root->focus(search);
        f.root->key(SDLK_RETURN, 0);  // Enter in an empty search: nothing either
        f.root->frame(false);
        CHECK(f.app->head().tracks.find(one)->chain.empty());
        CHECK(f.app->head().tracks.find(two)->chain.empty());
        // The arrow keys choose a row from the search, and Add is on.
        f.root->key(SDLK_DOWN, 0);
        f.root->frame(false);
        CHECK(list->selected());
        CHECK(add->enabled);
        f.selection.selectTracks({});
    }

    auto typed = [&](const std::string& text) {
        f.root->focus(search);
        search->setText("");
        f.root->text(text);
        f.root->frame(false);
    };
    // Nothing selected: nothing is added, and the status line says why.
    auto before = f.historyCount();
    typed("Hickory");
    REQUIRE(f.fx->sideBrowser().rowCount() >= 1);
    CHECK(f.fx->sideBrowser().rowText(0).name.find("Hickory") != std::string::npos);
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    CHECK(status->valueText() == "Select a track first");
    CHECK(f.historyCount() == before);

    // One track: Enter adds there; the browser and its search stay.
    f.selection.selectTracks(ids({one.str()}));
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    CHECK(f.app->head().tracks.find(one)->chain.size() == 1);
    CHECK(f.app->head().tracks.find(two)->chain.empty());
    CHECK(status->valueText() == "Added to One");
    CHECK(search->visibleInTree());
    CHECK(search->text() == "Hickory");
    CHECK(f.historyCount() == before + 1);

    // Two tracks: the Add button puts it on both, as one undo step.
    f.selection.selectTracks(ids({one.str(), two.str()}));
    REQUIRE(f.root->click("side.browser.plugins.add"));
    f.root->frame(false);
    CHECK(f.app->head().tracks.find(one)->chain.size() == 2);
    CHECK(f.app->head().tracks.find(two)->chain.size() == 1);
    CHECK(status->valueText() == "Added to 2 tracks");
    CHECK(f.historyCount() == before + 2);
    // A double click on a row adds it too.
    const ui::Rect rows = list->bounds();
    const ui::Point first{rows.x + 20, rows.y + list->rowHeight / 2};
    f.root->pointer({ui::PointerEvent::Type::Down, first, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, first, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Down, first, 1, 2});
    f.root->pointer({ui::PointerEvent::Type::Up, first, 1, 2});
    f.root->frame(false);
    CHECK(f.app->head().tracks.find(one)->chain.size() == 3);
    CHECK(f.app->head().tracks.find(two)->chain.size() == 2);
    CHECK(f.historyCount() == before + 3);

    // A row dragged out is told to the owner with the plugin's id and name;
    // the browser itself adds nothing. The plugin is the one the drag began
    // on, even when the rows change under it.
    before = f.historyCount();
    const std::string plugin = f.fx->sideBrowser().shown().front();
    f.root->pointer({ui::PointerEvent::Type::Down, first, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {first.x - 40, first.y}, 1, 1});
    REQUIRE(dragged.size() == 1);
    CHECK(dragged[0].phase == ui::DragPhase::Begin);
    CHECK(dragged[0].plugin == plugin);
    CHECK(dragged[0].name.find("Hickory") != std::string::npos);
    typed("no such plugin");
    CHECK(f.fx->sideBrowser().rowCount() == 0);
    f.root->pointer({ui::PointerEvent::Type::Move, {first.x - 300, first.y}, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, {first.x - 300, first.y}, 1, 1});
    REQUIRE(dragged.size() == 3);
    CHECK(dragged[2].phase == ui::DragPhase::End);
    CHECK(dragged[2].plugin == plugin);
    CHECK(f.historyCount() == before);
    typed("Hickory");

    // The strip's popup browser opens beside it; each keeps its own search.
    REQUIRE(f.fx->openToAdd(f.selection, json::Value(two.str())));
    f.root->frame(false);
    REQUIRE(f.root->find("browser.search"));
    CHECK(f.root->find("browser.title")->valueText() == "Add plugin to Two");
    f.root->text("Hickory");
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    CHECK_FALSE(f.root->find("browser.search"));  // the popup closed
    CHECK(f.app->head().tracks.find(two)->chain.size() == 3);
    CHECK(f.app->head().tracks.find(one)->chain.size() == 3);
    CHECK(search->text() == "Hickory");

    // A favourite set in one is first in the other when it comes into view.
    typed("");
    const std::string last = f.fx->sideBrowser().shown().back();
    list->select(f.fx->sideBrowser().rowCount() - 1, true);
    REQUIRE(f.root->click("side.browser.plugins.fav"));
    f.root->frame(false);
    CHECK(f.fx->sideBrowser().shown().front() == last);
    side.hide();
    f.root->frame(false);
    CHECK_FALSE(search->visibleInTree());
    side.show("browser");
    f.root->frame(false);
    CHECK(shown == 2);
    CHECK(f.fx->sideBrowser().shown().front() == last);
}

TEST_CASE("the short Browser sidebar preserves a full result in all four catalogues") {
    Fixture f;
    if (!f.ok) return;
    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    auto frame = std::make_unique<ui::Node>("window");
    frame->layout.dir = ui::Layout::Dir::Row;
    frame->add(side.build());
    f.root->setContent(std::move(frame));
    side.setWidth(240);
    side.show("browser");
    // The space left between the transport and status bars at 480x400.
    f.window->setSize(480, 264);
    for (std::string kind : {"plugins", "files", "media", "chains"}) {
        CAPTURE(kind);
        browser.show(kind);
        f.frame();
        auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser." + kind + ".results"));
        REQUIRE(list);
        REQUIRE(list->visibleInTree());
        CHECK(list->bounds().h >= list->rowHeight);
        CHECK(list->bounds().bottom() <= f.root->find("side")->bounds().bottom());
    }
    // After expanding to the default width the two plug-in kinds have room for names again.
    side.setWidth(340);
    browser.show("plugins");
    f.window->setSize(960, 768);
    f.frame();
    for (const std::string part : {"instruments", "effects"}) {
        const auto* tab =
            dynamic_cast<ui::TabButton*>(f.root->find("side.browser.plugins.filter." + part));
        REQUIRE(tab);
        CHECK_FALSE(tab->iconOnly);
    }
    f.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("the side panel's browser has kinds: saved FX chains go on tracks by Add or by a drag") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id source = f.addTrack("Source"), one = f.addTrack("One"), two = f.addTrack("Two");
    auto chain = [&](const model::Id& track) {
        return f.app->head().tracks.find(track)->chain.size();
    };
    gui::BrowserDrag drag(*f.root);
    // The test's drop target: anything left of x = 100 is track Two.
    model::Id target = two;
    drag.addTracks([&](ui::Point p) -> std::optional<gui::TrackTarget> {
        if (p.x >= 100) return std::nullopt;
        return gui::TrackTarget{target, {0, 0, 100, 400}};
    });
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    f.root->frame(false);
    auto inView = [&](const char* id) {
        const ui::Node* n = f.root->find(id);
        return n && n->visibleInTree();
    };
    auto text = [&](const char* id) { return f.root->find(id)->valueText(); };

    // Plug-ins first; a click on the row's second quarter shows Chains.
    CHECK(browser.kind() == "plugins");
    CHECK(text("side.browser.kinds") == "Plug-ins");
    CHECK(inView("side.browser.plugins.search"));
    CHECK_FALSE(inView("side.browser.chains.search"));
    const ui::Rect kinds = f.root->find("side.browser.kinds")->bounds();
    auto pick = [&](float part) {
        const ui::Point at{kinds.x + kinds.w * part, kinds.y + kinds.h / 2};
        f.root->pointer({ui::PointerEvent::Type::Down, at, 1});
        f.root->pointer({ui::PointerEvent::Type::Up, at, 1});
        f.root->frame(false);
    };
    f.root->focus(f.root->find("side.browser.plugins.search"));
    pick(0.375f);
    CHECK(browser.kind() == "chains");
    CHECK(text("side.browser.kinds") == "Chains");
    CHECK(inView("side.browser.chains.search"));
    CHECK_FALSE(inView("side.browser.plugins.search"));
    // The page that left gave up the keyboard.
    CHECK(f.root->focused() != f.root->find("side.browser.plugins.search"));
    // Nothing saved: the page says where chains come from.
    CHECK(browser.page("chains").rowCount() == 0);
    REQUIRE(inView("side.browser.chains.empty"));
    CHECK(text("side.browser.chains.empty").find("Save chain") != std::string::npos);

    // Two chains saved from a track: listed by name with their size, when
    // the page next comes into view.
    REQUIRE(f.run("fx.add", f.args({{"track", source.str()}, {"plugin", f.pluginId("Hickory")}})));
    REQUIRE(f.run("fx.chain.save", f.args({{"track", source.str()}, {"name", "Clean"}})));
    REQUIRE(f.run("fx.add", f.args({{"track", source.str()}, {"plugin", f.pluginId("Hickory")}})));
    REQUIRE(f.run("fx.chain.save", f.args({{"track", source.str()}, {"name", "Vocal bus"}})));
    CHECK(browser.page("chains").rowCount() == 0);  // not read while nothing asked
    pick(0.125f);
    pick(0.375f);
    REQUIRE(browser.page("chains").rowCount() == 2);
    CHECK_FALSE(inView("side.browser.chains.empty"));
    CHECK(browser.page("chains").row(0).name == "Clean");
    CHECK(browser.page("chains").row(0).detail == "1 effect");
    CHECK(browser.page("chains").row(1).name == "Vocal bus");
    CHECK(browser.page("chains").row(1).detail == "2 effects");
    // Add waits for a chosen row: nothing loads onto the selected tracks
    // from a click on it, or from Enter in an empty search.
    {
        ui::Node* add = f.root->find("side.browser.chains.add");
        CHECK_FALSE(add->enabled);
        f.selection.selectTracks(ids({one.str(), two.str()}));
        const auto steps = f.historyCount();
        CHECK_FALSE(f.root->click("side.browser.chains.add"));
        browser.focusSearch();
        f.root->key(SDLK_RETURN, 0);
        f.root->frame(false);
        CHECK(f.historyCount() == steps);
        f.root->key(SDLK_DOWN, 0);  // the arrow keys choose a row
        f.root->frame(false);
        CHECK(add->enabled);
        f.selection.selectTracks({});
    }

    // The search narrows by name; nothing found says so.
    browser.focusSearch();
    CHECK(f.root->focused() == f.root->find("side.browser.chains.search"));
    f.root->text("voc");
    f.root->frame(false);
    REQUIRE(browser.page("chains").rowCount() == 1);
    CHECK(browser.page("chains").row(0).name == "Vocal bus");
    // Enter with nothing selected: nothing loads.
    auto before = f.historyCount();
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    CHECK(text("side.browser.chains.status") == "Select a track first");
    CHECK(f.historyCount() == before);
    // One track: Enter appends the chain there.
    f.selection.selectTracks(ids({one.str()}));
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    CHECK(chain(one) == 2);
    CHECK(text("side.browser.chains.status") == "Loaded onto One");
    CHECK(f.historyCount() == before + 1);
    // Two tracks: Add loads it onto both as one undo step.
    f.selection.selectTracks(ids({one.str(), two.str()}));
    REQUIRE(f.root->click("side.browser.chains.add"));
    f.root->frame(false);
    CHECK(chain(one) == 4);
    CHECK(chain(two) == 2);
    CHECK(text("side.browser.chains.status") == "Loaded onto 2 tracks");
    CHECK(f.historyCount() == before + 2);
    REQUIRE(f.run("history.undo", json::Value::object()));
    CHECK(chain(one) == 2);
    CHECK(chain(two) == 0);

    // A row dragged onto a track loads the chain on that track only,
    // whatever is selected; released elsewhere it does nothing.
    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.chains.results"));
    REQUIRE(list);
    const ui::Point row{list->bounds().x + 20, list->bounds().y + list->rowHeight / 2};
    before = f.historyCount();
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {row.x - 30, row.y}, 1});
    CHECK(drag.view().active);
    CHECK(drag.view().label == "Vocal bus");
    CHECK_FALSE(drag.view().track);
    // Still over the Browser it came from, the pointer is the move cursor:
    // its own place refuses nothing.
    f.root->pointer({ui::PointerEvent::Type::Move, {row.x + 8, row.y}, 1});
    CHECK_FALSE(drag.view().track);
    CHECK(f.root->cursor() == ui::Cursor::Move);
    f.root->pointer({ui::PointerEvent::Type::Move, {50, 50}, 1});
    REQUIRE(drag.view().track);
    CHECK(*drag.view().track == two);
    f.root->pointer({ui::PointerEvent::Type::Up, {50, 50}, 1});
    f.root->frame(false);
    CHECK_FALSE(drag.view().active);
    CHECK(chain(two) == 2);
    CHECK(chain(one) == 2);
    CHECK(text("side.browser.chains.status") == "Loaded onto Two");
    CHECK(f.historyCount() == before + 1);
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {row.x - 30, row.y}, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, {row.x - 30, row.y}, 1});
    f.root->frame(false);
    CHECK(f.historyCount() == before + 1);
    f.snapshot("side-browser-chains.png");

    // A search that finds nothing, then the kinds from the keyboard.
    browser.focusSearch();
    f.root->text("zzz");
    f.root->frame(false);
    CHECK(browser.page("chains").rowCount() == 0);
    CHECK(text("side.browser.chains.empty") == "No chain matches.");
    f.root->focus(f.root->find("side.browser.kinds"));
    f.root->key(SDLK_LEFT, 0);
    f.root->frame(false);
    CHECK(browser.kind() == "plugins");
    f.root->key(SDLK_LEFT, 0);  // already the first
    CHECK(browser.kind() == "plugins");
    f.root->key(SDLK_RIGHT, 0);
    CHECK(browser.kind() == "chains");
    browser.show("no such kind");
    CHECK(browser.kind() == "chains");
    // A plug-in dragged from the Plug-ins page still lands through fx.add.
    browser.show("plugins");
    f.root->frame(false);
    auto* plugins = dynamic_cast<ui::List*>(f.root->find("side.browser.plugins.results"));
    REQUIRE(plugins);
    const ui::Point first{plugins->bounds().x + 20, plugins->bounds().y + plugins->rowHeight / 2};
    const auto chainBefore = f.app->head().tracks.find(two)->chain;
    const auto twoBefore = chainBefore.size();
    f.root->pointer({ui::PointerEvent::Type::Down, first, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {first.x - 30, first.y}, 1});
    CHECK(drag.view().active);
    const std::string dragged = f.fx->sideBrowser().shown().front();
    before = f.historyCount();
    f.root->pointer({ui::PointerEvent::Type::Up, {50, 50}, 1});
    f.root->frame(false);
    REQUIRE(chain(two) == twoBefore + 1);
    // Wherever fx.add puts it: an instrument goes before the effects.
    CHECK(std::ranges::any_of(f.app->head().tracks.find(two)->chain, [&](model::Id id) {
        return std::ranges::count(chainBefore, id) == 0 &&
               f.app->head().fx.find(id)->plugin.id == dragged;
    }));
    CHECK(f.historyCount() == before + 1);
    CHECK(text("side.browser.plugins.status") == "Added to Two");
    // What the command refuses is said there, and nothing changes.
    target = {model::Kind::Track, 999};
    f.root->pointer({ui::PointerEvent::Type::Down, first, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {first.x - 30, first.y}, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, {50, 50}, 1});
    f.root->frame(false);
    CHECK(f.historyCount() == before + 1);
    const std::string said = text("side.browser.plugins.status");
    CHECK(said.find("a removed track") != std::string::npos);
    CHECK(said.find("tr_999") == std::string::npos);
}

TEST_CASE("the side panel's browser calls a track that refuses by its name, never its id") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id keys = f.addTrack("Keys");
    f.addFx(keys, "Hickory");
    f.call(
        "item.add",
        f.args({{"track", keys.str()}, {"position", 0.0}, {"notation", "voice v; 1: c4:q r:*"}}));
    f.call("fx.chain.save", f.args({{"track", keys.str()}, {"name", "Clean"}}));
    f.call("track.freeze", f.args({{"track", keys.str()}}));
    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    f.root->find("window")->add(browser.build());
    browser.setVisible(true);
    f.selection.selectTracks({keys});
    const auto steps = f.historyCount();
    for (const auto& [kind, search] : {std::pair{"chains", "clean"}, {"plugins", "hickory"}}) {
        browser.show(kind);
        f.root->frame(false);
        browser.focusSearch();
        f.root->text(search);
        f.root->frame(false);
        f.root->key(SDLK_RETURN, 0);
        f.root->frame(false);
        const auto* said = f.root->find("side.browser." + std::string(kind) + ".status");
        REQUIRE(said);
        CHECK(said->valueText().starts_with("Keys is frozen"));
        CHECK(said->valueText().find(keys.str()) == std::string::npos);
    }
    CHECK(f.historyCount() == steps);
}

TEST_CASE("the side panel's browser lists a folder's files; a file is added or dragged") {
    Fixture f;
    if (!f.ok) return;
    // A folder with two subfolders, three files that import, one that does
    // not and a hidden one.
    const std::filesystem::path media = f.dir / "media";
    std::filesystem::create_directories(media / "Loops");
    std::filesystem::create_directories(media / "zeta");
    auto touch = [](const std::filesystem::path& file) {
        std::FILE* out = std::fopen(file.string().c_str(), "wb");
        REQUIRE(out);
        std::fclose(out);
    };
    for (const char* name : {"b.wav", "A.flac", "song.MID", "notes.txt", ".hidden.wav"})
        touch(media / name);
    touch(media / "Loops" / "x.mp3");

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    std::vector<std::filesystem::path> added;
    std::vector<std::pair<std::filesystem::path, ui::Point>> dropped;
    bool refuse = false;
    browser.files.add = [&](const std::filesystem::path& file, auto ended) {
        if (refuse) return ended(Error("test.refused", "that file cannot be read"));
        added.push_back(file);
        ended(okStatus());
    };
    // The test's arrangement: anything left of x = 100.
    browser.files.where = [](ui::Point p) -> std::optional<ui::Rect> {
        if (p.x >= 100) return std::nullopt;
        return ui::Rect{0, 0, 100, 400};
    };
    browser.files.drop = [&](const std::filesystem::path& file, ui::Point at, auto ended) {
        dropped.emplace_back(file, at);
        ended(okStatus());
    };
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    REQUIRE(browser.openFolder(media));  // before the page is first shown: it stays there
    browser.show("files");
    f.root->frame(false);
    auto text = [&](const char* id) { return f.root->find(id)->valueText(); };
    auto inView = [&](const char* id) {
        const ui::Node* n = f.root->find(id);
        return n && n->visibleInTree();
    };
    CHECK(text("side.browser.kinds") == "Files");
    REQUIRE(inView("side.browser.files.results"));
    CHECK(browser.folder() == media);
    CHECK(text("side.browser.files.folder") == "media");
    CHECK(text("side.browser.files.path") == media.string());

    // Folders first, then what imports, by name whatever the case.
    auto names = [&] {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < browser.page("files").rowCount(); ++i) {
            const auto row = browser.page("files").row(i);
            out.push_back(row.name + "|" + row.detail);
        }
        return out;
    };
    CHECK(names() == std::vector<std::string>{"Loops|folder", "zeta|folder", "A.flac|FLAC",
                                              "b.wav|WAV", "song.MID|MIDI"});
    CHECK(gui::SideBrowser::importable("take.WAV"));
    CHECK(gui::SideBrowser::importable("a/b/c.midi"));
    CHECK_FALSE(gui::SideBrowser::importable("notes.txt"));
    CHECK_FALSE(gui::SideBrowser::importable("wav"));

    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.files.results"));
    REQUIRE(list);
    auto rowPoint = [&](std::size_t row) {
        return ui::Point{list->bounds().x + 20,
                         list->bounds().y + (static_cast<float>(row) + 0.5f) * list->rowHeight};
    };
    auto doubleClick = [&](std::size_t row) {
        const ui::Point at = rowPoint(row);
        f.root->pointer({ui::PointerEvent::Type::Down, at, 1, 1});
        f.root->pointer({ui::PointerEvent::Type::Up, at, 1, 1});
        f.root->pointer({ui::PointerEvent::Type::Down, at, 1, 2});
        f.root->pointer({ui::PointerEvent::Type::Up, at, 1, 2});
        f.root->frame(false);
    };
    // Add waits for a chosen row; one click chooses it.
    {
        ui::Node* add = f.root->find("side.browser.files.add");
        CHECK_FALSE(list->selected());
        CHECK_FALSE(add->enabled);
        CHECK_FALSE(f.root->click("side.browser.files.add"));
        CHECK(added.empty());
        f.root->pointer({ui::PointerEvent::Type::Down, rowPoint(3), 1, 1});
        f.root->pointer({ui::PointerEvent::Type::Up, rowPoint(3), 1, 1});
        f.root->frame(false);
        CHECK(add->enabled);
        REQUIRE(f.root->click("side.browser.files.add"));
        f.root->frame(false);
        REQUIRE(added.size() == 1);
        CHECK(added[0] == media / "b.wav");
        added.clear();
    }
    // A double click on a folder goes into it; Up comes back.
    doubleClick(0);
    CHECK(browser.folder() == media / "Loops");
    CHECK(text("side.browser.files.folder") == "Loops");
    CHECK(names() == std::vector<std::string>{"x.mp3|MP3"});
    CHECK(added.empty());
    REQUIRE(f.root->click("side.browser.files.up"));
    f.root->frame(false);
    CHECK(browser.folder() == media);
    CHECK(browser.page("files").rowCount() == 5);
    // An empty folder says so.
    doubleClick(1);
    CHECK(browser.folder() == media / "zeta");
    CHECK(browser.page("files").rowCount() == 0);
    REQUIRE(inView("side.browser.files.empty"));
    CHECK(text("side.browser.files.empty") == "No folders and no audio or MIDI files here.");
    REQUIRE(f.root->click("side.browser.files.up"));
    f.root->frame(false);
    CHECK_FALSE(inView("side.browser.files.empty"));

    // The search narrows this folder; Enter adds the file found.
    browser.focusSearch();
    CHECK(f.root->focused() == f.root->find("side.browser.files.search"));
    f.root->text("SONG");
    f.root->frame(false);
    CHECK(names() == std::vector<std::string>{"song.MID|MIDI"});
    f.root->key(SDLK_RETURN, 0);
    f.root->frame(false);
    REQUIRE(added.size() == 1);
    CHECK(added[0] == media / "song.MID");
    CHECK(text("side.browser.files.status") == "Added song.MID");
    // What the import refuses is said, and nothing is claimed.
    refuse = true;
    REQUIRE(f.root->click("side.browser.files.add"));
    f.root->frame(false);
    CHECK(added.size() == 1);
    CHECK(text("side.browser.files.status") == "that file cannot be read");
    refuse = false;
    browser.focusSearch();
    f.root->text("zzz");
    f.root->frame(false);
    CHECK(browser.page("files").rowCount() == 0);
    CHECK(text("side.browser.files.empty") == "Nothing here matches.");
    // Going into a folder starts with an empty search.
    REQUIRE(browser.openFolder(media));
    f.root->frame(false);
    CHECK(text("side.browser.files.search").empty());
    CHECK(browser.page("files").rowCount() == 5);

    // A file drags to where the app says it may land; released there it is
    // dropped at that point, elsewhere nothing happens.
    const ui::Point wav = rowPoint(3);
    f.root->pointer({ui::PointerEvent::Type::Down, wav, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {wav.x - 30, wav.y}, 1});
    CHECK(drag.view().active);
    CHECK(drag.view().label == "b.wav");
    CHECK_FALSE(drag.view().place);
    f.root->pointer({ui::PointerEvent::Type::Move, {60, 70}, 1});
    REQUIRE(drag.view().place);
    CHECK(drag.view().place->w == 100);
    CHECK_FALSE(drag.view().track);
    f.root->pointer({ui::PointerEvent::Type::Up, {61, 71}, 1});
    f.root->frame(false);
    CHECK_FALSE(drag.view().active);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped[0].first == media / "b.wav");
    CHECK(dropped[0].second.x == 61);
    CHECK(dropped[0].second.y == 71);
    CHECK(text("side.browser.files.status") == "Added b.wav");
    f.root->pointer({ui::PointerEvent::Type::Down, wav, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {wav.x - 30, wav.y}, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, {wav.x - 30, wav.y}, 1});
    CHECK(dropped.size() == 1);
    // A folder does not drag.
    const ui::Point folder = rowPoint(0);
    f.root->pointer({ui::PointerEvent::Type::Down, folder, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {60, 70}, 1});
    CHECK_FALSE(drag.view().active);
    f.root->pointer({ui::PointerEvent::Type::Up, {60, 70}, 1});
    CHECK(dropped.size() == 1);
    CHECK(browser.folder() == media);
    f.snapshot("side-browser-files.png");

    // Up from a root lists the roots where there are several (the drives
    // on Windows); one of them opens as a folder does.
    CHECK(f.root->find("side.browser.files.up")->enabled);
    const std::filesystem::path top = media.root_path();
    REQUIRE(browser.openFolder(top));
    f.root->frame(false);
    CHECK(text("side.browser.files.folder") == top.string());  // a root has no name
#if !defined(_WIN32)
    CHECK_FALSE(f.root->find("side.browser.files.up")->enabled);  // one root: nowhere to go
#endif
    browser.files.roots = [&] {
        return std::vector<std::filesystem::path>{media, media / "Loops"};
    };
    REQUIRE(browser.openFolder(top));
    f.root->frame(false);
    CHECK(f.root->find("side.browser.files.up")->enabled);
    REQUIRE(f.root->click("side.browser.files.up"));
    f.root->frame(false);
    CHECK(browser.folder().empty());
    CHECK(text("side.browser.files.folder") == "Computer");
    CHECK_FALSE(f.root->find("side.browser.files.up")->enabled);
    CHECK(names() == std::vector<std::string>{media.string() + "|folder",
                                              (media / "Loops").string() + "|folder"});
    doubleClick(1);
    CHECK(browser.folder() == media / "Loops");
    CHECK(names() == std::vector<std::string>{"x.mp3|MP3"});
    REQUIRE(browser.openFolder(media));
    f.root->frame(false);

    // The path under the list: whole when it fits; a long one loses its
    // start, at a separator, and keeps its last folders.
    const std::filesystem::path deep =
        media / "a-folder-with-a-rather-long-name" / "and-another-one-inside-it";
    std::filesystem::create_directories(deep);
    REQUIRE(browser.openFolder(deep));
    f.root->frame(false);
    CHECK(text("side.browser.files.path") == deep.string());  // what it stands for
    const std::string shownPath = browser.shownPath();
    const std::string ellipsis = "\xE2\x80\xA6";
    REQUIRE(shownPath.size() > ellipsis.size() + 1);
    CHECK(shownPath.rfind(ellipsis, 0) == 0);
    CHECK((shownPath[ellipsis.size()] == '/' || shownPath[ellipsis.size()] == '\\'));
    CHECK(shownPath.size() < deep.string().size());
    const std::string last = "and-another-one-inside-it";
    REQUIRE(shownPath.size() >= last.size());
    CHECK(shownPath.compare(shownPath.size() - last.size(), last.size(), last) == 0);
    CHECK(deep.string().find(shownPath.substr(ellipsis.size())) != std::string::npos);
    browser.files.roots = [] { return std::vector<std::filesystem::path>{"/a", "/b"}; };
    browser.openRoots();
    f.root->frame(false);
    CHECK(browser.shownPath().empty());
    browser.files.roots = [&] {
        return std::vector<std::filesystem::path>{media, media / "Loops"};
    };
    std::filesystem::remove_all(media / "a-folder-with-a-rather-long-name");
    REQUIRE(browser.openFolder(media));
    f.root->frame(false);

    // A folder that cannot be opened: said, and the listing stays.
    CHECK_FALSE(browser.openFolder(media / "gone"));
    CHECK(text("side.browser.files.status").find("Cannot open gone") != std::string::npos);
    CHECK(browser.folder() == media);
    CHECK(browser.page("files").rowCount() == 5);
    // A folder removed while the tab was closed: the page falls back to
    // somewhere that exists when it comes into view again.
    REQUIRE(browser.openFolder(media / "zeta"));
    side.hide();
    std::filesystem::remove_all(media / "zeta");
    side.show("browser");
    f.root->frame(false);
    CHECK(browser.folder() != media / "zeta");
    std::error_code ec;
    CHECK(std::filesystem::is_directory(browser.folder(), ec));
}

// Media: the audio the project already holds, put on a track again without a
// second copy or a second source.
TEST_CASE("the side panel's browser lists the project's media; one is added or dragged") {
    Fixture f;
    if (!f.ok) return;
    // Three files outside the project: twelve seconds, 65 seconds, a third.
    const std::filesystem::path sounds = f.dir / "sounds";
    std::filesystem::create_directories(sounds);
    auto tone = [&](const char* name, int seconds, float level) {
        audio::AudioData audio;
        audio.sampleRate = 8000;
        audio.channels.assign(1,
                              std::vector<float>(static_cast<std::size_t>(8000 * seconds), level));
        REQUIRE(audio::writeWav(sounds / name, audio));
        return sounds / name;
    };
    const auto kick = tone("kick.wav", 12, 0.25f);
    const auto bass = tone("Bass.wav", 65, 0.5f);
    const auto pad = tone("pad.wav", 1, 0.125f);
    const std::string track =
        f.call("track.add", json::parse(R"({"name":"Keys"})").value())["track"].asString();
    auto import = [&](const std::filesystem::path& file, double position) {
        auto add = json::Value::object(
            {{"track", track}, {"audio_file", file.string()}, {"position", position}});
        return f.call("item.add", add);
    };

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    std::vector<std::filesystem::path> added;
    std::vector<std::pair<std::filesystem::path, ui::Point>> dropped;
    bool refuse = false;
    // As the app's hook: the file goes on a track through item.add.
    browser.files.add = [&](const std::filesystem::path& file, auto ended) {
        if (refuse) return ended(Error("test.refused", "that file cannot be read"));
        added.push_back(file);
        (void)import(file, 64.0 * static_cast<double>(added.size()));
        ended(okStatus());
    };
    browser.files.where = [](ui::Point p) -> std::optional<ui::Rect> {
        if (p.x >= 100) return std::nullopt;
        return ui::Rect{0, 0, 100, 400};
    };
    browser.files.drop = [&](const std::filesystem::path& file, ui::Point at, auto ended) {
        dropped.emplace_back(file, at);
        ended(okStatus());
    };
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("media");
    f.root->frame(false);
    auto text = [&](const char* id) { return f.root->find(id)->valueText(); };
    auto names = [&] {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < browser.page("media").rowCount(); ++i) {
            const auto row = browser.page("media").row(i);
            out.push_back(row.name + "|" + row.detail);
        }
        return out;
    };
    auto pass = [&] {  // the loop's
        browser.sync();
        f.root->frame(false);
    };
    CHECK(text("side.browser.kinds") == "Media");
    const ui::Node* results = f.root->find("side.browser.media.results");
    REQUIRE(results);
    REQUIRE(results->visibleInTree());
    CHECK_FALSE(f.root->find("side.browser.files.results")->visibleInTree());

    // A project with no audio: no rows, and Add waits.
    ui::Node* add = f.root->find("side.browser.media.add");
    REQUIRE(add);
    CHECK(browser.page("media").rowCount() == 0);
    CHECK_FALSE(add->enabled);
    const auto* empty = f.root->find("side.browser.media.empty");
    REQUIRE(empty);
    CHECK(empty->visibleInTree());
    CHECK_FALSE(empty->bounds().empty());
    f.snapshot("side-browser-media-empty.png");

    // The project takes in audio: the page in view lists it at the loop's
    // next pass, by name whatever the case, with its format and length.
    (void)import(kick, 0);
    (void)import(bass, 32);
    CHECK(browser.page("media").rowCount() == 0);
    pass();
    CHECK_FALSE(empty->visibleInTree());
    CHECK(names() ==
          std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05", "kick.wav|WAV \u00b7 0:12"});
    REQUIRE(f.app->head().media.size() == 2);

    // Add waits for a chosen row; one click chooses it, and the chosen row
    // stays chosen when the project changes elsewhere.
    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.media.results"));
    REQUIRE(list);
    auto rowPoint = [&](std::size_t row) {
        return ui::Point{list->bounds().x + 20,
                         list->bounds().y + (static_cast<float>(row) + 0.5f) * list->rowHeight};
    };
    CHECK_FALSE(list->selected());
    CHECK_FALSE(f.root->click("side.browser.media.add"));
    CHECK(added.empty());
    f.root->pointer({ui::PointerEvent::Type::Down, rowPoint(1), 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, rowPoint(1), 1, 1});
    f.root->frame(false);
    CHECK(add->enabled);
    (void)f.call("track.add", json::parse(R"({"name":"Other"})").value());
    pass();
    REQUIRE(list->selected());
    CHECK(*list->selected() == 1);
    // A source added that sorts before it: the same source stays chosen.
    (void)import(pad, 48);
    pass();
    CHECK(names() == std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05",
                                              "kick.wav|WAV \u00b7 0:12",
                                              "pad.wav|WAV \u00b7 0:01"});
    REQUIRE(list->selected());
    CHECK(browser.page("media").row(*list->selected()).name == "kick.wav");

    // Add puts the chosen media on a track: the file the source names, so
    // the project gains an item and no second source.
    const std::size_t items = f.app->head().items.size();
    REQUIRE(f.root->click("side.browser.media.add"));
    pass();
    REQUIRE(added.size() == 1);
    CHECK(added[0] == kick);
    CHECK(text("side.browser.media.status") == "Added kick.wav");
    CHECK(f.app->head().items.size() == items + 1);
    CHECK(f.app->head().media.size() == 3);
    f.snapshot("side-browser-media.png");
    // What the import refuses is said, and nothing is claimed.
    refuse = true;
    REQUIRE(f.root->click("side.browser.media.add"));
    f.root->frame(false);
    CHECK(added.size() == 1);
    CHECK(text("side.browser.media.status") == "that file cannot be read");
    refuse = false;

    // The search narrows the list; Enter adds the one found.
    browser.focusSearch();
    CHECK(f.root->focused() == f.root->find("side.browser.media.search"));
    f.root->text("BASS");
    f.root->frame(false);
    CHECK(names() == std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05"});
    f.root->key(SDLK_RETURN, 0);
    pass();
    REQUIRE(added.size() == 2);
    CHECK(added[1] == bass);
    CHECK(f.app->head().media.size() == 3);
    for (int i = 0; i < 4; ++i) f.root->key(SDLK_BACKSPACE, 0);
    f.root->frame(false);
    CHECK(browser.page("media").rowCount() == 3);

    // It drags into the arrangement as a file does.
    const ui::Point row = rowPoint(2);
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1});
    f.root->pointer({ui::PointerEvent::Type::Move, {row.x - 30, row.y}, 1});
    CHECK(drag.view().active);
    CHECK(drag.view().label == "pad.wav");
    CHECK_FALSE(drag.view().place);
    f.root->pointer({ui::PointerEvent::Type::Move, {60, 70}, 1});
    REQUIRE(drag.view().place);
    f.root->pointer({ui::PointerEvent::Type::Up, {61, 71}, 1});
    f.root->frame(false);
    CHECK_FALSE(drag.view().active);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped[0].first == pad);
    CHECK(dropped[0].second.x == 61);
    CHECK(text("side.browser.media.status") == "Added pad.wav");

    // The files are looked for when the page comes into view and when the
    // project's sources change, not at every edit: a file that has gone is
    // said to be missing when the page comes into view again; the others
    // are as they were.
    std::filesystem::remove(pad);
    (void)f.call("track.add", json::parse(R"({"name":"Elsewhere"})").value());
    pass();
    CHECK(names() == std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05",
                                              "kick.wav|WAV \u00b7 0:12",
                                              "pad.wav|WAV \u00b7 0:01"});
    side.hide();
    side.show("browser");
    f.root->frame(false);
    CHECK(names() == std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05",
                                              "kick.wav|WAV \u00b7 0:12", "pad.wav|missing"});
    // It comes back: still "missing" after an edit elsewhere, found again
    // when the project takes in another source, and at an undo of that.
    (void)tone("pad.wav", 1, 0.125f);
    (void)f.call("track.add", json::parse(R"({"name":"Elsewhere"})").value());
    pass();
    CHECK(browser.page("media").row(2).detail == "missing");
    (void)import(tone("hat.wav", 3, 0.25f), 80);
    pass();
    CHECK(names() == std::vector<std::string>{"Bass.wav|WAV \u00b7 1:05", "hat.wav|WAV \u00b7 0:03",
                                              "kick.wav|WAV \u00b7 0:12",
                                              "pad.wav|WAV \u00b7 0:01"});
    (void)f.call("history.undo", json::Value::object());
    pass();
    CHECK(browser.page("media").rowCount() == 3);
    // The other kinds are a click away, and the page comes back as it was.
    browser.show("files");
    f.root->frame(false);
    CHECK_FALSE(results->visibleInTree());
    // On the kinds row Right goes on from Files to Media, the last.
    f.root->focus(f.root->find("side.browser.kinds"));
    f.root->key(SDLK_RIGHT, 0);
    f.root->frame(false);
    CHECK(browser.kind() == "media");
    f.root->key(SDLK_RIGHT, 0);
    CHECK(browser.kind() == "media");
    CHECK(results->visibleInTree());
    CHECK(browser.page("media").rowCount() == 3);
}

// A saved project that copies what it imports names its media relative to
// its media folder: the page finds the file there.
TEST_CASE("the side panel's browser finds a project's own copy of its media") {
    Fixture f;
    if (!f.ok) return;
    f.app->setCopyImportedMedia(true);
    auto save = json::Value::object({{"path", (f.dir / "song" / "song.json").string()}});
    (void)f.call("project.save", save);
    REQUIRE_FALSE(f.app->projectDir().empty());
    audio::AudioData audio;
    audio.sampleRate = 8000;
    audio.channels.assign(1, std::vector<float>(8000 * 3, 0.25f));
    std::filesystem::create_directories(f.dir / "sounds");
    const auto outside = f.dir / "sounds" / "clap.wav";
    REQUIRE(audio::writeWav(outside, audio));
    const std::string track =
        f.call("track.add", json::parse(R"({"name":"Keys"})").value())["track"].asString();
    auto import = [&](const std::filesystem::path& file, double position) {
        auto add = json::Value::object(
            {{"track", track}, {"audio_file", file.string()}, {"position", position}});
        (void)f.call("item.add", add);
    };
    import(outside, 0);
    REQUIRE(f.app->head().media.size() == 1);
    const std::string stored = f.app->head().media.begin()->value->path;
    REQUIRE(std::filesystem::path(stored).is_relative());  // the project's own copy

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    std::vector<std::filesystem::path> added;
    browser.files.add = [&](const std::filesystem::path& file, auto ended) {
        added.push_back(file);
        import(file, 32);
        ended(okStatus());
    };
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("media");
    f.root->frame(false);
    REQUIRE(browser.page("media").rowCount() == 1);
    CHECK(browser.page("media").row(0).name == "clap.wav");
    CHECK(browser.page("media").row(0).detail == "WAV \u00b7 0:03");  // found, not "missing"
    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.media.results"));
    REQUIRE(list);
    const ui::Point row{list->bounds().x + 20, list->bounds().y + 0.5f * list->rowHeight};
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, row, 1, 1});
    f.root->frame(false);
    REQUIRE(f.root->click("side.browser.media.add"));
    REQUIRE(added.size() == 1);
    CHECK(added[0] == f.app->mediaDir() / stored);
    CHECK(added[0] != outside);
    // The copy's bytes are the source's: an item more, and still one source.
    CHECK(f.app->head().media.size() == 1);
    CHECK(f.app->head().items.size() == 2);

    // Saved somewhere else, the project has another media folder: the same
    // sources are found there from the next pass after an edit on.
    const std::filesystem::path was = f.app->mediaDir();
    save["path"] = (f.dir / "elsewhere" / "song.json").string();
    (void)f.call("project.save", save);
    REQUIRE(f.app->mediaDir() != was);
    (void)f.call("track.add", json::parse(R"({"name":"Other"})").value());
    browser.sync();
    f.root->frame(false);
    REQUIRE(browser.page("media").rowCount() == 1);
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, row, 1, 1});
    f.root->frame(false);
    REQUIRE(f.root->click("side.browser.media.add"));
    REQUIRE(added.size() == 2);
    CHECK(added[1] == f.app->mediaDir() / stored);
    CHECK(browser.page("media").row(0).detail ==
          "WAV \u00b7 0:03");  // the save took its copy along
}

TEST_CASE("a recording that plays in the browser goes on when a save moves the project's media") {
    Fixture f(false, Fixture::Bundle::Archived, {}, "unsaved");
    if (!f.ok) return;
    audio::AudioData audio;
    audio.sampleRate = 8000;
    audio.channels.assign(1, std::vector<float>(80 * 8000, 0.25f));
    const auto inMedia = [&] { return f.app->mediaDir() / "Vocal-1.wav"; };
    const std::filesystem::path recorded = inMedia();
    std::filesystem::create_directories(recorded.parent_path());
    REQUIRE(audio::writeWav(recorded, audio));
    auto add = json::Value::object({{"position", 0.0}, {"audio_file", recorded.string()}});
    add["track"] = f.call("track.add", json::parse(R"({"name":"Vocal"})").value())["track"];
    (void)f.call("item.add", add);

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("media");
    f.root->frame(false);
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    const auto pass = [&] {
        f.app->tick();
        while (f.app->audition().status().decoding) {
            std::this_thread::yield();
            f.app->tick();
        }
        browser.sync();
        f.root->frame(false);
    };
    const auto status = [&] { return f.app->audition().status(); };
    const auto button = [&] { return f.root->find("side.browser.media.play")->valueText(); };
    REQUIRE(browser.page("media").rowCount() == 1);
    browser.focusSearch();
    f.root->text("vocal");  // the first row found is chosen
    f.root->frame(false);
    REQUIRE(f.root->click("side.browser.media.play"));
    pass();
    backend.run(40);
    REQUIRE(status().playing);

    // The first save takes the recording out of the unsaved project's folder.
    auto save = json::Value::object({{"path", (f.dir / "song" / "song.json").string()}});
    (void)f.call("project.save", save);
    const std::filesystem::path moved = inMedia();
    REQUIRE(moved != recorded);
    REQUIRE(std::filesystem::exists(moved));
    REQUIRE_FALSE(std::filesystem::exists(recorded));
    pass();
    CHECK(button() == "Stop");
    CHECK(browser.auditioned() == moved);
    CHECK(browser.page("media").row(0).path == moved);
    CHECK(status().playing);
    CHECK(status().position == doctest::Approx(40 * 256 / 48000.0));

    // The bar's places are in the file where it is now.
    const ui::Rect bar = f.root->find("side.browser.media.place")->bounds();
    const ui::Point half{bar.x + bar.w / 2, bar.y + bar.h / 2};
    f.root->pointer({ui::PointerEvent::Type::Down, half, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, half, 1, 1});
    pass();
    CHECK(status().position == doctest::Approx(40).epsilon(0.02));

    // Neither another edit nor a copy of the project elsewhere ends it.
    (void)f.call("track.add", json::parse(R"({"name":"Other"})").value());
    pass();
    CHECK(button() == "Stop");
    save["path"] = (f.dir / "elsewhere" / "song.json").string();
    (void)f.call("project.save", save);
    REQUIRE(inMedia() != moved);
    pass();
    CHECK(status().playing);
    CHECK(button() == "Stop");
    REQUIRE(f.root->click("side.browser.media.play"));
    CHECK_FALSE(status().playing);
}

TEST_CASE("a file played from an unsaved project's folder can be stopped after the first save") {
    Fixture f(false, Fixture::Bundle::Archived, {}, "unsaved");
    if (!f.ok) return;
    audio::AudioData audio;
    audio.sampleRate = 8000;
    audio.channels.assign(1, std::vector<float>(80 * 8000, 0.25f));
    const std::filesystem::path recorded = f.app->mediaDir() / "Vocal-1.wav";
    std::filesystem::create_directories(recorded.parent_path());
    REQUIRE(audio::writeWav(recorded, audio));
    auto add = json::Value::object({{"position", 0.0}, {"audio_file", recorded.string()}});
    add["track"] = f.call("track.add", json::parse(R"({"name":"Vocal"})").value())["track"];
    (void)f.call("item.add", add);

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("files");
    REQUIRE(browser.openFolder(recorded.parent_path()));
    f.root->frame(false);
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    browser.focusSearch();
    f.root->text("vocal");
    f.root->frame(false);
    REQUIRE(f.root->click("side.browser.files.play"));
    do {
        std::this_thread::yield();
        f.app->tick();
    } while (f.app->audition().status().decoding);
    REQUIRE(f.app->audition().status().playing);

    auto save = json::Value::object({{"path", (f.dir / "song" / "song.json").string()}});
    (void)f.call("project.save", save);
    REQUIRE_FALSE(std::filesystem::exists(recorded));
    browser.sync();
    f.root->frame(false);
    CHECK(f.app->audition().status().playing);
    CHECK(f.root->find("side.browser.files.play")->valueText() == "Stop");
    REQUIRE(f.root->click("side.browser.files.play"));
    CHECK_FALSE(f.app->audition().status().playing);
}

// Two projects made by the same steps have the same head version: the page
// tells the projects apart, not only the versions.
TEST_CASE("the side panel's browser lists the opened project's media, not the last one's") {
    Fixture f;
    if (!f.ok) return;
    const std::filesystem::path sounds = f.dir / "sounds";
    std::filesystem::create_directories(sounds);
    auto tone = [&](const char* name, int seconds) {
        audio::AudioData audio;
        audio.sampleRate = 8000;
        audio.channels.assign(1,
                              std::vector<float>(static_cast<std::size_t>(8000 * seconds), 0.25f));
        REQUIRE(audio::writeWav(sounds / name, audio));
        return sounds / name;
    };
    // A project: one track, one audio file on it, saved.
    auto project = [&](const std::filesystem::path& audio, const char* file) {
        json::Value add = json::Value::object();
        add["track"] =
            f.call("track.add", json::parse(R"({"name":"Keys"})").value())["track"].asString();
        add["audio_file"] = audio.string();
        add["position"] = 0.0;
        (void)f.call("item.add", add);
        REQUIRE(f.app->save(f.dir / file));
    };
    project(tone("kick.wav", 2), "one.json");
    REQUIRE(f.app->newProject({}));
    project(tone("snare.wav", 5), "two.json");
    REQUIRE(f.app->open(f.dir / "one.json"));

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("media");
    f.root->frame(false);
    auto names = [&] {
        std::vector<std::string> out;
        for (std::size_t i = 0; i < browser.page("media").rowCount(); ++i) {
            const auto row = browser.page("media").row(i);
            out.push_back(row.name + "|" + row.detail);
        }
        return out;
    };
    auto pass = [&] {  // the loop's
        browser.sync();
        f.root->frame(false);
    };
    pass();
    CHECK(names() == std::vector<std::string>{"kick.wav|WAV \u00b7 0:02"});
    // Its row is chosen.
    auto* list = dynamic_cast<ui::List*>(f.root->find("side.browser.media.results"));
    REQUIRE(list);
    const ui::Node* add = f.root->find("side.browser.media.add");
    REQUIRE(add);
    const ui::Point row{list->bounds().x + 20, list->bounds().y + 0.5f * list->rowHeight};
    f.root->pointer({ui::PointerEvent::Type::Down, row, 1, 1});
    f.root->pointer({ui::PointerEvent::Type::Up, row, 1, 1});
    f.root->frame(false);
    REQUIRE(list->selected());
    CHECK(add->enabled);
    const std::string chosenId = f.app->head().media.begin()->id.str();

    // The other project, opened with the page in view, at the same version.
    const auto version = f.app->head().version;
    REQUIRE(f.app->open(f.dir / "two.json"));
    REQUIRE(f.app->head().version == version);
    pass();
    CHECK(names() == std::vector<std::string>{"snare.wav|WAV \u00b7 0:05"});
    // Its source has the id the first project's had, and is another file:
    // what was chosen there is not chosen here.
    REQUIRE(f.app->head().media.begin()->id.str() == chosenId);
    CHECK_FALSE(list->selected());
    CHECK_FALSE(add->enabled);
    // And an empty one.
    REQUIRE(f.app->newProject({}));
    pass();
    CHECK(browser.page("media").rowCount() == 0);
}

// Play, beside Add on the Files and Media pages: the chosen audio file is
// heard before it is added (audition.play), and what ends it.
TEST_CASE("the side panel's browser plays the chosen audio file until something ends it") {
    Fixture f;
    if (!f.ok) return;
    // A folder with a folder, two short audio files and a MIDI file.
    const std::filesystem::path sounds = f.dir / "sounds";
    std::filesystem::create_directories(sounds / "Loops");
    auto tone = [&](const char* name, float level) {
        audio::AudioData audio;
        audio.sampleRate = 8000;
        audio.channels.assign(1, std::vector<float>(400, level));  // 50 ms
        REQUIRE(audio::writeWav(sounds / name, audio));
        return sounds / name;
    };
    const auto kick = tone("kick.wav", 0.25f);
    const auto snare = tone("snare.wav", 0.5f);
    std::ofstream(sounds / "tune.mid") << "MThd";

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    std::vector<std::filesystem::path> added;
    browser.files.add = [&](const std::filesystem::path& file, auto ended) {
        added.push_back(file);
        ended(okStatus());
    };
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("files");
    REQUIRE(browser.openFolder(sounds));
    f.root->frame(false);
    // Folders first, then the files by name: Loops, kick.wav, snare.wav, tune.mid.
    REQUIRE(browser.page("files").rowCount() == 4);
    REQUIRE(browser.page("files").row(1).name == "kick.wav");
    REQUIRE(browser.page("files").row(3).name == "tune.mid");
    auto text = [&](const char* id) { return f.root->find(id)->valueText(); };
    auto choose = [&](const char* results, std::size_t row) {
        auto* list = dynamic_cast<ui::List*>(f.root->find(results));
        REQUIRE(list);
        const ui::Point at{list->bounds().x + 20,
                           list->bounds().y + (static_cast<float>(row) + 0.5f) * list->rowHeight};
        f.root->pointer({ui::PointerEvent::Type::Down, at, 1, 1});
        f.root->pointer({ui::PointerEvent::Type::Up, at, 1, 1});
        f.root->frame(false);
    };
    auto pass = [&] {  // the loop's
        f.app->tick();
        browser.sync();
        f.root->frame(false);
    };
    const char* const files = "side.browser.files.results";
    const char* const play = "side.browser.files.play";
    const char* const status = "side.browser.files.status";
    const ui::Node* button = f.root->find(play);
    REQUIRE(button);

    // Play waits for an audio file: no row, a folder and a MIDI file leave
    // it off, though Add is on for the last two.
    CHECK(text(play) == "Play");
    CHECK_FALSE(button->enabled);
    choose(files, 0);
    CHECK_FALSE(button->enabled);
    choose(files, 3);
    CHECK_FALSE(button->enabled);
    CHECK(f.root->find("side.browser.files.add")->enabled);
    CHECK_FALSE(f.root->click(play));
    choose(files, 1);
    CHECK(button->enabled);

    // With no engine running the press says so, and nothing is claimed.
    REQUIRE(f.root->click(play));
    CHECK(text(status) == "the engine is not running");
    CHECK(text(play) == "Play");
    CHECK(browser.auditioned().empty());

    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    // The file is read off this thread: waited for by its state, not the clock.
    auto read = [&] {
        while (f.app->audition().status().decoding) {
            f.app->tick();
            std::this_thread::yield();
        }
        pass();
    };
    auto press = [&](const char* id) {
        REQUIRE(f.root->click(id));
        f.root->frame(false);
    };

    // A press runs audition.play with the chosen file: the button reads Stop
    // and the line says what plays, first that it is being read.
    press(play);
    CHECK(browser.auditioned() == kick);
    CHECK(text(play) == "Stop");
    CHECK(text(status) == "Reading kick.wav…");
    CHECK(f.app->audition().status().playing);
    CHECK(std::filesystem::path(f.app->audition().status().path) == kick);
    read();
    CHECK(text(status) == "Playing kick.wav");
    CHECK(text(play) == "Stop");
    f.snapshot("side-browser-files-playing.png");
    // The file's end gives the button back: 50 ms is ten cycles of 256 at 48 kHz.
    for (int cycle = 0; f.app->audition().status().playing; ++cycle) {
        REQUIRE(cycle < 64);
        backend.run(1);
        f.app->tick();
    }
    CHECK(text(play) == "Stop");  // until the loop's next pass
    pass();
    CHECK(text(play) == "Play");
    CHECK(text(status) == "");
    CHECK(browser.auditioned().empty());
    CHECK(button->enabled);
    f.snapshot("side-browser-files-play.png");

    // A second press stops it.
    press(play);
    read();
    CHECK(f.app->audition().status().playing);
    press(play);
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(text(play) == "Play");
    CHECK(text(status) == "");

    // Another row chosen stops it; the row it was played from does not.
    press(play);
    choose(files, 1);
    CHECK(f.app->audition().status().playing);
    CHECK(text(play) == "Stop");
    choose(files, 2);
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(text(play) == "Play");
    CHECK(button->enabled);  // the row now chosen can be played
    // A MIDI row chosen stops it too, and is not offered: a press there
    // reaches no command, with the engine running as without it.
    press(play);
    choose(files, 3);
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(text(play) == "Play");
    CHECK_FALSE(button->enabled);
    CHECK_FALSE(f.root->click(play));
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(browser.auditioned().empty());
    CHECK(text(status) == "");
    choose(files, 2);
    CHECK(button->enabled);
    // Add stops it: the file is in the project, no longer only heard.
    press(play);
    CHECK(browser.auditioned() == snare);
    press("side.browser.files.add");
    CHECK_FALSE(f.app->audition().status().playing);
    REQUIRE(added.size() == 1);
    CHECK(added[0] == snare);
    CHECK(text(status) == "Added snare.wav");
    CHECK(text(play) == "Play");
    // A search that chooses another file stops it.
    press(play);
    browser.focusSearch();
    f.root->text("kick");
    f.root->frame(false);
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(text(play) == "Play");
    // The same file found by the search goes on playing.
    press(play);
    CHECK(browser.auditioned() == kick);
    browser.focusSearch();  // the press took the keyboard
    f.root->key(SDLK_BACKSPACE, 0);
    f.root->frame(false);
    CHECK(browser.page("files").rowCount() == 1);  // "kic" still finds it
    CHECK(f.app->audition().status().playing);
    for (int i = 0; i < 3; ++i) f.root->key(SDLK_BACKSPACE, 0);  // no search: no row chosen
    f.root->frame(false);
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK_FALSE(button->enabled);

    // Another kind shown stops it, and so does the Browser going out of view.
    choose(files, 1);
    press(play);
    browser.show("media");
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(text(play) == "Play");
    browser.show("files");
    f.root->frame(false);
    choose(files, 1);
    press(play);
    side.hide();
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(browser.auditioned().empty());
    side.show("browser");
    f.root->frame(false);
    CHECK(text(play) == "Play");

    // What something else plays in its place is not this page's: the button
    // reads Play again at the next pass, and the other file is left playing.
    choose(files, 1);
    press(play);
    auto other = json::Value::object({{"path", snare.string()}});
    (void)f.call("audition.play", other);
    pass();
    CHECK(text(play) == "Play");
    CHECK(browser.auditioned().empty());
    choose(files, 2);
    choose(files, 1);
    CHECK(f.app->audition().status().playing);
    CHECK(std::filesystem::path(f.app->audition().status().path) == snare);
    (void)f.call("audition.stop", json::Value::object());
    // The same when a row is chosen before the loop's next pass: the page
    // gives up its own, and does not stop the other.
    press(play);
    CHECK(browser.auditioned() == kick);
    (void)f.call("audition.play", other);
    choose(files, 2);
    CHECK(text(play) == "Play");
    CHECK(f.app->audition().status().playing);
    CHECK(std::filesystem::path(f.app->audition().status().path) == snare);
    (void)f.call("audition.stop", json::Value::object());
    choose(files, 1);

    // A file the engine could not read after all (its audition.error event)
    // is said, when it is the one played from here.
    press(play);
    auto failed = json::Value::object(
        {{"path", snare.string()}, {"code", "audio.format"}, {"message", "snare.wav: not audio"}});
    browser.auditionFailed(failed);
    CHECK(text(play) == "Stop");
    failed["path"] = kick.string();
    failed["message"] = "kick.wav: its data cannot be read";
    browser.auditionFailed(failed);
    CHECK(text(play) == "Play");
    CHECK(text(status) == "kick.wav: its data cannot be read");
    (void)f.call("audition.stop", json::Value::object());

    // The Media page has the same button for the project's own audio.
    const std::string track =
        f.call("track.add", json::parse(R"({"name":"Keys"})").value())["track"].asString();
    auto import = [&](const std::filesystem::path& file, double position) {
        auto add = json::Value::object(
            {{"track", track}, {"audio_file", file.string()}, {"position", position}});
        (void)f.call("item.add", add);
    };
    import(kick, 0);
    import(snare, 16);
    browser.show("media");
    pass();
    const char* const media = "side.browser.media.results";
    const char* const mediaPlay = "side.browser.media.play";
    REQUIRE(browser.page("media").rowCount() == 2);
    CHECK_FALSE(f.root->find(mediaPlay)->enabled);
    choose(media, 1);
    CHECK(f.root->find(mediaPlay)->enabled);
    press(mediaPlay);
    CHECK(browser.auditioned() == snare);
    CHECK(text(mediaPlay) == "Stop");
    read();
    CHECK(text("side.browser.media.status") == "Playing snare.wav");
    f.snapshot("side-browser-media-playing.png");
    // The project changing elsewhere, and a source listed before the chosen
    // one, leave it playing: the same source is still chosen.
    (void)f.call("track.add", json::parse(R"({"name":"Other"})").value());
    pass();
    CHECK(text(mediaPlay) == "Stop");
    import(tone("alpha.wav", 0.125f), 32);
    pass();
    REQUIRE(browser.page("media").rowCount() == 3);
    CHECK(browser.page("media").row(2).name == "snare.wav");
    CHECK(text(mediaPlay) == "Stop");
    CHECK(f.app->audition().status().playing);
    // Another project opened ends it in the engine; the button follows.
    (void)f.call("project.new", json::Value::object());
    CHECK_FALSE(f.app->audition().status().playing);
    pass();
    CHECK(text(mediaPlay) == "Play");
    CHECK(browser.auditioned().empty());
}

TEST_CASE("the bar beside Play shows the place in the file and goes to another") {
    Fixture f;
    if (!f.ok) return;
    const std::filesystem::path sounds = f.dir / "sounds";
    std::filesystem::create_directories(sounds);
    audio::AudioData audio;
    audio.sampleRate = 8000;
    audio.channels.assign(1, std::vector<float>(80 * 8000, 0.25f));
    REQUIRE(audio::writeWav(sounds / "take.wav", audio));

    gui::BrowserDrag drag(*f.root);
    gui::SideBrowser browser(*f.root, *f.commands, f.selection, *f.fx, drag);
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, browser.build(),
                [&](bool on) { browser.setVisible(on); });
    f.root->find("window")->add(side.build());
    side.show("browser");
    browser.show("files");
    REQUIRE(browser.openFolder(sounds));
    f.root->frame(false);
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));

    const ui::Node* bar = f.root->find("side.browser.files.place");
    REQUIRE(bar);
    const auto pass = [&] {
        while (f.app->audition().status().decoding) {
            f.app->tick();
            std::this_thread::yield();
        }
        f.app->tick();
        browser.sync();
        f.root->frame(false);
    };
    const auto pointer = [&](ui::PointerEvent::Type type, float share) {
        const ui::Rect b = bar->bounds();
        f.root->pointer({type, {b.x + 4 + share * (b.w - 8), b.y + b.h / 2}, 1, 1});
    };
    const auto position = [&] { return f.app->audition().status().position; };
    const auto line = [&] { return f.root->find("side.browser.files.status")->valueText(); };
    using T = ui::PointerEvent::Type;

    // Nothing plays: there is no place to go to, and nothing to wake up for.
    CHECK_FALSE(bar->enabled);
    CHECK(bar->valueText().empty());
    CHECK_FALSE(browser.nextDeadline());
    browser.focusSearch();
    f.root->text("take");
    f.root->frame(false);
    REQUIRE(f.root->click("side.browser.files.play"));
    pass();
    CHECK(bar->enabled);
    CHECK(bar->valueText() == "0:00 of 1:20");
    CHECK(line() == "Playing take.wav \u00b7 0:00 of 1:20");
    CHECK(browser.nextDeadline());

    // A press and a drag show the place, and the release goes there: one seek.
    pointer(T::Down, 0.25f);
    pointer(T::Move, 0.5f);
    CHECK(position() == 0);
    pass();
    CHECK(bar->valueText() == "0:40 of 1:20");
    CHECK(line() == "Playing take.wav \u00b7 0:40 of 1:20");
    pointer(T::Up, 0.5f);
    CHECK(position() == doctest::Approx(40).epsilon(0.02));
    pass();
    const double from = position();
    backend.run(1);
    pass();
    CHECK(position() == doctest::Approx(from + 256 / 48000.0));
    CHECK(f.root->find("side.browser.files.play")->valueText() == "Stop");
    f.snapshot("side-browser-place.png");

    // The keys, from where the press left the keyboard.
    f.root->key(SDLK_RIGHT, 0);
    CHECK(position() == doctest::Approx(from + 5).epsilon(0.001));
    pass();
    f.root->key(SDLK_HOME, 0);
    CHECK(position() == 0);
    // The far end is the last of the file and not past it.
    pointer(T::Down, 1);
    pointer(T::Up, 1);
    CHECK(position() > 79.9);
    pass();

    REQUIRE(f.root->click("side.browser.files.play"));
    CHECK_FALSE(bar->enabled);
    CHECK_FALSE(browser.nextDeadline());
    CHECK(line().empty());
}

#if SUPPLE_GUI_TEST_STOCK_PLUGINS
TEST_CASE("the plugin browsers find instruments inside a family and processors by task") {
    Fixture f(false, Fixture::Bundle::Current);
    if (!f.ok) return;
    auto& catalog = f.fx->browser();
    std::string added;
    catalog.open([&](const std::string& id) { added = id; });
    f.frame();
    f.snapshot("stock-browser.png");
    auto* search = dynamic_cast<ui::TextField*>(f.uiRoot().find("browser.search"));
    REQUIRE(search);
    auto first = [&](const char* word) {
        search->setText("");
        f.root->focus(search);
        f.type(word);
        REQUIRE(catalog.rowCount() > 0);
        return catalog.rowText(0).name;
    };
    CHECK(first("OBoe") == "Zephyr (woodwinds)");
    CHECK(first("tromb") == "Aurora (brass)");
    CHECK(first("marimba") == "Flint (percussion)");
    CHECK(first("gong") == "Rime (percussion)");
    CHECK(first("granular") == "Moraine (sampler)");
    CHECK(first("electric piano") == "Firefly (electric piano)");
    CHECK(first("piano") == "Linden (piano)");
    const auto& pianos = catalog.shown();
    CHECK(std::find(pianos.begin(), pianos.end(), "com.suppleaudio.firefly") != pianos.end());
    CHECK(first("expander") == "Ibis (gate)");
    CHECK(first("gain") == "Rill (utility)");
    CHECK(first("de esser") == "Scree (spectral)");
    CHECK(first("de-esser") == "Scree (spectral)");
    CHECK(first("deesser") == "Scree (spectral)");
    CHECK(first("analyzer") == "Meridian (analyzer)");  // ahead of a mention in the EQ
    for (const char* term :
         {"clipper", "soft clipper", "soft-clipper", "softclipper", "master bus", "master buss"}) {
        CAPTURE(term);
        CHECK(first(term) == "Cornice (soft clipper)");
    }
    CHECK(first("mastering") == "Cornice (soft clipper)");
    const auto& mastering = catalog.shown();
    for (const char* id : {"com.suppleaudio.kestrel", "com.suppleaudio.meridian"})
        CHECK(std::find(mastering.begin(), mastering.end(), id) != mastering.end());
    CHECK(first("eq") == "Cirrus (eq)");
    f.key("Return");
    CHECK(added == "com.suppleaudio.cirrus");
    CHECK_FALSE(catalog.isOpen());

    const model::Id bass = f.addTrack("Bass");
    f.selection.selectTracks(ids({bass.str()}));
    gui::SidePanel side(*f.root);
    side.addTab("browser", "Browser", ui::Icon::Browser, f.fx->buildSideBrowser(f.selection, {}),
                [&](bool on) {
                    if (on) f.fx->sideBrowser().reload();
                });
    f.root->find("window")->add(side.build());
    side.show("browser");
    f.root->frame(false);
    auto* field = f.root->find("side.browser.plugins.search");
    REQUIRE(field);
    f.root->focus(field);
    f.type("pickup");
    REQUIRE(f.fx->sideBrowser().rowCount() > 0);
    CHECK(f.fx->sideBrowser().rowText(0).name == "Strata (bass guitar)");
    f.key("Return");
    CHECK(f.app->head().tracks.find(bass)->chain.size() == 1);
}
#endif

TEST_CASE("the plugin browser finds a stock plugin by what it is") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const model::Id track = f.addTrack("Guitar");
    REQUIRE(f.fx->open(track));
    f.click("fx.add");
    f.snapshot("plugin-browser.png");
    f.type("reverb");
    const auto& shown = f.fx->browser().shown();
    const auto ghyll = std::find(shown.begin(), shown.end(), "com.suppleaudio.ghyll");
    REQUIRE(ghyll != shown.end());
    CHECK(f.fx->browser().rowText(static_cast<std::size_t>(ghyll - shown.begin())).name ==
          "Ghyll (reverb)");
    f.key("Escape");
}

TEST_CASE("plugin browser: category, favourites and search compose without changing the track") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto track = f.addTrack("Pads");
    REQUIRE(f.fx->open(track));
    REQUIRE(f.click("fx.add"));
    auto& catalog = f.fx->browser();
    auto& root = f.uiRoot();
    const auto all = catalog.rowCount();
    REQUIRE(f.click("browser.filter.instruments"));
    const auto instruments = catalog.rowCount();
    CHECK(instruments > 0);
    CHECK(instruments < all);
    CHECK(root.focused() == root.find("browser.search"));
    f.snapshot("browser-instruments.png");
    REQUIRE(f.click("browser.filter.effects"));
    CHECK(catalog.rowCount() + instruments == all);
    f.type("Hickory");
    REQUIRE(catalog.rowCount() == 1);
    REQUIRE(f.click("browser.fav"));
    REQUIRE(f.click("browser.filter.favourites"));
    CHECK(catalog.rowCount() == 1);
    REQUIRE(f.click("browser.filter.instruments"));
    CHECK(catalog.rowCount() == 0);
    CHECK_FALSE(root.find("browser.add")->enabled);
    CHECK_FALSE(root.find("browser.fav")->enabled);
    f.snapshot("browser-no-matches.png");
    root.key(SDLK_RETURN, 0);
    CHECK(catalog.isOpen());
    REQUIRE(f.click("browser.filter.all"));
    CHECK(catalog.rowCount() == 1);
    CHECK(f.fx->chain().empty());
    root.key(SDLK_RETURN, 0);
    CHECK(f.fx->chain().size() == 1);
}

TEST_CASE("simultaneous plugin browsers preserve each other's favourite toggles") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    REQUIRE(f.panel->ensure());
    const auto file = gui::Favourites::defaultFile(gui::test::slug());
    gui::PluginBrowser first(*f.commands, *f.root, file);
    gui::PluginBrowser second(*f.commands, f.panel->root(), file);
    first.open([](const std::string&) {});
    second.open([](const std::string&) {});
    auto toggle = [&](ui::Root& root, const char* name) {
        root.frame(false);
        root.focus(root.find("browser.search"));
        root.key(SDLK_A, ui::kCtrl);
        root.text(name);
        root.frame(false);
        REQUIRE(root.click("browser.fav"));
    };
    const auto a = f.pluginId("Hickory"), b = f.pluginId("Yarrow");
    toggle(*f.root, "Hickory");
    toggle(f.panel->root(), "Yarrow");
    auto saved = gui::Favourites::load(file);
    REQUIRE(saved);
    CHECK(saved->has(a));
    CHECK(saved->has(b));
    toggle(*f.root, "Hickory");  // remove A through its older browser cache
    saved = gui::Favourites::load(file);
    REQUIRE(saved);
    CHECK_FALSE(saved->has(a));
    CHECK(saved->has(b));
    first.close();
    second.close();
}

TEST_CASE("plugin browser: a favourites file it cannot read is kept as a copy, and it says so") {
    Fixture f;
    if (!f.ok || !f.stockPlugins()) return;
    const auto file = gui::Favourites::defaultFile(gui::test::slug());
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file) << "{\"favourites\": [";
    gui::PluginBrowser browser(*f.commands, *f.root, file);
    browser.open([](const std::string&) {});
    f.root->frame(false);
    f.root->focus(f.root->find("browser.search"));
    f.root->text("Hickory");
    f.root->frame(false);
    REQUIRE(f.root->click("browser.fav"));
    const auto* status = dynamic_cast<ui::Label*>(f.root->find("browser.status"));
    REQUIRE(status);
    auto copy = file;
    copy += ".bak";
    CHECK(status->text().find("kept as " + copy.filename().string()) != std::string::npos);
    CHECK(std::filesystem::exists(copy));
    CHECK(gui::Favourites::load(file)->has(f.pluginId("Hickory")));
    browser.close();
}
