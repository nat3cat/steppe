// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The routing matrix driven like a user: the audio, MIDI, hardware MIDI and
// Hardware Audio tabs.
#include <doctest/doctest.h>
#include "gui_fixture.h"
#include "midi_fixture.h"
#include "ui_driver.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <iterator>
#include <string_view>

#include "mixer/routing_matrix.h"
#include "supple/base/fader.h"
#include "supple/gui/window.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;

namespace {

// The routing matrix in a floating panel of its own. The panel's title is
// the matrix's to set.
struct Routing : gui::test::UiDriver {
    gui::FloatingPanel panel;
    gui::RoutingMatrix matrix;
    explicit Routing(Fixture& f, int width = 860)
        : panel(*f.platform, *f.window, *f.root, SUPPLE_GUI_FONTS_DIR, "Panel", width, 560, 800,
                360),
          matrix(panel, *f.actions) {}
    ui::Root& root() { return panel.root(); }
    void open() {
        matrix.open();
        root().frame(false);
    }
    // The first row of source `id` (its main pair), and of `pair` when given.
    std::size_t row(const std::string& id, int pair = 0) const {
        const auto& sources = matrix.model().sources;
        for (std::size_t i = 0; i < sources.size(); ++i)
            if (sources[i].id == id && (pair == 0 || sources[i].pair == pair)) return i;
        FAIL("no source " << id);
        return 0;
    }
    // The first column of destination `id`, of `kind` when given.
    std::size_t col(const std::string& id, std::string_view kind = {}) const {
        const auto& destinations = matrix.model().destinations;
        for (std::size_t i = 0; i < destinations.size(); ++i)
            if (destinations[i].id == id && (kind.empty() || destinations[i].kind == kind))
                return i;
        FAIL("no destination " << id);
        return 0;
    }
    // The id of the source row named `name` (the fixture's channel is "Keys").
    std::string named(const std::string& name) const {
        for (const auto& s : matrix.model().sources)
            if (s.name == name) return s.id;
        FAIL("no source named " << name);
        return {};
    }
    ui::Root& handRoot() override { return root(); }
    // A right-click on column `col`'s header, through the grid's own pointer path.
    bool headerMenu(std::size_t col) {
        const ui::Rect b = matrix.grid()->bounds();
        ui::PointerEvent click;
        click.type = ui::PointerEvent::Type::Down;
        click.button = 3;
        click.pos = {matrix.cellCentre(0, col).x, b.y + 60};
        const bool heard = matrix.grid()->onPointer(click);
        root().frame(false);
        return heard;
    }
};

}  // namespace

TEST_CASE("routing matrix: rules shown, a double click sends, the send edits and goes") {
    Fixture f;
    if (!f.ok) return;
    const std::string drums =
        f.exec("track.add", R"({"type":"buss","name":"Drums"})")["track"].asString();
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    f.exec("route.add", R"({"from":")" + verb + R"(","to":")" + drums + R"("})");
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(matrix.isOpen());
    CHECK(std::string(SDL_GetWindowTitle(routing.panel.window()->sdl())) == "Routing");
    CHECK(routing.root().find("routing.title")->valueText() ==
          SDL_GetWindowTitle(routing.panel.window()->sdl()));
    const auto& m = matrix.model();
    const std::string keys = routing.named("Keys");
    // Rules: a channel takes no strip audio; the master is terminal; Drums -> Verb feeds back.
    CHECK_FALSE(m.blocked(routing.row(drums), routing.col(keys)).empty());
    CHECK_FALSE(m.blocked(routing.row("tr_0"), routing.col(drums)).empty());
    CHECK(m.blocked(routing.row(drums), routing.col(verb)).find("feed back") != std::string::npos);
    CHECK(m.blocked(routing.row(keys), routing.col(drums)).empty());
    // Hovering a blocked cell says why.
    auto* grid = matrix.grid();
    REQUIRE(grid);
    f.snapshot("routing-open.png", &routing.root());
    // A click on an allowed cell selects it; a double click there sends (one
    // version) and the new send is the one the controls show.
    const auto v = f.app->head().version;
    REQUIRE(matrix.clickCell(routing.row(keys), routing.col(drums)));
    CHECK(f.app->head().version == v);
    CHECK(matrix.isSelected(routing.row(keys), routing.col(drums)));
    REQUIRE(matrix.doubleClickCell(routing.row(keys), routing.col(drums)));
    CHECK(f.app->head().version == v + 1);
    REQUIRE(matrix.selectedSend());
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).size() == 1);
    // A blocked double click changes nothing.
    CHECK_FALSE(matrix.doubleClickCell(routing.row(drums), routing.col(verb)));
    CHECK(f.app->head().version == v + 1);
    REQUIRE(matrix.clickCell(routing.row(keys), routing.col(drums)));
    // Edit the send: the level (the fader's one-shot: a double click or the
    // wheel), pre-fader, mute; then remove it.
    REQUIRE(matrix.volumeControl());
    matrix.volumeControl()->onChange(-6.0, ui::Gesture::Set);
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->volumeDb ==
          doctest::Approx(-6.0));
    CHECK(routing.root().find("routing.volume.value")->valueText() == "-6.0 dB");
    REQUIRE(routing.root().click("routing.tap.pre"));
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->tap == "pre_fader");
    REQUIRE(routing.root().click("routing.mute"));
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->mute);
    f.snapshot("routing-send.png", &routing.root());
    // Channels: the menu's second row swaps left and right (route.set channels).
    REQUIRE(routing.root().click("routing.channels"));
    routing.root().frame(false);
    routing.menuRow("routing.channels.menu", 1);
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->mapTo ==
          std::vector<int>{2, 1});
    CHECK(routing.root().find("routing.channels")->valueText() == "Swap R/L");
    // A 4-channel destination offers its aux pair: row 7, "1/2 -> 3/4".
    f.exec("track.set", R"({"track":")" + drums + R"(","channels":4})");
    matrix.sync();
    REQUIRE(routing.root().click("routing.channels"));
    routing.root().frame(false);
    routing.menuRow("routing.channels.menu", 7);
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->mapTo ==
          std::vector<int>{3, 4});
    CHECK(routing.root().find("routing.channels")->valueText() == "1/2\u21923/4");
    REQUIRE(routing.root().click("routing.phase"));
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->phaseInvert);
    f.snapshot("routing-channels.png", &routing.root());
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).empty());
    // Changes from elsewhere arrive on sync.
    f.exec("route.add", R"({"from":")" + keys + R"(","to":")" + verb + R"("})");
    matrix.sync();
    CHECK(m.sendsAt(routing.row(keys), routing.col(verb)).size() == 1);
    // A double click on the parent's cell toggles the parent send.
    REQUIRE(matrix.doubleClickCell(routing.row(keys), routing.col("tr_0")));
    CHECK_FALSE(f.app->head().tracks.find(*model::Id::parse(keys))->parentSend.enabled);
    REQUIRE(matrix.doubleClickCell(routing.row(keys), routing.col("tr_0")));
    CHECK(f.app->head().tracks.find(*model::Id::parse(keys))->parentSend.enabled);
    REQUIRE(routing.root().click("routing.close"));
    CHECK_FALSE(matrix.isOpen());
    CHECK(routing.root().focused() == nullptr);
}

TEST_CASE("routing matrix: a send shows what a drawn curve plays, and a hand on a control wins") {
    Fixture f;
    if (!f.ok) return;
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const std::string keys = routing.named("Keys");
    const std::string send = f.exec("route.add", R"({"from":")" + keys + R"(","to":")" + verb +
                                                     R"(","volume_db":-3})")["id"]
                                 .asString();
    const auto draw = [&](const char* param, double before, double after) {
        const auto point = [&](double beat, double value) {
            return "{\"beat\":" + std::to_string(beat) + ",\"value\":" + std::to_string(value) +
                   "}";
        };
        f.exec("env.add", R"({"route":")" + send + R"(","param":")" + param + R"(","points":[)" +
                              point(0, before) + "," + point(4, before) + "," + point(4, after) +
                              "," + point(8, after) + "]}");
    };
    draw("volume", -20, -10);
    draw("pan", -50, 50);
    draw("mute", 0, 1);
    matrix.sync();
    REQUIRE(matrix.clickCell(routing.row(keys), routing.col(verb)));
    const auto level = [&] { return routing.root().find("routing.volume.value")->valueText(); };
    const auto mute = [&] { return routing.root().find("routing.mute")->valueText(); };
    const auto at = [&](double beat) {
        f.exec("transport.seek", R"({"beat":)" + std::to_string(beat) + "}");
        matrix.sync();
        routing.root().frame(false);
        return level();
    };
    CHECK(at(1) == "-20.0 dB");
    CHECK(matrix.panControl()->value() == -50);
    CHECK(mute() == "Mute");
    CHECK(at(6) == "-10.0 dB");
    CHECK(matrix.volumeControl()->value() == doctest::Approx(-10));
    CHECK(matrix.panControl()->value() == 50);
    CHECK(mute() == "Unmute");
    f.snapshot("routing-drawn.png", &routing.root());
    matrix.sync();
    CHECK_FALSE(routing.root().wantsFrame());  // nothing moves, nothing is drawn

    const ui::Rect b = matrix.volumeControl()->bounds();
    const ui::Point from{b.x + b.w / 2, b.y + b.h / 2}, to{from.x + 20, from.y};
    routing.root().pointer({ui::PointerEvent::Type::Down, from, 1});
    routing.root().pointer({ui::PointerEvent::Type::Move, to, 1});
    const double held = matrix.volumeControl()->value();
    CHECK(held > -10);
    at(1);
    CHECK(matrix.volumeControl()->value() == held);
    CHECK(matrix.panControl()->value() == -50);
    routing.root().pointer({ui::PointerEvent::Type::Up, to, 1});
    matrix.sync();
    CHECK(level() == "-20.0 dB");
}

