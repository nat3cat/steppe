// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_window.h"

#include <SDL3/SDL_keycode.h>
#include <supple/engine/music.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <utility>

#include "plugins/fx_chain_rows.h"
#include "plugins/fx_preset_menus.h"
#include "shell/app_actions.h"
#include "supple/json/get.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace fx_detail;

namespace {

bool draggingSlider(const ui::Node& node) {
    if (const auto* slider = dynamic_cast<const ui::Slider*>(&node);
        slider && (slider->dragging() || slider->depthDragging()))
        return true;
    for (const auto& child : node.children())
        if (draggingSlider(*child)) return true;
    return false;
}

}  // namespace

FxWindow::FxWindow(UiCommands& commands, ui::Root& mainRoot, FloatingPanel& panel, Hooks hooks,
                   std::filesystem::path favouritesFile)
    : main_(commands),
      app_(commands.app()),
      commands_(commands, notices_),
      liveAutomation_(commands),
      panel_(panel),
      favouritesFile_(std::move(favouritesFile)),
      hooks_(std::move(hooks)),
      mainBrowser_(std::make_unique<PluginBrowser>(commands, mainRoot, favouritesFile_)),
      sideBrowser_(std::make_unique<PluginBrowser>(commands, mainRoot, favouritesFile_)),
      watchers_(app_),
      pluginParams_(app_),
      followed_(app_.head().fx) {
    notices_.onSay = notices_.onError = [this](const std::string& text) { setStatus(text); };
    notices_.onLog = [this](const std::string& text) {
        if (main_.notices().onLog) main_.notices().onLog(text);
    };
}

bool FxWindow::shows(model::Id fx) const {
    const auto rows = rowOrder();
    return page_ && std::ranges::find(rows, fx) != rows.end();
}

bool FxWindow::hasFocus() const { return page_ && panel_.hasFocus(); }

FxWindow::~FxWindow() { close(); }

std::unique_ptr<ui::Node> FxWindow::buildPage() {
    auto page = std::make_unique<ui::Node>("fx");
    page_ = page.get();
    page->layout.dir = ui::Layout::Dir::Column;
    page->layout.width = ui::SizeRule::fraction();
    page->layout.height = ui::SizeRule::fraction();
    page->layout.gap = 4;
    buildHeader(*page);
    chainPrompt_ = &page->emplace<SavePrompt>(
        "fx.chain", "Chain preset", [this](const std::string& name) { return saveChain(name); });
    chainPrompt_->opener = "fx.chain.save";
    presetPrompt_ = &page->emplace<SavePrompt>(
        "fx.preset", "Preset", [this](const std::string& name) { return savePreset(name); });
    buildTabs(*page);
    auto& scroll = page->emplace<EmptyChainScroll>([this](ui::Point p) {
        if (tab_ != Tab::Chain) return;
        const auto* section = root().find(take_ ? "fx.section.take" : "fx.section.chain");
        if (!section) return;  // the track may have been removed
        float end = section->bounds().bottom();
        for (auto id : chain())
            if (auto* row = root().find("fx.row." + id.str()))
                end = std::max(end, row->bounds().bottom());
        if (p.y >= end) openBrowser();
    });
    scroll.layout.width = ui::SizeRule::fraction();
    scroll.layout.height = ui::SizeRule::fraction();
    body_ = &scroll.content();
    body_->layout.gap = 6;
    body_->layout.padding = {14, 1, 14, 14};
    return page;
}

