// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_window.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "plugins/learn_dialog.h"
#include "plugins/plugin_browser.h"
#include "rack/mod_source.h"
#include "rack/rack_browser.h"
#include "rack/rack_pick_list.h"
#include "rack/rack_tabs.h"
#include "rack/rack_window_internal.h"
#include "supple/engine/racks.h"
#include "supple/json/get.h"
#include "supple/rack/host_modules.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace rack_detail;

namespace {

constexpr float kStatusH = 28;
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

RackWindow::RackWindow(FloatingPanel& panel, AppActions& actions)
    : panel_(panel),
      actions_(actions),
      app_(actions.app()),
      commands_(actions.commands(), notices_),
      selection_(actions.selection()),
      watchers_(app_),
      pluginParams_(app_) {
    // What an edit did besides, such as a modulation route it removed: here
    // and in the main window.
    notices_.onSay = [this](const std::string& text) {
        say(text);
        actions_.commands().notices().say(text);
    };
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
    auto r = commands_.tryRun(command, std::move(args), cmd::Origin::gui("gui", gesture));
    if (!r) report(r.error());
    return r;
}

void RackWindow::report(const Error& e) {
    const Error named = views::objectNames(app_.head(), e);
    error_ = named.message + (named.hint.empty() ? "" : " (" + named.hint + ")");
    if (status_) status_->setText(status());
    const Notices& main = actions_.commands().notices();
    if (!isOpen())
        main.error("rack: " + error_);
    else if (main.onLog)
        main.onLog(e.toString());
}

void RackWindow::showBrowser(bool on) {
    browserVisible_ = on;
    if (!browser_) return;
    if (!on) browser_->dismissCard();
    browser_->visible = on;
    browser_->relayout();
}

void RackWindow::showPatches(bool patches) {
    if (!browser_) return;
    showBrowser(true);
    browser_->setPatches(patches);
    browser_->focusSearch();
}

std::string RackWindow::status() const {
    if (!error_.empty()) return error_;
    if (!rack_ || !space_) return "No racks";
    const auto& s = space_->scene();
    std::string out =
        model::rackLabel(app_.head(), *rack_) + "  ·  " + std::to_string(s.modules.size()) +
        (s.modules.size() == 1 ? " module" : " modules") + "  ·  " +
        std::to_string(s.cables.size()) + (s.cables.size() == 1 ? " cable" : " cables");
    if (s.latencyKnown && s.latencySamples > 0)
        out += "  ·  Latency " + formatLatency(s.latencySamples, s.sampleRate, true);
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
        actions_.commands().notices().error(ready.error());
        return;
    }
    panel_.setTitle("Racks");
    presetsRead_ = false;  // saved elsewhere meanwhile (an agent's rack.preset.save)
    auto content = std::make_unique<ui::Node>("rack");
    content->layout.dir = ui::Layout::Dir::Column;
    addHeader(*content);
    auto& body = content->emplace<ui::Node>("rack.body");
    body.layout.dir = ui::Layout::Dir::Row;
    addBrowser(body);
    space_ = &body.emplace<RackSpace>(static_cast<RackSpace::Host&>(*this));
    addStatusBar(*content);
    panel_.open(std::move(content), [this] {
        watchers_.set({});
        space_ = nullptr;
        tabs_ = nullptr;
        browser_ = nullptr;
        status_ = nullptr;
        stop_ = nullptr;
        zoom_ = nullptr;
        nextTelemetry_.reset();
        plugins_.reset();
    });
    reload();
    root().focus(space_);
    showCapture();
}