TEST_CASE("routing matrix: a rack's In modules are columns; a cell sends into one") {
    Fixture f;
    if (!f.ok) return;
    const std::string synth = f.exec("track.add", R"({"name":"Synth"})")["track"].asString();
    const std::string rack =
        f.exec("rack.add", R"({"track":")" + synth + R"("})")["rack"].asString();
    const std::string in =
        f.exec("module.add", R"({"rack":")" + rack + R"(","type":"in"})")["module"].asString();
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(matrix.isOpen());
    const auto& m = matrix.model();
    const std::size_t col = routing.col(in);
    // The In module's column follows its channel's, named as the input menu names an Out.
    CHECK(m.destinations[col].kind == "module");
    CHECK(m.destinations[col].name == "Synth \u00bb In 1");
    CHECK(m.destinations[col].track == synth);
    REQUIRE(col > 0);
    CHECK(m.destinations[col - 1].id == synth);
    const std::string keys = routing.named("Keys");
    // The rack's own channel would feed back (its Out is the channel's input);
    // the master is terminal; another channel may send.
    CHECK(m.blocked(routing.row(synth, 1), col) ==
          "it would feed back: Synth (rack) -> Synth -> Synth (rack)");  // by name
    CHECK_FALSE(m.blocked(routing.row("tr_0", 1), col).empty());
    CHECK(m.blocked(routing.row(keys, 1), col).empty());
    // The rack's Out route is the channel's input, not a send.
    CHECK(m.sends.empty());
    CHECK(matrix.status().starts_with("0 sends"));
    CHECK_FALSE(matrix.doubleClickCell(routing.row(synth, 1), col));
    // A double click sends Keys into the In module (route.add {to: mo_N}), one version.
    const auto v = f.app->head().version;
    REQUIRE(matrix.clickCell(routing.row(keys, 1), col));
    REQUIRE(matrix.doubleClickCell(routing.row(keys, 1), col));
    CHECK(f.app->head().version == v + 1);
    REQUIRE(m.sendsAt(routing.row(keys, 1), col).size() == 1);
    const std::string send = m.sendsAt(routing.row(keys, 1), col).front()->id;
    CHECK(matrix.selectedSend() == send);
    const model::Route* r = f.app->head().routes.find(*model::Id::parse(send));
    REQUIRE(r);
    CHECK(r->to.module == model::Id::parse(in));
    CHECK(r->from.track == model::Id::parse(keys));
    CHECK(matrix.status().starts_with("1 sends"));
    // It edits as any send: the level, the tap, mute.
    REQUIRE(matrix.volumeControl());
    matrix.volumeControl()->onChange(-6.0, ui::Gesture::Set);
    CHECK(f.app->head().routes.find(*model::Id::parse(send))->volumeDb == doctest::Approx(-6.0));
    REQUIRE(routing.root().click("routing.tap.pre"));
    CHECK(m.sendsAt(routing.row(keys, 1), col).front()->tap == "pre_fader");
    REQUIRE(routing.root().click("routing.mute"));
    CHECK(m.sendsAt(routing.row(keys, 1), col).front()->mute);
    f.snapshot("routing-rack-in.png", &routing.root());
    // Remove takes it away.
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(m.sendsAt(routing.row(keys, 1), col).empty());
    CHECK_FALSE(f.app->head().routes.find(*model::Id::parse(send)));
    // An auxiliary pair sends into the In module's pair.
    f.exec("track.set", R"({"track":")" + keys + R"(","channels":4})");
    matrix.sync();
    REQUIRE(matrix.doubleClickCell(routing.row(keys, 3), col));
    REQUIRE(m.sendsAt(routing.row(keys, 3), col).size() == 1);
    CHECK(m.sendsAt(routing.row(keys, 1), col).empty());
    const model::Route* aux = f.app->head().routes.find(
        *model::Id::parse(m.sendsAt(routing.row(keys, 3), col).front()->id));
    REQUIRE(aux);
    CHECK(aux->to.module == model::Id::parse(in));
    CHECK(aux->channels.from == std::vector<int>{3, 4});
    CHECK(aux->channels.to == std::vector<int>{1, 2});
}

