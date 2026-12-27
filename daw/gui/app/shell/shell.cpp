// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/shell.h"

#include <algorithm>
#include <filesystem>
#include <tuple>
#include <utility>

#include "arrange/empty_arrangement.h"
#include "help/crash_banner.h"
#include "mixer/track_menu.h"
#include "plugins/param_menu.h"
#include "plugins/plugin_scales.h"
#include "rack/mod_source.h"
#include "rack/rack_controls.h"
#include "supple/engine/realtime.h"
#include "supple/json/get.h"
#include "supple/ui/root.h"
#include "transport/transport_bar.h"

namespace supple::gui {

Shell::Shell(UiCommands& commands, views::Selection& selection, std::string status,
             peaks::PeakService& peaks, MeterFeed& meters, StripMenus::InputsSource inputs)
    : note(commands.app()),
      commands_(commands),
      app_(commands.app()),
      selection_(selection),
      selectionEdit_(commands, selection),
      status_(std::move(status)),
      peaks_(peaks),
      meters_(meters),
      inputsSource_(std::move(inputs)),
      follows_(commands.heldIds().add([this](const NotedIds& ids) {
          const auto now = [&](model::Id id) { return ids.now(id); };
          if (root_) root_->closeMenus();
          selection_.rename(now);
          if (arrange_) arrange_->rename(now);
      })) {}

Shell::~Shell() {
    if (transport_ && transport_->masterMeter()) meters_.detach(transport_->masterMeter());
}

void Shell::setStatus(const std::string& text) {
    note.set(text);
    if (line_) line_->show({}, note.text());
}

void Shell::engineEvents(const std::vector<std::pair<std::string, json::Value>>& events) {
    if (const std::string said = recordingNote(app_.head(), events); !said.empty()) setStatus(said);
    for (const auto& [topic, payload] : events) {
        if (topic == "bus.post_failed" && json::text(payload, "label") == "render.add_to_project")
            setStatus("The rendered files were not added to the project: " +
                      json::text(payload, "message"));
        if (topic == "media.located" && arrange_) arrange_->mediaChanged();
    }
}

std::unique_ptr<Workspace> Shell::build(ui::Root& root, AppActions& actions, DockPanels panels) {
    root_ = &root;
    actions_ = &actions;
    addViewActions(actions);
    if (transport_ && transport_->masterMeter()) meters_.detach(transport_->masterMeter());
    transport_ = std::make_unique<TransportBar>(actions, root);
    transport_->setFollow(
        [this] { return arrange_ ? arrange_->follow() : views::Follow::Page; });  // ui.follow.*
    transport_->onEngineReadout = [this](const EngineReadout& readout) {
        if (onEngineReadout) onEngineReadout(readout);
    };
    transport_->onClickLevel = [this](double db) {
        if (onClickLevel) onClickLevel(db);
    };
    auto deck = transport_->build();
    meters_.attach(model::kMaster.str(), transport_->masterMeter());
    // Under the transport: the restart notice, when the last run ended unexpectedly.
    auto banner = std::make_unique<CrashBanner>(app_.diagnosticsDir());
    banner->setOnShowReport([this](const std::string& incident) {
        if (showCrashReport) showCrashReport(incident);
    });
    menus_ = std::make_unique<StripMenus>(root, actions, inputsSource_);
    trackMenu_ = std::make_unique<TrackMenu>(
        TrackMenu{root, commands_, selection_, [&actions](const char* id, const model::Id& track) {
                      actions.run(id, json::Value::object({{"track", track.str()}}));
                  }});
    auto body = std::make_unique<ui::Node>("body");
    body->layout.dir = ui::Layout::Dir::Row;
    buildArrange(*body, actions);
    joinTrackPanel(actions);
    auto line = std::make_unique<StatusLine>(status_, actions, *arrange_);
    line_ = line.get();
    shownVersion_ = ~std::uint64_t{0};
    return std::make_unique<Workspace>(std::move(deck), std::move(banner), std::move(body),
                                       std::move(panels), std::move(line));
}

void Shell::buildArrange(ui::Node& body, AppActions& actions) {
    arrange_ = &body.emplace<views::ArrangeView>(
        peaks_,
        [this](const model::MediaSource& m) {
            const std::filesystem::path p(m.path);
            return p.is_absolute() ? p : app_.mediaDir() / p;
        },
        [this] {
            views::Transport t;
            t.loopEnabled = app_.transport().loop().enabled;
            t.loopStart = app_.transport().loop().start;
            t.loopEnd = app_.transport().loop().end;
            t.punchEnabled = app_.transport().punch().enabled;
            t.punchStart = app_.transport().punch().start;
            t.punchEnd = app_.transport().punch().end;
            if (const engine::Engine* e = app_.engine()) t.playing = e->transport().playing;
            t.seconds = app_.transport().position();
            return t;
        },
        &selection_);
    arrange_->layout.width = ui::SizeRule::fraction();
    empty_ = &arrange_->lanes().add(emptyArrangement(actions, [this] { addStrip("channel"); }));
    // The timeline's gestures (item drags, envelope points, the item and take
    // menus): a refusal goes to the status line, as does a comp's warning.
    arrange_->noteIds = [this] { return noteIds(app_); };
    views::ItemGestures& gestures = arrange_->gestures();
    gestures.projectGeneration = [this] { return app_.projectGeneration(); };
    gestures.onError = [this](const Error& e) { commands_.notices().error(e); };
    gestures.onNotice = [this](const std::string& notice) { commands_.notices().say(notice); };
    // Whether a comp on an edit-grouped track differs from its group, as the
    // engine reads it back (the lanes break its seam lines).
    arrange_->lanes().compQuery = [this](const json::Value& args) -> std::optional<json::Value> {
        auto r = commands_.tryRun("take.comp.get", args);
        if (!r) return std::nullopt;
        return std::move(*r);
    };
    // Plugin parameter lanes take their scale from the effect's description.
    arrange_->trackLayout().pluginScales =
        [scales = std::make_shared<PluginScales>(commands_)](const model::Envelope& env) {
            return (*scales)(env);
        };
    // A modulated lane's band spans 0..1 sources one way (ADR-0096).
    arrange_->trackLayout().unipolarSource = [this](const model::Session& s,
                                                    const model::ModSource& source) {
        const auto catalog = app_.modules();
        return catalog && racks::unipolarSource(s, *catalog, source);
    };
}

void Shell::addViewActions(AppActions& actions) {
    // The playrate's menu leads here: open in its place.
    actions.addUi("ui.master.envelopes", "Master: envelopes",
                  [this] { menus_->openEnvelopes(model::kMaster, transport_->rateAnchor()); });
    // How the view follows the playhead; the transport bar's
    // follow button cycles the modes.
    using views::Follow;
    for (auto [id, name, mode] :
         {std::tuple{"ui.follow.page", "View: follow the playhead a page at a time", Follow::Page},
          {"ui.follow.off", "View: do not follow the playhead", Follow::Off},
          {"ui.follow.continuous", "View: scroll smoothly with the playhead", Follow::Continuous}})
        actions.addUi(id, name, [this, mode] { arrange_->setFollow(mode); });
    actions.addUi("ui.follow.cycle", "View: next playhead follow mode (page, off, smooth)", [this] {
        const Follow f = arrange_->follow();
        arrange_->setFollow(f == Follow::Page  ? Follow::Off
                            : f == Follow::Off ? Follow::Continuous
                                               : Follow::Page);
    });
    // The chord row and the clip launcher are shown
    // while the project has a chord or scenes; these choose for the project
    // (the UI file keeps the choice).
    actions.addUi("ui.view.chords", "View: chord row",
                  [this] { arrange_->setChordRow(!arrange_->chordRowShown()); });
    actions.setChecked("ui.view.chords",
                       [this](const actions::Context&) { return arrange_->chordRowShown(); });
    actions.addUi("ui.clips", "View: clip launcher",
                  [this] { arrange_->setLauncherShown(!arrange_->launcherShown()); });
    actions.setChecked("ui.clips",
                       [this](const actions::Context&) { return arrange_->launcherShown(); });
}

// The TCP talks to the app through these: selection state, commands (with a
// drag's gesture), the strip's menus and the meters it pools with its rows.
void Shell::joinTrackPanel(AppActions& actions) {
    views::TcpCallbacks tcp;
    tcp.commit = [this](std::string_view command, json::Value args, std::string gesture) {
        commit(command, std::move(args), std::move(gesture));
    };
    tcp.onError = [this](const Error& error) { commands_.notices().error(error); };
    tcp.addStrip = [this](std::string_view type) { addStrip(type); };
    tcp.meterShown = [this](const std::string& track, ui::Meter* meter) {
        meters_.attach(track, meter);
    };
    tcp.meterHidden = [this](ui::Meter* meter) { meters_.detach(meter); };
    tcp.inputText = [this](const model::Id& track, const std::string&) {
        return menus_->inputLabel(track);
    };
    tcp.pickInput = [this](const model::Id& track, const ui::Rect& anchor) {
        menus_->openInputs(track, anchor);
    };
    tcp.envelopes = [this](const model::Id& track, const ui::Rect& anchor) {
        menus_->openEnvelopes(track, anchor);
    };
    // A right-click on a strip's fader, pan or button: the parameter menu
    // (MIDI learn, lane, reset; a pan's mode and law), as in the mixer.
    tcp.learn = [this, &actions](const model::Id& track, const std::string& param,
                                 const ui::Rect& anchor) {
        openParamMenu(*root_, actions, track, param, anchor);
    };
    tcp.modulationSource = [this, &actions](const model::EnvTarget& target,
                                            const ui::Rect& anchor) {
        const auto catalog = app_.modules();
        openModSource(*root_, actions, app_.head(), catalog.get(), target, anchor);
    };
    tcp.menu = [this](const model::Id& track, const ui::Rect& anchor,
                      std::function<void()> rename) {
        trackMenu_->open(track, anchor, std::move(rename));
    };
    // The panel header's Mixer and Racks toggles: the actions (their windows
    // are the app's), lit while the action is checked.
    auto checked = [&actions](const char* id) {
        const actions::Action* a = actions.registry().find(id);
        return a && a->checked && a->checked(actions.context());
    };
    tcp.mixer = [&actions] { (void)actions.run("ui.mixer"); };
    tcp.mixerShown = [checked] { return checked("ui.mixer"); };
    tcp.racks = [&actions] { (void)actions.run("ui.rack"); };
    tcp.racksShown = [checked] { return checked("ui.rack"); };
    // "fx": the chain window; "+": the plugin browser on its own.
    auto runFor = [&actions](const char* id, const model::Id& track) {
        actions.run(id, json::Value::object({{"track", track.str()}}));
    };
    tcp.fx = [runFor](const model::Id& track) { runFor("ui.fx.chain", track); };
    tcp.addFx = [runFor](const model::Id& track) { runFor("ui.fx.add", track); };
    tcp.fxNeedsAttention = [this](const model::Id& track) {
        const model::Track* t = app_.head().tracks.find(track);
        return t && attention_.chainNeeds(app_.head(), *t);
    };
    tcp.addSend = [this](const model::Id& from, const model::Id& to) {
        auto args = json::Value::object({{"from", from.str()}, {"to", to.str()}});
        return commands_.tryRun("route.add", std::move(args));
    };
    tcp.routing = [this, &actions](const model::Id& track, const ui::Rect& anchor) {
        if (onRouting)
            onRouting(track, anchor);
        else
            (void)actions.run("ui.routing");
    };
    tcp.lanesRect = [this] { return arrange_->lanesRect(); };
    arrange_->setTcpCallbacks(std::move(tcp));
}

std::optional<TrackTarget> Shell::trackTargetAt(ui::Point p) const {
    if (!arrange_ || !arrange_->tcpPanel().visibleInTree()) return std::nullopt;
    // The rows as shown: the control panel and the lanes side by side.
    const ui::Rect tcp = arrange_->tcpPanel().bounds(), lanes = arrange_->lanesRect();
    const ui::Rect area{tcp.x, tcp.y, lanes.right() - tcp.x, tcp.h};
    if (!area.contains(p)) return std::nullopt;
    const auto& rows = arrange_->trackLayout().rows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const ui::Rect row = arrange_->tcpRowRect(i);
        if (p.y < row.y || p.y >= row.bottom()) continue;
        if (rows[i].lane() || !app_.head().tracks.find(rows[i].track)) return std::nullopt;
        return TrackTarget{rows[i].track, ui::Rect{area.x, row.y, area.w, row.h}.intersect(area)};
    }
    return std::nullopt;
}

