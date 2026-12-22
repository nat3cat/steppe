// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack_window.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "learn_dialog.h"
#include "mod_source.h"
#include "plugin_browser.h"
#include "rack_browser.h"
#include "rack_pick_list.h"
#include "rack_tabs.h"
#include "rack_window_internal.h"
#include "supple/engine/racks.h"
#include "supple/json/get.h"
#include "supple/rack/host_modules.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace rack_detail;

namespace {

constexpr float kHeaderH = RackTabs::kHeight, kStatusH = 28;
constexpr auto kTelemetryInterval = std::chrono::milliseconds(33);

// The mouse reminders that end a patch's status.
#if defined(__APPLE__)
constexpr std::string_view kWheelHelp =
    "  ·  Wheel: scroll  ·  Cmd+wheel: zoom  ·  Shift+wheel: across";
#else
constexpr std::string_view kWheelHelp =
    "  ·  Wheel: scroll  ·  Ctrl+wheel: zoom  ·  Shift+wheel: across";
#endif

// Keep capture progress and notices ahead of the mouse reminders. When
// space is tight the reminders give way first, and remain in the accessible text.
class RackStatus final : public ui::Label {
  public:
    RackStatus() : Label("rack.status", "", ui::Font::Ui, "small", "ink-quiet") {}
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto b = bounds();
        std::string_view message = text();
        const bool patch = message.ends_with(kWheelHelp);
        const float size = t.type("small");
        if (patch) message.remove_suffix(kWheelHelp.size());
        ui::drawIcon(c, ui::Icon::Rack, {b.x, b.y, 18, b.h},
                     t.color(patch ? "accent" : "ink-quiet"), 15);
        c.text({b.x + 24, b.y, b.w - 28, b.h}, message, ui::Font::Ui, size, t.color("ink-quiet"));
        if (!patch) return;
        const auto help = kWheelHelp.substr(kWheelHelp.find("Wheel"));
        const float w = c.textWidth(help, ui::Font::Ui, t.type("caption"));
        if (b.w > c.textWidth(message, ui::Font::Ui, size) + w + 64) {
            c.fillRect({b.right() - w - 15, b.y + 6, 1, b.h - 12}, t.color("rule"));
            c.text({b.right() - w - 4, b.y, w + 4, b.h}, help, ui::Font::Ui, t.type("caption"),
                   t.color("ink-quiet"), ui::kRight | ui::kMiddle);
        }
    }
};

// The bar under the space: what the rack holds, or what went wrong.
class StatusBar : public ui::Node {
  public:
    StatusBar() : Node("rack.statusbar") {
        layout.dir = ui::Layout::Dir::Row;
        layout.height = ui::SizeRule::fixed(kStatusH);
        layout.padding = ui::Insets::xy(10, 0);
        layout.align = ui::Layout::Align::Center;
    }
    void paint(ui::Canvas& c) override {
        c.fillRect(bounds(), c.theme().color("panel"));
        c.fillRect({bounds().x, bounds().y, bounds().w, 1}, c.theme().color("rule"));
    }
};

}  // namespace

// --- the window ----------------------------------------------------------------------

RackWindow::RackWindow(FloatingPanel& panel, AppActions& actions, cmd::Dispatcher& dispatcher,
                       engine::EngineApp& app, const views::Selection& selection)
    : panel_(panel),
      actions_(actions),
      dispatcher_(dispatcher),
      app_(app),
      selection_(selection),
      watchers_(app),
      pluginParams_(app) {
    actions_.addUi("ui.rack", "View: racks", [this] {
        if (isOpen())
            close();
        else
            open();
    });
    // Checked in View while open; the track panel header's Racks toggle reads it too.
    actions_.setChecked("ui.rack", [this](const actions::Context&) { return isOpen(); });
    actions_.addUiFor("ui.rack.show", "Track: show rack", "track",
                      [this](const json::Value& v) -> Status {
                          // The first rack homed on the track (or the selected one).
                          const std::string text = v.isString() ? v.asString() : std::string();
                          const auto track = text.empty() && !selection_.tracks().empty()
                                                 ? std::optional(selection_.tracks().front())
                                                 : model::Id::parse(text);
                          if (!track)
                              return Error("gui.rack", "no track given and nothing is selected",
                                           "/track", "select a channel first");
                          for (const auto& e : app_.head().racks)
                              if (e.value->track == *track) {
                                  open(e.id);
                                  return {};
                              }
                          return Error("gui.rack", "the track has no rack", "/track",
                                       "add one with Track: add rack");
                      });
    actions_.addUiFor(
        "ui.rack.add", "Track: add rack", "track", [this](const json::Value& v) -> Status {
            const auto track = v.isString() ? model::Id::parse(v.asString()) : std::nullopt;
            return addRack(track);
        });
}

RackWindow::~RackWindow() { close(); }

Result<json::Value> RackWindow::exec(const std::string& command, json::Value args,
                                     const std::string& gesture) {
    cmd::Origin origin = kOrigin;
    origin.gesture = gesture;
    auto r = dispatcher_.execute({command, std::move(args), origin});
    // A Notes source, Hear MIDI sends, a Notes module added, a patch loaded
    // or a rack's home that would loop a modulation, in the GUI's words
    // (gui.md §2).
    if (!r) report(views::modulationRefusal(app_.head(), command, r.error()));
    return r;
}

void RackWindow::report(const Error& e) {
    const Error named = views::objectNames(app_.head(), e);
    error_ = named.message + (named.hint.empty() ? "" : " (" + named.hint + ")");
    if (status_) status_->setText(status());
    if (!isOpen() && actions_.onError) actions_.onError("rack: " + error_);
}

std::vector<std::string> RackWindow::tagChips() const {
    return browser_ ? browser_->tagChips() : std::vector<std::string>{};
}