TEST_CASE("routing matrix: any pair of a track keys a plug-in, on any pair its key has") {
    Fixture f({FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    const std::string bed =
        f.exec("track.add", R"({"name":"Bed","channels":6})")["track"].asString();
    const std::string keys = f.exec("track.add", R"({"name":"Film"})")["track"].asString();
    const auto add = [&](const char* plugin) {
        return f.exec("fx.add", R"({"track":")" + keys + R"(","plugin":")" + plugin + R"("})")["fx"]
            .asString();
    };
    const std::string wide = add("com.suppleaudio.test.surround-keymix"),
                      stereo = add("com.suppleaudio.test.keymix");
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const auto& m = matrix.model();
    const auto route = [&](std::size_t row, std::size_t col) {
        REQUIRE(m.sendsAt(row, col).size() == 1);
        return *f.app->head().routes.find(*model::Id::parse(m.sendsAt(row, col).front()->id));
    };
    const std::size_t centre = routing.row(bed, 3);
    CHECK(m.blocked(centre, routing.col(stereo)).empty());
    REQUIRE(matrix.doubleClickCell(centre, routing.col(stereo)));
    CHECK(route(centre, routing.col(stereo)).channels.from == std::vector<int>{3, 4});
    CHECK(route(centre, routing.col(stereo)).channels.to == std::vector<int>{1, 2});
    CHECK_FALSE(m.blocked(routing.row(keys, 1), routing.col(stereo)).empty());  // its own track

    // The channels menu names the pairs the plug-in's key has.
    REQUIRE(matrix.doubleClickCell(centre, routing.col(wide)));
    const auto choices = [&] {
        REQUIRE(routing.root().click("routing.channels"));
        const auto shown = ui::menuItems(*routing.root().find("routing.channels.menu"));
        std::vector<ui::MenuItem> items(shown.begin(), shown.end());
        routing.root().closePopup();
        return items;
    };
    auto items = choices();
    const auto same = std::ranges::find(items, "3/4 → 3/4", &ui::MenuItem::label);
    REQUIRE(same != items.end());
    same->run();
    CHECK(route(centre, routing.col(wide)).channels.to == std::vector<int>{3, 4});
    CHECK(std::ranges::find(items, "3/4 → 5/6", &ui::MenuItem::label) != items.end());
    REQUIRE(matrix.clickCell(centre, routing.col(stereo)));
    items = choices();
    CHECK(std::ranges::find(items, "3/4 → 1/2", &ui::MenuItem::label) != items.end());
    CHECK(std::ranges::find(items, "3/4 → 3/4", &ui::MenuItem::label) == items.end());
}

TEST_CASE("routing matrix: a rack's Out rows send to busses and masters only") {
    Fixture f;
    if (!f.ok) return;
    const std::string synth = f.exec("track.add", R"({"name":"Synth"})")["track"].asString();
    const auto added = f.exec("rack.add", R"({"track":")" + synth + R"("})");
    const std::string out = added.find("out")->asString();
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(matrix.isOpen());
    const auto& m = matrix.model();
    const std::string keys = routing.named("Keys");
    // The Out's row follows its channel's, one level in, named as the input menu names it.
    const std::size_t o = routing.row(out, 1);
    CHECK(o == routing.row(synth, 1) + 1);
    CHECK(m.sources[o].type == "rack_out");
    CHECK(m.sources[o].name == "Synth » Out 1");
    CHECK(m.sources[o].depth == m.sources[routing.row(synth, 1)].depth + 1);
    // Busses and masters are open; channels (its own and others) are not.
    CHECK(m.blocked(o, routing.col(verb, "track")).empty());
    CHECK(m.blocked(o, routing.col("tr_0", "track")).empty());
    CHECK(m.blocked(o, routing.col(keys, "track")) == "a rack's Out sends to busses and masters");
    CHECK_FALSE(m.blocked(o, routing.col(synth, "track")).empty());
    // The hover text names the home whose mute and solo a send follows.
    CHECK(m.sources[o].track == synth);
    CHECK(matrix.hoverText(o, routing.col(verb, "track")) ==
          "Synth » Out 1 → Verb: double-click to send; follows Synth's mute and solo");
    // Its being the channel's input is not a send.
    CHECK(m.sends.empty());
    CHECK_FALSE(matrix.doubleClickCell(o, routing.col(keys, "track")));
    // A double click sends it to the buss, one version.
    const auto v = f.app->head().version;
    REQUIRE(matrix.doubleClickCell(o, routing.col(verb, "track")));
    CHECK(f.app->head().version == v + 1);
    REQUIRE(m.sendsAt(o, routing.col(verb, "track")).size() == 1);
    const std::string send = m.sendsAt(o, routing.col(verb, "track")).front()->id;
    CHECK(matrix.selectedSend() == send);
    const model::Route* r = f.app->head().routes.find(*model::Id::parse(send));
    REQUIRE(r);
    CHECK(r->from.module == model::Id::parse(out));
    CHECK(r->to.track == model::Id::parse(verb));
    CHECK(matrix.status().starts_with("1 sends"));
    // Level and mute edit it; the tap, pan, channels and polarity do not apply.
    REQUIRE(matrix.volumeControl());
    matrix.volumeControl()->onChange(-6.0, ui::Gesture::Set);
    CHECK(f.app->head().routes.find(*model::Id::parse(send))->volumeDb == doctest::Approx(-6.0));
    CHECK(matrix.hoverText(o, routing.col(verb, "track"))
              .ends_with("; follows Synth's mute and solo — click to select"));
    CHECK(matrix.hoverText(o, routing.col(verb, "track")).find("post_fader") == std::string::npos);
    CHECK(matrix.volumeControl()->enabled);
    CHECK_FALSE(matrix.panControl()->enabled);
    for (const char* id : {"routing.tap.post", "routing.tap.pre", "routing.tap.prefx",
                           "routing.channels", "routing.phase"}) {
        CAPTURE(id);
        const auto* control = routing.root().find(id);
        REQUIRE(control);
        CHECK_FALSE(control->enabled);
    }
    REQUIRE(routing.root().click("routing.mute"));
    CHECK(f.app->head().routes.find(*model::Id::parse(send))->mute);
    routing.root().frame(false);
    f.snapshot("routing-rack-send.png", &routing.root());
    // A strip send's controls come back with a strip send selected.
    REQUIRE(matrix.doubleClickCell(routing.row(keys, 1), routing.col(verb, "track")));
    CHECK(matrix.panControl()->enabled);
    // Remove takes the rack send away.
    REQUIRE(matrix.clickCell(o, routing.col(verb, "track")));
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(m.sendsAt(o, routing.col(verb, "track")).empty());
    CHECK_FALSE(f.app->head().routes.find(*model::Id::parse(send)));
}

TEST_CASE("routing matrix: a channel's hardware or MIDI input is not a send") {
    Fixture f;
    if (!f.ok) return;
    // Both inputs are routes with no source strip.
    const std::string mic = f.exec("track.add", R"({"name":"Mic"})")["track"].asString();
    const std::string keys = f.exec("track.add", R"({"name":"Keyboard"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + mic + R"(","record_input":[1, 2]})");
    f.exec("track.set", R"({"track":")" + keys + R"(","record_midi":"*"})");
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(matrix.isOpen());
    CHECK(matrix.model().sends.empty());
    CHECK(matrix.status().starts_with("0 sends"));
    // A real send still counts beside them.
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    f.exec("route.add", R"({"from":")" + mic + R"(","to":")" + verb + R"("})");
    matrix.sync();
    CHECK(matrix.model().sends.size() == 1);
    CHECK(matrix.status().starts_with("1 sends"));
}

TEST_CASE(
    "routing matrix: cells select by click, Ctrl, Shift, row and column; controls act on all") {
    Fixture f;
    if (!f.ok) return;
    const std::string drums =
        f.exec("track.add", R"({"type":"buss","name":"Drums"})")["track"].asString();
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const auto& m = matrix.model();
    const std::string keys = routing.named("Keys");
    // Through the grid: a click selects, a double click sends.
    auto* grid = matrix.grid();
    REQUIRE(grid);
    const auto at = matrix.cellCentre(routing.row(keys), routing.col(drums));
    auto before = f.steps();
    routing.click(at);
    CHECK(f.steps() == before);
    CHECK(matrix.selectedCells() == 1);
    routing.click(at, {.clicks = 2});
    CHECK(f.steps() == before + 1);
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).size() == 1);
    // Add, over a cell and Ctrl+click another: the one without a send gets one.
    REQUIRE(matrix.clickCell(routing.row(keys), routing.col(verb), ui::kCtrl));
    CHECK(matrix.selectedCells() == 2);
    before = f.steps();
    REQUIRE(routing.root().click("routing.add"));
    CHECK(f.steps() == before + 1);
    REQUIRE(m.sendsAt(routing.row(keys), routing.col(verb)).size() == 1);
    CHECK(matrix.selectedSends().size() == 2);
    // A level drag moves both by the same dB (one undo step); the shown send
    // is the last one clicked.
    f.exec("route.set", R"({"route":")" +
                            m.sendsAt(routing.row(keys), routing.col(verb)).front()->id +
                            R"(","volume_db":-3})");
    matrix.sync();
    auto* fader = matrix.volumeControl();
    before = f.steps();
    fader->onChange(-3, ui::Gesture::Begin);
    fader->onChange(-6, ui::Gesture::Move);
    fader->onChange(-9, ui::Gesture::Move);
    fader->onChange(-9, ui::Gesture::End);
    CHECK(f.steps() == before + 1);
    CHECK(m.sendsAt(routing.row(keys), routing.col(verb)).front()->volumeDb ==
          doctest::Approx(-9.0));
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).front()->volumeDb ==
          doctest::Approx(-6.0));
    // Pan and mute go to both.
    matrix.panControl()->onChange(-40, ui::Gesture::Set);
    REQUIRE(routing.root().click("routing.mute"));
    for (const std::string& to : {drums, verb}) {
        CHECK(m.sendsAt(routing.row(keys), routing.col(to)).front()->pan == doctest::Approx(-40.0));
        CHECK(m.sendsAt(routing.row(keys), routing.col(to)).front()->mute);
    }
    // Shift+click: the rectangle from the anchor. A row's name: all of it.
    REQUIRE(matrix.clickCell(routing.row(drums), routing.col(drums)));
    REQUIRE(matrix.clickCell(routing.row(verb), routing.col(verb), ui::kShift));
    CHECK(matrix.selectedCells() == 4);
    matrix.clickRow(routing.row(keys));
    CHECK(matrix.selectedCells() == m.destinations.size());
    CHECK(matrix.selectedSends().size() == 2);
    matrix.clickColumn(routing.col(drums), ui::kCtrl);
    CHECK(matrix.isSelected(routing.row(verb), routing.col(drums)));
    matrix.selectAll();
    CHECK(matrix.selectedCells() == m.sources.size() * m.destinations.size());
    // Remove over the keys row: both sends, and its parent send, in one step.
    matrix.clickRow(routing.row(keys));
    before = f.steps();
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(f.steps() == before + 1);
    CHECK(m.sendsAt(routing.row(keys), routing.col(drums)).empty());
    CHECK(m.sendsAt(routing.row(keys), routing.col(verb)).empty());
    CHECK_FALSE(f.app->head().tracks.find(*model::Id::parse(keys))->parentSend.enabled);
    f.snapshot("routing-selection.png", &routing.root());
}

TEST_CASE(
    "routing matrix: a right-click learns MIDI for the selected sends; a knob follows the last") {
    Fixture f;
    if (!f.ok) return;
    f.app->attachCommands(*f.dispatcher);  // learned controls move through the bus
    const std::string drums =
        f.exec("track.add", R"({"type":"buss","name":"Drums"})")["track"].asString();
    const std::string verb =
        f.exec("track.add", R"({"type":"buss","name":"Verb"})")["track"].asString();
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const auto& m = matrix.model();
    const std::size_t keys = routing.row(routing.named("Keys"));
    const std::size_t toDrums = routing.col(drums), toVerb = routing.col(verb);
    REQUIRE(matrix.doubleClickCell(keys, toDrums));
    REQUIRE(matrix.doubleClickCell(keys, toVerb));
    REQUIRE(matrix.clickCell(keys, toDrums));
    REQUIRE(matrix.clickCell(keys, toVerb, ui::kCtrl));  // shown: the Verb send
    REQUIRE(matrix.selectedSends().size() == 2);
    const std::string drumsSend = m.sendsAt(keys, toDrums).front()->id;
    const std::string verbSend = m.sendsAt(keys, toVerb).front()->id;
    auto route = [&](const std::string& id) {
        return *f.app->head().routes.find(*model::Id::parse(id));
    };

    // A right-click on the level: its menu, then the dialog; OK binds both.
    const ui::Rect level = matrix.volumeControl()->bounds();
    const ui::Point at{level.x + level.w / 2, level.y + level.h / 2};
    routing.rightClick(at);
    routing.root().frame(false);
    ui::Node* menu = routing.root().find("strip.learn.menu");
    REQUIRE(menu);
    CHECK(ui::menuItems(*menu)[0].label == "MIDI learn: Volume…");
    routing.menuRow("strip.learn.menu", 0);
    REQUIRE(routing.root().find("learn"));
    engine::EngineApp::ControlEvent cc;
    cc.midi.bytes[0] = 0xb0;
    cc.midi.bytes[1] = 30;
    cc.midi.bytes[2] = 100;
    f.actions->controls().hear({cc});
    auto before = f.steps();
    REQUIRE(routing.root().click("learn.ok"));
    CHECK(f.steps() == before + 1);
    for (const std::string& id : {drumsSend, verbSend}) {
        REQUIRE(route(id).learn.size() == 1);
        CHECK(route(id).learn[0].param == "volume");
        CHECK(route(id).learn[0].control.number == 30);
    }

    // "Routing: last touched send (MIDI CC)" on an encoder moves the send
    // whose level the matrix moved last: the shown one.
    matrix.volumeControl()->onChange(-6, ui::Gesture::Set);
    gui::ActionControl binding;
    binding.action = "control.route.last";
    binding.control = {model::ControlKind::Cc, 1, 31, ""};
    binding.mode = model::ControlMode::Relative1;
    f.actions->controls().map().bind(binding);
    cc.midi.bytes[1] = 31;
    cc.midi.bytes[2] = 2;  // two steps up
    f.actions->controls().hear({cc});
    CHECK(route(verbSend).volumeDb == doctest::Approx(fader::db(fader::position(-6) + 2.0 / 128)));
    CHECK(route(drumsSend).volumeDb == doctest::Approx(-6.0));
}

