// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's browser: modules, patches, search and module source.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>

#include "gui_fixture.h"
#include "image_checks.h"
#include "panels/floating_panel.h"
#include "product_fixture.h"
#include "rack/rack_browser.h"
#include "rack/rack_device.h"
#include "rack/rack_plugin_params.h"
#include "rack/rack_window.h"
#include "racks_fixture.h"
#include "shell/app_actions.h"
#include "supple/gui/window.h"
#include "supple/rack/stock.h"
#include "supple/script_code.h"
#include "supple/ui/canvas.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/track_layout.h"
#include "ui_driver.h"

using namespace supple;
using namespace supple::gui::test::racks_window;

TEST_CASE("rack window: a stock module's source forks into the library, which compiles on save") {
    Fixture f;
    if (!f.ok) return;
    f.open();
    f.racks->showSource("vca");
    f.frame();
    auto* text = dynamic_cast<ui::TextArea*>(f.r().find("rack.source.text"));
    REQUIRE(text);
    CHECK(text->text().find("struct") != std::string::npos);
    CHECK_FALSE(f.r().find("rack.source.save"));
    f.snapshot("rack-source.png");
    // Make editable copy: com.library.vca, shown with Save.
    REQUIRE(f.r().click("rack.source.fork"));
    f.frame();
    REQUIRE(f.app->modules()->find("com.library.vca"));
    REQUIRE(f.r().find("rack.source.save"));
    text = dynamic_cast<ui::TextArea*>(f.r().find("rack.source.text"));
    REQUIRE(text);
    const std::string good = text->text();
    CHECK(good.find("com.library.vca") != std::string::npos);
    // A mistake is marked on its line and said under the code.
    text->setText(good + "\nint broken = ;\n");
    REQUIRE(f.r().click("rack.source.save"));
    f.frame();
    CHECK_FALSE(text->marks().empty());
    auto* note = dynamic_cast<ui::Label*>(f.r().find("rack.source.status"));
    REQUIRE(note);
    CHECK(note->text().rfind("Line ", 0) == 0);
    f.snapshot("rack-source-error.png");
    // Fixed, it compiles.
    text->setText(good);
    REQUIRE(f.r().click("rack.source.save"));
    f.frame();
    CHECK(text->marks().empty());
    CHECK(note->text().rfind("Compiled", 0) == 0);
}

TEST_CASE("rack window: categories cover the catalog, narrow tags and remember each view") {
    Fixture f;
    if (!f.ok) return;
    f.open();
    auto* category = dynamic_cast<ui::Dropdown*>(f.r().find("rack.browser.category"));
    REQUIRE(category);
    const auto all = f.racks->browser()->shown();
    std::set<std::string> seen;
    const auto choices = category->choices();
    for (const auto& choice : choices) {
        if (choice.value.empty()) continue;
        CAPTURE(choice.label);
        CHECK(choice.value != "Stock");  // every stock type has a more specific home
        category->choose(choice.value);
        f.frame();
        const auto group = f.racks->browser()->shown();
        REQUIRE_FALSE(group.empty());
        for (const auto& id : group) CHECK(seen.insert(id).second);
    }
    CHECK(seen == std::set<std::string>(all.begin(), all.end()));

    category->choose("");
    f.frame();
    const auto b = category->bounds();
    f.click({b.x + 20, b.y + b.h / 2});
    f.snapshot("rack-categories.png");
    auto circuits = std::find_if(choices.begin(), choices.end(),
                                 [](const auto& c) { return c.value == "Circuit parts"; });
    REQUIRE(circuits != choices.end());
    REQUIRE(f.pick("rack.browser.category.menu", circuits->label));
    f.frame();
    auto has = [&](const std::string& id) {
        const auto shown = f.racks->browser()->shown();
        return std::find(shown.begin(), shown.end(), id) != shown.end();
    };
    CHECK(has("com.suppleaudio.rack.tube"));
    CHECK_FALSE(has("com.suppleaudio.rack.vco"));
    CHECK(f.racks->browser()->tagChips().front() == "circuit");
    f.snapshot("rack-circuits.png");
    f.racks->showPatches(true);
    f.frame();
    CHECK(category->value().empty());
    category->choose("Generative");
    CHECK(has("preset:Paper Theatre"));
    CHECK_FALSE(has("preset:Ink Wash"));
    category->choose("Instruments");
    CHECK(has("preset:Ink Wash"));
    CHECK_FALSE(has("preset:Copper & Pine"));
    category->choose("Effects");
    CHECK(has("preset:Copper & Pine"));
    CHECK_FALSE(has("preset:Glass Orchard"));
    f.racks->showPatches(false);
    f.frame();
    CHECK(category->value() == "Circuit parts");
    f.racks->showPatches(true);
    f.frame();
    CHECK(category->value() == "Effects");
    auto* search = dynamic_cast<ui::TextField*>(f.r().find("rack.browser.search"));
    REQUIRE(search);
    f.r().focus(search);
    f.r().text("tone stack");
    f.frame();
    CHECK(f.racks->browser()->shown() == std::vector<std::string>{"preset:Copper & Pine"});
    f.snapshot("rack-effect-search.png");
    search->selectAll();
    f.r().text("convolution");
    f.frame();
    CHECK(f.racks->browser()->shown() == std::vector<std::string>{"preset:Borrowed Body"});
    search->selectAll();
    f.r().text("tonestack");
    f.frame();
    CHECK(f.racks->browser()->shown() == std::vector<std::string>{"preset:Copper & Pine"});
}