void FxWindow::buildHeader(ui::Node& page) {
    auto& header = page.emplace<ui::PanelBar>("fx.header", 48);
    header.layout.gap = 5;
    // The shown track: the arrows step through the strips in mixer order, the
    // title opens a menu of them all.
    header.emplace<ui::Button>("fx.track.prev", "Previous track", [this] { stepTrack(-1); })
        .symbol(ui::Icon::Previous);
    header.emplace<ui::Button>("fx.track.next", "Next track", [this] { stepTrack(1); })
        .symbol(ui::Icon::Next);
    title_ = &header.emplace<TrackButton>("fx.title", "FX", [this] { trackMenu(); });
    title_->layout.width = ui::SizeRule::fraction();
    presetChainButton_ = &header.emplace<ui::Button>("fx.chain.target", "Main chain",
                                                     [this] { choosePresetChain(!presetInput_); });
    header.emplace<ui::Button>("fx.chain.save", "Save chain…", [this] { toggleSaveChain(); }).icon =
        ui::Icon::Save;
    header.emplace<LoadChainButton>([this](bool replace) { loadChainMenu(replace); }).icon =
        ui::Icon::Folder;
    header.emplace<ui::Button>("fx.close", "Close", [this] { close(); }).symbol(ui::Icon::Close);
}

void FxWindow::buildTabs(ui::Node& page) {
    auto& tabs = page.emplace<ui::Node>("fx.tabs");
    tabs.layout.dir = ui::Layout::Dir::Row;
    tabs.layout.height = ui::SizeRule::fixed(38);
    tabs.layout.padding = ui::Insets::xy(14, 3);
    tabs.layout.gap = 6;
    tabs.layout.align = ui::Layout::Align::Center;
    tabs.emplace<ui::TabButton>(
        "fx.tab.chain", ui::Icon::Routing, "Chain", [this] { showChainTab(); },
        [this] { return tab_ == Tab::Chain; });
    tabs.emplace<ui::TabButton>(
        "fx.tab.params", ui::Icon::Mixer, "Parameters", [this] { showParamsTab(); },
        [this] { return tab_ == Tab::Params; });
    status_ = &tabs.emplace<ui::Label>("fx.status", "", ui::Font::Ui, "caption", "ink-quiet");
    status_->layout.width = ui::SizeRule::fraction();
    // What "FX: last touched parameter (MIDI CC)" moves (ADR-0027).
    touched_ = &tabs.emplace<ui::Label>("fx.touched", "", ui::Font::Ui, "caption", "ink-quiet");
    touched_->layout.width = ui::SizeRule::content();
    touched_->layout.maxWidth = 224;
    touchedSerial_ = ~std::uint64_t{0};
    auto& add = tabs.emplace<ui::Button>("fx.add", "Add plug-in", [this] { openBrowser(); });
    add.primary = true;
    add.icon = ui::Icon::Plus;
}

Status FxWindow::open(model::Id track) {
    if (!app_.head().tracks.find(track))
        return Error("track.unknown", "no track " + track.str(), "/track", "use track.list");
    SUPPLE_TRY(panel_.ensure());
    if (!browser_) {
        browser_ = std::make_unique<PluginBrowser>(commands_, root(), favouritesFile_);
        params_ = std::make_unique<ParamPanel>(commands_, root());
        params_->openLearn = hooks_.openLearn;
        params_->sourceItems = hooks_.sourceItems;
    }
    followPlugins();
    root().closePopups();
    track_ = track;
    take_.reset();
    selected_ = anchor_ = {};
    picked_.clear();
    tab_ = Tab::Chain;
    choosePresetChain(false);
    if (page_) {
        chainPrompt_->dismiss();
        presetPrompt_->dismiss();
    }
    latency_.clear();  // a fresh window measures each effect again
    if (page_) {       // already open: switch track in place
        refresh();
        panel_.raise();
        return {};
    }
    panel_.open(buildPage(), [this] {
        page_ = body_ = nullptr;
        title_ = presetChainButton_ = nullptr;
        chainPrompt_ = presetPrompt_ = nullptr;
        status_ = touched_ = nullptr;
        devices_.clear();
        watchers_.set({});
        nextFollow_.reset();
    });
    refresh();
    return {};
}