TEST_CASE("routing matrix: a multi-out instrument's outputs get rows that send them") {
    Fixture f({FIXTURE_CLAP_PATH});
    if (!f.ok) return;
    const std::string drums = f.exec("track.add", R"({"name":"Drums"})")["track"].asString();
    const std::string kick =
        f.exec("track.add", R"({"type":"buss","name":"Kick"})")["track"].asString();
    f.exec("fx.add", R"({"track":")" + drums + R"(","plugin":"com.suppleaudio.test.multiout"})");
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const auto& m = matrix.model();
    const std::size_t main = routing.row(drums, 1);
    REQUIRE(main + 2 < m.sources.size());
    // Under the strip's own row: its outputs' pairs, by their names.
    CHECK(m.sources[main + 1].id == drums);
    CHECK(m.sources[main + 1].pair == 3);
    CHECK(m.sources[main + 1].name == "3/4  Kick");
    CHECK(m.sources[main + 2].name == "5/6  Snare");
    const std::size_t col = routing.col(kick);
    // A double click on the Kick row sends 3/4 to the buss's main pair; its
    // cell alone shows it.
    REQUIRE(matrix.doubleClickCell(main + 1, col));
    CHECK(m.sendsAt(main + 1, col).size() == 1);
    CHECK(m.sendsAt(main, col).empty());
    CHECK(m.sendsAt(main + 2, col).empty());
    REQUIRE(f.app->head().routes.size() == 1);
    const model::Route& route = *f.app->head().routes.begin()->value;
    CHECK(route.channels.from == std::vector<int>{3, 4});
    CHECK(route.channels.to == std::vector<int>{1, 2});
    CHECK(routing.root().find("routing.send")->valueText().find("Drums 3/4  Kick") == 0);
    // An auxiliary pair's send leaves room for the main pair's (and a send drag's).
    const auto drumsId = *model::Id::parse(drums), kickId = *model::Id::parse(kick);
    CHECK_FALSE(model::sendsTo(f.app->head(), drumsId, kickId));
    REQUIRE(matrix.doubleClickCell(main, col));
    CHECK(m.sendsAt(main, col).size() == 1);
    CHECK(model::sendsTo(f.app->head(), drumsId, kickId));
    CHECK(f.app->head().routes.size() == 2);
    f.snapshot("routing-multiout.png", &routing.root());
}

TEST_CASE("routing matrix clamps scrolling when channel rows are deleted") {
    Fixture f;
    REQUIRE(f.ok);
    std::vector<std::string> tracks;
    for (int i = 0; i < 30; ++i)
        tracks.push_back(
            f.exec("track.add", R"({"type":"buss","name":"Bus"})")["track"].asString());
    Routing routing(f);
    auto& matrix = routing.matrix;
    routing.open();
    const auto bounds = matrix.grid()->bounds();
    ui::PointerEvent wheel;
    wheel.type = ui::PointerEvent::Type::Wheel;
    wheel.pos = matrix.cellCentre(0, 0);
    wheel.wheelY = -100;
    wheel.wheelX = -100;
    matrix.grid()->onPointer(wheel);
    for (const auto& track : tracks) f.exec("track.remove", R"({"track":")" + track + R"("})");
    matrix.sync();
    routing.root().frame(false);
    // Row zero and column zero return to their ordinary screen positions.
    ui::PointerEvent hover;
    hover.type = ui::PointerEvent::Type::Move;
    hover.pos = matrix.cellCentre(0, 0);
    CHECK(bounds.contains(hover.pos));
    CHECK(hover.pos.x >= wheel.pos.x);
    CHECK(hover.pos.y >= wheel.pos.y);
    matrix.grid()->onPointer(hover);
    auto* status = routing.root().find("routing.status");
    REQUIRE(status);
    CHECK(status->valueText().find(matrix.model().blocked(0, 0)) != std::string::npos);
    CHECK(status->valueText().find("not allowed") != std::string::npos);
    // The pointer says so too, and only over a cell that cannot be connected.
    CHECK(matrix.grid()->cursorAt(hover.pos) == ui::Cursor::NotAllowed);
    std::size_t open = 0;
    while (open < matrix.model().destinations.size() && !matrix.model().blocked(0, open).empty())
        ++open;
    REQUIRE(open < matrix.model().destinations.size());
    CHECK(matrix.grid()->cursorAt(matrix.cellCentre(0, open)) == ui::Cursor::Arrow);
    CHECK(matrix.grid()->cursorAt({bounds.x + 20, bounds.y + 123}) ==
          ui::Cursor::Arrow);  // a label
}

TEST_CASE("routing matrix: MIDI mode exposes channels and note modules with MIDI controls") {
    Fixture f;
    if (!f.ok) return;
    const auto channel = f.exec("track.add", R"({"name":"MIDI target"})")["track"].asString();
    f.exec("track.add", R"({"name":"Hidden buss","type":"buss"})");
    const auto rack = f.exec("rack.add", R"({"track":")" + channel + R"("})")["rack"].asString();
    const auto notes = f.exec("module.add", R"({"rack":")" + rack +
                                                R"(","type":"notes","source":"none"})")["module"]
                           .asString();
    const auto output =
        f.exec("module.add", R"({"rack":")" + rack + R"(","type":"notes_out"})")["module"]
            .asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(routing.root().click("routing.mode.midi"));
    routing.root().frame(false);
    REQUIRE(matrix.mode() == gui::RoutingMode::Midi);
    // The switch shows the mode: the MIDI tab lit, the Audio tab not.
    const auto tab = [&](const char* id) {
        return static_cast<const ui::Toggle*>(routing.root().find(id))->on();
    };
    CHECK(tab("routing.mode.midi"));
    CHECK_FALSE(tab("routing.mode.audio"));
    REQUIRE(routing.root().click("routing.mode.midi"));  // the lit tab stays lit
    CHECK(tab("routing.mode.midi"));
    CHECK(matrix.mode() == gui::RoutingMode::Midi);
    const auto& model = matrix.model();
    bool hasOutput = false, hasNotes = false;
    std::size_t row = 0, col = 0;
    for (std::size_t i = 0; i < model.sources.size(); ++i) {
        const auto& s = model.sources[i];
        CHECK(s.type != "buss");
        CHECK(s.type != "master");
        if (s.id == output) {
            hasOutput = true;
            CHECK(s.name.ends_with("Note Out"));
            row = i;
        }
    }
    for (std::size_t i = 0; i < model.destinations.size(); ++i) {
        const auto& d = model.destinations[i];
        CHECK(d.type != "buss");
        CHECK(d.type != "master");
        if (d.id == notes) {
            hasNotes = true;
            CHECK(d.name.ends_with("Notes"));
        }
        if (d.id == channel) col = i;
    }
    REQUIRE(hasOutput);
    REQUIRE(hasNotes);
    REQUIRE(matrix.doubleClickCell(row, col));
    routing.root().frame(false);
    REQUIRE(model.sendsAt(row, col).size() == 1);
    CHECK_FALSE(matrix.volumeControl()->visible);
    CHECK(routing.root().find("routing.midi.from")->visible);
    CHECK(routing.root().find("routing.midi.to")->visible);
    REQUIRE(routing.root().click("routing.tap.prefx"));
    CHECK(model.sendsAt(row, col).front()->tap == "pre_fx");
    f.snapshot("routing-midi.png", &routing.root());
    REQUIRE(routing.root().click("routing.mute"));
    CHECK(model.sendsAt(row, col).front()->mute);
    REQUIRE(routing.root().click("routing.midi.from"));
    CHECK(routing.root().find("routing.midi.channels") != nullptr);
    routing.root().closePopup();
    // A double-click on a send selects it, in both modes; Remove removes it.
    REQUIRE(matrix.doubleClickCell(row, col));
    CHECK(model.sendsAt(row, col).size() == 1);
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(model.sendsAt(row, col).empty());
    REQUIRE(routing.root().click("routing.mode.audio"));
    CHECK(matrix.mode() == gui::RoutingMode::Audio);
    CHECK(tab("routing.mode.audio"));
    CHECK_FALSE(tab("routing.mode.midi"));
    f.snapshot("routing-audio.png", &routing.root());
    CHECK(matrix.volumeControl()->visible);
    matrix.setMode(gui::RoutingMode::Midi);
    matrix.close();
    matrix.open();
    CHECK(matrix.mode() == gui::RoutingMode::Midi);
}

TEST_CASE("routing matrix: hardware ports share input assignments and output menus") {
    Fixture f;
    if (!f.ok) return;
    auto input = json::Value::object({{"enabled", true}});
    auto output = input;
    output["clock"] = true;
    REQUIRE(f.app->setMidiPreferences({{"Keyboard", input}}, {{"Synth", output}}, false));
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    routing.open();
    REQUIRE(routing.root().click("routing.mode.hardware"));
    routing.root().frame(false);
    REQUIRE(matrix.mode() == gui::RoutingMode::HardwareMidi);
    const auto& model = matrix.model();
    REQUIRE(model.sources.front().type == "midi_input");
    std::size_t row = 0, col = 0, out = 0;
    for (std::size_t i = 0; i < model.sources.size(); ++i)
        if (model.sources[i].type == "channel") row = i;
    for (std::size_t i = 0; i < model.destinations.size(); ++i) {
        if (model.destinations[i].kind == "track") col = i;
        if (model.destinations[i].kind == "midi_output") out = i;
    }
    REQUIRE(matrix.doubleClickCell(0, col));
    CHECK(model.sendsAt(0, col).size() == 1);
    REQUIRE(matrix.clickCell(0, col));
    REQUIRE(matrix.removeSelected());
    CHECK(model.sendsAt(0, col).empty());
    REQUIRE(matrix.doubleClickCell(row, out));
    REQUIRE(model.sendsAt(row, out).size() == 1);
    CHECK_FALSE(matrix.volumeControl()->visible);
    // A stored clock record with no device running sends nothing: no mark.
    CHECK_FALSE(model.destinations[out].clock);
    CHECK_FALSE(static_cast<ui::Toggle*>(routing.root().find("routing.mode.midi"))->on());
    CHECK(static_cast<ui::Toggle*>(routing.root().find("routing.mode.hardware"))->on());
    // Drive the header's actual right-click path, then inspect and invoke its menu.
    REQUIRE(routing.headerMenu(out));
    auto* menu = routing.root().find("routing.port.menu");
    REQUIRE(menu);
    const auto items = ui::menuItems(*menu);
    auto item = [&](const std::string& label) -> const ui::MenuItem& {
        for (const auto& i : items)
            if (i.label == label) return i;
        FAIL("no menu item " << label);
        return items.front();
    };
    REQUIRE(items.size() == 10);  // Enabled | five clock items | Reset, Timing offset
    CHECK(item("Enabled").checked);
    CHECK(item("Send clock").checked);
    CHECK(item("Reset notes on stop").checked);
    CHECK(items.back().label == "Timing offset…");
    auto timing = item("Timing offset…").run;
    routing.root().closePopup();
    timing();
    routing.root().frame(false);
    auto* field = static_cast<ui::TextField*>(routing.root().find("routing.port.offset.value"));
    REQUIRE(field);
    REQUIRE(routing.root().find("routing.port.offset.lead"));
    CHECK(routing.root().find("routing.port.offset.lead")->valueText().find("all audio") !=
          std::string::npos);
    field->setText("-3.5");
    REQUIRE(routing.root().click("routing.port.offset.apply"));
    CHECK(engine::midiPortSettings(f.app->midiOutputsPreferences(), "Synth").offsetMs == -3.5);
    auto settings = matrix.midiPortMenu(true, "Synth");
    REQUIRE(settings[0].label == "Enabled");
    settings[0].run();
    CHECK_FALSE(engine::midiPortSettings(f.app->midiOutputsPreferences(), "Synth").enabled);
    f.snapshot("routing-hardware-midi.png", &routing.root());
    matrix.close();
    matrix.open();
    CHECK(matrix.mode() == gui::RoutingMode::HardwareMidi);
    routing.root().frame(false);
    REQUIRE(routing.root().click("routing.mode.midi"));
    CHECK(matrix.mode() == gui::RoutingMode::Midi);
}