std::optional<ui::Rect> Shell::fileTargetAt(ui::Point p) const {
    if (!arrange_ || !arrange_->tcpPanel().visibleInTree()) return std::nullopt;
    if (const views::LauncherPane& pane = arrange_->launcherPane();
        pane.visibleInTree() && pane.bounds().contains(p)) {
        const views::LauncherPane::Hit cell = pane.hitAt(p);
        if (!cell.scene || cell.clip) return std::nullopt;  // a taken cell refuses a clip
        const auto column = arrange_->launcherGrid().columnOf(*cell.scene);
        return pane.cellRect(cell.row, *column).intersect(pane.bounds());
    }
    const ui::Rect lanes = arrange_->lanesRect();
    if (!lanes.contains(p)) return std::nullopt;
    const auto& rows = arrange_->trackLayout().rows();
    float below = lanes.y;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const ui::Rect row = arrange_->rowRect(i);
        below = std::max(below, row.bottom());
        if (p.y < row.y || p.y >= row.bottom()) continue;
        // A buss or an automation lane holds no items (ADR-0056).
        if (!views::holdsItem(app_.head(), rows[i], nullptr)) return std::nullopt;
        return row.intersect(lanes);
    }
    if (p.y < below) return std::nullopt;
    return ui::Rect{lanes.x, below, lanes.w, lanes.bottom() - below};
}