void RackWindow::addHeader(ui::Node& content) {
    auto& header = content.emplace<ui::PanelBar>("rack.header", RackTabs::kHeight);
    header.layout.padding = ui::Insets::xy(8, 0);
    header.layout.gap = 4;
    auto& browser = header.emplace<ui::Button>("rack.browser.toggle", "Browser",
                                               [this] { showBrowser(!browserVisible_); });
    browser.icon = ui::Icon::Browser;
    browser.quiet = true;
    tabs_ = &header.emplace<RackTabs>(
        RackTabs::Hooks{.select = [this](model::Id id) { show(id); },
                        .rename = [this](model::Id id) { renameRack(id); },
                        .menu = [this](model::Id id, ui::Point at) { tabMenu(id, at); },
                        .add = [this] { (void)addRack(); }});
    auto& add = header.emplace<ui::Button>("rack.quick", "Add module", [this] {
        const ui::Point at = space_->middle();
        quickAdd(at, space_->toSpace(at), {}, std::nullopt);
    });
    add.icon = ui::Icon::Plus;
    add.primary = true;
    auto& tidy = header.emplace<ui::Button>("rack.tidy", "Tidy up", [this] { tidyUp(); });
    tidy.icon = ui::Icon::Grid;
    tidy.quiet = true;
    header.showFrom(tidy, 860);
    auto key = [&](const char* id, const char* label, ui::Icon icon,
                   std::function<void()> run) -> ui::Button& {
        auto& button = header.emplace<ui::Button>(id, label, std::move(run));
        button.symbol(icon);
        return button;
    };
    header.showFrom(key("rack.frame", "Fit rack", ui::Icon::Expand, [this] { space_->frameAll(); }),
                    765);
    key("rack.zoom.out", "Zoom out", ui::Icon::Minus, [this] { space_->zoomBy(0.8); });
    zoom_ = &header.emplace<ui::Button>("rack.zoom", "100 %", [this] {
        if (std::fabs(space_->view().zoom - 1) < 1e-6)
            space_->frameAll();
        else
            space_->zoomBy(1 / space_->view().zoom);
    });
    zoom_->layout.width = ui::SizeRule::fixed(62);
    key("rack.zoom.in", "Zoom in", ui::Icon::Plus, [this] { space_->zoomBy(1.25); });
    auto& more = key("rack.options", "Rack options", ui::Icon::More, {});
    more.onClick = [this, &more] {
        spaceMenu({more.bounds().right(), more.bounds().bottom()},
                  space_->toSpace(space_->middle()));
    };
}

void RackWindow::addBrowser(ui::Node& body) {
    browser_ = &body.emplace<RackBrowser>(RackBrowser::Hooks{
        .add = [this](const std::string& type) { (void)addModule(type); },
        .menu = [this](const std::string& type, ui::Point at) { browserMenu(type, at); },
        .dragOver =
            [this](const std::string& name, std::optional<ui::Point> at) {
                const bool lands = at && space_->bounds().contains(*at);
                space_->dragTypeOver(name, lands ? at : std::nullopt);
                // In hand: the move cursor over the space and over the list it
                // came from (no point: back over the list), "not allowed"
                // elsewhere.
                root().setDragCursor(
                    name.empty()
                        ? std::nullopt
                        : std::optional(lands || !at ? ui::Cursor::Move : ui::Cursor::NotAllowed));
            },
        .drop =
            [this](const std::string& type, ui::Point at) {
                if (space_->bounds().contains(at)) (void)addModule(type, space_->toSpace(at));
            }});
    browser_->visible = browserVisible_;
}

void RackWindow::addStatusBar(ui::Node& content) {
    auto& bar = content.emplace<StatusBar>();
    status_ = &bar.emplace<RackStatus>();
    status_->layout.width = ui::SizeRule::fraction();
    stop_ = &bar.emplace<ui::Button>("rack.capture.stop", "Stop", [this] { stopCapture(); });
    stop_->layout.height = ui::SizeRule::fixed(22);
    stop_->icon = ui::Icon::Stop;
    stop_->setTextColor("armed");
}

void RackWindow::reload() {
    const model::Session& s = app_.head();
    auto catalog = app_.modules();
    browserStale_ = browserStale_ || catalog != catalog_;
    catalog_ = std::move(catalog);
    if (std::exchange(projectGeneration_, app_.projectGeneration()) != app_.projectGeneration())
        ports_.clear();
    version_ = s.version;
    (void)attention_.poll();
    if (rack_ && !s.racks.find(*rack_)) rack_.reset();
    if (!rack_ && !s.racks.empty()) rack_ = s.racks.begin()->id;
    refreshTabs();
    if (!presetsRead_) readPresets();
    // Not on every version: a new list starts at its top.
    if (std::exchange(browserStale_, false)) browser_->setEntries(entriesOf(*catalog_, presets_));
    const bool other = rack_ && space_->scene().rack != *rack_;
    space_->setScene(makeScene());
    (void)followCurves();
    const engine::Engine* eng = app_.engine();
    planGeneration_ = eng ? eng->planGeneration() : ~std::uint64_t{0};
    latencyRate_ = space_->scene().sampleRate;
    space_->setEmptyText(s.racks.empty() ? "The rack opens on the selected channel." : "");
    space_->setStartHint(s.racks.empty() || rackEmpty());
    if (other) {
        if (const auto v = views_.find(*rack_); v != views_.end())
            space_->setView(v->second);
        else
            space_->frameAllWhenLaidOut();
    }
    nextTelemetry_ = std::chrono::steady_clock::now();
    status_->setText(status());
}