TEST_CASE("routing matrix: wildcard input removal is atomic and replacements are explicit") {
    Fixture f;
    if (!f.ok) return;
    auto record = json::Value::object();
    REQUIRE(f.app->setMidiPreferences({{"Keyboard", record}, {"Pads", record}}, {}, false));
    const auto channel = f.exec("track.add", R"({"name":"Input target"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_midi":"*"})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareMidi);
    routing.open();
    const auto& model = matrix.model();
    const std::size_t col = routing.col(channel);
    REQUIRE(model.sendsAt(0, col).size() == 1);
    CHECK(model.sendsAt(0, col)[0]->allInputs);
    REQUIRE(matrix.clickCell(0, col));
    CHECK_FALSE(matrix.removeSelected());
    CHECK(matrix.status().find("All inputs (*)") != std::string::npos);
    CHECK(model.sendsAt(0, col).size() == 1);
    CHECK(model.sendsAt(1, col).size() == 1);
    matrix.clickColumn(col);
    REQUIRE(matrix.removeSelected());
    CHECK(model.sendsAt(0, col).empty());
    REQUIRE(matrix.doubleClickCell(0, col));
    REQUIRE(matrix.doubleClickCell(1, col));
    CHECK(matrix.status().find("replaces Keyboard") != std::string::npos);
    f.exec("track.set", R"({"track":")" + channel + R"(","record_midi":"*"})");
    matrix.sync();
    f.snapshot("routing-hardware-all-inputs.png", &routing.root());
}

TEST_CASE("routing matrix: output offset previews the prepared shared audio lead") {
    Fixture f;
    if (!f.ok) return;
    engine::DummyBackend backend({.midiOutputPorts = {"Synth"}});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.blockSize = 64, .midiOutputs = true},
                               {.anticipative = false, .workers = 0}));
    const auto source = f.exec("track.add", R"({"name":"Hardware notes"})")["track"].asString();
    f.exec("route.add", R"({"from":")" + source + R"(","to_midi":"Synth","midi":{}})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareMidi);
    routing.open();
    auto menu = matrix.midiPortMenu(true, "Synth");
    REQUIRE(menu.back().label == "Timing offset…");
    menu.back().run();
    routing.root().frame(false);
    auto* field = static_cast<ui::TextField*>(routing.root().find("routing.port.offset.value"));
    REQUIRE(field);
    routing.root().focus(field);
    field->selectAll();
    routing.root().text("-20");
    auto* lead = routing.root().find("routing.port.offset.lead");
    REQUIRE(lead);
    CHECK(lead->valueText() == "adds 20.0 ms latency to all audio");
    f.snapshot("routing-hardware-offset-lead.png", &routing.root());
}

TEST_CASE("routing matrix: an output header's menu sets clock output, its mark shows it sends") {
    Fixture f;
    if (!f.ok) return;
    engine::DummyBackend backend({.midiOutputPorts = {"Synth", "Drums"}});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.blockSize = 64, .midiOutputs = true},
                               {.anticipative = false, .workers = 0}));
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareMidi);
    routing.open();
    auto column = [&](const std::string& name) {
        for (const auto& d : matrix.model().destinations)
            if (d.kind == "midi_output" && d.name == name) return d;
        FAIL("no column " << name);
        return matrix.model().destinations.front();
    };
    auto run = [&](const std::string& port, const std::string& label) {
        for (auto& item : matrix.midiPortMenu(true, port))
            if (item.label == label) {
                REQUIRE(item.enabled);
                item.run();
                routing.root().frame(false);
                return;
            }
        FAIL("no menu item " << label);
    };
    auto menuItem = [&](const std::string& port, const std::string& label) {
        for (auto& item : matrix.midiPortMenu(true, port))
            if (item.label == label) return item;
        FAIL("no menu item " << label);
        return ui::MenuItem{};
    };
    CHECK_FALSE(column("Synth").clock);
    // Clock while stopped needs the clock.
    CHECK_FALSE(menuItem("Synth", "Clock while stopped").enabled);
    for (const char* label : {"Send clock", "Send transport", "Song Position Pointer", "MTC"})
        run("Synth", label);
    run("Synth", "Clock while stopped");
    const auto s = engine::midiPortSettings(f.app->midiOutputsPreferences(), "Synth");
    CHECK((s.clock && s.transport && s.spp && s.mtc && s.clockWhileStopped));
    CHECK(f.app->engine()->syncConfig().outputs[0].clock);
    CHECK(column("Synth").clock);
    CHECK_FALSE(column("Drums").clock);
    for (const char* label : {"Send clock", "Send transport", "Song Position Pointer", "MTC",
                              "Clock while stopped", "Reset notes on stop"})
        CHECK_MESSAGE(menuItem("Synth", label).checked, label);
    // Transport alone: no clock mark.
    run("Drums", "Send transport");
    CHECK_FALSE(column("Drums").clock);
    run("Synth", "Reset notes on stop");
    CHECK_FALSE(engine::midiPortSettings(f.app->midiOutputsPreferences(), "Synth").resetOnStop);
    f.snapshot("routing-hardware-clock.png", &routing.root());
    // The header's right-click opens the same menu.
    std::size_t out = 0;
    for (std::size_t i = 0; i < matrix.model().destinations.size(); ++i)
        if (matrix.model().destinations[i].name == "Synth") out = i;
    REQUIRE(routing.headerMenu(out));
    auto* menu = routing.root().find("routing.port.menu");
    REQUIRE(menu);
    CHECK(ui::menuItems(*menu).size() == 10);
    f.snapshot("routing-hardware-clock-menu.png", &routing.root());
    routing.root().closePopup();
    // Off again, every member back at its default: the record goes.
    for (const char* label : {"Clock while stopped", "Send clock", "Send transport",
                              "Song Position Pointer", "MTC", "Reset notes on stop"})
        run("Synth", label);
    CHECK_FALSE(f.app->midiOutputsPreferences().contains("Synth"));
    CHECK_FALSE(column("Synth").clock);
}

TEST_CASE("routing matrix: a single wildcard input cell can be removed") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.app->setMidiPreferences({{"Keyboard", json::Value::object()}}, {}, false));
    const auto channel = f.exec("track.add", R"({"name":"Single input"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_midi":"*"})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareMidi);
    routing.open();
    const auto& model = matrix.model();
    const std::size_t col = routing.col(channel);
    REQUIRE(model.sendsAt(0, col).size() == 1);
    CHECK(model.sendsAt(0, col)[0]->allInputs);
    REQUIRE(matrix.clickCell(0, col));
    REQUIRE(matrix.removeSelected());
    CHECK(model.sendsAt(0, col).empty());
}

namespace {
// A manual device naming its first ports, running `app`'s engine with
// `inputs` and `outputs` channels until it goes.
struct AudioGridDevice : engine::DummyBackend {
    engine::EngineApp& app;
    AudioGridDevice(engine::EngineApp& engineApp, std::uint32_t inputs, std::uint32_t outputs)
        : DummyBackend({.mode = Mode::Manual}), app(engineApp) {
        REQUIRE(app.startEngine(*this, {.blockSize = 64, .inputs = inputs, .outputs = outputs},
                                {.anticipative = false, .workers = 0}));
    }
    ~AudioGridDevice() override { app.stopEngine(); }
    std::vector<std::string> inputNames() const override { return {"Mic left", "Mic right"}; }
    std::vector<std::string> outputNames() const override {
        return {"Monitor left", "Monitor right"};
    }
};
std::size_t audioRow(const gui::RoutingMatrix& matrix, const std::string& signal, int side = 0) {
    const auto& rows = matrix.model().sources;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].signal == signal && rows[i].side == side) return i;
    FAIL("missing audio row " << signal << " side " << side);
    return 0;
}
std::size_t audioCol(const gui::RoutingMatrix& matrix, const std::string& signal, int side = 0) {
    const auto& cols = matrix.model().destinations;
    for (std::size_t i = 0; i < cols.size(); ++i)
        if (cols[i].signal == signal && cols[i].side == side) return i;
    FAIL("missing audio column " << signal << " side " << side);
    return 0;
}
std::vector<int> audioInput(const Fixture& f, const std::string& channel) {
    const auto& session = f.app->head();
    const auto* track = session.tracks.find(*model::Id::parse(channel));
    if (!track || !track->record.input) return {};
    const auto* route = session.routes.find(*track->record.input);
    return route && route->from.hwChannels ? *route->from.hwChannels : std::vector<int>{};
}
std::vector<int> audioOutput(const Fixture& f, const std::string& master = "tr_0") {
    const auto id = *model::Id::parse(master);
    return model::hardwareOutputs(*f.app->head().tracks.find(id), id);
}
}  // namespace