void Shell::installOverlay(ui::Root& root) {
    if (arrange_) arrange_->installOverlay(root);
}

bool Shell::showProject() {
    const model::Session& s = app_.head();
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    if (replaced && transport_->masterMeter()) transport_->masterMeter()->reset();
    selection_.follow(app_.projectGeneration());
    commands_.heldIds().check();
    if (!replaced && s.version == shownVersion_) return false;
    // A folded track must not remain a target of Delete or a selection edit.
    auto hidden = [&](model::Id id) {
        const auto* t = s.tracks.find(id);
        while (t && t->parent) {
            t = s.tracks.find(*t->parent);
            if (t && t->folderCompact == 2) return true;
        }
        return false;
    };
    selection_.keepShown(s, hidden);
    // One step on from what is shown, or one back: only what changed is drawn.
    const std::vector<model::Change>* changes = nullptr;
    auto follows = [](const auto* version, std::uint64_t parent) {
        return version && !version->parents.empty() && version->parents.front() == parent;
    };
    const auto* next = app_.versions().version(s.version);
    const auto* previous = app_.versions().version(shownVersion_);
    if (!replaced && follows(next, shownVersion_))
        changes = &next->changes;
    else if (!replaced && follows(previous, s.version))
        changes = &previous->changes;
    shownVersion_ = s.version;
    projectGeneration_ = app_.projectGeneration();
    arrange_->show(s, changes, projectGeneration_);
    const bool blank = arrange_->trackLayout().rowCount() == 0 && views::countTracks(s) == 0;
    if (blank != empty_->visible) {
        if (!blank && root_->focused() && root_->focused()->parent() == empty_)
            root_->focus(nullptr);
        empty_->visible = blank;
        empty_->invalidate();
    }
    return true;
}