Status FxWindow::openTake(model::Id take) {
    const model::Session& s = app_.head();
    if (!s.takes.find(take))
        return Error("take.unknown", "no take " + take.str(), "/take", "use take.list");
    // An item's take, or a launcher clip's (its chain plays when the clip is
    // launched, ADR-0097): the window opens on the owner's track.
    auto owns = [&](const auto& takes) { return std::ranges::find(takes, take) != takes.end(); };
    std::optional<model::Id> track;
    for (const auto& e : s.items)
        if (owns(e.value->takes)) track = e.value->track;
    for (const auto& e : s.clips)
        if (!track && owns(e.value->takes)) track = e.value->track;
    if (!track) return Error("take.orphan", take.str() + " belongs to no item or clip", "/take");
    SUPPLE_TRY(open(*track));
    take_ = take;
    refresh();
    return {};
}

Status FxWindow::openFor(const views::Selection& selection, const json::Value& prompt) {
    std::string text;
    if (prompt.isString()) text = prompt.asString();
    if (text.empty() && !selection.tracks().empty()) return open(selection.tracks().front());
    if (text.empty())
        return Error("gui.track", "no track given and nothing is selected", "/track",
                     "select a track, or give a track id like tr_1");
    auto id = model::Id::parse(text);
    if (!id)
        return Error("gui.track", "not a track id: " + text, "/track", "use a track id like tr_1");
    return open(*id);
}

// The plugin browser on its own: what it adds goes last in the chain of the
// track given (a strip's "+"), else of every selected track; a chain window
// open on one of them shows it.
Status FxWindow::openToAdd(const views::Selection& selection, const json::Value& prompt) {
    const std::string text = prompt.isString() ? prompt.asString() : json::text(prompt, "track");
    const model::Session& s = app_.head();
    std::vector<model::Id> tracks;
    if (!text.empty()) {
        const auto id = model::Id::parse(text);
        if (!id || !s.tracks.find(*id))
            return Error("gui.track", "no track " + text, "/track", "give a track id like tr_1");
        tracks.push_back(*id);
    } else {
        tracks = selection.tracksIn(s);
    }
    if (tracks.empty())
        return Error("gui.track", "nothing is selected", "/track", "select a track first");
    // A failure is reported where it happens (the status line, the hook).
    mainBrowser_->open(
        [this, tracks, now = noteIds(app_)](const std::string& pluginId) {
            const auto to = here(now, tracks);
            if (to.empty()) return sayNotHere(main_);
            (void)addFxTo(to, pluginId);
        },
        tracks.size() == 1 ? "Add plugin to " + model::trackLabel(s, tracks.front())
                           : "Add plugin to " + std::to_string(tracks.size()) + " tracks");
    return {};
}

std::unique_ptr<ui::Node> FxWindow::buildSideBrowser(
    const views::Selection& selection,
    std::function<void(const std::string&, const std::string&, ui::DragPhase, ui::Point)> drag) {
    sideBrowser_->onDrag = std::move(drag);
    return sideBrowser_->buildEmbedded(
        "side.browser.plugins", [this, &selection](const std::string& plugin) {
            const auto added = addToSelection(selection, plugin);
            std::string status;
            if (!added)
                status = added.error().code == "gui.track"
                             ? std::string("Select a track first")
                             : views::objectNames(app_.head(), added.error().message);
            else if (added->size() == 1)
                status = "Added to " + model::trackLabel(app_.head(), added->front());
            else
                status = "Added to " + std::to_string(added->size()) + " tracks";
            sideBrowser_->setStatus(std::move(status));
        });
}

Result<std::vector<model::Id>> FxWindow::addToSelection(const views::Selection& selection,
                                                        const std::string& pluginId) {
    const std::vector<model::Id> tracks = selection.tracksIn(app_.head());
    if (tracks.empty())
        return Error("gui.track", "nothing is selected", "/track", "select a track first");
    if (auto added = addFxTo(tracks, pluginId); !added) return added.error();
    return tracks;
}

