// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer.h"

#include "mixer_widgets.h"
#include "supple/views/object_name.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>

#include <SDL3/SDL_keycode.h>

#include "pan_menu.h"
#include "panel_grip.h"
#include "panel_height.h"
#include "param_menu.h"
#include "rack_controls.h"
#include "rack_engine.h"
#include "strip_learn.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/control_names.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"
#include "supple/views/tcp_geometry.h"
#include "supple/views/track_layout.h"
#include "workspace.h"

namespace supple::gui {

using namespace mixer_detail;

namespace {

std::string_view consoleName(model::ConsoleAlgorithm a) {
    switch (a) {
        case model::ConsoleAlgorithm::None:
            return "None";
        case model::ConsoleAlgorithm::Console9:
            return "Console 9";
        case model::ConsoleAlgorithm::Original:
            return "Original";
        case model::ConsoleAlgorithm::SinAsin:
            return "Sin / Asin";
        case model::ConsoleAlgorithm::Console6:
            return "Console 6";
        case model::ConsoleAlgorithm::Console7:
            return "Console 7";
        case model::ConsoleAlgorithm::BShifty:
            return "BShifty";
        case model::ConsoleAlgorithm::ConsoleZero:
            return "Console Zero";
    }
    return "Console 9";
}
}  // namespace

Mixer::Mixer(ui::Root& root, AppActions& actions, cmd::Dispatcher& dispatcher,
             engine::EngineApp& app, MeterFeed& meters)
    : root_(root),
      actions_(actions),
      dispatcher_(dispatcher),
      app_(app),
      meters_(meters),
      selectionEdit_(actions.commands(), actions.selection()),
      trackMenu_{root, actions.commands(), actions.selection(),
                 [this](const char* id, const model::Id& track) {
                     actions_.run(id, json::Value::object({{"track", track.str()}}));
                 }} {
    actions_.addUi("ui.mixer", "View: mixer", [this] { toggle(); });
    // Checked in View while shown; the track panel header's Mixer toggle reads it too.
    actions_.setChecked("ui.mixer", [this](const actions::Context&) { return visible(); });
}

Mixer::~Mixer() {
    ghost_.reset();
    for (const Strip& s : strips_) meters_.detach(s.meter);
}

float Mixer::defaultHeight() { return panelHeight(kDefaultSlots); }

float Mixer::maxHeight() const { return maxPanelHeight(panel_, panelHeight(kMinSlots)); }

void Mixer::setHeight(float height) {
    height_ = std::clamp(height, panelHeight(kMinSlots), 4000.0f);
    applyHeight();
}

json::Value Mixer::saveLayout() const {
    return json::Value::object({{"height", static_cast<double>(height_)}});
}

void Mixer::loadLayout(const json::Value& v) {
    if (const json::Value* h = v.find("height"); h && h->isNumber() && std::isfinite(h->asDouble()))
        setHeight(static_cast<float>(h->asDouble()));
}

// The height shown: the one asked for, within what the window gives now.
void Mixer::applyHeight() {
    const float shown = std::min(height_, maxHeight());
    if (!panel_ || shown == shown_) return;
    shown_ = shown;
    panel_->layout.height = ui::SizeRule::fixed(shown_);
    root_.relayout();
    root_.damageAll();
}

void Mixer::showSelection() {
    shownSelection_ = actions_.selection().revision();
    for (const Strip& st : strips_) st.node->invalidate();
}

std::unique_ptr<ui::Node> Mixer::build() {
    auto panel = std::make_unique<ui::Node>("mixer");
    panel_ = panel.get();
    panel->layout.dir = ui::Layout::Dir::Column;
    shown_ = height_;
    panel->layout.height = ui::SizeRule::fixed(shown_);
    panel->layout.minHeight = panelHeight(kMinSlots);
    panel->visible = false;
    auto& grip = panel->emplace<PanelGrip>("mixer.grip", kGripH);
    grip.size = [this] { return panel_->bounds().h; };
    grip.resize = [this](float h) { setHeight(std::min(h, maxHeight())); };
    grip.reset = [this] { setHeight(defaultHeight()); };
    auto& header = panel->emplace<ui::PanelBar>("mixer.header", kHeaderH);
    header.showFrom(header.emplace<ui::Heading>("mixer.title", ui::Icon::Mixer, "Mixer"), 398);
    // The project's console summing (ADR-0106): the encode every strip ends
    // with and the decode every buss and master starts with, each a menu of
    // the eight algorithms.
    std::vector<ui::Choice> consoles;
    for (unsigned i = 0; i < model::kConsoleAlgorithms; ++i) {
        const auto a = static_cast<model::ConsoleAlgorithm>(i);
        consoles.push_back({consoleId(a), std::string(consoleName(a))});
    }
    const auto console = [&](const char* id, const char* caption, const char* field) {
        header.showFrom(header.emplace<ui::Label>(std::string(id) + ".label", caption, ui::Font::Ui,
                                                  "caption", "ink-quiet"),
                        484);
        auto& pick = header.emplace<ui::Dropdown>(id, consoles,
                                                  consoleId(model::ConsoleAlgorithm::Console9));
        pick.layout.height = ui::SizeRule::fixed(26);
        pick.layout.width = ui::SizeRule::fixed(118);
        pick.hint = {std::string("Console ") + caption, {}};
        pick.onChange = [this, field](const std::string& value) { setConsole(field, value); };
        return &pick;
    };
    consoleEncode_ = console("mixer.console.encode", "Encode", "console_encode");
    consoleDecode_ = console("mixer.console.decode", "Decode", "console_decode");
    auto& note = header.emplace<ui::Label>("mixer.console.note", "Airwindows console summing",
                                           ui::Font::Ui, "caption", "ink-faint");
    header.showFrom(note, 724);
    header.emplace<ui::Node>("mixer.header.spring").layout.width = ui::SizeRule::fraction();
    auto& add =
        header.emplace<ui::Button>("mixer.add", "Add channel", [this] { addStrip("channel"); });
    add.icon = ui::Icon::Plus;
    add.quiet = true;
    header.showFrom(add, 610);
    auto& close = header.emplace<ui::Button>("mixer.close", "Close", [this] { setVisible(false); });
    close.symbol(ui::Icon::Close).hint = {"Close mixer", "ui.mixer"};
    auto& viewport = panel->emplace<ui::ScrollView>("mixer.viewport");
    viewport.reserveScrollbar = false;
    viewport.stickToEnd = true;
    auto row = std::make_unique<StripRow>(viewport);
    row->onDoubleClick = [this] { addStrip("channel"); };
    // A right-click on the empty space: the TCP's "+ track" menu.
    row->onContextMenu = [this](ui::Point p) {
        std::vector<ui::MenuItem> items;
        for (const char* type : {"Channel", "Buss", "Master"}) {
            std::string lower(type);
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            items.push_back({type, {}, [this, lower] { addStrip(lower); }, true, false, false});
        }
        root_.openMenu("mixer.addmenu", std::move(items), {p.x, p.y, 1, 1});
    };
    row_ = &viewport.content().add(std::move(row));
    return panel;
}

bool Mixer::editing(const std::string& control) {
    if (projectGeneration_ != app_.projectGeneration()) return false;
    edited_.insert(control);
    return true;
}

void Mixer::setConsole(const char* field, const std::string& algorithm) {
    if (!editing(field)) return;
    json::Value args = json::Value::object();
    args[field] = algorithm;
    if (auto r = dispatcher_.execute({"project.set", std::move(args), kOrigin});
        !r && actions_.onError)
        actions_.onError("Console: " + r.error().message);
    // The project's choices (a refused one shows the project's again).
    const model::Project& p = *app_.head().project;
    consoleEncode_->setValue(consoleId(p.consoleEncode));
    consoleDecode_->setValue(consoleId(p.consoleDecode));
}

void Mixer::addStrip(const std::string& type) {
    if (onAddStrip) {
        onAddStrip(type);
        return;
    }
    auto args = json::Value::object({{"type", type}});
    if (auto r = dispatcher_.execute({"track.add", std::move(args), kOrigin});
        !r && actions_.onError)
        actions_.onError(r.error().message);
}

void Mixer::toggle() { setVisible(!visible()); }

bool Mixer::visible() const { return panel_ && panel_->visible; }

void Mixer::setVisible(bool visible) {
    if (!panel_ || panel_->visible == visible) return;
    panel_->visible = visible;
    if (visible) {
        revealDock(*panel_);
        follow();
    } else {
        root_.releaseWithin(panel_);
        displayed_.reset();
    }
    root_.relayout();
    root_.damageAll();
}

Result<json::Value> Mixer::set(const std::string& track, const char* field, json::Value value,
                               const std::string& gesture, bool bypassGroups) {
    if (!editing(track))
        return Error("gui.mixer.stale", "the project changed; edit the control again", "/track",
                     "wait for the mixer to refresh");
    auto args = json::Value::object({{"track", track}, {"bypass_groups", bypassGroups}});
    args[field] = std::move(value);
    auto r = selectionEdit_.set(std::move(args), gesture);
    if (!r && actions_.onError) actions_.onError(std::string("mixer: ") + r.error().message);
    return r;
}

std::optional<TrackTarget> Mixer::trackTargetAt(ui::Point p) const {
    if (!visible() || !panel_->visibleInTree()) return std::nullopt;
    const Strip* strip = stripAt(p);
    const auto id = strip ? model::Id::parse(strip->track) : std::nullopt;
    if (!id || !app_.head().tracks.find(*id)) return std::nullopt;
    return TrackTarget{*id, static_cast<const StripRow*>(row_)->visibleStrip(*strip->node)};
}

// A plug-in's own menu (a right-click on it in the chain).
void Mixer::openFxMenu(model::Id fx, const ui::Rect& slot, ui::Point at) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    std::vector<ui::MenuItem> items;
    // First, for a plug-in this run has disabled: loading it again is the likeliest thing wanted.
    if (app_.loadModeOf(inst->plugin) == engine::LoadMode::Disable) {
        ui::MenuItem enable;
        enable.label = "Enable";
        enable.run = [this, fx] {
            auto args = json::Value::object({{"fx", fx.str()}});
            actions_.run("ui.fx.enable", std::move(args));
        };
        items.push_back(std::move(enable));
    }
    ui::MenuItem rename, duplicate, remove;
    rename.label = "Rename…";
    rename.run = [this, fx, slot] { openFxRename(fx, slot); };
    duplicate.label = "Duplicate";
    duplicate.run = [this, fx] { duplicateFx(fx); };
    remove.label = "Delete";
    remove.run = [this, fx] { removeFx(fx); };
    items.push_back(std::move(rename));
    items.push_back(std::move(duplicate));
    items.push_back(std::move(remove));
    root_.openMenu("mixer.fxmenu." + fx.str(), std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

// A copy of the plug-in with its live settings, right after it in its chain
// (fx.copy, one undo step).
void Mixer::duplicateFx(model::Id fx) {
    const auto& s = app_.head();
    const auto track = model::trackOfFx(s, fx);
    const model::Track* t = track ? s.tracks.find(*track) : nullptr;
    if (!t) return;
    const auto at = std::find(t->chain.begin(), t->chain.end(), fx);
    if (at == t->chain.end()) return;  // an input-chain plug-in: not shown here
    auto args =
        json::Value::object({{"fx", fx.str()},
                             {"track", track->str()},
                             {"index", static_cast<std::int64_t>(at - t->chain.begin() + 1)}});
    if (auto r = dispatcher_.execute({"fx.copy", std::move(args), kOrigin}); !r && actions_.onError)
        actions_.onError("mixer: " + r.error().message);
}

// Alt+click on a plug-in, or Delete in its menu (one undo step).
void Mixer::removeFx(model::Id fx) {
    auto args = json::Value::object({{"fx", fx.str()}});
    const model::Session before = app_.head();  // names a route that goes with it
    auto r = dispatcher_.execute({"fx.remove", std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError("mixer: " + r.error().message);
    } else if (const std::string note = views::modulationNote(before, "fx.remove", *r);
               !note.empty() && actions_.onNotice) {
        actions_.onNotice(note);
    }
}

// A send's own menu (a right-click on it under the chain).
void Mixer::openSendMenu(model::Id route, ui::Point at) {
    if (!app_.head().routes.find(route)) return;
    std::vector<ui::MenuItem> items(1);
    items[0].label = "Delete";
    items[0].run = [this, route] { removeSend(route); };
    root_.openMenu("mixer.sendmenu." + route.str(), std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

// Alt+click on a send, or Delete in its menu (one undo step).
void Mixer::removeSend(model::Id route) {
    auto args = json::Value::object({{"route", route.str()}});
    const model::Session before = app_.head();  // names a route that goes with it
    auto r = dispatcher_.execute({"route.remove", std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError("mixer: " + r.error().message);
    } else if (const std::string note = views::modulationNote(before, "route.remove", *r);
               !note.empty() && actions_.onNotice) {
        actions_.onNotice(note);
    }
}

// A name for this instance over its slot; an empty one goes back to the
// plug-in's own name (fx.set label).
void Mixer::openFxRename(model::Id fx, const ui::Rect& slot) {
    const model::FxInstance* f = app_.head().fx.find(fx);
    if (!f) return;
    const std::string shown = f->label.empty() ? f->plugin.name : f->label;
    auto submit = [this, fx](const std::string& text) {
        auto args = json::Value::object({{"fx", fx.str()}, {"label", text}});
        if (auto done = dispatcher_.execute({"fx.set", std::move(args), kOrigin});
            !done && actions_.onError)
            actions_.onError("mixer: " + done.error().message);
        return true;
    };
    ui::openTextPrompt(root_, {.id = "mixer.fxrename." + fx.str(),
                               .text = shown,
                               .anchor = {slot.x, slot.y, slot.w, 0},
                               .width = std::max(slot.w, 160.0f),
                               .height = 24,
                               .submit = std::move(submit)});
}

void Mixer::sync(std::chrono::steady_clock::time_point now) {
    if (!visible()) return;
    // A drag held at the strips' edge scrolls by the time since the last pass
    // (capped, so a stalled frame is not a jump).
    if (autoScrolling()) {
        const double seconds = edgeClock_.step(now);
        if (autoScroll(seconds) || seconds == 0) root_.requestAnimationFrame();
    } else {
        edgeClock_.reset();
    }
    follow();
    // Modulation telemetry (ADR-0096, M2): the modulated controls' live
    // values, redrawn only when they move.
    if (auto live = liveModulation_.read(dispatcher_, app_); live != live_) {
        live_ = std::move(live);
        const model::Session& s = app_.head();
        for (Strip& st : strips_)
            if (const model::Track* t = s.tracks.find(st.id)) showModulation(st, *t);
    }
}

// The pass without its time: what the panel shows follows the window, the
// selection and the session.
void Mixer::follow() {
    if (!visible()) return;
    applyHeight();  // the window may have been resized
    if (actions_.selection().revision() != shownSelection_) showSelection();  // the TCP changed it
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    // A load override or a failed plug-in changes the strips without a new project version.
    const bool attention = attention_.poll();
    auto current = app_.versions().head();
    if (!replaced && !attention && current == displayed_ && edited_.empty()) return;
    projectGeneration_ = app_.projectGeneration();
    if (replaced || attention || !displayed_ || !sameStripLayout(*displayed_, *current)) {
        displayed_.reset();
        rebuild(!replaced);
    }
    update();
    edited_.clear();
    displayed_ = std::move(current);
}

}  // namespace supple::gui