void Shell::sync(bool event) {
    // A load override or a failed plug-in changes "fx" without a new project version.
    if (attention_.poll()) arrange_->tcpPanel().refresh();
    const bool moved = showProject();
    arrange_->showSelection();  // the mixer selects too
    line_->show(countsText(app_.head()), note.current(root_->hint(), *actions_),
                note.underway().cancel);
    // Live values on the modulated controls and lanes; nothing is redrawn
    // while they hold still.
    arrange_->setModulationOffsets(liveModulation_.read(commands_));
    arrange_->setAutomatedControls(liveAutomation_.read());
    // What each track with clips plays (ADR-0097): the launcher's playing,
    // queued and held cells, its Arr dots and the held tracks' lanes; and what
    // a press on each clip and scene would be refused for.
    arrange_->setLaunchState(launchViews(app_.launchState()));
    refusals_.update(app_, *arrange_);
    // A capture the transport or the engine ended is committed, and the toggle
    // shows whether it is armed, ending, or a take is kept uncommitted.
    capture_.service();
    arrange_->setCaptureArmed(capture_.lit());
    arrange_->setCaptureEnding(capture_.ending());
    arrange_->setCaptureKept(capture_.keptLine());
    // The bar changes with the model or while the engine runs; refreshing it on
    // every idle pass would repaint (and cost) for nothing.
    transport_->sync(event || moved);
    arrange_->refreshPanelToggles();  // the mixer or racks may have opened or closed
    // The input names track the engine (started or stopped), not the model.
    if (moved || app_.engine()) menus_->inputs();
}