TEST_CASE("Hardware Audio: assignments replace inputs, edit masters and warn about LTC") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 4, 4);
    const auto channel = f.exec("track.add", R"({"name":"Vocal input"})")["track"].asString();
    const auto bus = f.exec("track.add", R"({"name":"Bus","type":"buss"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_midi":"Keyboard"})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    REQUIRE(f.actions->run("ui.routing.hardware_audio"));
    routing.root().frame(false);
    REQUIRE(matrix.mode() == gui::RoutingMode::HardwareAudio);
    CHECK_FALSE(matrix.volumeControl()->visible);
    const auto in = audioRow(matrix, "audio_in:1");
    const auto col = audioCol(matrix, channel);
    CHECK(matrix.model().sources[in].name.find("Mic left") != std::string::npos);
    CHECK(matrix.model().destinations[audioCol(matrix, "audio_out:1")].name.find("Monitor left") !=
          std::string::npos);
    ui::PointerEvent hover;
    hover.type = ui::PointerEvent::Type::Move;
    hover.pos = matrix.cellCentre(in, col);
    routing.root().pointer(hover);
    CHECK(routing.root().find("routing.status")->valueText().find("replaces MIDI input Keyboard") !=
          std::string::npos);
    REQUIRE(matrix.doubleClickCell(in, col));
    CHECK(audioInput(f, channel) == std::vector<int>{1, 2});
    CHECK_FALSE(model::midiInputRoute(f.app->head(), *model::Id::parse(channel)));
    CHECK(matrix.status().find("replaces MIDI input Keyboard") != std::string::npos);
    REQUIRE(matrix.clickCell(in, col));
    CHECK(routing.root().find("routing.send")->valueText() == "1 cell selected");
    REQUIRE(matrix.removeSelected());
    CHECK(audioInput(f, channel).empty());
    // A rack Out is replaced through the same existing track.set path.
    const auto rack = f.exec("rack.add", R"({"track":")" + channel + R"("})")["rack"].asString();
    const auto module =
        f.exec("module.add",
               R"({"rack":")" + rack + R"(","type":"out","label":"Record return"})")["module"]
            .asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_rack":")" + module + R"("})");
    matrix.sync();
    REQUIRE(matrix.doubleClickCell(in, col));
    CHECK(audioInput(f, channel) == std::vector<int>{1, 2});
    CHECK(matrix.status().find("replaces Record return") != std::string::npos);
    CHECK(matrix.status().find(module) == std::string::npos);
    const auto output = audioCol(matrix, "audio_out:3");
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "tr_0"), output));
    CHECK(audioOutput(f) == std::vector<int>{3, 4});
    CHECK(std::none_of(
        matrix.model().sources.begin(), matrix.model().sources.end(),
        [&](const auto& source) { return source.signal == channel || source.signal == bus; }));
    CHECK(std::all_of(matrix.model().sources.begin(), matrix.model().sources.end(),
                      [](const auto& source) {
                          return source.type == "audio_input" || source.type == "master";
                      }));
    CHECK_FALSE(matrix.doubleClickCell(in, output));
    f.exec("sync.set", R"({"ltc_output":true,"ltc_output_channel":3})");
    matrix.sync();
    CHECK(matrix.model().destinations[output].name.find("[LTC]") != std::string::npos);
    const auto sends = matrix.model().sendsAt(audioRow(matrix, "tr_0"), output);
    REQUIRE(sends.size() == 1);
    CHECK(sends.front()->warning.find("LTC replaces Master's audio") != std::string::npos);
    f.snapshot("routing-hardware-audio.png", &routing.root());
    REQUIRE(matrix.clickCell(audioRow(matrix, "tr_0"), output));
    REQUIRE(routing.root().click("routing.remove"));
    CHECK(audioOutput(f).empty());
    matrix.close();
    matrix.open();
    CHECK(matrix.mode() == gui::RoutingMode::HardwareAudio);
    routing.root().frame(false);
    REQUIRE(routing.root().click("routing.mode.hardware"));
    CHECK(matrix.mode() == gui::RoutingMode::HardwareMidi);
    REQUIRE(routing.root().click("routing.mode.hardware_audio"));
    CHECK(matrix.mode() == gui::RoutingMode::HardwareAudio);
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1"), audioCol(matrix, channel)));
    REQUIRE(routing.root().click("routing.mode.hardware_audio"));
    CHECK(matrix.selectedCells() == 1);
    CHECK(static_cast<ui::Toggle*>(routing.root().find("routing.mode.hardware_audio"))->on());
    REQUIRE(routing.root().click("routing.mode.audio"));
    CHECK(matrix.mode() == gui::RoutingMode::Audio);
    CHECK(matrix.selectedCells() == 0);
}

TEST_CASE("Hardware Audio: per-signal and whole-tab split edit only representable sides") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 4, 4);
    const auto channel = f.exec("track.add", R"({"name":"Stereo input"})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    routing.open();
    const auto version = f.app->head().version;
    // Exercise the row-header right-click path as well as the menu seam.
    ui::PointerEvent context;
    context.type = ui::PointerEvent::Type::Down;
    context.button = 3;
    const auto gridBounds = matrix.grid()->bounds();
    context.pos = {gridBounds.x + 30, matrix.cellCentre(0, 0).y};
    routing.root().pointer(context);
    REQUIRE(routing.root().find("routing.audio.signal"));
    context.type = ui::PointerEvent::Type::Up;
    routing.root().pointer(context);
    routing.root().closePopup();
    auto menu = matrix.audioSignalMenu(true, audioRow(matrix, "audio_in:1"));
    REQUIRE(menu.size() == 1);
    CHECK(menu[0].label == "Split into L/R");
    menu[0].run();
    CHECK(f.app->head().version == version);
    const auto leftInput = audioRow(matrix, "audio_in:1", 1);
    REQUIRE(matrix.doubleClickCell(leftInput, audioCol(matrix, channel)));
    CHECK(audioInput(f, channel) == std::vector<int>{1});
    menu = matrix.audioSignalMenu(true, leftInput);
    CHECK(menu[0].label == "Join");
    menu[0].run();
    CHECK(audioInput(f, channel) == std::vector<int>{1});
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "audio_in:3"), audioCol(matrix, channel)));
    CHECK(audioInput(f, channel) == std::vector<int>{3, 4});
    routing.root().frame(false);
    REQUIRE(routing.root().click("routing.audio.split"));
    CHECK(matrix.model().destinations[audioCol(matrix, channel, 1)].side == 1);
    REQUIRE(
        matrix.doubleClickCell(audioRow(matrix, "audio_in:1", 1), audioCol(matrix, channel, 2)));
    CHECK(audioInput(f, channel) == std::vector<int>{3, 1});
    // The master retains R=2 while L moves to hardware output 3.
    REQUIRE(
        matrix.doubleClickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:3", 1)));
    CHECK(audioOutput(f) == std::vector<int>{3, 2});
    f.exec("history.undo", "{}");
    CHECK(audioOutput(f) == std::vector<int>{1, 2});
    f.exec("history.redo", "{}");
    matrix.sync();
    CHECK(audioOutput(f) == std::vector<int>{3, 2});
    routing.root().frame(false);
    f.snapshot("routing-hardware-audio-split.png", &routing.root());
    REQUIRE(matrix.clickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:3", 1)));
    auto partial = matrix.removeSelected();
    REQUIRE_FALSE(partial);
    CHECK_FALSE(partial.error().hint.empty());
    CHECK(audioOutput(f) == std::vector<int>{3, 2});
    CHECK_FALSE(
        matrix.doubleClickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:1", 2)));
    // Removing the entire split assignment remains one undoable track edit.
    matrix.clickRow(audioRow(matrix, "tr_0", 1));
    matrix.clickRow(audioRow(matrix, "tr_0", 2), ui::kCtrl);
    REQUIRE(matrix.removeSelected());
    CHECK(audioOutput(f).empty());
    const auto denied =
        matrix.doubleClickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:3", 1));
    REQUIRE_FALSE(denied);
    CHECK_FALSE(denied.error().hint.empty());
    const auto splits = matrix.saveAudioSplits();
    matrix.loadAudioSplits(json::Value());
    CHECK(matrix.model().sources[audioRow(matrix, "tr_0")].side == 0);
    matrix.loadAudioSplits(splits);
    CHECK(matrix.model().sources[audioRow(matrix, "tr_0", 1)].side == 1);
    routing.root().frame(false);
    REQUIRE(routing.root().click("routing.audio.split"));
    CHECK(matrix.saveAudioSplits().asArray().empty());
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "tr_0"), audioCol(matrix, "audio_out:1")));
    // Joined master -> one output is the existing mono sum, not left-only.
    menu = matrix.audioSignalMenu(false, audioCol(matrix, "audio_out:3"));
    menu[0].run();
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "tr_0"), audioCol(matrix, "audio_out:3", 1)));
    CHECK(audioOutput(f) == std::vector<int>{3});
}