std::optional<ui::Point> RackWindow::tagChipAt(const std::string& label) const {
    return browser_ ? browser_->tagChipAt(label) : std::nullopt;
}

std::vector<std::string> RackWindow::browserShows() const {
    return browser_ ? browser_->shown() : std::vector<std::string>{};
}

void RackWindow::showPatches(bool patches) {
    if (!browser_) return;
    if (!browserVisible_) {
        browserVisible_ = true;
        if (browserColumn_) {
            browserColumn_->visible = true;
            browserColumn_->relayout();
        }
    }
    browser_->setPatches(patches);
    browser_->focusSearch();
}

bool RackWindow::patchesShown() const { return browser_ && browser_->patches(); }

std::optional<ui::Point> RackWindow::browserViewAt(bool patches) const {
    return browser_ ? std::optional(browser_->viewAt(patches)) : std::nullopt;
}

std::optional<ui::Point> RackWindow::browserRowAt(const std::string& id) const {
    return browser_ ? browser_->rowAt(id) : std::nullopt;
}

std::string RackWindow::status() const {
    if (!error_.empty()) return error_;
    if (!rack_ || !space_) return "No racks";
    const auto& s = space_->scene();
    std::string out =
        model::rackLabel(app_.head(), *rack_) + "  ·  " + std::to_string(s.modules.size()) +
        (s.modules.size() == 1 ? " module" : " modules") + "  ·  " +
        std::to_string(s.cables.size()) + (s.cables.size() == 1 ? " cable" : " cables");
    if (!space_->selection().empty())
        out += "  ·  " + std::to_string(space_->selection().size()) + " selected";
    if (capture_) out += "  ·  " + capture_->progress;
    if (waitsForPlay()) out += "  ·  Stopped: press play to start the patch";
    if (!notice_.empty() && app_.head().version == noticeVersion_) out += "  ·  " + notice_;
    out += kWheelHelp;
    return out;
}

Status RackWindow::showModulationSource(model::Id route) {
    const model::Session s = app_.head();
    const auto view = modSourceView(s, route);
    if (!view)
        return Error("modulation.source", route.str() + " is not a modulation route", "",
                     "Pick a route that exists: modulation.list names them.");
    open(view->rack);
    if (!space_) return Error("rack.window", "the rack window could not open", "", "");
    space_->select(view->modules);
    space_->revealWhenLaidOut(view->modules);
    return {};
}

Status RackWindow::showModule(model::Id module) {
    const auto* m = app_.head().modules.find(module);
    if (!m)
        return Error("rack.window", module.str() + " is not a module", "",
                     "Pick a module that exists: rack.get lists a rack's modules.");
    open(m->rack);
    if (!space_) return Error("rack.window", "the rack window could not open", "", "");
    space_->select({module});
    space_->revealWhenLaidOut({module});
    return {};
}