// One undo step however many tracks it goes on.
Status FxWindow::addFxTo(const std::vector<model::Id>& tracks, const std::string& pluginId) {
    std::optional<model::Id> shown;  // the new instance on the track the window shows
    const auto add = [&]() -> Status {
        for (const model::Id& track : tracks) {
            auto made = main_.tryRun(
                "fx.add", json::Value::object({{"track", track.str()}, {"plugin", pluginId}}));
            if (!made) return made.error();
            if (track == track_) shown = model::Id::parse(json::text(*made, "fx"));
        }
        return {};
    };
    const Status added = tracks.size() == 1 ? add() : main_.tryTransact("Add FX", add);
    if (!added) {
        if (page_) setStatus(added.error().message);
        main_.notices().error(added.error(), "Add FX");
        return added;
    }
    if (!page_ || take_ || std::ranges::find(tracks, track_) == tracks.end()) return {};
    if (shown) {
        selected_ = *shown;
        picked_.clear();
    }
    setStatus(shown ? "Added " + nameOf(*shown) : "Added plug-in");
    refresh();
    return {};
}

void FxWindow::close() { panel_.close(); }

std::optional<std::chrono::steady_clock::time_point> FxWindow::nextDeadline() const {
    return page_ && !watchers_.modules().empty() ? nextFollow_ : std::nullopt;
}

void FxWindow::setStatus(std::string message) {
    if (status_) status_->setText(views::objectNames(app_.head(), message));
}

std::vector<model::Id> FxWindow::chain() const {
    if (take_) {
        const model::Take* tk = app_.head().takes.find(*take_);
        return tk ? tk->chain : std::vector<model::Id>{};
    }
    const model::Track* t = app_.head().tracks.find(track_);
    return t ? t->chain : std::vector<model::Id>{};
}

std::vector<model::Id> FxWindow::inputChain() const {
    if (take_) return {};
    const model::Track* t = app_.head().tracks.find(track_);
    return t ? t->inputChain : std::vector<model::Id>{};
}

std::string FxWindow::nameOf(model::Id fx) const { return views::objectName(app_.head(), fx); }

// --- each pass -----------------------------------------------------------------------

void FxWindow::tick() {
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    if (replaced) projectReplaced();
    followPlugins();
    mainBrowser_->tick();
    sideBrowser_->tick();
    if (browser_) browser_->tick();
    followPresets();
    const bool marks = attention_.poll();
    if (page_) {
        showTouched();
        followAutomation();
        if (replaced || marks || app_.head().version != shownVersion_) refresh();
        // The parameter tab's modulated sliders follow the engine (ADR-0096).
        if (tab_ == Tab::Params) params_->tickLive();
        showLatencies();
    }
    followRacks();
}

void FxWindow::projectReplaced() {
    projectGeneration_ = app_.projectGeneration();
    followed_ = app_.head().fx;
    latency_.clear();
    ports_.clear();
    selected_ = anchor_ = presetFx_ = {};
    picked_.clear();
    take_.reset();
    gesture_.clear();
    presetReplace_.clear();
    choosePresetChain(false);
    if (!page_) return;
    // These siblings of the page retain project ids in callbacks.
    root().closePopups();
    chainPrompt_->dismiss();
    presetPrompt_->dismiss();
    root().releaseWithin(page_);
}

void FxWindow::idsMoved(const NotedIds& ids) {
    followed_ = app_.head().fx;
    latency_.clear();
    ports_.clear();
    ids.follow(track_);
    ids.follow(selected_);
    ids.follow(anchor_);
    ids.follow(picked_);
    ids.follow(take_);
    if (params_) params_->follow(ids);
    gesture_.clear();
    touchedSerial_ = ~std::uint64_t{0};  // the last touched parameter's name
    if (!page_) return;
    root().closeMenus();
    if (!ids.now(presetFx_)) presetPrompt_->dismiss();
    ids.follow(presetFx_);
    root().cancelWithin(page_);
    // The chain's nodes are named by the effects, so the focus would go to another one. A value
    // being typed on the other tab stays, as its effect does.
    if (tab_ == Tab::Chain) root().releaseWithin(body_);
    refresh();
}