RackScene RackWindow::makeScene() {
    if (!rack_) return {};
    // Whether a plug-in plays notes: from the scan, which adding a plugin
    // module (or loading one) has made.
    auto instrument = [this](const model::PluginRef& ref) {
        const auto list = app_.plugins().catalogue();
        return list && std::ranges::any_of(
                           *list, [&](const auto& p) { return p.id == ref.id && p.instrument; });
    };
    const auto beside = [this](model::Id fx) {
        const host::PluginPorts& ports = ports_.of(fx);
        return RackScene::Beside{.more = ports.in > 2 || ports.auxChannels() > 0,
                                 .key = ports.key > 0,
                                 .moreKey = ports.key > 2};
    };
    RackScene scene =
        RackScene::build(app_.head(), *rack_, *catalog_, attention_, instrument, beside);
    // Cables that close a loop carry the previous frame; they are drawn so.
    if (!scene.cables.empty())
        if (auto got = commands_.tryRun("rack.get", json::Value::object({{"rack", rack_->str()}})))
            for (const auto& c : json::items(*got, "cables"))
                if (const auto id = model::Id::parse(json::text(c, "cable")))
                    if (auto* k = scene.cable(*id)) k->feedback = json::flag(c, "feedback");
    // A plug-in parameter's socket shows the parameter's name.
    for (auto& m : scene.modules)
        if (m.fx)
            for (const std::string& key : m.mods) m.modNames[key] = pluginParams_.name(*m.fx, key);
    const auto latency = app_.rackLatencies(*rack_);
    scene.applyLatencies(latency.info, latency.known);
    return scene;
}

void RackWindow::refreshLatencies() {
    if (!isOpen() || !rack_ || !space_) return;
    const auto latency = app_.rackLatencies(*rack_);
    space_->scene().applyLatencies(latency.info, latency.known);
    space_->telemetryChanged();
    if (status_) status_->setText(status());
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
    if (!isOpen()) return;  // the window could not be made
    if (rack && !app_.head().racks.find(*rack)) return;
    if (rack == rack_ && space_->scene().rack == rack_.value_or(model::Id{})) return;
    watchers_.set({});
    rack_ = rack;
    error_.clear();
    reload();
}

void RackWindow::idsMoved(const NotedIds& ids) {
    ids.follow(rack_);
    std::map<model::Id, RackSpace::View> views;
    for (const auto& [rack, view] : views_)
        if (const auto now = ids.now(rack)) views.emplace(*now, view);
    views_ = std::move(views);
    if (capture_) ids.follow(capture_->track);
    if (!isOpen()) return;
    root().closeMenus();
    watchers_.set({});
    space_->rename([&](model::Id id) { return ids.now(id); });
}

void RackWindow::sync() {
    if (!isOpen()) return;
    const bool marks = attention_.poll();  // an override, a failure or a recovery
    if (app_.projectGeneration() == projectGeneration_ && app_.head().version == version_ && !marks)
        return;
    error_.clear();
    reload();
}

void RackWindow::refresh() {
    version_ = ~std::uint64_t{0};
    sync();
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
    bool shown = pollCapture();  // with the window closed too
    if (!isOpen()) return shown;
    if (waitsForPlay() != waiting_) {  // played or stopped, from anywhere
        waiting_ = !waiting_;
        status_->setText(status());
        shown = true;
    }
    const engine::Engine* eng = app_.engine();
    const std::uint64_t gen = eng ? eng->planGeneration() : ~std::uint64_t{0};
    const double rate = eng ? eng->config().sampleRate : app_.head().project->sampleRate;
    if (gen != planGeneration_ || rate != latencyRate_) {
        planGeneration_ = gen;
        latencyRate_ = rate;
        refreshLatencies();
        shown = true;
    }
    if (nextTelemetry_ && now >= *nextTelemetry_ && readTelemetry(now)) {
        space_->telemetryChanged();
        shown = true;
    }
    return shown;
}