void RackWindow::open(std::optional<model::Id> rack) {
    if (rack) rack_ = rack;
    if (isOpen()) {
        show(rack_);
        panel_.raise();
        return;
    }
    if (auto ready = panel_.ensure(); !ready) {
        if (actions_.onError) actions_.onError(ready.error().message);
        return;
    }
    panel_.setTitle("Racks");
    presetsRead_ = false;  // saved elsewhere meanwhile (an agent's rack.preset.save)
    auto content = std::make_unique<ui::Node>("rack");
    content->layout.dir = ui::Layout::Dir::Column;
    auto& header = content->emplace<ui::PanelBar>("rack.header", kHeaderH);
    header.layout.padding = ui::Insets::xy(8, 0);
    header.layout.gap = 4;
    browserToggle_ = &header.emplace<ui::Button>("rack.browser.toggle", "Browser", [this] {
        browserVisible_ = !browserVisible_;
        if (browser_ && !browserVisible_) browser_->dismissCard();
        if (browserColumn_) {
            browserColumn_->visible = browserVisible_;
            browserColumn_->relayout();
        }
    });
    browserToggle_->icon = ui::Icon::Browser;
    browserToggle_->quiet = true;
    RackTabs::Hooks th;
    th.select = [this](model::Id id) { show(id); };
    th.rename = [this](model::Id id) { renameRack(id); };
    th.menu = [this](model::Id id, ui::Point at) { tabMenu(id, at); };
    th.add = [this] { (void)addRack(); };
    tabs_ = &header.emplace<RackTabs>(std::move(th));
    auto centre = [this] {
        const auto b = space_->bounds();
        return ui::Point{b.x + b.w / 2, b.y + b.h / 2};
    };
    auto& quick = header.emplace<ui::Button>("rack.quick", "Add module", [this, centre] {
        if (!space_) return;
        const auto at = centre();
        quickAdd(at, space_->toSpace(at), {}, std::nullopt, true);
    });
    quick.icon = ui::Icon::Plus;
    quick.primary = true;
    auto& tidy = header.emplace<ui::Button>("rack.tidy", "Tidy up", [this] { tidyUp(); });
    tidy.icon = ui::Icon::Grid;
    tidy.quiet = true;
    header.showFrom(tidy, 860);
    auto& fit = header.emplace<ui::Button>("rack.frame", "Fit rack", [this] {
        if (space_) space_->frameAll();
    });
    fit.symbol(ui::Icon::Expand);
    header.showFrom(fit, 765);
    header
        .emplace<ui::Button>("rack.zoom.out", "Zoom out",
                             [this, centre] {
                                 if (space_) space_->zoomAt(centre(), 0.8);
                             })
        .symbol(ui::Icon::Minus);
    zoom_ = &header.emplace<ui::Button>("rack.zoom", "100 %", [this] {
        if (!space_) return;
        if (std::fabs(space_->view().zoom - 1) < 1e-6)
            space_->frameAll();
        else {
            const ui::Rect b = space_->bounds();
            space_->zoomAt({b.x + b.w / 2, b.y + b.h / 2}, 1 / space_->view().zoom);
        }
    });
    zoom_->layout.width = ui::SizeRule::fixed(62);
    header
        .emplace<ui::Button>("rack.zoom.in", "Zoom in",
                             [this, centre] {
                                 if (space_) space_->zoomAt(centre(), 1.25);
                             })
        .symbol(ui::Icon::Plus);
    auto& options = header.emplace<ui::Button>("rack.options", "Rack options", [this, centre] {
        if (space_) {
            const auto r = root().find("rack.options")->bounds();
            spaceMenu({r.right(), r.bottom()}, space_->toSpace(centre()));
        }
    });
    options.symbol(ui::Icon::More);
    auto& body = content->emplace<ui::Node>("rack.body");
    body.layout.dir = ui::Layout::Dir::Row;
    RackBrowser::Hooks bh;
    bh.add = [this](const std::string& type) { (void)addModule(type); };
    bh.menu = [this](const std::string& type, ui::Point at) { browserMenu(type, at); };
    bh.dragOver = [this](const std::string& name, std::optional<ui::Point> at) {
        const bool lands = space_ && at && space_->bounds().contains(*at);
        if (space_) space_->dragTypeOver(name, lands ? at : std::nullopt);
        // In hand: the move cursor over the space and over the list it came
        // from (no point: back over the list), "not allowed" elsewhere.
        root().setDragCursor(
            name.empty() ? std::nullopt
                         : std::optional(lands || !at ? ui::Cursor::Move : ui::Cursor::NotAllowed));
    };
    bh.drop = [this](const std::string& type, ui::Point at) {
        if (space_ && space_->bounds().contains(at)) (void)addModule(type, space_->toSpace(at));
    };
    browser_ = &body.emplace<RackBrowser>(std::move(bh));
    browserColumn_ = browser_;
    browserColumn_->visible = browserVisible_;
    RackSpace::Hooks sh;
    sh.move = [this](const std::vector<RackSpace::Move>& moves) { move(moves); };
    sh.open = [this](model::Id module) {
        const model::RackModule* m = app_.head().modules.find(module);
        if (!m || !m->fx) return;
        // A failed plug-in has no editor to open: say why, and how to restart it.
        if (const model::FxInstance* f = app_.head().fx.find(*m->fx);
            f && attention_.markOf(*m->fx, *f) == FxAttention::Mark::Failed) {
            const auto* shown = space_ ? space_->scene().module(module) : nullptr;
            report(Error("fx.failed",
                         attention_.failureMessage(*m->fx, shown ? shown->title : m->fx->str(),
                                                   "Right-click the module and choose Restart.")));
            return;
        }
        if (!openEditor) return;
        if (auto r = openEditor(*m->fx); !r) report(r.error());
    };
    sh.displayEdit = [this](model::Id module, const std::vector<ModuleFace::Edit>& edits,
                            const std::string& gesture) {
        const auto* m = space_ ? space_->scene().module(module) : nullptr;
        if (!m || !m->type) return;
        json::Value params = json::Value::object();
        for (const auto& e : edits)
            if (e.param >= 0 && static_cast<std::size_t>(e.param) < m->type->params().size()) {
                const auto& p = m->type->params()[static_cast<std::size_t>(e.param)];
                params[p.key] = engine::moduleParamJson(p, e.value);
            }
        auto args = json::Value::object({{"module", module.str()}, {"params", std::move(params)}});
        (void)exec("module.set", std::move(args), gesture);
    };
    sh.moduleMenu = [this](model::Id module, ui::Point at) { moduleMenu(module, at); };
    sh.spaceMenu = [this](ui::Point at, ui::Point sp) { spaceMenu(at, sp); };
    sh.param = [this](model::Id module, int index, double value, ui::Gesture g) {
        param(module, index, value, g);
    };
    sh.paramMenu = [this](model::Id module, int index, ui::Point at) {
        paramMenu(module, index, at);
    };
    sh.connect = [this](const model::CableEnd& from, const model::CableEnd& to,
                        std::optional<model::Id> replace) { connect(from, to, replace); };
    sh.pickParam = [this](const model::CableEnd& from, model::Id module,
                          std::optional<model::Id> replace,
                          ui::Point at) { pickParam(from, module, replace, at); };
    sh.cableMenu = [this](model::Id cable, ui::Point at) { cableMenu(cable, at); };
    sh.quickAdd = [this](ui::Point at, ui::Point sp, const std::string& text,
                         std::optional<model::CableEnd> from,
                         bool fromOutput) { quickAdd(at, sp, text, from, fromOutput); };
    sh.copy = [this] { copySelected(); };
    sh.cut = [this] {
        if (copySelected()) deleteSelected();
    };
    sh.duplicate = [this] { duplicateSelected(); };
    sh.paste = [this](ui::Point sp) {
        if (auto r = paste(sp); !r) report(r.error());
    };
    sh.disconnect = [this](model::Id cable) {
        auto args = json::Value::object({{"cable", cable.str()}});
        (void)exec("cable.remove", std::move(args));
    };
    sh.amount = [this](model::Id cable, double amount, ui::Gesture g) {
        if (g == ui::Gesture::Begin) ++gesture_;
        if (g != ui::Gesture::Move) return;
        auto args = json::Value::object({{"cable", cable.str()}, {"amount", amount}});
        (void)exec("cable.set", std::move(args),
                   "rack.amount:" + cable.str() + ":" + std::to_string(gesture_));
    };
    sh.selectionChanged = [this](const std::set<model::Id>&) {
        if (status_) status_->setText(status());
    };
    sh.viewChanged = [this](const RackSpace::View& v) {
        if (rack_) views_[*rack_] = v;
        if (zoom_)
            zoom_->setText(std::to_string(static_cast<int>(std::lround(v.zoom * 100))) + " %");
        // What is in view changed: watch it from the next tick.
        nextTelemetry_ = std::chrono::steady_clock::now();
    };
    sh.deleteSelected = [this] { deleteSelected(); };
    sh.start = [this](bool patch) { showPatches(patch); };
    sh.spaceTap = [this] {
        if (spaceTap) spaceTap();
    };
    space_ = &body.emplace<RackSpace>(std::move(sh));
    auto& bar = content->emplace<StatusBar>();
    status_ = &bar.emplace<RackStatus>();
    status_->layout.width = ui::SizeRule::fraction();
    stop_ = &bar.emplace<ui::Button>("rack.capture.stop", "Stop", [this] { stopCapture(); });
    stop_->layout.height = ui::SizeRule::fixed(22);
    stop_->icon = ui::Icon::Stop;
    stop_->setTextColor("armed");
    panel_.open(std::move(content), [this] {
        watch(false);
        space_ = nullptr;
        tabs_ = nullptr;
        browser_ = nullptr;
        browserColumn_ = nullptr;
        status_ = nullptr;
        stop_ = nullptr;
        zoom_ = nullptr;
        browserToggle_ = nullptr;
        nextTelemetry_.reset();
        plugins_.reset();
    });
    version_ = projectGeneration_ = ~std::uint64_t{0};
    if (auto r = reload(); !r) report(r.error());
    root().focus(space_);
    showCapture();
}