TEST_CASE("rack window: the browser and quick add agree on short keys and separate search words") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    auto* search = dynamic_cast<ui::TextField*>(f.r().find("rack.browser.search"));
    REQUIRE(search);
    f.r().focus(search);
    auto first = [&](const char* text, const char* key) {
        INFO("query " << std::string(text));
        search->selectAll();
        f.r().text(text);
        f.frame();
        const auto results = f.racks->browser()->shown();
        REQUIRE_FALSE(results.empty());
        CHECK(results.front() == std::string("com.suppleaudio.rack.") + key);
    };
    first("  LOWpass  ", "filter");
    first("band pass", "filter");
    first("BPF", "filter");
    first("LPF", "filter");
    first("high-pass", "filter");
    first("mid/side", "stereo");
    first("S&H", "sample");
    first("IR", "imprint");
    first("VCF", "filter");
    first("PWM", "vco");
    first("saw sync", "vco");
    first("trigger bipolar", "lfo");
    first("markov", "afteryou");
    search->selectAll();
    f.r().text("tube");
    f.frame();
    const auto matches = f.racks->browser()->shown();
    REQUIRE_FALSE(matches.empty());
    CHECK(matches.front() == "com.suppleaudio.rack.tube");
    f.r().key(SDLK_RETURN);
    f.frame();
    auto& space = *f.racks->space();
    REQUIRE(space.selection().size() == 1);
    CHECK(space.scene().module(*space.selection().begin())->typeId == "com.suppleaudio.rack.tube");
    const auto b = space.bounds();
    f.click({b.right() - 40, b.bottom() - 40}, {.clicks = 2});
    REQUIRE(f.r().find("rack.add"));
    f.r().text("tube circuit");
    f.frame();
    CHECK(f.r().find("rack.add")->valueText().starts_with("Triode"));
    auto* quick = dynamic_cast<ui::TextField*>(f.r().find("rack.add.search"));
    REQUIRE(quick);
    quick->selectAll();
    f.r().text("IR");
    f.frame();
    CHECK(f.r().find("rack.add")->valueText().starts_with("Imprint"));
    quick->selectAll();
    f.r().text("saw sync");
    f.frame();
    CHECK(f.r().find("rack.add")->valueText().starts_with("VCO"));
}

TEST_CASE("rack window: the browser's tags fold into one row, opened by +N") {
    Fixture f;
    if (!f.ok) return;
    f.open();
    auto click = [&](const std::string& label) {
        const auto at = f.racks->browser()->tagChipAt(label);
        REQUIRE(at);
        f.click(*at);
    };
    // Folded: a row of the most used tags, then "+N" for the rest.
    auto folded = f.racks->browser()->tagChips();
    REQUIRE(folded.size() >= 2);
    const std::string more = folded.back();
    REQUIRE(more.front() == '+');
    const std::size_t hidden = std::stoul(more.substr(1));
    CHECK(f.racks->browser()->tagChipAt(folded.front())->y ==
          f.racks->browser()->tagChipAt(more)->y);  // one row
    // Open: every tag, alphabetically, and "Less".
    click(more);
    auto open = f.racks->browser()->tagChips();
    CHECK(open.size() == folded.size() - 1 + hidden + 1);
    CHECK(open.back() == "Less");
    CHECK(std::is_sorted(open.begin(), open.end() - 1));
    f.snapshot("rack-tags-open.png");
    auto* filters = dynamic_cast<ui::ScrollView*>(f.r().find("rack.browser.filters"));
    REQUIRE(filters);
    CHECK(f.r().find("rack.browser.list")->bounds().h >= 100);
    filters->scrollToEnd();
    f.frame();
    REQUIRE(filters->bounds().contains(*f.racks->browser()->tagChipAt("visual")));
    // Picking one filters the list and folds the tags, the pick first.
    click("visual");
    folded = f.racks->browser()->tagChips();
    CHECK(folded.front() == "visual");
    CHECK(folded.back().front() == '+');
    const auto shows = f.racks->browser()->shown();
    CHECK(std::find(shows.begin(), shows.end(), "com.example.test.scope") != shows.end());
    CHECK(std::find(shows.begin(), shows.end(), "com.example.test.osc") == shows.end());
    // Again: the filter off.
    click("visual");
    CHECK(f.racks->browser()->shown().size() > shows.size());
    f.snapshot("rack-tags-folded.png");
}