TEST_CASE("Hardware Audio: conflicting selections refuse atomically, input sides need a pair") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 4, 4);
    const auto channel = f.exec("track.add", R"({"name":"Unassigned input"})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    const auto version = f.app->head().version;
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1"), audioCol(matrix, channel)));
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:3"), audioCol(matrix, channel), ui::kCtrl));
    CHECK_FALSE(matrix.addSelected());
    CHECK(audioInput(f, channel).empty());
    CHECK(f.app->head().version == version);
    matrix.splitAllAudio(true);
    auto denied =
        matrix.doubleClickCell(audioRow(matrix, "audio_in:1", 1), audioCol(matrix, channel, 1));
    REQUIRE_FALSE(denied);
    CHECK(denied.error().message.find("assign an input first") != std::string::npos);
    CHECK(audioInput(f, channel).empty());
    // External commands can clear the map before the next GUI sync. A
    // formerly usable split cell must refuse rather than index an empty map.
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1,2]})");
    matrix.sync();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":null})");
    denied =
        matrix.doubleClickCell(audioRow(matrix, "audio_in:3", 1), audioCol(matrix, channel, 1));
    REQUIRE_FALSE(denied);
    CHECK_FALSE(denied.error().hint.empty());
    CHECK(audioInput(f, channel).empty());
    matrix.sync();
    f.exec("track.set", R"({"track":"tr_0","hw_output":[]})");
    denied =
        matrix.doubleClickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:3", 1));
    REQUIRE_FALSE(denied);
    CHECK_FALSE(denied.error().hint.empty());
    CHECK(audioOutput(f).empty());
}

TEST_CASE("Hardware Audio: a 64-channel device stays addressable and refreshes on stop") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 64, 64);
    const auto channel = f.exec("track.add", R"({"name":"Last pair"})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    CHECK(audioRow(matrix, "audio_in:63") < matrix.model().sources.size());
    CHECK(audioCol(matrix, "audio_out:63") < matrix.model().destinations.size());
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "audio_in:63"), audioCol(matrix, channel)));
    CHECK(audioInput(f, channel) == std::vector<int>{63, 64});
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "tr_0"), audioCol(matrix, "audio_out:63")));
    CHECK(audioOutput(f) == std::vector<int>{63, 64});
    matrix.splitAllAudio(true);
    CHECK(matrix.model().sources[audioRow(matrix, "audio_in:63", 2)].deviceChannels ==
          std::vector<int>{64});
    CHECK(matrix.model().destinations[audioCol(matrix, "audio_out:63", 2)].deviceChannels ==
          std::vector<int>{64});
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:63", 1), audioCol(matrix, channel, 1)));
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:63", 2), audioCol(matrix, channel, 2),
                             ui::kCtrl));
    CHECK(matrix.selectedCells() == 2);
    CHECK(routing.root().find("routing.send")->valueText() == "2 cells selected");
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1", 1), audioCol(matrix, channel, 1)));
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1", 2), audioCol(matrix, channel, 2),
                             ui::kCtrl));
    REQUIRE(matrix.addSelected());
    CHECK(audioInput(f, channel) == std::vector<int>{1, 2});
    f.exec("history.undo", "{}");
    matrix.sync();
    CHECK(audioInput(f, channel) == std::vector<int>{63, 64});
    routing.root().frame(false);
    f.snapshot("routing-hardware-audio-64.png", &routing.root());
    f.app->stopEngine();
    matrix.sync();
    CHECK(matrix.model().sources[audioRow(matrix, "audio_in:63", 2)].name.find("engine stopped") !=
          std::string::npos);
    REQUIRE(f.app->startEngine(device, {.blockSize = 64, .inputs = 2, .outputs = 2},
                               {.anticipative = false, .workers = 0}));
    matrix.sync();
    CHECK(matrix.model().sources[audioRow(matrix, "audio_in:63", 2)].name.find("unavailable") !=
          std::string::npos);
    matrix.selectAll();
    REQUIRE(matrix.removeSelected());
    CHECK(audioInput(f, channel).empty());
    CHECK(audioOutput(f).empty());
    f.exec("history.undo", "{}");
    CHECK(audioInput(f, channel) == std::vector<int>{63, 64});
    CHECK(audioOutput(f) == std::vector<int>{63, 64});
    matrix.loadAudioSplits(json::Value::object());
    CHECK(matrix.saveAudioSplits().asArray().empty());
}

TEST_CASE("Hardware Audio: mono signals and odd device channels stay joined") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 3, 3);
    const auto mono = f.exec("track.add", R"({"name":"Mono","channels":1})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    CHECK_FALSE(matrix.audioSignalMenu(false, audioCol(matrix, mono))[0].enabled);
    CHECK_FALSE(matrix.audioSignalMenu(true, audioRow(matrix, "audio_in:3"))[0].enabled);
    CHECK_FALSE(matrix.audioSignalMenu(false, audioCol(matrix, "audio_out:3"))[0].enabled);
    matrix.splitAllAudio(true);
    CHECK(matrix.model().destinations[audioCol(matrix, mono)].width == 1);
    REQUIRE(matrix.doubleClickCell(audioRow(matrix, "audio_in:3"), audioCol(matrix, mono)));
    CHECK(audioInput(f, mono) == std::vector<int>{3});
}

TEST_CASE("Hardware Audio: LTC resolves the unavailable default to output two") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 2, 2);
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    f.exec("sync.set", R"({"ltc_output":true,"ltc_output_channel":3})");
    matrix.sync();
    CHECK(f.app->sync().ltcOutputChannel() == 2);
    const auto col = audioCol(matrix, "audio_out:1");
    CHECK(matrix.model().destinations[col].name.starts_with("[LTC] "));
    CHECK(std::none_of(matrix.model().destinations.begin(), matrix.model().destinations.end(),
                       [](const auto& d) { return d.signal == "audio_out:3"; }));
    const auto sends = matrix.model().sendsAt(audioRow(matrix, "tr_0"), col);
    REQUIRE(sends.size() == 1);
    CHECK(sends.front()->warning == "LTC replaces Master's audio on output 2");
    routing.root().frame(false);
    ui::PointerEvent hover;
    hover.type = ui::PointerEvent::Type::Move;
    hover.pos = matrix.cellCentre(audioRow(matrix, "tr_0"), col);
    routing.root().pointer(hover);
    CHECK(routing.root()
              .find("routing.status")
              ->valueText()
              .find("LTC replaces Master's audio on output 2") != std::string::npos);
    f.snapshot("routing-hardware-audio-ltc-fallback.png", &routing.root());
    matrix.splitAllAudio(true);
    CHECK_FALSE(
        matrix.model().destinations[audioCol(matrix, "audio_out:1", 1)].name.starts_with("[LTC] "));
    CHECK(
        matrix.model().destinations[audioCol(matrix, "audio_out:1", 2)].name.starts_with("[LTC] "));
    const auto split =
        matrix.model().sendsAt(audioRow(matrix, "tr_0", 2), audioCol(matrix, "audio_out:1", 2));
    REQUIRE(split.size() == 1);
    CHECK(split.front()->warning == "LTC replaces Master's audio on output 2");
}

TEST_CASE("Hardware Audio: swap sides atomically and refuse mixed blocked selections") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 2, 4);
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    matrix.splitAllAudio(true);
    const auto l = audioRow(matrix, "tr_0", 1), r = audioRow(matrix, "tr_0", 2);
    REQUIRE(matrix.model().blocked(l, audioCol(matrix, "audio_out:1", 2)).empty());
    REQUIRE(matrix.clickCell(l, audioCol(matrix, "audio_out:1", 2)));
    REQUIRE(matrix.clickCell(r, audioCol(matrix, "audio_out:1", 1), ui::kCtrl));
    REQUIRE(matrix.addSelected());
    CHECK(audioOutput(f) == std::vector<int>{2, 1});
    f.exec("history.undo", "{}");
    matrix.sync();
    CHECK(audioOutput(f) == std::vector<int>{1, 2});
    const auto version = f.app->head().version;
    REQUIRE(matrix.clickCell(l, audioCol(matrix, "audio_out:3", 1)));
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1", 1), audioCol(matrix, "audio_out:3", 1),
                             ui::kCtrl));
    auto denied = matrix.addSelected();
    REQUIRE_FALSE(denied);
    CHECK(denied.error().message.find("Input 1") != std::string::npos);
    CHECK_FALSE(denied.error().hint.empty());
    CHECK(audioOutput(f) == std::vector<int>{1, 2});
    CHECK(f.app->head().version == version);
}

TEST_CASE("Hardware Audio: joined mono cells identify mono and double-click restores the pair") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 2, 6);
    const auto channel = f.exec("track.add", R"({"name":"Mono input"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1]})");
    f.exec("track.set", R"({"track":"tr_0","hw_output":[5]})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    routing.open();
    auto hover = [&](std::size_t row, std::size_t col) {
        ui::PointerEvent e;
        e.type = ui::PointerEvent::Type::Move;
        e.pos = matrix.cellCentre(row, col);
        routing.root().pointer(e);
        return routing.root().find("routing.status")->valueText();
    };
    const auto input = audioRow(matrix, "audio_in:1"), col = audioCol(matrix, channel);
    const auto master = audioRow(matrix, "tr_0"), output = audioCol(matrix, "audio_out:5");
    CHECK(matrix.model().sendsAt(input, col).front()->mono);
    CHECK(matrix.model().sendsAt(master, output).front()->mono);
    CHECK(hover(input, col).find("mono: input 1 to both sides") != std::string::npos);
    CHECK(hover(master, output).find("mono: (L+R)/2 to output 5") != std::string::npos);
    f.snapshot("routing-hardware-audio-mono.png", &routing.root());
    REQUIRE(matrix.doubleClickCell(input, col));
    CHECK(audioInput(f, channel) == std::vector<int>{1, 2});
    CHECK_FALSE(matrix.model().sendsAt(input, col).front()->mono);
    REQUIRE(matrix.doubleClickCell(master, output));
    CHECK(audioOutput(f) == std::vector<int>{5, 6});
    CHECK_FALSE(matrix.model().sendsAt(master, output).front()->mono);
    f.exec("history.undo", "{}");
    CHECK(audioOutput(f) == std::vector<int>{5});
}