Status RackWindow::reload() {
    const model::Session& s = app_.head();
    auto catalog = app_.modules();
    browserStale_ = browserStale_ || catalog != catalog_;
    catalog_ = std::move(catalog);
    projectGeneration_ = app_.projectGeneration();
    version_ = s.version;
    (void)attention_.poll();
    if (rack_ && !s.racks.find(*rack_)) rack_.reset();
    if (!rack_ && !s.racks.empty()) rack_ = s.racks.begin()->id;
    refreshTabs();
    if (browser_) {
        if (!presetsRead_) readPresets();
        // Not on every version: a new list starts at its top.
        if (std::exchange(browserStale_, false))
            browser_->setEntries(entriesOf(*catalog_, presets_));
    }
    if (!space_) return {};
    const bool other = !(rack_ ? space_->scene().rack == *rack_ : false);
    // Whether a plug-in plays notes: from the scan, which adding a plugin
    // module (or loading one) has made.
    auto instrument = [this](const model::PluginRef& ref) {
        auto list = app_.plugins();
        if (!list) return false;
        for (const auto& p : *list)
            if (p.id == ref.id) return p.instrument;
        return false;
    };
    RackScene scene =
        rack_ ? RackScene::build(s, *rack_, *catalog_, attention_, instrument) : RackScene{};
    // Cables that close a loop carry the previous frame; they are drawn so.
    if (rack_ && !scene.cables.empty()) {
        auto args = json::Value::object({{"rack", rack_->str()}});
        if (auto got = dispatcher_.execute({"rack.get", std::move(args), kOrigin}))
            for (const auto& c : json::items(*got, "cables")) {
                if (!json::flag(c, "feedback")) continue;
                const auto id = model::Id::parse(json::text(c, "cable"));
                for (auto& k : scene.cables)
                    if (id && k.id == *id) k.feedback = true;
            }
    }
    // A plug-in parameter's socket shows the parameter's name.
    for (auto& m : scene.modules)
        if (m.fx && !m.mods.empty()) {
            for (const std::string& key : m.mods) m.modNames[key] = pluginParams_.name(*m.fx, key);
        }
    space_->setScene(std::move(scene));
    space_->setEmptyText(s.racks.empty() ? "The rack opens on the selected channel." : "");
    space_->setStartHint(s.racks.empty() || rackEmpty());
    if (other && rack_) {
        if (const auto v = views_.find(*rack_); v != views_.end())
            space_->setView(v->second);
        else
            space_->frameAllWhenLaidOut();
    }
    nextTelemetry_ = std::chrono::steady_clock::now();
    if (status_) status_->setText(status());
    return {};
}

void RackWindow::refreshTabs() {
    if (!tabs_) return;
    const model::Session& s = app_.head();
    std::vector<RackTabs::Tab> tabs;
    for (const auto& e : s.racks) {
        RackTabs::Tab t;
        t.rack = e.id;
        t.label = model::rackLabel(s, e.id);
        if (const model::Track* tr = s.tracks.find(e.value->track)) t.color = tr->color;
        tabs.push_back(std::move(t));
    }
    tabs_->set(std::move(tabs), rack_);
    panel_.setTitle(rack_ ? "Racks — " + model::rackLabel(s, *rack_) : std::string("Racks"));
}

void RackWindow::show(std::optional<model::Id> rack) {
    if (rack && !app_.head().racks.find(*rack)) return;
    if (rack == rack_ && space_ && space_->scene().rack == rack_.value_or(model::Id{})) return;
    watch(false);
    rack_ = rack;
    error_.clear();
    version_ = ~std::uint64_t{0};
    (void)reload();
}

void RackWindow::sync() {
    if (!isOpen()) return;
    const bool marks = attention_.poll();  // an override, a failure or a recovery
    if (app_.projectGeneration() != projectGeneration_ || app_.head().version != version_ ||
        marks) {
        error_.clear();
        (void)reload();
    }
}

void RackWindow::watch(bool on) {
    if (on) return;
    watchers_.set({});
}