TEST_CASE("rack window: typing adds a module at the pointer; a cable let go on nothing picks one") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    gui::RackSpace& space = *f.racks->space();
    const ui::Rect b = space.bounds();
    const ui::Point empty{b.x + b.w - 90, b.y + 60};
    f.pointer(ui::PointerEvent::Type::Move, empty);
    const std::size_t modules = f.app->head().modules.size();
    // A letter typed over the space opens the list there, that letter in it.
    f.r().text("v");
    f.frame();
    auto* search = dynamic_cast<ui::TextField*>(f.r().find("rack.add.search"));
    REQUIRE(search);
    CHECK(search->text() == "v");
    f.r().text("co");
    f.frame();
    CHECK(f.r().find("rack.add")->valueText().rfind("VCO", 0) == 0);
    f.snapshot("rack-quick-add.png");
    f.r().key(SDLK_RETURN);
    f.frame();
    CHECK_FALSE(f.r().find("rack.add"));
    REQUIRE(f.app->head().modules.size() == modules + 1);
    REQUIRE(space.selection().size() == 1);
    const auto* made = space.scene().module(*space.selection().begin());
    REQUIRE(made);
    CHECK(made->typeId == "com.suppleaudio.rack.vco");
    const ui::Point at = space.toSpace(empty);
    CHECK(std::abs(made->x + made->w / 2 - double(at.x)) < 1);
    // A double-click on nothing opens it too; Escape closes it.
    const ui::Point other{b.x + b.w - 90, b.y + b.h - 40};
    f.pointer(ui::PointerEvent::Type::Move, other);
    f.click(other, {.clicks = 2});
    REQUIRE(f.r().find("rack.add"));
    f.r().key(SDLK_ESCAPE);
    f.frame();
    CHECK_FALSE(f.r().find("rack.add"));
    // A new cable let go on nothing: the module chosen takes it, in one step.
    const model::Id osc = *model::Id::parse(p.osc);
    const std::size_t cables = f.app->head().cables.size();
    f.drag(*space.jackAt(osc, "out", true), other);
    REQUIRE(f.r().find("rack.add"));
    f.r().text("VCF");
    f.r().key(SDLK_RETURN);
    f.frame();
    REQUIRE(f.app->head().cables.size() == cables + 1);
    REQUIRE(space.selection().size() == 1);
    const model::Id filter = *space.selection().begin();
    bool wired = false;
    for (const auto& c : f.app->head().cables)
        wired = wired || (c.value->from == model::CableEnd{osc, "out"} &&
                          c.value->to == model::CableEnd{filter, "in"});
    CHECK(wired);
    REQUIRE(f.exec("history.undo", "{}").isObject());
    f.frame();
    CHECK(f.app->head().cables.size() == cables);
    CHECK_FALSE(f.app->head().modules.find(filter));
}

