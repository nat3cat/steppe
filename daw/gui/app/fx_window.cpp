// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "fx_window.h"

#include <SDL3/SDL_keycode.h>
#include <supple/engine/music.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <utility>

#include "app_actions.h"
#include "fx_chain_rows.h"
#include "fx_preset_menus.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace fx_detail;

namespace {

const cmd::Origin kUiOrigin{cmd::Origin::Type::Ui, "gui", {}};

bool draggingSlider(const ui::Node& node) {
    if (const auto* slider = dynamic_cast<const ui::Slider*>(&node);
        slider && (slider->dragging() || slider->depthDragging()))
        return true;
    for (const auto& child : node.children())
        if (draggingSlider(*child)) return true;
    return false;
}

}  // namespace

FxWindow::FxWindow(engine::EngineApp& app, cmd::Dispatcher& dispatcher, ui::Root& mainRoot,
                   FloatingPanel& panel, Hooks hooks, std::filesystem::path favouritesFile)
    : app_(app),
      dispatcher_(dispatcher),
      panel_(panel),
      favouritesFile_(std::move(favouritesFile)),
      hooks_(std::move(hooks)),
      mainBrowser_(std::make_unique<PluginBrowser>(app, dispatcher, mainRoot, favouritesFile_)),
      sideBrowser_(std::make_unique<PluginBrowser>(app, dispatcher, mainRoot, favouritesFile_)),
      watchers_(app),
      pluginParams_(app),
      followed_(app.head().fx) {}