bool RackWindow::tick(std::chrono::steady_clock::time_point now) {
    if (plugins_ && plugins_->isOpen()) plugins_->tick();
    // A drag held at the space's edge pans by the time since the last pass
    // (capped, so a stalled frame is not a jump).
    if (space_ && space_->autoScrolling()) {
        const double seconds = edgeClock_.step(now);
        if (space_->autoScroll(seconds) || seconds == 0) root().requestAnimationFrame();
    } else {
        edgeClock_.reset();
    }
    const bool captured = pollCapture();  // with the window closed too
    bool shown = captured;
    if (isOpen() && waitsForPlay() != waiting_) {  // played or stopped, from anywhere
        waiting_ = !waiting_;
        if (status_) status_->setText(status());
        shown = true;
    }
    if (!isOpen() || !nextTelemetry_ || now < *nextTelemetry_) return shown;
    nextTelemetry_ = now + kTelemetryInterval;
    bool changed = false;
    const ui::Rect seen = space_->visibleSpace();
    // Modules in view are watched. Out of view, the sources of cables that
    // cross it are measured, for their cables' glow (no telemetry; the
    // engine measures while the transport plays).
    const std::vector<model::Id> sources = space_->cableSources(seen);
    const engine::Engine* engine = app_.engine();
    const bool playing = engine && engine->running() && engine->transport().playing;
    std::vector<model::Id> watching;
    bool measuring = false;
    for (auto& m : space_->scene().modules) {
        rack::Instance* in = app_.moduleInstance(m.id);
        const bool visible = !seen.intersect(m.rect()).empty();
        const bool source = !visible && playing && in && m.type &&
                            std::find(sources.begin(), sources.end(), m.id) != sources.end();
        if (source) {
            std::vector<float> levels;
            for (int k = 0; k < static_cast<int>(m.type->outputs().size()); ++k)
                levels.push_back(app_.moduleOutputLevel(m.id, m.type->output(k).key));
            if (!m.measured || levels != m.levels) changed = true;
            m.levels = std::move(levels);
            m.measured = measuring = true;
        } else if (m.measured) {
            m.measured = false;
            m.levels.clear();
            changed = true;
        }
        if (!in || !visible || !m.type) {
            if (m.live) {
                m.live = false;
                changed = true;
            }
            continue;
        }
        in->watch(true);
        watching.push_back(m.id);
        if (in->readTelemetry(m.telemetry)) {
            m.live = true;
            changed = true;
        }
    }
    const bool none = watching.empty();
    watchers_.set(std::move(watching));  // and off for those no view reads
    if (none && !measuring) nextTelemetry_ = now + std::chrono::milliseconds(250);
    if (changed) space_->telemetryChanged();
    return changed || shown;
}

std::optional<std::chrono::steady_clock::time_point> RackWindow::nextDeadline() const {
    auto next = isOpen() ? nextTelemetry_ : std::nullopt;
    if (capture_) {  // the job is followed, with the window closed too
        const auto poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        if (!next || poll < *next) next = poll;
    }
    return next;
}

json::Value RackWindow::saveLayout() const {
    json::Value out = json::Value::object();
    if (rack_) out["rack"] = rack_->str();
    out["browser"] = browserVisible_;
    json::Value views = json::Value::object();
    for (const auto& [id, v] : views_) {
        if (!app_.head().racks.find(id)) continue;
        auto one = json::Value::object({{"x", std::round(v.x * 10) / 10},
                                        {"y", std::round(v.y * 10) / 10},
                                        {"zoom", std::round(v.zoom * 1000) / 1000}});
        views[id.str()] = std::move(one);
    }
    out["views"] = std::move(views);
    return out;
}

void RackWindow::loadLayout(const json::Value& layout) {
    views_.clear();
    if (!layout.isObject()) return;
    if (auto id = model::Id::parse(json::text(layout, "rack")); id && id->kind == model::Kind::Rack)
        rack_ = id;
    browserVisible_ = json::flag(layout, "browser", browserVisible_);
    if (const auto* views = layout.find("views"); views && views->isObject())
        for (const auto& m : views->asObject()) {
            const auto id = model::Id::parse(m.key);
            if (!id || id->kind != model::Kind::Rack || !m.value.isObject()) continue;
            views_[*id] = {json::number(m.value, "x"), json::number(m.value, "y"),
                           std::clamp(json::number(m.value, "zoom", 1), RackSpace::kMinZoom,
                                      RackSpace::kMaxZoom)};
        }
    if (isOpen()) {
        version_ = ~std::uint64_t{0};
        if (browserColumn_) {
            browserColumn_->visible = browserVisible_;
            browserColumn_->relayout();
        }
        if (space_) space_->setScene({});  // so the saved view applies
        (void)reload();
    }
}

// --- edits ---------------------------------------------------------------------------

Status RackWindow::addRack(std::optional<model::Id> track) {
    const model::Session& s = app_.head();
    if (!track && !selection_.tracks().empty())
        if (const model::Track* t = s.tracks.find(selection_.tracks().front());
            t && t->type == model::StripType::Channel)
            track = selection_.tracks().front();
    json::Value args = json::Value::object();
    if (track) args["track"] = track->str();
    auto r = exec("rack.add", std::move(args));
    if (!r) return std::move(r).error();
    const auto id = model::Id::parse(json::text(*r, "rack"));
    open(id);
    show(id);
    return {};
}