TEST_CASE("rack window: modules saved as a patch load into another rack from the browser") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    const model::Id osc = *model::Id::parse(p.osc), vca = *model::Id::parse(p.vca);
    // Two modules, saved under a name asked for.
    f.racks->space()->select({osc, vca});
    f.racks->savePreset(std::vector<model::Id>{osc, vca});
    f.frame();
    auto* name = dynamic_cast<ui::TextField*>(f.r().find("rack.preset.name"));
    REQUIRE(name);
    name->setText("Voice");
    f.r().key(SDLK_RETURN);
    f.frame();
    // Not among the modules: on the Patches view, the user's before the factory's.
    auto shows = f.racks->browser()->shown();
    CHECK(std::find(shows.begin(), shows.end(), "preset:Voice") == shows.end());
    f.racks->showPatches(true);
    f.frame();
    shows = f.racks->browser()->shown();
    REQUIRE_FALSE(shows.empty());
    CHECK(shows.front() == "preset:Voice");
    CHECK(std::find(shows.begin(), shows.end(), "preset:Ink Wash") != shows.end());
    f.snapshot("rack-presets-browser.png");
    // The same name again: replaced only when the user says so.
    f.racks->savePreset(std::vector<model::Id>{osc});
    f.frame();
    name = dynamic_cast<ui::TextField*>(f.r().find("rack.preset.name"));
    REQUIRE(name);
    name->setText("Voice");
    f.r().key(SDLK_RETURN);
    f.frame();
    REQUIRE(f.pick("rack.preset.replace", "Replace"));
    CHECK_FALSE(f.r().find("rack.preset.name"));
    json::Value list = f.exec("rack.preset.list", R"({"factory": false})");
    REQUIRE(list["presets"].size() == 1);
    CHECK(list["presets"].asArray()[0].find("modules")->asInt() == 1);
    // A new rack: the patch loads into it, in view.
    REQUIRE(f.racks->addRack());
    f.frame();
    const std::size_t before = f.racks->space()->scene().modules.size();
    REQUIRE(f.racks->addModule("preset:Voice"));
    f.frame();
    CHECK(f.racks->space()->scene().modules.size() == before + 1);
    for (const auto& m : f.racks->space()->scene().modules) {
        const ui::Rect seen = f.racks->space()->visibleSpace(), r = m.rect();
        CHECK(seen.contains({r.x, r.y}));
        CHECK(seen.contains({r.right(), r.bottom()}));
    }
    // In a rack with more than its Out: added beside, selected and shown.
    REQUIRE(f.racks->addModule("preset:Voice"));
    f.frame();
    CHECK(f.racks->space()->scene().modules.size() == before + 2);
    CHECK(f.racks->space()->selection().size() == 1);
    // The space's menu: Add module… asks which at the pointer, and puts it there.
    const ui::Rect b = f.racks->space()->bounds();
    const ui::Point empty{b.x + b.w - 60, b.y + b.h - 60};
    f.rightClick(empty);
    REQUIRE(f.pick("rack.space.menu", "Add module"));
    REQUIRE(f.r().find("rack.add"));
    const ui::Point at = f.racks->space()->toSpace(empty);
    f.r().text("vca");
    f.r().key(SDLK_RETURN);
    f.frame();
    bool placed = false;
    for (const auto& m : f.racks->space()->scene().modules)
        placed = placed || (m.typeId == "com.suppleaudio.rack.vca" &&
                            std::abs(m.x + m.w / 2 - double(at.x)) < 1 &&
                            std::abs(m.y - double(at.y) + 12) < 1);
    CHECK(placed);
    // Deleted from the browser's menu; a factory patch cannot be.
    f.racks->browserMenu("preset:Ink Wash", {b.x + 40, b.y + 40});
    CHECK_FALSE(f.pick("rack.browser.menu", "Delete patch"));
    f.r().closePopups();
    f.racks->browserMenu("preset:Voice", {b.x + 40, b.y + 40});
    REQUIRE(f.pick("rack.browser.menu", "Delete patch"));
    shows = f.racks->browser()->shown();
    CHECK(std::find(shows.begin(), shows.end(), "preset:Voice") == shows.end());
}

TEST_CASE("rack window: an edit leaves the browser where it was scrolled") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.open();
    const ui::Rect list = f.r().find("rack.browser.list")->bounds();
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = {list.x + list.w / 2, list.y + list.h / 2};
    wheel.wheelY = -20;
    f.r().pointer(wheel);
    f.frame();
    const std::string type = f.racks->browser()->shown()[20];
    const auto before = f.racks->browser()->rowAt(type);
    REQUIRE(before);
    f.exec("module.set", R"({"module":")" + p.vca + R"(","params":{"level":-3}})");
    f.frame();
    const auto after = f.racks->browser()->rowAt(type);
    REQUIRE(after);
    CHECK(after->y == before->y);
}