void FxWindow::showTouched() {
    const auto t = app_.pluginEdits().lastTouched();
    if (std::exchange(touchedSerial_, t ? t->serial : 0) == (t ? t->serial : 0)) return;
    touched_->setText(
        t ? "Last touched: " + nameOf(t->fx) + " · " + app_.fx().paramName(t->fx, t->param) : "");
    root().relayout();
    root().damageAll();
}

void FxWindow::showLatencies() {
    for (const auto& [fx, cached] : latency_) {
        if (!app_.head().fx.find(fx)) continue;
        const auto text = latencyOf(fx);
        for (const char* prefix : {"fx.latency.", "ifx.latency."})
            if (auto* label = dynamic_cast<ui::Label*>(body_->find(prefix + fx.str())))
                label->setText(text);
    }
}

void FxWindow::followRacks() {
    std::vector<model::Id> macros;
    for (const RackDevice* d : devices_)
        macros.insert(macros.end(), d->macroModules().begin(), d->macroModules().end());
    if (macros.empty()) {
        if (!watchers_.modules().empty()) watchers_.set({});
        nextFollow_.reset();
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (nextFollow_ && now < *nextFollow_) return;
    watchers_.set(std::move(macros));  // again: instances made since are watched too
    for (RackDevice* d : devices_) d->follow();
    nextFollow_ = now + std::chrono::milliseconds(33);
}

// An effect keeps its id when its plug-in is replaced (or that is undone), so
// a control made for the old plug-in would write into the new one: its popups
// and preset prompt close, a drag or text edit on its parameters is dropped,
// and the page is rebuilt. A wet drag goes on (refresh() waits for it): wet is
// the effect's own, whichever plug-in it holds.
void FxWindow::followPlugins() {
    const model::Session& now = app_.head();
    if (now.fx.sameStorage(followed_)) return;
    const auto before = std::exchange(followed_, now.fx);
    if (!page_) return;
    const auto replaced = [&](model::Id fx) {
        const model::FxInstance *was = before.find(fx), *is = now.fx.find(fx);
        return was && is &&
               (was->plugin.id != is->plugin.id || was->plugin.format != is->plugin.format);
    };
    const bool params = tab_ == Tab::Params && replaced(selected_);
    if (params || replaced(menuFx_)) root().closePopups();
    if (replaced(presetFx_)) presetPrompt_->dismiss();
    if (params) root().releaseWithin(body_);
    if (!params && std::ranges::none_of(rowOrder(), replaced)) return;
    touchedSerial_ = ~std::uint64_t{0};  // the last touched parameter's name
    refresh();
}

void FxWindow::refresh() {
    if (!page_ || draggingSlider(*body_)) return;  // keep capture and previews until release
    gesture_.clear();
    shownVersion_ = app_.head().version;
    projectGeneration_ = app_.projectGeneration();
    const std::string focusId = root().focused() ? root().focused()->id() : std::string();
    std::optional<std::string> typed;  // a value half typed outlives an edit made elsewhere
    if (const auto* field = dynamic_cast<ui::TextField*>(root().focused()); field && field->typed())
        typed = field->text();
    const model::Id edited = params_->fx();
    params_->clear();
    body_->clear();
    devices_.clear();
    if (!app_.head().tracks.find(track_)) {
        selected_ = {};
        setStatus("the track is gone");
        return;
    }
    if (take_ && !app_.head().takes.find(*take_)) take_.reset();  // the take is gone
    showTitle();
    // What went from the chain goes from the selection.
    const auto order = rowOrder();
    const auto gone = [&](model::Id fx) { return std::ranges::find(order, fx) == order.end(); };
    std::erase_if(picked_, gone);
    if (!hasSelected() || gone(selected_)) {
        const auto main = chain();
        selected_ = !main.empty() ? main.front() : !order.empty() ? order.front() : model::Id{};
    }
    if (tab_ == Tab::Chain)
        buildChain(*body_);
    else
        buildParams(*body_);
    root().relayout();
    root().damageAll();
    if (focusId.empty()) return;
    ui::Node* node = root().find(focusId);
    if (!node) return;
    root().focus(node);
    if (auto* field = dynamic_cast<ui::TextField*>(node);
        field && typed && edited == params_->fx() && !field->typed()) {
        field->selectAll();
        field->onText(*typed);
    }
}

void FxWindow::showTitle() {
    const std::string track = views::objectName(app_.head(), track_);
    std::string title = "FX: " + track;
    if (take_) {
        // The take after its track, in the inspector's words (takeLabel:
        // "Bass / Take 2" in an item of several takes, "Bass / kick" for a
        // lone unnamed take called by its file or clip), unless its words
        // already say the track ("Bass's item at bar 2").
        const std::string words = views::takeLabel(app_.head(), *take_);
        title = "Take FX: " + (words.starts_with(track + "'s ") ? words : track + " / " + words);
    }
    title_->setText(title);
    panel_.setTitle(title);
}

// --- the selection -------------------------------------------------------------------

// The rows top to bottom: the input chain, then the chain (a take: its chain).
std::vector<model::Id> FxWindow::rowOrder() const {
    std::vector<model::Id> order = inputChain();
    const auto main = chain();
    order.insert(order.end(), main.begin(), main.end());
    return order;
}

bool FxWindow::isInput(model::Id fx) const {
    const auto input = inputChain();
    return std::ranges::find(input, fx) != input.end();
}

bool FxWindow::picked(model::Id fx) const { return fx == selected_ || picked_.contains(fx); }

std::vector<model::Id> FxWindow::selection() const {
    std::vector<model::Id> out;
    std::ranges::copy_if(rowOrder(), std::back_inserter(out),
                         [this](model::Id fx) { return picked(fx); });
    return out;
}

std::vector<model::Id> FxWindow::targets(model::Id fx) const {
    std::vector<model::Id> all = selection();
    if (all.size() > 1 && picked(fx)) return all;
    return {fx};
}

void FxWindow::showPicked() {
    if (body_)
        for (const auto& child : body_->children())
            if (auto* row = dynamic_cast<Row*>(child.get())) row->selected = picked(row->fx);
    root().damageAll();
}

void FxWindow::select(model::Id fx) {
    selected_ = anchor_ = fx;
    picked_.clear();
    choosePresetChain(isInput(fx));
    if (tab_ == Tab::Params)
        refresh();
    else
        showPicked();
}

// A press on a row: alone it selects the effect (a double click also opens
// its editor, only that one); Ctrl adds or takes it out of the selection;
// Shift selects every row from the last one clicked.
void FxWindow::press(model::Id fx, unsigned mods, int clicks) {
    const bool ctrl = (mods & ui::kCtrl) != 0, shift = (mods & ui::kShift) != 0;
    if (!ctrl && !shift) {
        if (clicks < 2 || selected_ != fx || !picked_.empty()) select(fx);
        if (clicks >= 2) openEditor(fx);
        return;
    }
    if (shift && hasSelected()) {
        const std::vector<model::Id> order = rowOrder();
        auto a = std::ranges::find(order, anchor_.n != 0 ? anchor_ : selected_);
        auto b = std::ranges::find(order, fx);
        if (a != order.end() && b != order.end()) {
            if (a > b) std::swap(a, b);
            picked_ = {a, b + 1};
        }
        selected_ = fx;
    } else {
        if (picked_.empty() && hasSelected()) picked_.insert(selected_);
        if (picked_.erase(fx) == 0) {
            picked_.insert(fx);
            selected_ = fx;
        } else if (selected_ == fx) {
            selected_ = {};
            const auto remaining = selection();
            if (!remaining.empty()) selected_ = remaining.front();
        }
        anchor_ = fx;
    }
    showPicked();
}

void FxWindow::showChainTab() {
    tab_ = Tab::Chain;
    refresh();
}

void FxWindow::showParamsTab() {
    tab_ = Tab::Params;
    refresh();
}

// --- the parameter page --------------------------------------------------------------

void FxWindow::buildParams(ui::Node& body) {
    auto& chooser = line(body, "fx.params.chooser", 28);
    auto& name = chooser.emplace<ui::Heading>(
        "fx.params.title", ui::Icon::Effects,
        hasSelected() ? nameOf(selected_) : std::string("No effect selected"));
    name.layout.width = ui::SizeRule::fraction();
    chooser.emplace<ui::Button>("fx.params.prev", "Previous effect", [this] { stepEffect(-1); })
        .symbol(ui::Icon::Previous);
    chooser.emplace<ui::Button>("fx.params.next", "Next effect", [this] { stepEffect(1); })
        .symbol(ui::Icon::Next);
    if (!hasSelected()) {
        body.emplace<ui::Label>("fx.params.note", "Add or select an effect first.", ui::Font::Ui,
                                "small", "ink-quiet");
        return;
    }
    if (auto built = params_->build(body, selected_); !built)
        body.emplace<ui::Label>("fx.params.error", built.error().message, ui::Font::Ui, "small",
                                "meter-clip");
}

// The effect after or before the one shown, round the chain.
void FxWindow::stepEffect(int delta) {
    const std::vector<model::Id> c = chain();
    if (c.empty()) return;
    const auto n = std::ssize(c), at = std::ranges::find(c, selected_) - c.begin();
    // From an effect of the input chain: its nearer end.
    const auto to = at == n ? (delta > 0 ? 0 : n - 1) : (at + delta + n) % n;
    select(c[static_cast<std::size_t>(to)]);
}

// --- edits ---------------------------------------------------------------------------

bool FxWindow::run(const char* command, json::Value args) {
    // The wet drag's edits share one undo step; gesture_ is empty between drags.
    auto done = commands_.tryRun(command, std::move(args), cmd::Origin::gui("gui", gesture_));
    if (!done) notices_.error(done.error());
    return static_cast<bool>(done);
}

void FxWindow::change(const char* command, json::Value args) {
    if (run(command, std::move(args))) refresh();
}

void FxWindow::setEach(model::Id fx, const char* field, bool value) {
    const char* label = std::string_view(field) == "bypass" ? "Bypass effects" : "Offline effects";
    if (commands_.transact(label, [&]() -> Status {
            for (const model::Id& each : targets(fx))
                SUPPLE_TRY(commands_.tryRun(
                    "fx.set", json::Value::object({{"fx", each.str()}, {field, value}})));
            return {};
        }))
        refresh();
}

void FxWindow::remove(model::Id fx) {
    const std::vector<model::Id> each = targets(fx);
    if (commands_.transact(each.size() > 1 ? "Remove effects" : "Remove effect", [&]() -> Status {
            for (const model::Id& one : each)
                SUPPLE_TRY(commands_.tryRun("fx.remove", json::Value::object({{"fx", one.str()}})));
            return {};
        }))
        refresh();
}

void FxWindow::restart(model::Id fx) {
    if (!run("fx.restart", json::Value::object({{"fx", fx.str()}}))) return;
    latency_.erase(fx);
    attention_.poll();
    setStatus({});
    refresh();
}

void FxWindow::moveTo(model::Id fx, std::size_t index) {
    change("fx.move",
           json::Value::object({{"fx", fx.str()}, {"index", static_cast<std::int64_t>(index)}}));
}

void FxWindow::moveSelected(int delta) {
    if (!isOpen() || !hasSelected()) return;
    const std::vector<model::Id> c = chain();
    const auto at = std::ranges::find(c, selected_) - c.begin(), to = at + delta;
    if (at < std::ssize(c) && to >= 0 && to < std::ssize(c))
        moveTo(selected_, static_cast<std::size_t>(to));
}

bool FxWindow::disabledFx(model::Id fx) const {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    return inst && app_.plugins().modeOf(inst->plugin) == engine::LoadMode::Disable;
}

void FxWindow::openEditor(model::Id fx) {
    if (disabledFx(fx))
        return setStatus(nameOf(fx) +
                         " is disabled for this run and not loaded. Enable it to open its editor.");
    if (attention_.failed().contains(fx))
        return setStatus(attention_.failureMessage(fx, nameOf(fx), "Choose Restart to try again."));
    if (hooks_.openEditor)
        if (auto opened = hooks_.openEditor(fx); !opened)
            setStatus("editor: " + opened.error().message);
}

void FxWindow::openBrowser(bool input) {
    browser_->open([this, input](const std::string& pluginId) { addFx(pluginId, input); });
}

void FxWindow::addFx(const std::string& pluginId, bool input) {
    auto args = json::Value::object({{"plugin", pluginId}});
    if (take_)
        args["take"] = take_->str();
    else
        args["track"] = track_.str();
    if (input && !take_) args["chain"] = "input";
    const auto result = commands_.run("fx.add", std::move(args));
    if (!result) return;
    if (const auto added = model::Id::parse(json::text(*result, "fx"))) {
        selected_ = *added;
        picked_.clear();
        setStatus("Added " + nameOf(*added));
    }
    refresh();
}

// --- the shown track -----------------------------------------------------------------

void FxWindow::showTrack(model::Id track) {
    const Tab tab = tab_;  // the Parameters tab stays open across the switch
    if (auto opened = open(track); !opened) return setStatus(opened.error().message);
    if (tab == tab_) return;
    tab_ = tab;
    refresh();
}

void FxWindow::stepTrack(int delta) {
    const std::vector<model::Id> order = views::stripOrder(app_.head());
    if (order.empty()) return;
    const auto n = std::ssize(order), at = std::ranges::find(order, track_) - order.begin();
    const auto to = at == n ? (delta > 0 ? 0 : n - 1) : (at + delta + n) % n;
    showTrack(order[static_cast<std::size_t>(to)]);
}

// --- saved chains and presets --------------------------------------------------------

void FxWindow::choosePresetChain(bool input) {
    presetInput_ = input;
    if (presetChainButton_) presetChainButton_->setText(input ? "Input chain" : "Main chain");
}

void FxWindow::toggleSaveChain() {
    if (take_) return setStatus("Chain presets are for track chains");
    if (chainPrompt_->visible) return chainPrompt_->dismiss();
    presetPrompt_->dismiss();
    chainPrompt_->ask();
    setStatus(std::string("Save the ") + presetChain() + " chain");
}

bool FxWindow::saveChain(const std::string& name) {
    if (!run("fx.chain.save",
             json::Value::object(
                 {{"track", track_.str()}, {"name", name}, {"chain", presetChain()}})))
        return false;
    setStatus("Saved " + name);
    return true;
}

void FxWindow::promptSavePreset(model::Id fx) {
    chainPrompt_->dismiss();
    presetFx_ = fx;
    presetReplace_.clear();
    presetPrompt_->ask();
    setStatus("Save " + nameOf(fx) + "'s settings as a preset");
}

bool FxWindow::savePreset(const std::string& name) {
    auto args = json::Value::object({{"fx", presetFx_.str()}, {"name", name}});
    if (!presetReplace_.empty() && presetReplace_ == name) args["replace"] = true;
    auto saved = commands_.tryRun("fx.preset.save", std::move(args));
    if (saved) {
        setStatus("Saved " + name);
    } else if (saved.error().code == "fx.preset_exists") {
        presetReplace_ = name;
        setStatus("“" + name + "” exists: Save again to replace it");
    } else {
        notices_.error(saved.error());
    }
    return static_cast<bool>(saved);
}

}  // namespace supple::gui