Status RackWindow::addModule(const std::string& type, std::optional<ui::Point> at) {
    if (!rack_) {
        if (auto r = addRack(); !r) return r;
    }
    if (type.starts_with(kPresetPrefix)) return loadPreset(type.substr(kPresetPrefix.size()), at);
    if (type == model::kPluginModule && isOpen()) {  // which plug-in: the browser says
        if (!plugins_)
            plugins_ = std::make_unique<PluginBrowser>(app_, dispatcher_, root(), favouritesFile);
        plugins_->open(
            [this, at](const std::string& id) {
                if (plugins_) plugins_->close();
                auto args = json::Value::object({{"rack", rack_->str()}, {"plugin", id}});
                std::optional<ui::Point> place = at;
                if (!place && space_) {
                    const ui::Rect v = space_->visibleSpace();
                    place = ui::Point{v.x + v.w / 2 - 80, v.y + v.h / 2 - 60};
                }
                if (place) {
                    args["x"] = std::round(static_cast<double>(place->x));
                    args["y"] = std::round(static_cast<double>(place->y));
                }
                if (auto r = exec("module.add", std::move(args)); r && space_) {
                    sync();
                    if (auto made = model::Id::parse(json::text(*r, "module")))
                        space_->select({*made});
                }
            },
            "Add a plug-in to the rack");
        return {};
    }
    auto args = json::Value::object({{"rack", rack_->str()}, {"type", type}});
    if (!at && space_) {  // the middle of the view
        const ui::Rect v = space_->visibleSpace();
        at = ui::Point{v.x + v.w / 2 - 50, v.y + v.h / 2 - 60};
    }
    if (at) {
        args["x"] = std::round(static_cast<double>(at->x));
        args["y"] = std::round(static_cast<double>(at->y));
    }
    auto r = exec("module.add", std::move(args));
    if (!r) return std::move(r).error();
    sync();
    if (space_)
        if (auto id = model::Id::parse(json::text(*r, "module"))) space_->select({*id});
    return {};
}

void RackWindow::move(const std::vector<RackSpace::Move>& moves) {
    auto r = dispatcher_.transact(
        moves.size() == 1 ? "Move module" : "Move modules", kOrigin, [&]() -> Result<json::Value> {
            for (const auto& m : moves) {
                auto args =
                    json::Value::object({{"module", m.module.str()}, {"x", m.x}, {"y", m.y}});
                SUPPLE_TRY(dispatcher_.execute({"module.set", std::move(args), kOrigin}));
            }
            return json::Value::object();
        });
    if (!r) {
        report(r.error());
        version_ = ~std::uint64_t{0};  // back to where the session has them
        sync();
    }
}

void RackWindow::param(model::Id module, int index, double value, ui::Gesture g) {
    if (g == ui::Gesture::Begin) {
        ++gesture_;
        return;
    }
    if (g == ui::Gesture::End) return;
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m || !m->type || index < 0 || static_cast<std::size_t>(index) >= m->type->params().size())
        return;
    const auto& p = m->type->params()[static_cast<std::size_t>(index)];
    json::Value params = json::Value::object();
    params[p.key] = engine::moduleParamJson(p, value);
    auto args = json::Value::object({{"module", module.str()}, {"params", std::move(params)}});
    (void)exec("module.set", std::move(args),
               g == ui::Gesture::Move
                   ? "rack.param:" + module.str() + ":" + p.key + ":" + std::to_string(gesture_)
                   : std::string());
}

void RackWindow::connect(const model::CableEnd& from, const model::CableEnd& to,
                         std::optional<model::Id> replace, std::optional<double> amount) {
    if (replace)
        if (const model::Cable* old = app_.head().cables.find(*replace);
            old && old->from == from && old->to == to)
            return;  // dropped back where it was
    auto add = [&]() -> Result<json::Value> {
        auto args = json::Value::object({{"from", from.str()}, {"to", to.str()}});
        if (amount) args["amount"] = *amount;
        return dispatcher_.execute({"cable.add", std::move(args), kOrigin});
    };
    Result<json::Value> r = json::Value();
    if (replace)
        r = dispatcher_.transact("Move cable", kOrigin, [&]() -> Result<json::Value> {
            auto args = json::Value::object({{"cable", replace->str()}});
            SUPPLE_TRY(dispatcher_.execute({"cable.remove", std::move(args), kOrigin}));
            return add();
        });
    else
        r = add();
    if (!r) report(r.error());
}

void RackWindow::pickParam(const model::CableEnd& from, model::Id module,
                           std::optional<model::Id> replace, ui::Point at) {
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m || !m->fx) return;
    // A parameter cable moved here keeps its amount.
    std::optional<double> amount;
    if (replace)
        if (const model::Cable* old = app_.head().cables.find(*replace);
            old && old->to.object.kind == model::Kind::Fx)
            amount = old->amount;
    const model::Id fx = *m->fx;
    const racks::PluginParams& params = paramsOf(fx);
    std::vector<PickRow> rows;
    for (const auto& q : params.params)
        if (q.modulatable) rows.push_back({q.name, q.group, q.key, {}});
    auto picker = std::make_unique<PickList>(
        root(), "rack.params", "Modulate " + m->title, std::move(rows), params.note, "",
        "Search parameters…", 300.0f, [this, from, fx, replace, amount](const PickRow& row) {
            connect(from, model::CableEnd{fx, row.key}, replace, amount);
        });
    ui::TextField* search = picker->search();
    root().openPopup(std::move(picker), {at.x, at.y, 0, 0});
    if (search) root().focus(search);
}

void RackWindow::quickAdd(ui::Point at, ui::Point sp, const std::string& text,
                          std::optional<model::CableEnd> from, bool fromOutput) {
    if (!catalog_ || !space_) return;
    if (!rack_) {
        if (auto r = addRack(); !r) return report(r.error());
    }
    if (!presetsRead_) readPresets();
    std::vector<PickRow> rows;
    for (const auto& e : entriesOf(*catalog_, presets_)) {
        // A cable needs a module it can plug into now: no plug-in browser, no preset.
        if (from && (e.preset || e.id == model::kPluginModule)) continue;
        rows.push_back({e.name, e.description, e.id, e.terms(), e.tags, e.related});
    }
    const std::string title = !from        ? "Add a module"
                              : fromOutput ? "Add a module for this cable"
                                           : "Add a module to feed this input";
    auto list = std::make_unique<PickList>(
        root(), "rack.add", title, std::move(rows), "Nothing to add.", text,
        "Type a module’s name…", 380.0f, [this, sp, from, fromOutput](const PickRow& row) {
            if (auto r = addWired(row.key, sp, from, fromOutput); !r) report(r.error());
        });
    ui::TextField* search = list->search();
    root().openPopup(std::move(list), {at.x, at.y, 0, 0});
    if (search) {
        root().focus(search);
        if (!text.empty()) search->setText(text);  // the letter typed, the cursor after it
    }
}