TEST_CASE(
    "Hardware Audio: widen mono record inputs for side edits but preserve mono master refusal") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 4, 4);
    const auto channel = f.exec("track.add", R"({"name":"Mono input"})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1]})");
    f.exec("track.set", R"({"track":"tr_0","hw_output":[1]})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    matrix.splitAllAudio(true);
    REQUIRE(
        matrix.doubleClickCell(audioRow(matrix, "audio_in:3", 1), audioCol(matrix, channel, 1)));
    CHECK(audioInput(f, channel) == std::vector<int>{3, 1});
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1]})");
    matrix.sync();
    REQUIRE(
        matrix.doubleClickCell(audioRow(matrix, "audio_in:3", 2), audioCol(matrix, channel, 2)));
    CHECK(audioInput(f, channel) == std::vector<int>{1, 4});
    auto denied =
        matrix.doubleClickCell(audioRow(matrix, "tr_0", 1), audioCol(matrix, "audio_out:3", 1));
    REQUIRE_FALSE(denied);
    CHECK_FALSE(denied.error().hint.empty());
    CHECK(audioOutput(f) == std::vector<int>{1});
}

TEST_CASE("Hardware Audio: save keeps project device splits and drops deleted track IDs") {
    Fixture f;
    REQUIRE(f.ok);
    const auto channel = f.exec("track.add", R"({"name":"Transient"})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    auto splits = json::Value::array();
    for (const auto& signal :
         {std::string("audio_in:1"), std::string("audio_out:1"), channel, std::string("tr_99999")})
        splits.push_back(signal);
    matrix.loadAudioSplits(splits);
    CHECK(matrix.saveAudioSplits().size() == 3);
    f.exec("track.remove", R"({"track":")" + channel + R"("})");
    const auto version = f.app->head().version;
    auto saved = matrix.saveAudioSplits();
    REQUIRE(saved.size() == 2);
    CHECK(saved.asArray()[0].asString() == "audio_in:1");
    CHECK(saved.asArray()[1].asString() == "audio_out:1");
    CHECK(f.app->head().version == version);
}

TEST_CASE("Hardware Audio: split button eligibility requires a stereo signal") {
    gui::MatrixModel model;
    CHECK_FALSE(model.hasStereoSignals());
    gui::MatrixModel::Source input;
    input.width = 1;
    gui::MatrixModel::Destination output;
    output.width = 1;
    model.sources.push_back(input);
    model.destinations.push_back(output);
    CHECK_FALSE(model.hasStereoSignals());
    model.destinations.front().width = 2;
    CHECK(model.hasStereoSignals());
    model.destinations.front().side = 1;
    CHECK(model.hasStereoSignals());  // Split stereo still needs Join all.
}

TEST_CASE("Hardware Audio: stale deleted targets refuse the whole selection") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 2, 4);
    const auto channel = f.exec("track.add", R"({"name":"Removed input"})")["track"].asString();
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    matrix.open();
    REQUIRE(matrix.clickCell(audioRow(matrix, "tr_0"), audioCol(matrix, "audio_out:3")));
    REQUIRE(matrix.clickCell(audioRow(matrix, "audio_in:1"), audioCol(matrix, channel), ui::kCtrl));
    f.exec("track.remove", R"({"track":")" + channel + R"("})");
    const auto version = f.app->head().version;
    auto denied = matrix.addSelected();
    REQUIRE_FALSE(denied);
    CHECK(denied.error().message.find("Removed input") != std::string::npos);
    CHECK(audioOutput(f) == std::vector<int>{1, 2});
    CHECK(f.app->head().version == version);
}

TEST_CASE("Hardware Audio: lit multi-channel input cells preserve the complete recording map") {
    Fixture f;
    REQUIRE(f.ok);
    AudioGridDevice device(*f.app, 6, 2);
    const auto channel =
        f.exec("track.add", R"({"name":"Four inputs","channels":4})")["track"].asString();
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1,2,3,4]})");
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareAudio);
    routing.open();
    auto check = [&](const std::vector<int>& expected, const std::string& description) {
        const auto row = audioRow(matrix, "audio_in:1"), col = audioCol(matrix, channel);
        REQUIRE(matrix.model().sendsAt(row, col).size() == 1);
        ui::PointerEvent e;
        e.type = ui::PointerEvent::Type::Move;
        e.pos = matrix.cellCentre(row, col);
        routing.root().pointer(e);
        const auto hover = routing.root().find("routing.status")->valueText();
        CHECK(hover.find(description) != std::string::npos);
        CHECK(hover.find("assign the pair") == std::string::npos);
        CHECK(hover.find("replaces") == std::string::npos);
        const auto version = f.app->head().version;
        REQUIRE(matrix.doubleClickCell(row, col));
        CHECK(audioInput(f, channel) == expected);
        CHECK(f.app->head().version == version);
    };
    check({1, 2, 3, 4}, "4-channel input 1, 2, 3, 4");
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1,3,2,4]})");
    matrix.sync();
    routing.root().frame(false);
    check({1, 3, 2, 4}, "4-channel input 1, 3, 2, 4");
    f.snapshot("routing-hardware-audio-multichannel.png", &routing.root());

    // A command may widen the input after the cached cell offered a pair replacement.
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1]})");
    matrix.sync();
    const auto row = audioRow(matrix, "audio_in:1"), col = audioCol(matrix, channel);
    REQUIRE_FALSE(matrix.model().sendsAt(row, col).front()->matchesCell);
    f.exec("track.set", R"({"track":")" + channel + R"(","record_input":[1,2,3,4]})");
    const auto version = f.app->head().version;
    const auto denied = matrix.doubleClickCell(row, col);
    REQUIRE_FALSE(denied);
    CHECK(denied.error().message.find("multi-channel") != std::string::npos);
    CHECK(audioInput(f, channel) == std::vector<int>{1, 2, 3, 4});
    CHECK(f.app->head().version == version);
}

TEST_CASE("routing matrix: every tab opens with grid focus and immediate keyboard selection") {
    for (int mode = 0; mode < 4; ++mode) {
        CAPTURE(mode);
        Fixture f;
        REQUIRE(f.ok);
        Routing routing(f, 1000);
        auto& matrix = routing.matrix;
        if (mode == 0) {
            const auto bus =
                f.exec("track.add", R"({"name":"Bus","type":"buss"})")["track"].asString();
            f.exec("route.add", R"({"from":"tr_1","to":")" + bus + R"("})");
        } else if (mode == 1) {
            const auto target =
                f.exec("track.add", R"({"name":"MIDI target"})")["track"].asString();
            f.exec("route.add", R"({"from":"tr_1","to":")" + target + R"(","midi":{}})");
            matrix.setMode(gui::RoutingMode::Midi);
        } else if (mode == 2) {
            REQUIRE(f.app->setMidiPreferences({{"Keyboard", json::Value::object()}},
                                              {{"Synth", json::Value::object()}}, false));
            f.exec("track.set", R"({"track":"tr_1","record_midi":"Keyboard"})");
            f.exec("route.add", R"({"from":"tr_1","to_midi":"Synth","midi":{}})");
            matrix.setMode(gui::RoutingMode::HardwareMidi);
        } else {
            f.exec("track.set", R"({"track":"tr_1","record_input":[1,2]})");
            matrix.setMode(gui::RoutingMode::HardwareAudio);
        }
        routing.open();
        REQUIRE(routing.root().focused() == matrix.grid());
        REQUIRE_FALSE(matrix.model().sends.empty());
        routing.root().key(SDLK_A, ui::kCtrl);
        CHECK(matrix.selectedCells() ==
              matrix.model().sources.size() * matrix.model().destinations.size());
        routing.root().key(SDLK_DELETE);
        CHECK(matrix.model().sends.empty());
        CHECK(static_cast<int>(matrix.mode()) == mode);
        matrix.close();
        matrix.open();
        CHECK(routing.root().focused() == matrix.grid());
    }
}

TEST_CASE("routing matrix: hardware MIDI replaces audio and rack inputs") {
    Fixture f;
    if (!f.ok) return;
    auto input = json::Value::object({{"enabled", true}});
    REQUIRE(f.app->setMidiPreferences({{"Keyboard", input}}, {}, false));
    Routing routing(f, 1000);
    auto& matrix = routing.matrix;
    matrix.setMode(gui::RoutingMode::HardwareMidi);
    routing.open();
    std::size_t col = 0;
    while (matrix.model().destinations[col].kind != "track") ++col;
    const auto track = matrix.model().destinations[col].id;
    const auto id = *model::Id::parse(track);
    for (bool rack : {false, true}) {
        if (rack)
            f.exec("rack.add", R"({"track":")" + track + R"("})");
        else
            f.exec("track.set", R"({"track":")" + track + R"(","record_input":[1,2]})");
        matrix.sync();
        REQUIRE(matrix.doubleClickCell(0, col));
        const auto* route = model::midiInputRoute(f.app->head(), id);
        REQUIRE(route);
        CHECK(route->from.midiDevice == "Keyboard");
        CHECK_FALSE(route->from.module);
        CHECK_FALSE(route->from.hwChannels);
        CHECK(matrix.status().find("replaces") != std::string::npos);
        REQUIRE(matrix.clickCell(0, col));
        REQUIRE(matrix.removeSelected());
        CHECK_FALSE(f.app->head().tracks.find(id)->record.input);
        CHECK_FALSE(f.app->head().tracks.find(id)->record.midiInput);
    }
}