// The knobs and the plug-ins' bypasses show what drawn curves play, as the faders do.
bool RackWindow::followCurves() {
    std::vector<RackScene::Module>& modules = space_->scene().modules;
    std::vector<model::Id> ids;
    for (const auto& m : modules) ids.push_back(m.id);
    const auto now = liveCurves_.read(ids);
    const auto levels = liveAutomation_.read();
    bool changed = false;
    for (auto& m : modules) {
        const model::FxInstance* fx = m.fx ? app_.head().fx.find(*m.fx) : nullptr;
        const model::RackModule* own = fx ? app_.head().modules.find(m.id) : nullptr;
        if (own) {
            bool bypass = fx->bypass;
            if (const auto at = levels.find(*m.fx); at != levels.end())
                if (const auto drawn = at->second.find(model::kBypassParam);
                    drawn != at->second.end())
                    bypass = drawn->second >= .5;
            bypass = bypass || own->bypass;
            changed = changed || bypass != m.bypass;
            m.bypass = bypass;
        }
        std::map<int, double> played;
        if (const auto at = now.find(m.id); at != now.end() && m.type)
            for (const auto& [key, value] : at->second)
                if (const int index = m.type->param(key); index >= 0) played[index] = value;
        if (played == m.played) continue;
        m.played = std::move(played);
        changed = true;
    }
    return changed;
}