Status RackWindow::addWired(const std::string& type, ui::Point sp,
                            std::optional<model::CableEnd> from, bool fromOutput) {
    const rack::Catalog::Entry* entry = catalog_ ? catalog_->find(type) : nullptr;
    if (!entry || !from) {
        // Its top centred at the point, the title under the pointer.
        const double w = entry ? entry->type->layout().width : 0;
        return addModule(
            type, ui::Point{static_cast<float>(static_cast<double>(sp.x) - w / 2), sp.y - 12});
    }
    const rack::ModuleType& t = *entry->type;
    // The port the cable takes: the first of its signal, else the first.
    const Signal want = space_ ? space_->scene().signalOf(*from, fromOutput) : Signal::Audio;
    std::string key;
    const int count = static_cast<int>(fromOutput ? t.inputs().size() : t.outputs().size());
    for (int k = 0; k < count && key.empty(); ++k) {
        const auto& port = fromOutput ? t.input(k) : t.output(k);
        if (port.signal == want) key = port.key;
    }
    if (key.empty() && count > 0) key = (fromOutput ? t.input(0) : t.output(0)).key;
    // The module sits beside the pointer, on the side the cable comes from.
    const double w = t.layout().width;
    const double px = static_cast<double>(sp.x), py = static_cast<double>(sp.y);
    const double x = fromOutput ? px - 12 : px - w + 12;
    json::Value made;
    auto r = dispatcher_.transact("Add module", kOrigin, [&]() -> Result<json::Value> {
        auto args = json::Value::object({{"rack", rack_->str()},
                                         {"type", type},
                                         {"x", std::round(x)},
                                         {"y", std::round(py - 20)}});
        auto added = dispatcher_.execute({"module.add", std::move(args), kOrigin});
        if (!added) return views::modulationRefusal(app_.head(), "module.add", added.error());
        made = *added;
        if (key.empty()) return made;
        model::CableEnd end{*model::Id::parse(json::text(made, "module")), key};
        auto cable = json::Value::object(
            {{"from", (fromOutput ? *from : end).str()}, {"to", (fromOutput ? end : *from).str()}});
        SUPPLE_TRY(dispatcher_.execute({"cable.add", std::move(cable), kOrigin}));
        return made;
    });
    if (!r) return std::move(r).error();
    sync();
    if (space_)
        if (auto id = model::Id::parse(json::text(made, "module"))) space_->select({*id});
    return {};
}

bool RackWindow::copySelected() {
    if (!space_ || space_->selection().empty()) return false;
    auto r = exec("module.copy", json::Value::object({{"modules", listOf(space_->selection())}}));
    if (!r) return false;
    const auto n = json::integer(*r, "modules");
    if (status_)
        status_->setText("Copied " + std::to_string(n) + (n == 1 ? " module" : " modules"));
    return true;
}

void RackWindow::duplicateSelected() {
    if (!space_ || space_->selection().empty()) return;
    auto r =
        exec("module.duplicate", json::Value::object({{"modules", listOf(space_->selection())}}));
    if (!r || !space_) return;
    const std::set<model::Id> made = idsIn(*r, "modules");
    sync();
    space_->select(made);
    space_->reveal(made);
}

Status RackWindow::paste(ui::Point sp) {
    if (!app_.rackClipboard()) return {};  // module.copy copies one or more
    if (!rack_) SUPPLE_TRY(addRack());
    auto args = json::Value::object({{"rack", rack_->str()},
                                     {"x", std::round(static_cast<double>(sp.x))},
                                     {"y", std::round(static_cast<double>(sp.y))}});
    auto r = dispatcher_.execute({"rack.paste", std::move(args), kOrigin});
    // A pasted Notes module that would loop a modulation, in the GUI's
    // words (gui.md §2); the callers report it.
    if (!r) return views::modulationRefusal(app_.head(), "rack.paste", std::move(r).error());
    const std::set<model::Id> made = idsIn(*r, "modules");
    sync();
    if (space_) {
        space_->select(made);
        space_->reveal(made);
    }
    return {};
}

void RackWindow::deleteSelected() {
    if (!space_ || space_->selection().empty()) return;
    const auto ids = space_->selection();
    const model::Session before = app_.head();  // names a route that goes with them
    json::Value warnings = json::Value::object();
    auto r = dispatcher_.transact(
        ids.size() == 1 ? "Remove module" : "Remove modules", kOrigin,
        [&]() -> Result<json::Value> {
            for (model::Id id : ids) {
                auto args = json::Value::object({{"module", id.str()}});
                auto one = dispatcher_.execute({"module.remove", std::move(args), kOrigin});
                if (!one) return one;
                views::collectWarnings(warnings, *one);
            }
            return json::Value::object();
        });
    if (!r) return report(r.error());
    noteRemoved(before, "module.remove", warnings);
}

// The routes a removal took with it (ADR-0096 M5, modulation.removed), in the
// window's status and the app's (views::modulationNote).
void RackWindow::noteRemoved(const model::Session& before, std::string_view command,
                             const json::Value& result) {
    const std::string note = views::modulationNote(before, command, result);
    if (note.empty()) return;
    if (status_) status_->setText(note);
    if (actions_.onNotice) actions_.onNotice(note);
}

void RackWindow::tidyUp() {
    if (!rack_ || !space_) return;
    const std::set<model::Id> selected = space_->selection();
    const bool some = selected.size() > 1;
    auto args = json::Value::object({{"rack", rack_->str()}});
    if (some) args["modules"] = listOf(selected);
    if (!exec("rack.arrange", std::move(args))) return;
    sync();
    if (some)
        space_->reveal(selected);
    else
        space_->frameAll();
}