bool FxWindow::shows(model::Id fx) const {
    if (!page_) return false;
    for (const auto& list : {chain(), take_ ? std::vector<model::Id>{} : inputChain()})
        if (std::find(list.begin(), list.end(), fx) != list.end()) return true;
    return false;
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

    auto& header = page->emplace<ui::PanelBar>("fx.header", 48);
    header.layout.gap = 5;
    // The shown track: the arrows step through the strips in mixer order, the
    // title opens a menu of them all.
    header.emplace<ui::Button>("fx.track.prev", "Previous track", [this] { stepTrack(-1); })
        .symbol(ui::Icon::Previous);
    header.emplace<ui::Button>("fx.track.next", "Next track", [this] { stepTrack(1); })
        .symbol(ui::Icon::Next);
    title_ = &header.emplace<TrackButton>("fx.title", "FX", [this] { trackMenu(); });
    title_->layout.width = ui::SizeRule::fraction();
    presetChainButton_ = &header.emplace<ui::Button>(
        "fx.chain.target", "Main chain", [this] { choosePresetChain(presetChain_ != "input"); });
    header
        .emplace<ui::Button>("fx.chain.save", "Save chain…",
                             [this] {
                                 if (take_) return setStatus("Chain presets are for track chains");
                                 if (savePrompt_ && savePrompt_->visible) return hideSavePrompt();
                                 promptSaveChain();
                             })
        .icon = ui::Icon::Save;
    header
        .emplace<LoadChainButton>([this](bool replace) {
            if (take_) return setStatus("Chain presets are for track chains");
            loadChainMenu(replace);
        })
        .icon = ui::Icon::Folder;
    header.emplace<ui::Button>("fx.close", "Close", [this] { close(); }).symbol(ui::Icon::Close);

    auto prompt = [&](std::string id, std::string title, ui::Node*& bar, ui::TextField*& name,
                      std::function<void()> save, std::function<void()> dismiss) {
        auto& line = page->emplace<ui::PanelBar>(id + ".prompt", 46);
        line.layout.padding = ui::Insets::xy(14, 6);
        line.visible = false;
        bar = &line;
        line.showFrom(line.emplace<ui::Heading>(id + ".label", ui::Icon::Save, title), 460);
        name = &line.emplace<ui::TextField>(id + ".name", "", title + " name");
        name->layout.width = ui::SizeRule::fraction();
        name->layout.height = ui::SizeRule::fixed(32);
        name->onSubmit = [save](const std::string&) { save(); };
        name->onCancel = dismiss;
        auto& accept = line.emplace<ui::Button>(id + ".commit", "Save", std::move(save));
        accept.primary = true;
        accept.icon = ui::Icon::Check;
        line.emplace<ui::Button>(id + ".cancel", "Cancel", std::move(dismiss))
            .symbol(ui::Icon::Close);
    };
    prompt(
        "fx.chain", "Chain preset", savePrompt_, saveName_, [this] { saveChain(); },
        [this] { hideSavePrompt(); });
    prompt(
        "fx.preset", "Preset", presetPrompt_, presetName_, [this] { savePreset(); },
        [this] { hidePresetPrompt(); });

    tabsRow_ = &page->emplace<ui::Node>("fx.tabs");
    tabsRow_->layout.dir = ui::Layout::Dir::Row;
    tabsRow_->layout.height = ui::SizeRule::fixed(38);
    tabsRow_->layout.padding = ui::Insets::xy(14, 3);
    tabsRow_->layout.gap = 6;
    tabsRow_->layout.align = ui::Layout::Align::Center;
    tabsRow_->emplace<ui::TabButton>(
        "fx.tab.chain", ui::Icon::Routing, "Chain", [this] { showChainTab(); },
        [this] { return tab_ == Tab::Chain; });
    tabsRow_->emplace<ui::TabButton>(
        "fx.tab.params", ui::Icon::Mixer, "Parameters", [this] { showParamsTab(); },
        [this] { return tab_ == Tab::Params; });
    status_ = &tabsRow_->emplace<ui::Label>("fx.status", "", ui::Font::Ui, "caption", "ink-quiet");
    status_->layout.width = ui::SizeRule::fraction();
    // What "FX: last touched parameter (MIDI CC)" moves (ADR-0027).
    touched_ =
        &tabsRow_->emplace<ui::Label>("fx.touched", "", ui::Font::Ui, "caption", "ink-quiet");
    touched_->layout.width = ui::SizeRule::content();
    touched_->layout.maxWidth = 224;
    auto& add = tabsRow_->emplace<ui::Button>("fx.add", "Add plug-in", [this] { openBrowser(); });
    add.primary = true;
    add.icon = ui::Icon::Plus;
    touchedSerial_ = ~std::uint64_t{0};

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

Status FxWindow::open(model::Id track) {
    if (!app_.head().tracks.find(track))
        return Error("track.unknown", "no track " + track.str(), "/track", "use track.list");
    SUPPLE_TRY(panel_.ensure());
    if (!browser_) {
        browser_ = std::make_unique<PluginBrowser>(app_, dispatcher_, root(), favouritesFile_);
        params_ = std::make_unique<ParamPanel>(app_, dispatcher_, root());
        params_->onError = [this](const std::string& message) { setStatus(message); };
        params_->openLearn = hooks_.openLearn;
        params_->sourceItems = hooks_.sourceItems;
    }
    followPlugins();
    root().closePopups();
    track_ = track;
    pendingChain_ = "main";
    take_.reset();
    selected_ = {};
    picked_.clear();
    tab_ = Tab::Chain;
    presetChain_ = "main";
    if (presetChainButton_) presetChainButton_->setText("Main chain");
    if (savePrompt_) {
        savePrompt_->visible = false;
        root().releaseWithin(savePrompt_);
    }
    if (presetPrompt_) {
        presetPrompt_->visible = false;
        root().releaseWithin(presetPrompt_);
    }
    latency_.clear();  // a fresh window measures each effect again
    if (page_) {       // already open: switch track in place
        refresh();
        panel_.raise();
        return {};
    }
    auto page = buildPage();
    panel_.open(std::move(page), [this] {
        page_ = nullptr;
        body_ = nullptr;
        devices_.clear();
        watchers_.set({});
        nextFollow_.reset();
        tabsRow_ = nullptr;
        title_ = nullptr;
        status_ = nullptr;
        presetChainButton_ = nullptr;
        savePrompt_ = nullptr;
        saveName_ = nullptr;
        presetPrompt_ = nullptr;
        presetName_ = nullptr;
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
    auto owns = [&](const std::vector<model::Id>& takes) {
        return std::find(takes.begin(), takes.end(), take) != takes.end();
    };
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
    std::string text;
    if (prompt.isString()) text = prompt.asString();
    if (const json::Value* t = prompt.isObject() ? prompt.find("track") : nullptr;
        t && t->isString())
        text = t->asString();
    const model::Session& s = app_.head();
    std::vector<model::Id> tracks;
    if (!text.empty()) {
        const auto id = model::Id::parse(text);
        if (!id || !s.tracks.find(*id))
            return Error("gui.track", "no track " + text, "/track", "give a track id like tr_1");
        tracks.push_back(*id);
    } else {
        tracks = selection.tracksIn(s);
        if (tracks.empty())
            return Error("gui.track", "nothing is selected", "/track", "select a track first");
    }
    // A failure is reported where it happens (the status line, the hook).
    mainBrowser_->open(
        [this, tracks](const std::string& pluginId) { (void)addFxTo(tracks, pluginId); },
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
                status = added.error().code == "gui.track" ? std::string("Select a track first")
                                                           : added.error().message;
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
    auto add = [&]() -> Result<json::Value> {
        for (const model::Id& track : tracks) {
            auto args = json::Value::object({{"track", track.str()}, {"plugin", pluginId}});
            auto made = dispatcher_.execute({"fx.add", std::move(args), kUiOrigin});
            if (!made) return made;
            if (const json::Value* fx = made->find("fx"); track == track_ && fx && fx->isString())
                shown = model::Id::parse(fx->asString());
        }
        return json::Value::object();
    };
    auto result = tracks.size() == 1 ? add() : dispatcher_.transact("Add FX", kUiOrigin, add);
    if (!result) {
        const std::string message = "fx.add: " + result.error().message;
        if (page_) setStatus(message);
        if (hooks_.onError) hooks_.onError(message);
        return result.error();
    }
    if (!page_ || take_ || std::find(tracks.begin(), tracks.end(), track_) == tracks.end())
        return {};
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

Status FxWindow::dispatch(const char* command, json::Value args) {
    // gesture_ carries an in-progress slider drag, so its edits coalesce into
    // one undo step (Origin::gesture); it is empty between gestures.
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}, gesture_};
    auto result = dispatcher_.execute({command, std::move(args), origin});
    if (!result) {
        // A refusal changes nothing, so the head is the session it ran on.
        if (auto words = views::modulationRefusalWords(app_.head(), command, result.error()))
            setStatus(*words);  // fx.move's loop (gui.md §2, "Modulation words")
        else
            setStatus(std::string(command) + ": " + result.error().message);
        return std::move(result).error();
    }
    return {};
}

void FxWindow::tick() {
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    if (replaced) {
        latency_.clear();
        selected_ = anchor_ = {};
        picked_.clear();
        take_.reset();
        gesture_.clear();
        pendingChain_ = "main";
        presetFx_ = {};
        presetReplace_.clear();
        choosePresetChain(false);
        if (page_) {
            // These siblings of the page retain project ids in callbacks.
            root().closePopups();
            hideSavePrompt();
            hidePresetPrompt();
            if (saveName_) saveName_->setText("");
            if (presetName_) presetName_->setText("");
            root().releaseWithin(page_);
        }
        projectGeneration_ = app_.projectGeneration();
        followed_ = app_.head().fx;  // its ids are other effects
    }
    followPlugins();
    mainBrowser_->tick();
    sideBrowser_->tick();
    if (browser_) browser_->tick();
    if (page_ && touched_) {
        const auto t = app_.lastTouched();
        const std::uint64_t serial = t ? t->serial : 0;
        if (serial != touchedSerial_) {
            touchedSerial_ = serial;
            touched_->setText(t ? "Last touched: " + nameOf(t->fx) + " · " +
                                      app_.paramName(t->fx, t->param)
                                : std::string());
            root().relayout();
            root().damageAll();
        }
    }
    const bool changed = attention_.poll();
    if (page_ && (replaced || changed || app_.head().version != shownVersion_)) refresh();
    // The parameter tab's modulated sliders follow the engine (ADR-0096).
    if (page_ && tab_ == Tab::Params && params_) params_->tickLive();
    // The Rack devices' knobs follow their Macros (automation as it plays).
    std::vector<model::Id> macros;
    if (page_)
        for (const RackDevice* d : devices_)
            macros.insert(macros.end(), d->macroModules().begin(), d->macroModules().end());
    const auto now = std::chrono::steady_clock::now();
    if (macros.empty()) {
        if (!watchers_.modules().empty()) watchers_.set({});
        nextFollow_.reset();
    } else if (!nextFollow_ || now >= *nextFollow_) {
        watchers_.set(std::move(macros));  // again: instances made since are watched too
        for (RackDevice* d : devices_) d->follow();
        nextFollow_ = now + std::chrono::milliseconds(33);
    }
    if (page_ && body_)
        for (const auto& [id, cached] : latency_) {
            const auto fx = model::Id::parse(id);
            if (!fx || !app_.head().fx.find(*fx)) continue;
            const auto text = latencyOf(*fx);
            for (const char* prefix : {"fx.latency.", "ifx.latency."})
                if (auto* label = dynamic_cast<ui::Label*>(body_->find(prefix + id)))
                    label->setText(text);
        }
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
    if (replaced(presetFx_)) hidePresetPrompt();
    if (params) root().releaseWithin(body_);
    const auto order = rowOrder();
    if (!params && std::none_of(order.begin(), order.end(), replaced)) return;
    touchedSerial_ = ~std::uint64_t{0};  // the last touched parameter's name
    refresh();
}

void FxWindow::select(model::Id fx) {
    selected_ = fx;
    anchor_ = fx;
    picked_.clear();
    const auto input = inputChain();
    choosePresetChain(std::find(input.begin(), input.end(), fx) != input.end());
    if (tab_ == Tab::Params)
        refresh();
    else {
        if (body_)
            for (const auto& child : body_->children())
                if (auto* row = dynamic_cast<Row*>(child.get()))
                    row->selected =
                        row->id() == "fx.row." + fx.str() || row->id() == "ifx.row." + fx.str();
        root().damageAll();
    }
}

bool FxWindow::picked(model::Id fx) const {
    return fx == selected_ || picked_.count(fx.str()) != 0;
}

std::vector<model::Id> FxWindow::selection() const {
    std::vector<model::Id> out;
    for (const model::Id& fx : rowOrder())
        if (picked(fx)) out.push_back(fx);
    return out;
}

// The rows top to bottom: the input chain, then the chain (a take: its chain).
std::vector<model::Id> FxWindow::rowOrder() const {
    std::vector<model::Id> order = take_ ? std::vector<model::Id>{} : inputChain();
    for (const model::Id& fx : chain()) order.push_back(fx);
    return order;
}

std::vector<model::Id> FxWindow::targets(model::Id fx) const {
    const std::vector<model::Id> all = selection();
    if (all.size() > 1 && picked(fx)) return all;
    return {fx};
}

Status FxWindow::setEach(model::Id fx, const char* field, bool value) {
    const std::vector<model::Id> each = targets(fx);
    auto set = dispatcher_.transact(
        std::string(field) == "bypass" ? "Bypass effects" : "Offline effects", kUiOrigin,
        [&]() -> Result<json::Value> {
            for (const model::Id& one : each) {
                json::Value args = json::Value::object();
                args["fx"] = one.str();
                args[field] = value;
                SUPPLE_TRY(dispatcher_.execute({"fx.set", std::move(args), kUiOrigin}));
            }
            return json::Value::object();
        });
    if (!set) {
        setStatus(std::string("fx.set: ") + set.error().message);
        return std::move(set).error();
    }
    return {};
}

// A press on a row: alone it selects the effect (a double click also opens
// its editor, only that one); Ctrl adds or takes it out of the selection;
// Shift selects every row from the last one clicked.
bool FxWindow::disabledFx(model::Id fx) const {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    return inst && app_.loadModeOf(inst->plugin) == engine::LoadMode::Disable;
}

void FxWindow::openEditor(model::Id fx) {
    if (disabledFx(fx)) {
        setStatus(nameOf(fx) +
                  " is disabled for this run and not loaded. Enable it to "
                  "open its editor.");
        return;
    }
    if (attention_.failed().contains(fx)) {
        setStatus(attention_.failureMessage(fx, nameOf(fx), "Choose Restart to try again."));
        return;
    }
    if (hooks_.openEditor)
        if (auto opened = hooks_.openEditor(fx); !opened)
            setStatus("editor: " + opened.error().message);
}

void FxWindow::press(model::Id fx, unsigned mods, int clicks) {
    const bool ctrl = (mods & ui::kCtrl) != 0, shift = (mods & ui::kShift) != 0;
    if (!ctrl && !shift) {
        if (clicks >= 2) {
            if (selected_ != fx || !picked_.empty()) select(fx);
            openEditor(fx);
            return;
        }
        select(fx);
        return;
    }
    if (shift && hasSelected()) {
        const std::vector<model::Id> order = rowOrder();
        const model::Id from = anchor_.n != 0 ? anchor_ : selected_;
        auto a = std::find(order.begin(), order.end(), from);
        auto b = std::find(order.begin(), order.end(), fx);
        if (a != order.end() && b != order.end()) {
            if (a > b) std::swap(a, b);
            picked_.clear();
            for (auto it = a; it <= b; ++it) picked_.insert(it->str());
        }
        selected_ = fx;
    } else {
        if (picked_.empty() && hasSelected()) picked_.insert(selected_.str());
        if (picked_.erase(fx.str()) != 0) {
            if (selected_ == fx) {
                selected_ = {};
                const auto remaining = selection();
                if (!remaining.empty()) selected_ = remaining.front();
            }
        } else {
            picked_.insert(fx.str());
            selected_ = fx;
        }
        anchor_ = fx;
    }
    if (body_)
        for (const auto& child : body_->children())
            if (auto* row = dynamic_cast<Row*>(child.get())) {
                const std::string& rid = row->id();
                const auto dot = rid.rfind('.');
                const auto id = model::Id::parse(rid.substr(dot + 1));
                row->selected = id && picked(*id);
            }
    root().damageAll();
}

void FxWindow::showChainTab() {
    tab_ = Tab::Chain;
    refresh();
}

void FxWindow::showParamsTab() {
    tab_ = Tab::Params;
    refresh();
}

void FxWindow::refresh() {
    if (!page_) return;
    if (body_ && draggingSlider(*body_)) return;  // keep capture and previews until release
    gesture_.clear();
    const std::string focusId = root().focused() ? root().focused()->id() : std::string();
    const model::Track* track = app_.head().tracks.find(track_);
    if (!track) {
        body_->clear();
        devices_.clear();
        selected_ = {};
        shownVersion_ = app_.head().version;
        projectGeneration_ = app_.projectGeneration();
        setStatus("the track is gone");
        return;
    }
    const std::string trackName = views::objectName(app_.head(), track_);
    if (take_ && !app_.head().takes.find(*take_)) take_.reset();  // the take is gone
    if (title_) {
        // The take after its track, in the inspector's words (takeLabel:
        // "Bass / Take 2" in an item of several takes, "Bass / kick" for a
        // lone unnamed take called by its file or clip), unless its words
        // already say the track ("Bass's item at bar 2").
        std::string title = "FX: " + trackName;
        if (take_) {
            const std::string words = views::takeLabel(app_.head(), *take_);
            title = "Take FX: " +
                    (words.starts_with(trackName + "'s ") ? words : trackName + " / " + words);
        }
        title_->setText(title);
        panel_.setTitle(title_->valueText());
    }
    body_->clear();
    devices_.clear();
    const auto order = rowOrder();
    const auto inChain = [&](model::Id fx) {
        return std::find(order.begin(), order.end(), fx) != order.end();
    };
    if (hasSelected() && !inChain(selected_)) selected_ = {};
    for (auto it = picked_.begin(); it != picked_.end();) {
        const auto id = model::Id::parse(*it);
        it = id && inChain(*id) ? std::next(it) : picked_.erase(it);
    }
    if (!hasSelected()) {
        const auto main = chain(), input = inputChain();
        if (!main.empty())
            selected_ = main.front();
        else if (!input.empty())
            selected_ = input.front();
    }
    if (tab_ == Tab::Chain)
        buildChain(*body_);
    else
        buildParams(*body_);
    shownVersion_ = app_.head().version;
    projectGeneration_ = app_.projectGeneration();
    root().relayout();
    root().damageAll();
    if (!focusId.empty())
        if (ui::Node* node = root().find(focusId)) root().focus(node);
}

void FxWindow::buildParams(ui::Node& body) {
    auto& chooser = line(body, "fx.params.chooser");
    chooser.layout.height = ui::SizeRule::fixed(28);
    std::string label = "No effect selected";
    if (hasSelected()) label = nameOf(selected_);
    auto& name = chooser.emplace<ui::Heading>("fx.params.title", ui::Icon::Effects, label);
    name.layout.width = ui::SizeRule::fraction();
    chooser
        .emplace<ui::Button>("fx.params.prev", "Previous effect",
                             [this] {
                                 const std::vector<model::Id> c = chain();
                                 auto it = std::find(c.begin(), c.end(), selected_);
                                 if (it != c.end() && it != c.begin())
                                     select(*(it - 1));
                                 else if (!c.empty())
                                     select(c.back());
                             })
        .symbol(ui::Icon::Previous);
    chooser
        .emplace<ui::Button>("fx.params.next", "Next effect",
                             [this] {
                                 const std::vector<model::Id> c = chain();
                                 auto it = std::find(c.begin(), c.end(), selected_);
                                 if (it != c.end() && it + 1 != c.end())
                                     select(*(it + 1));
                                 else if (!c.empty())
                                     select(c.front());
                             })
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

void FxWindow::moveSelected(int delta) {
    if (!isOpen() || !hasSelected()) return;
    const std::vector<model::Id> c = chain();
    auto it = std::find(c.begin(), c.end(), selected_);
    if (it == c.end()) return;
    const auto from = static_cast<std::ptrdiff_t>(it - c.begin());
    const auto to = from + delta;
    if (to < 0 || to >= static_cast<std::ptrdiff_t>(c.size())) return;
    auto args =
        json::Value::object({{"fx", selected_.str()}, {"index", static_cast<std::int64_t>(to)}});
    if (dispatch("fx.move", std::move(args))) refresh();
}

void FxWindow::openBrowser(bool input) {
    pendingChain_ = input ? "input" : "main";
    browser_->open([this](const std::string& pluginId) { addFx(pluginId); });
}

void FxWindow::addFx(const std::string& pluginId) {
    json::Value args = json::Value::object();
    if (take_)
        args["take"] = take_->str();
    else
        args["track"] = track_.str();
    args["plugin"] = pluginId;
    if (pendingChain_ == "input" && !take_) args["chain"] = "input";
    auto result = dispatcher_.execute({"fx.add", std::move(args), kUiOrigin});
    if (!result) {
        setStatus("fx.add: " + result.error().message);
        return;
    }
    const auto* made = result->find("fx");
    const auto added = made && made->isString() ? model::Id::parse(made->asString()) : std::nullopt;
    if (added) {
        selected_ = *added;
        picked_.clear();
    }
    setStatus(added ? "Added " + nameOf(*added) : "Added plug-in");
    refresh();
}

void FxWindow::showTrack(model::Id track) {
    const Tab tab = tab_;  // the Parameters tab stays open across the switch
    if (auto opened = open(track); !opened) return setStatus(opened.error().message);
    if (tab != tab_) {
        tab_ = tab;
        refresh();
    }
}

void FxWindow::stepTrack(int delta) {
    const std::vector<model::Id> order = views::stripOrder(app_.head());
    if (order.empty()) return;
    const auto it = std::find(order.begin(), order.end(), track_);
    const auto n = static_cast<std::ptrdiff_t>(order.size());
    const std::ptrdiff_t at = it == order.end() ? (delta > 0 ? -1 : 0) : it - order.begin();
    showTrack(order[static_cast<std::size_t>(((at + delta) % n + n) % n)]);
}

void FxWindow::choosePresetChain(bool input) {
    presetChain_ = input ? "input" : "main";
    if (presetChainButton_) presetChainButton_->setText(input ? "Input chain" : "Main chain");
}

void FxWindow::promptSaveChain() {
    if (!savePrompt_ || !saveName_) return;
    hidePresetPrompt();
    savePrompt_->visible = true;
    saveName_->setText("");
    root().relayout();
    root().focus(saveName_);
    setStatus("Save the " + presetChain_ + " chain");
}

void FxWindow::saveChain() {
    if (!saveName_) return;
    auto args = json::Value::object(
        {{"track", track_.str()}, {"name", saveName_->text()}, {"chain", presetChain_}});
    auto result = dispatcher_.execute({"fx.chain.save", std::move(args), kUiOrigin});
    if (!result) {
        setStatus(result.error().message);
        return;
    }
    setStatus("Saved " + saveName_->text());
    hideSavePrompt();
}

void FxWindow::hideSavePrompt() {
    if (!savePrompt_) return;
    savePrompt_->visible = false;
    root().releaseWithin(savePrompt_);
    root().focus(root().find("fx.chain.save"));
    root().relayout();
    root().damageAll();
}

void FxWindow::promptSavePreset(model::Id fx) {
    if (!presetPrompt_ || !presetName_) return;
    if (savePrompt_ && savePrompt_->visible) hideSavePrompt();
    presetFx_ = fx;
    presetReplace_.clear();
    presetPrompt_->visible = true;
    presetName_->setText("");
    root().relayout();
    root().focus(presetName_);
    setStatus("Save " + nameOf(fx) + "'s settings as a preset");
}

void FxWindow::savePreset() {
    if (!presetName_) return;
    const std::string name = presetName_->text();
    auto args = json::Value::object({{"fx", presetFx_.str()}, {"name", name}});
    if (!presetReplace_.empty() && presetReplace_ == name) args["replace"] = true;
    auto result = dispatcher_.execute({"fx.preset.save", std::move(args), kUiOrigin});
    if (!result) {
        if (result.error().code == "fx.preset_exists") {
            presetReplace_ = name;
            setStatus("“" + name + "” exists: Save again to replace it");
        } else {
            setStatus(result.error().message);
        }
        return;
    }
    setStatus("Saved " + name);
    hidePresetPrompt();
}

void FxWindow::hidePresetPrompt() {
    if (!presetPrompt_ || !presetPrompt_->visible) return;
    presetPrompt_->visible = false;
    presetReplace_.clear();
    root().releaseWithin(presetPrompt_);
    root().relayout();
    root().damageAll();
}

}  // namespace supple::gui