std::optional<std::chrono::steady_clock::time_point> Shell::nextDeadline() const {
    auto next = transport_ ? transport_->nextDeadline() : std::nullopt;
    if (const auto expiry = note.expiry()) next = next ? std::min(*next, *expiry) : expiry;
    return next;
}

json::Value Shell::saveTransportLayout() const {
    return transport_ ? transport_->saveLayout() : json::Value::object();
}

void Shell::loadTransportLayout(const json::Value& value) {
    if (transport_) transport_->loadLayout(value);
}

void Shell::addStrip(std::string_view type) {
    auto args = json::Value::object({{"type", std::string(type)}});
    auto r = commands_.run("track.add", std::move(args));
    if (!r) return;
    if (const auto created = model::Id::parse((*r)["track"].asString()))
        selection_.selectTracks({*created});
}

Status Shell::openColorMenu(const model::Id& track, const ui::Rect& anchor) {
    if (!trackMenu_) return Error("gui.root", "the window is not ready");
    return trackMenu_->openColors(track, anchor);
}

Status Shell::openChannelsMenu(const model::Id& track, const ui::Rect& anchor) {
    if (!trackMenu_) return Error("gui.root", "the window is not ready");
    if (!app_.head().tracks.find(track))
        return Error("track.unknown", "no track " + track.str(), "/track", "select a track");
    trackMenu_->openChannels(track, anchor);
    return {};
}

void Shell::commit(std::string_view command, json::Value args, std::string gesture) {
    if (arrange_->projectGeneration() != app_.projectGeneration())
        return commands_.notices().error("The project changed: edit the control again");
    if (command == "track.set")  // a strip control: the whole selection when it is selected
        return selectionEdit_.run(std::move(args), gesture);
    const auto r = commands_.tryRun(std::string(command), std::move(args),
                                    cmd::Origin::gui("gui", std::move(gesture)));
    if (!r) commands_.notices().error(r.error());
}

}  // namespace supple::gui