bool RackWindow::waitsForPlay() const {
    if (!rack_ || !space_) return false;
    const engine::Engine* engine = app_.engine();
    if (engine && engine->running() && engine->transport().playing) return false;
    for (const auto& m : space_->scene().modules) {
        if (m.typeId == rack::host::kTransport) return true;
        if (!m.type) continue;
        for (const auto& tag : m.type->info().tags)
            if (tag == "sequencer" || tag == "clock" || tag == "song") return true;
    }
    return false;
}

void RackWindow::readPresets() {
    presetsRead_ = browserStale_ = true;
    auto r = dispatcher_.execute({"rack.preset.list", json::Value::object(), kOrigin});
    presets_ = r ? std::move(*r) : json::Value::object();
}

bool RackWindow::rackEmpty() const {
    if (!rack_) return false;
    for (const auto& m : app_.head().modules)
        if (m.value->rack == *rack_ && m.value->type != model::kOutModule &&
            m.value->type != model::kInModule)
            return false;
    return true;
}

Status RackWindow::loadPreset(const std::string& name, std::optional<ui::Point> at) {
    if (!rack_) return {};
    auto args = json::Value::object({{"rack", rack_->str()}, {"name", name}});
    if (at) {
        args["x"] = std::round(static_cast<double>(at->x));
        args["y"] = std::round(static_cast<double>(at->y));
    }
    if (rackEmpty()) {
        // A start: the patch's Outs and Ins are the rack's own (nothing is
        // replaced), moved to the patch's places by the load (its own
        // layout), and all of it shown.
        auto r = exec("rack.preset.load", std::move(args));
        if (!r) return r.error();
        sync();
        if (space_) {
            space_->select({});
            space_->frameAll();
        }
        return {};
    }
    auto r = exec("rack.preset.load", std::move(args));
    if (!r) return r.error();
    sync();
    // The preset's modules, selected and in view.
    const std::set<model::Id> made = idsIn(*r, "modules");
    if (space_ && !made.empty()) {
        space_->select(made);
        space_->reveal(made);
    }
    return {};
}

// The rack (none: all of it) or its chosen modules, saved under a name asked
// for; a name in use is replaced only when the user says so.
void RackWindow::savePreset(std::optional<std::vector<model::Id>> modules) {
    if (!rack_ || !space_) return;
    std::string suggestion = model::rackLabel(app_.head(), *rack_);
    if (modules && modules->size() == 1)
        if (const auto* m = space_->scene().module(modules->front())) suggestion = m->title;
    const ui::Rect b = space_->bounds();
    const ui::Rect where{b.x + b.w / 2 - 120, b.y + 12, 240, 0};
    auto save = [this, modules](const std::string& name, bool replace) -> Result<json::Value> {
        auto args = json::Value::object({{"rack", rack_->str()}, {"name", name}});
        if (modules) args["modules"] = listOf(*modules);
        if (replace) args["replace"] = true;
        return dispatcher_.execute({"rack.preset.save", std::move(args), kOrigin});
    };
    openPrompt(
        root(), "rack.preset.name", suggestion, where,
        [this, save, where](const std::string& name) {
            auto r = save(name, false);
            if (!r && r.error().code == "rack.preset_exists") {
                std::vector<ui::MenuItem> confirm;
                confirm.push_back({"Replace \u201c" + name + "\u201d", "", [this, save, name] {
                                       if (auto again = save(name, true); !again)
                                           report(again.error());
                                       presetsSaved();
                                   }});
                confirm.push_back({"Cancel", "Esc", [] {}});
                root().closePopup();  // the question takes the field's place
                root().openMenu("rack.preset.replace", std::move(confirm), where);
                return false;
            }
            if (!r) report(r.error());
            presetsSaved();
            return true;
        });
}

void RackWindow::presetsSaved() {
    readPresets();
    version_ = ~std::uint64_t{0};
    sync();
}

void RackWindow::learn(model::Id module, int index) {
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m || !m->type || index < 0 || static_cast<std::size_t>(index) >= m->type->params().size())
        return;
    const auto& p = m->type->params()[static_cast<std::size_t>(index)];
    openLearnDialog(root(), actions_, app_,
                    racks::knobLearn(app_.head(), module, m->title, p,
                                     [this](const std::string& command, json::Value args) {
                                         (void)exec(command, std::move(args));
                                     }));
}

void RackWindow::rename(model::Id module) {
    const auto* m = space_ ? space_->scene().module(module) : nullptr;
    if (!m) return;
    const ui::Point a = space_->toWindow({static_cast<float>(m->x), static_cast<float>(m->y)});
    const float w = static_cast<float>(m->w * space_->view().zoom);
    const model::RackModule* mm = app_.head().modules.find(module);
    openPrompt(root(), "rack.rename", mm && !mm->label.empty() ? mm->label : m->title,
               {a.x, a.y, w, 0}, [this, module](const std::string& text) {
                   auto args = json::Value::object({{"module", module.str()}, {"label", text}});
                   return static_cast<bool>(exec("module.set", std::move(args)));
               });
}

void RackWindow::renameRack(model::Id rack) {
    if (!tabs_) return;
    const auto r = tabs_->tabRect(rack);
    const model::Rack* rk = app_.head().racks.find(rack);
    if (!r || !rk) return;
    openPrompt(root(), "rack.tab.rename", model::rackLabel(app_.head(), rack),
               {r->x, r->y, r->w, 0}, [this, rack](const std::string& text) {
                   auto args = json::Value::object({{"rack", rack.str()}, {"name", text}});
                   return static_cast<bool>(exec("rack.set", std::move(args)));
               });
}

}  // namespace supple::gui