TEST_CASE("rack window: patches have a view of their own, searchable, with a card on hover") {
    Fixture f;
    if (!f.ok) return;
    Patch p(f);
    f.exec("rack.preset.save",
           R"({"rack":")" + p.rack + R"(","name":"My Bass","modules":[")" + p.osc + R"("]})");
    f.open();
    // The default view lists module types only, so patches never move it.
    auto shows = f.racks->browser()->shown();
    CHECK(std::none_of(shows.begin(), shows.end(),
                       [](const std::string& id) { return id.starts_with("preset:"); }));
    CHECK(std::find(shows.begin(), shows.end(), "com.suppleaudio.rack.vco") != shows.end());
    CHECK_FALSE(f.racks->browser()->tagChips().empty());
    // Patches: the user's, then the factory's; no module types, no tags.
    f.click(f.racks->browser()->viewAt(true));
    f.frame();
    CHECK(f.racks->browser()->patches());
    shows = f.racks->browser()->shown();
    REQUIRE(shows.size() >= 2);
    CHECK(shows.front() == "preset:My Bass");
    CHECK(std::all_of(shows.begin(), shows.end(),
                      [](const std::string& id) { return id.starts_with("preset:"); }));
    CHECK(f.racks->browser()->tagChips().empty());
    // Searchable, by name or description.
    auto* search = dynamic_cast<ui::TextField*>(f.r().find("rack.browser.search"));
    REQUIRE(search);
    CHECK(search->placeholder() == "Search patches");
    f.r().focus(search);
    f.r().text("subtractive");
    f.frame();
    shows = f.racks->browser()->shown();
    REQUIRE_FALSE(shows.empty());
    CHECK(shows.front() == "preset:Ink Wash");  // description first
    // Both use the VCO, which carries the subtractive tag.
    CHECK(std::find(shows.begin(), shows.end(), "preset:Wire Choir") != shows.end());
    CHECK(std::find(shows.begin(), shows.end(), "preset:Tar Bass") != shows.end());
    CHECK(std::find(shows.begin(), shows.end(), "preset:Tin Parade") == shows.end());
    // A hovered row shows its whole description beside the browser.
    const auto row = f.racks->browser()->rowAt("preset:Ink Wash");
    REQUIRE(row);
    f.pointer(ui::PointerEvent::Type::Move, *row);
    f.frame();
    const ui::Node* card = f.r().find("rack.browser.card");
    REQUIRE(card);
    CHECK(card->valueText().find("Play a subtractive voice") != std::string::npos);
    CHECK(card->valueText().find("Factory patch") != std::string::npos);
    CHECK(card->bounds().x >= f.racks->space()->bounds().x);
    f.snapshot("rack-patches.png");
    // Away from it, the card goes; back to Modules, the search is the modules'.
    const ui::Rect sb = f.racks->space()->bounds();
    f.pointer(ui::PointerEvent::Type::Move, {sb.x + sb.w / 2, sb.y + sb.h / 2});
    f.frame();
    CHECK_FALSE(f.r().find("rack.browser.card"));
    f.racks->showPatches(false);
    f.frame();
    CHECK(search->placeholder() == "Search modules");
    CHECK(search->text().empty());
    CHECK(f.racks->browser()->shown().size() > 40);
    // A module type carried out of the browser: the move cursor over the
    // list it came from and over the space, "not allowed" where nothing
    // takes it; let go over the list it adds nothing and the pointer is the
    // nodes' again.
    const auto modules = f.app->head().modules.size();
    const auto type = f.racks->browser()->rowAt(f.racks->browser()->shown()[0]);
    REQUIRE(type);
    f.pointer(ui::PointerEvent::Type::Move, *type);
    f.pointer(ui::PointerEvent::Type::Down, *type);
    f.pointer(ui::PointerEvent::Type::Move, {type->x + 3, type->y + 6});
    CHECK(f.r().cursor() == ui::Cursor::Move);  // over its own list: not refused
    f.pointer(ui::PointerEvent::Type::Move, {sb.x + sb.w / 2, sb.y + sb.h / 2});
    CHECK(f.r().cursor() == ui::Cursor::Move);
    // Above the space, in the window's top row, nothing takes a module.
    f.pointer(ui::PointerEvent::Type::Move, {sb.x + sb.w / 2, sb.y - 6});
    CHECK(f.r().cursor() == ui::Cursor::NotAllowed);
    f.pointer(ui::PointerEvent::Type::Move, {type->x + 3, type->y + 6});
    CHECK(f.r().cursor() == ui::Cursor::Move);
    f.pointer(ui::PointerEvent::Type::Up, {type->x + 3, type->y + 6});
    CHECK_FALSE(f.r().dragCursor());
    CHECK(f.app->head().modules.size() == modules);
}