bool RackWindow::readTelemetry(std::chrono::steady_clock::time_point now) {
    nextTelemetry_ = now + kTelemetryInterval;
    bool changed = followCurves();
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
    return changed;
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
    if (!isOpen()) return;
    showBrowser(browserVisible_);
    space_->setScene({});  // so the saved view applies
    reload();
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

// Adds a module (`args` says which) with its top left at `at`, else in the
// middle of the view, and selects it.
Status RackWindow::addTo(json::Value args, std::optional<ui::Point> at, float halfWidth) {
    if (!rack_) SUPPLE_TRY(addRack());
    args["rack"] = rack_->str();
    if (!at && space_) {
        const ui::Rect v = space_->visibleSpace();
        at = ui::Point{v.x + v.w / 2 - halfWidth, v.y + v.h / 2 - 60};
    }
    if (at) place(args, *at);
    auto r = exec("module.add", std::move(args));
    if (!r) return std::move(r).error();
    sync();
    if (auto id = model::Id::parse(json::text(*r, "module")); id && space_) space_->select({*id});
    return {};
}

Status RackWindow::addModule(const std::string& type, std::optional<ui::Point> at) {
    if (!rack_) SUPPLE_TRY(addRack());
    if (type.starts_with(kPresetPrefix)) return loadPreset(type.substr(kPresetPrefix.size()), at);
    if (type != model::kPluginModule || !isOpen())
        return addTo(json::Value::object({{"type", type}}), at, 50);
    // Which plug-in: the plug-in browser says.
    if (!plugins_) plugins_ = std::make_unique<PluginBrowser>(commands_, root(), favouritesFile);
    plugins_->open(
        [this, at](const std::string& id) {
            if (plugins_) plugins_->close();
            (void)addTo(json::Value::object({{"plugin", id}}), at, 80);
        },
        "Add a plug-in to the rack");
    return {};
}

void RackWindow::moveModules(const std::vector<RackSpace::Move>& moves) {
    const Status moved =
        commands_.tryTransact(moves.size() == 1 ? "Move module" : "Move modules", [&]() -> Status {
            for (const auto& m : moves)
                SUPPLE_TRY(commands_.tryRun(
                    "module.set",
                    json::Value::object({{"module", m.module.str()}, {"x", m.x}, {"y", m.y}})));
            return {};
        });
    if (moved) return;
    refresh();  // back to where the session has them
    report(moved.error());
}

void RackWindow::setParams(model::Id module, const std::vector<ModuleFace::Edit>& edits,
                           const std::string& step) {
    const auto* m = moduleShown(module);
    if (!m) return;
    json::Value params = json::Value::object();
    for (const auto& e : edits)
        if (const auto* p = m->param(e.param))
            params[p->key] = engine::moduleParamJson(*p, e.value);
    (void)exec("module.set",
               json::Value::object({{"module", module.str()}, {"params", std::move(params)}}),
               step);
}

void RackWindow::setAmount(model::Id cable, double amount, const std::string& step) {
    (void)exec("cable.set", json::Value::object({{"cable", cable.str()}, {"amount", amount}}),
               step);
}

void RackWindow::disconnect(model::Id cable) {
    (void)exec("cable.remove", json::Value::object({{"cable", cable.str()}}));
}

void RackWindow::connect(const model::CableEnd& from, const model::CableEnd& to,
                         std::optional<model::Id> replace) {
    addCable(from, to, replace, std::nullopt);
}

void RackWindow::addCable(const model::CableEnd& from, const model::CableEnd& to,
                          std::optional<model::Id> replace, std::optional<double> amount) {
    if (replace)
        if (const model::Cable* old = app_.head().cables.find(*replace);
            old && old->from == from && old->to == to)
            return;  // dropped back where it was
    auto args = json::Value::object({{"from", from.str()}, {"to", to.str()}});
    if (amount) args["amount"] = *amount;
    if (!replace) {
        (void)exec("cable.add", std::move(args));
        return;
    }
    const Status moved = commands_.tryTransact("Move cable", [&]() -> Status {
        SUPPLE_TRY(
            commands_.tryRun("cable.remove", json::Value::object({{"cable", replace->str()}})));
        SUPPLE_TRY(commands_.tryRun("cable.add", args));
        return {};
    });
    if (!moved) report(moved.error());
}

void RackWindow::openModule(model::Id module) {
    const model::RackModule* m = app_.head().modules.find(module);
    if (!m || !m->fx) return;
    // A failed plug-in has no editor to open: say why, and how to restart it.
    if (const model::FxInstance* f = app_.head().fx.find(*m->fx);
        f && attention_.markOf(*m->fx, *f) == FxAttention::Mark::Failed) {
        const auto* shown = moduleShown(module);
        return report(Error(
            "fx.failed", attention_.failureMessage(*m->fx, shown ? shown->title : m->fx->str(),
                                                   "Right-click the module and choose Restart.")));
    }
    if (!openEditor) return;
    if (auto r = openEditor(*m->fx); !r) report(r.error());
}

void RackWindow::selectionChanged() { status_->setText(status()); }

void RackWindow::viewChanged(const RackSpace::View& v) {
    if (rack_) views_[*rack_] = v;
    zoom_->setText(std::to_string(static_cast<int>(std::lround(v.zoom * 100))) + " %");
    // What is in view changed: watch it from the next tick.
    nextTelemetry_ = std::chrono::steady_clock::now();
}

void RackWindow::spaceTapped() {
    if (spaceTap) spaceTap();
}

const RackScene::Module* RackWindow::moduleShown(model::Id module) const {
    return space_ ? std::as_const(*space_).scene().module(module) : nullptr;
}

void RackWindow::pickParam(const model::CableEnd& from, model::Id module,
                           std::optional<model::Id> replace, ui::Point at) {
    const auto* m = moduleShown(module);
    if (!m || !m->fx) return;
    // A parameter cable moved here keeps its amount.
    std::optional<double> amount;
    if (replace)
        if (const model::Cable* old = app_.head().cables.find(*replace);
            old && old->to.object.kind == model::Kind::Fx)
            amount = old->amount;
    const model::Id fx = *m->fx;
    const racks::PluginParams& params = pluginParams_.of(fx);
    std::vector<PickRow> rows;
    for (const auto& q : params.params)
        if (q.modulatable) rows.push_back({q.name, q.group, q.key, {}});
    openPickList(root(),
                 {.id = "rack.params",
                  .title = "Modulate " + m->title,
                  .rows = std::move(rows),
                  .note = params.note,
                  .placeholder = "Search parameters…",
                  .width = 300,
                  .chosen =
                      [this, from, fx, replace, amount](const PickRow& row) {
                          addCable(from, model::CableEnd{fx, row.key}, replace, amount);
                      }},
                 at);
}

void RackWindow::quickAdd(ui::Point at, ui::Point sp, const std::string& text,
                          std::optional<RackSpace::LooseEnd> cable) {
    if (!rack_) {
        if (auto r = addRack(); !r) return report(r.error());
    }
    if (!presetsRead_) readPresets();
    std::vector<PickRow> rows;
    for (const auto& e : entriesOf(*catalog_, presets_)) {
        // A cable needs a module it can plug into now: no plug-in browser, no preset.
        if (cable && (e.preset || e.id == model::kPluginModule)) continue;
        rows.push_back({e.name, e.description, e.id, e.terms(), e.tags, e.related});
    }
    openPickList(root(),
                 {.id = "rack.add",
                  .title = !cable          ? "Add a module"
                           : cable->output ? "Add a module for this cable"
                                           : "Add a module to feed this input",
                  .rows = std::move(rows),
                  .note = "Nothing to add.",
                  .text = text,
                  .placeholder = "Type a module’s name…",
                  .width = 380,
                  .chosen =
                      [this, sp, cable](const PickRow& row) {
                          if (auto r = addWired(row.key, sp, cable); !r) report(r.error());
                      }},
                 at);
}

Status RackWindow::addWired(const std::string& type, ui::Point sp,
                            const std::optional<RackSpace::LooseEnd>& cable) {
    const rack::Catalog::Entry* entry = catalog_->find(type);
    const auto w = entry ? static_cast<float>(entry->type->layout().width) : 0;
    // Its top centred at the point, the title under the pointer.
    if (!entry || !cable) return addModule(type, ui::Point{sp.x - w / 2, sp.y - 12});
    // The port the cable takes: the first of its signal, else the first.
    const rack::ModuleType& t = *entry->type;
    const Signal want = space_->scene().signalOf(cable->from, cable->output);
    std::string key;
    bool matched = false;
    const int count = static_cast<int>(cable->output ? t.inputs().size() : t.outputs().size());
    for (int k = 0; k < count && !matched; ++k) {
        const auto& port = cable->output ? t.input(k) : t.output(k);
        matched = port.signal == want;
        if (matched || k == 0) key = port.key;
    }
    // The module sits beside the pointer, on the side the cable comes from.
    auto args = json::Value::object({{"rack", rack_->str()}, {"type", type}});
    place(args, {cable->output ? sp.x - 12 : sp.x - w + 12, sp.y - 20});
    std::optional<model::Id> made;
    SUPPLE_TRY(commands_.tryTransact("Add module", [&]() -> Status {
        auto added = commands_.tryRun("module.add", args);
        if (!added) return added.error();
        made = model::Id::parse(json::text(*added, "module"));
        if (key.empty() || !made) return {};
        const model::CableEnd port{*made, key};
        const auto& from = cable->output ? cable->from : port;
        const auto& to = cable->output ? port : cable->from;
        auto patched = commands_.tryRun(
            "cable.add", json::Value::object({{"from", from.str()}, {"to", to.str()}}));
        if (!patched) return patched.error();
        return {};
    }));
    sync();
    if (made && space_) space_->select({*made});
    return {};
}

bool RackWindow::copy() {
    if (!space_ || space_->selection().empty()) return false;
    auto r = exec("module.copy", json::Value::object({{"modules", listOf(space_->selection())}}));
    if (!r) return false;
    const auto n = json::integer(*r, "modules");
    say("Copied " + std::to_string(n) + (n == 1 ? " module" : " modules"));
    return true;
}

void RackWindow::copySelected() { (void)copy(); }

void RackWindow::cutSelected() {
    if (copy()) deleteSelected();
}

void RackWindow::duplicateSelected() {
    if (!space_ || space_->selection().empty()) return;
    if (auto r = exec("module.duplicate",
                      json::Value::object({{"modules", listOf(space_->selection())}})))
        showMade(*r);
}

// What a command added (its result's `modules`), selected and in view.
void RackWindow::showMade(const json::Value& result) {
    sync();
    if (!space_) return;
    const std::set<model::Id> made = idsIn(result, "modules");
    space_->select(made);
    space_->reveal(made);
}

void RackWindow::pasteAt(ui::Point sp) {
    if (auto r = paste(sp); !r) report(r.error());
}

Status RackWindow::paste(ui::Point sp) {
    if (!app_.rackClipboard()) return {};  // module.copy copies one or more
    if (!rack_) SUPPLE_TRY(addRack());
    auto args = json::Value::object({{"rack", rack_->str()}});
    place(args, sp);
    auto r = commands_.tryRun("rack.paste", std::move(args));
    if (!r) return std::move(r).error();
    showMade(*r);
    return {};
}

void RackWindow::deleteSelected() {
    if (!space_ || space_->selection().empty()) return;
    const auto ids = space_->selection();
    const Status removed = commands_.tryTransact(
        ids.size() == 1 ? "Remove module" : "Remove modules", [&]() -> Status {
            for (model::Id id : ids)
                SUPPLE_TRY(
                    commands_.tryRun("module.remove", json::Value::object({{"module", id.str()}})));
            return {};
        });
    if (!removed) report(removed.error());
}

void RackWindow::say(std::string text) {
    notice_ = std::move(text);
    noticeVersion_ = app_.head().version;
    if (status_) status_->setText(status());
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
    auto r = commands_.tryRun("rack.preset.list");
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
    const bool start = rackEmpty();
    auto args = json::Value::object({{"rack", rack_->str()}, {"name", name}});
    if (at) place(args, *at);
    auto r = exec("rack.preset.load", std::move(args));
    if (!r) return std::move(r).error();
    if (!start) {
        showMade(*r);
        return {};
    }
    // The patch's Outs and Ins are the rack's own (nothing is replaced), moved
    // to the patch's places by the load; all of it is shown.
    sync();
    if (space_) {
        space_->select({});
        space_->frameAll();
    }
    return {};
}

// The rack (none: all of it) or its chosen modules, saved under a name asked
// for; a name in use is replaced only when the user says so.
void RackWindow::savePreset(std::optional<std::vector<model::Id>> modules) {
    if (!rack_ || !space_) return;
    std::string suggestion = model::rackLabel(app_.head(), *rack_);
    if (modules && modules->size() == 1)
        if (const auto* m = moduleShown(modules->front())) suggestion = m->title;
    const ui::Rect b = space_->bounds();
    const ui::Rect where{b.x + b.w / 2 - 120, b.y + 12, 240, 0};
    auto save = [this, modules, now = noteIds(app_)](model::Id rack, const std::string& name,
                                                     bool replace) -> Result<json::Value> {
        auto args = json::Value::object({{"rack", rack.str()}, {"name", name}});
        if (modules) args["modules"] = listOf(here(now, *modules));
        if (replace) args["replace"] = true;
        return commands_.tryRun("rack.preset.save", std::move(args));
    };
    openPrompt(root(), "rack.preset.name", suggestion, where,
               about(commands_, *rack_, [this, save](model::Id of, const std::string& name) {
                   auto r = save(of, name, false);
                   if (!r && r.error().code == "rack.preset_exists") {
                       // Under the field, which keeps the name for another try unless it is saved.
                       const auto* field = root().find("rack.preset.name");
                       root().openMenu("rack.preset.replace",
                                       {{.label = "Replace \u201c" + name + "\u201d",
                                         .run =
                                             [this, save, of, name] {
                                                 if (auto again = save(of, name, true); !again)
                                                     return report(again.error());
                                                 root().closePopup();
                                                 presetsSaved();
                                             }},
                                        {.label = "Cancel", .shortcut = "Esc", .run = [] {}}},
                                       field->bounds());
                       return false;
                   }
                   if (!r) {
                       report(r.error());
                       return false;
                   }
                   presetsSaved();
                   return true;
               }));
}

void RackWindow::presetsSaved() {
    readPresets();
    refresh();
}

void RackWindow::learn(model::Id module, int index) {
    const auto* m = moduleShown(module);
    const auto* p = m ? m->param(index) : nullptr;
    if (!p) return;
    openLearnDialog(root(), actions_, app_,
                    racks::knobLearn(app_.head(), module, m->title, *p,
                                     [this](const std::string& command, json::Value args) {
                                         (void)exec(command, std::move(args));
                                     }));
}

void RackWindow::rename(model::Id module) {
    const auto* m = moduleShown(module);
    const model::RackModule* saved = app_.head().modules.find(module);
    if (!m || !saved) return;
    const ui::Point a = space_->toWindow({m->rect().x, m->rect().y});
    const float w = static_cast<float>(m->w * space_->view().zoom);
    openPrompt(root(), "rack.rename", saved->label.empty() ? m->title : saved->label,
               {a.x, a.y, w, 0},
               about(commands_, module, [this](model::Id to, const std::string& text) {
                   auto args = json::Value::object({{"module", to.str()}, {"label", text}});
                   return static_cast<bool>(exec("module.set", std::move(args)));
               }));
}

void RackWindow::renameRack(model::Id rack) {
    const auto r = tabs_ ? tabs_->tabRect(rack) : std::nullopt;
    if (!r || !app_.head().racks.find(rack)) return;
    openPrompt(root(), "rack.tab.rename", model::rackLabel(app_.head(), rack), *r,
               about(commands_, rack, [this](model::Id to, const std::string& text) {
                   auto args = json::Value::object({{"rack", to.str()}, {"name", text}});
                   return static_cast<bool>(exec("rack.set", std::move(args)));
               }));
}

}  // namespace supple::gui