TEST_CASE("rack window: each factory patch fits, has room for every face and cues the player") {
    Fixture f(ui::Theme::dark(), {}, 1400, 900);
    if (!f.ok) return;
    for (const auto& patch : rack::factoryPatches()) {
        CAPTURE(patch.file);
        auto doc = json::parse(patch.text);
        REQUIRE(doc);
        auto made = f.exec("rack.add", R"({"name":"Stage"})");
        const std::string id = made["rack"].asString();
        const auto name = (*doc)["name"].asString();
        f.exec("rack.preset.load",
               json::writeCanonical(json::Value::object({{"rack", id}, {"name", name}})));
        f.racks->open(model::Id::parse(id));
        f.frame();
        auto& space = *f.racks->space();
        space.frameAll();
        f.frame();
        const ui::Rect seen = space.visibleSpace();
        const auto& modules = space.scene().modules;
        CHECK(modules.size() == (*doc)["modules"].size());
        CHECK(space.scene().cables.size() == (*doc)["cables"].size());
        bool selfPlaying = true;
        for (std::size_t i = 0; i < modules.size(); ++i) {
            const auto& m = modules[i];
            CAPTURE(m.title);
            REQUIRE(m.type);
            if (m.typeId == model::kNotesModule || m.typeId == model::kInModule)
                selfPlaying = false;
            const auto r = m.rect();
            CHECK(seen.contains({r.x, r.y}));
            CHECK(seen.contains({r.right(), r.bottom()}));
            for (std::size_t j = 0; j < i; ++j) CHECK(r.intersect(modules[j].rect()).empty());
        }
        if (selfPlaying) CHECK(f.racks->status().find("press play") != std::string::npos);
        f.snapshot(("rack-factory-" + std::string(patch.file) + ".png").c_str());
        f.exec("rack.remove", R"({"rack":")" + id + R"("})");
        f.frame();
    }
}

TEST_CASE("rack window: an empty rack invites a start, and a patch lands in it whole") {
    Fixture f;
    if (!f.ok) return;
    auto made = f.exec("rack.add", R"({"name":"Start"})");
    const model::Id out = *model::Id::parse(made["out"].asString());
    f.open();
    gui::RackSpace& space = *f.racks->space();
    REQUIRE(space.startHint());
    f.snapshot("rack-start.png");  // the golden is rack-empty.png
    // "start from a patch" opens the Patches view.
    const auto link = space.startLinkAt(true);
    REQUIRE(link);
    f.click(*link);
    f.frame();
    CHECK(f.racks->browser()->patches());
    // A double-click loads one: the rack's Out is its Out (nothing replaced),
    // moved into the patch's own layout, all in view, one undo step.
    // Find it via the focused search independent of the number of presets.
    f.r().text("Ink Wash");
    f.frame();
    const auto row = f.racks->browser()->rowAt("preset:Ink Wash");
    REQUIRE(row);
    f.click(*row);
    f.pointer(ui::PointerEvent::Type::Down, *row, {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, *row);
    f.frame();
    const auto& modules = space.scene().modules;
    CHECK(modules.size() == 7);
    std::size_t outs = 0;
    for (const auto& m : modules) outs += m.out;
    CHECK(outs == 1);
    CHECK(space.scene().module(out));
    CHECK(space.scene().cables.size() == 13);
    // Ink Wash places Out 1130 units to the right of Keys and 138 units lower.
    const auto* keys = [&]() -> const gui::RackScene::Module* {
        for (const auto& m : modules)
            if (m.title == "Keys") return &m;
        return nullptr;
    }();
    REQUIRE(keys);
    CHECK(space.scene().module(out)->x - keys->x == doctest::Approx(1130));
    CHECK(space.scene().module(out)->y - keys->y == doctest::Approx(138));
    const ui::Rect seen = space.visibleSpace();
    for (std::size_t i = 0; i < modules.size(); ++i) {
        const ui::Rect r = modules[i].rect();
        CHECK(seen.contains({r.x, r.y}));
        CHECK(seen.contains({r.right(), r.bottom()}));
        for (std::size_t j = i + 1; j < modules.size(); ++j)
            CHECK(r.intersect(modules[j].rect()).empty());
    }
    CHECK_FALSE(space.startHint());
    f.snapshot("rack-start-loaded.png");
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(space.scene().modules.size() == 1);
    CHECK(space.startHint());
    // "Add a module" opens the Modules view, its search focused.
    f.frame();
    const auto add = space.startLinkAt(false);
    REQUIRE(add);
    f.click(*add);
    f.frame();
    CHECK_FALSE(f.racks->browser()->patches());
}
