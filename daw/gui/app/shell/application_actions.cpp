// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The actions that need more than one part of the app; a part adds those that
// are its own.
#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "panels/actions_list.h"
#include "shell/application.h"

namespace supple::gui {
namespace {

std::optional<model::Id> idFrom(const json::Value& v) {
    return v.isString() ? model::Id::parse(v.asString()) : std::nullopt;
}

std::string textFrom(const json::Value& v) { return v.isString() ? v.asString() : std::string(); }

}  // namespace

double Application::playheadBeat() { return app->head().timeMap->beatAt(commands.playhead()); }

// The parts have added their own as they were made. All of them are there
// before the window is built: its bars show keys for them.
void Application::addActions() {
    addWindowActions();
    addTrackActions();
    addItemActions();
    addNavigationActions();
    addScreensetActions();
    files.registerQuit(
        [this] {
            quit_ = true;
            loop.stop();
        },
        options.interactive());
}

void Application::addWindowActions() {
    actions.addUi("ui.actions", "View: actions list",
                  [this] { openActionsList(root, actions, &chrome); });
    actions.addUi("ui.keys.reset", "Edit: reset key bindings to the defaults…",
                  [this] { openKeymapReset(root, actions); });
    actions.addUi("ui.theme", "View: appearance…", [this] {
        openAppearance(
            root, [this](ui::Design design) { setDesign(design); }, look.transportAtBottom);
    });
    side.addToggleAction(actions);
    actions.addUi("ui.inspector", "View: inspector", [this] { side.toggle("inspector"); });
    actions.addUi("ui.browser", "View: browser", [this] {
        side.toggle("browser");
        if (side.showing("browser")) browser.focusSearch();
    });
    actions.addUi("ui.history", "View: history and command log",
                  [this] { side.toggle("history"); });
    actions.addUi("ui.mouse", "Edit: mouse modifiers…", [this] { mouseDialog.open(); });
    actions.addUi("ui.preferences", "Edit: preferences…",
                  [this] { preferencesDialog.open(&workspace); });
    actions.addUi("ui.audio.device", "Edit: audio device…", [this] { audioDevice.open(); });
    actions.addUi("ui.project.timecode", "Project: timecode…", [this] { timecode.open(); });
    actions.addUi("ui.sync.settings", "Transport: sync settings…", [this] { sync.open(); });
    actions.addUi("ui.render", "File: render…", [this] { render.open(); });
    // The project's render settings, as a job; its label names the file it
    // will write.
    actions.addUi("ui.render.mix", "File: mix", [this] { render.mixJob(); });
}

void Application::addTrackActions() {
    // The first selected track, when no other is named.
    auto trackFrom = [this](const json::Value& v) {
        const std::string text = textFrom(v);
        if (!text.empty() || selection.tracks().empty()) return model::Id::parse(text);
        return std::optional(selection.tracks().front());
    };
    actions.addUi("ui.track.channels", "Track: channels…", [this, trackFrom]() -> Status {
        const auto id = trackFrom({});
        if (!id) return Error("action.selection", "select a track first", "/track");
        return shell.openChannelsMenu(*id, {});
    });
    // It colours every selected track.
    actions.addUiFor("ui.track.color", "Track: color…", "track",
                     [this, trackFrom](const json::Value& v) -> Status {
                         const auto id = trackFrom(v);
                         if (!id)
                             return Error("action.selection",
                                          "no track given and nothing is selected", "/track",
                                          "select a track first");
                         return shell.openColorMenu(*id, {});
                     });
    actions.addUiFor("ui.fx.add", "FX: add plugin…", "track",
                     [this](const json::Value& v) { return fx.openToAdd(selection, v); });
    actions.addUiFor("ui.fx.chain", "FX: chain…", "track",
                     [this](const json::Value& v) { return fx.openFor(selection, v); });
    actions.addUi("ui.fx.move_up", "FX: move the selected plugin up the chain",
                  [this] { fx.moveSelected(-1); });
    actions.addUi("ui.fx.move_down", "FX: move the selected plugin down the chain",
                  [this] { fx.moveSelected(1); });
    actions.addUi("ui.fx.editor", "FX: open or close editor", "fx",
                  [this](const json::Value& v) -> Status {
                      const auto id = idFrom(v);
                      if (!id) return Error("gui.editor", "an effect id like fx_3", "/fx");
                      return editors.toggle(*id);
                  });
    // A plug-in this run has disabled: the strip's menu, the FX window's row.
    actions.addUi("ui.fx.enable", "FX: enable a disabled plug-in", "fx",
                  [this](const json::Value& v) -> Status {
                      const auto id = idFrom(v);
                      const auto* effect = id ? app->head().fx.find(*id) : nullptr;
                      if (!effect) return Error("gui.fx_enable", "an effect id like fx_3", "/fx");
                      return safeLoad.enable(effect->plugin.id);
                  });
    // A modulation route's source in the rack window: a lane's
    // "mod", the inspector's lines and the parameter menus run it.
    actions.addUiFor("ui.modulation.source", "Modulation: show source", "modulation",
                     [this](const json::Value& v) -> Status {
                         const auto route = idFrom(v);
                         if (!route || route->kind != model::Kind::Modulation)
                             return Error("modulation.source", "name a modulation route",
                                          "/modulation",
                                          "Pass {\"modulation\": \"mr_N\"}; modulation.list "
                                          "names them.");
                         return racks.showModulationSource(*route);
                     });
}

// A new, empty MIDI item on the selected channel (else the first), over the
// loop range when it is on, else one bar at the playhead; opened.
Status Application::newMidiItem() {
    const model::Session& s = app->head();
    std::optional<model::Id> track;
    for (model::Id id : selection.tracks())
        if (const model::Track* t = s.tracks.find(id);
            !track && t && t->type == model::StripType::Channel)
            track = id;
    for (const views::TrackRow& row : arrange().trackLayout().rows())
        if (!track && !row.lane() && row.type == model::StripType::Channel) track = row.track;
    if (!track) return Error("action.selection", "add a channel first", "/track");
    double from = playheadBeat();
    std::optional<double> to;
    if (const auto& over = app->transport().loop(); over.enabled && over.end > over.start) {
        from = s.timeMap->beatAt(over.start);
        to = s.timeMap->beatAt(over.end);
    }
    SUPPLE_TRY(gestures().newMidiItem(*track, from, to));
    return {};
}

void Application::exportItem(model::Id item) {
    files.exportItem(item, about(commands, item, [this](model::Id now, const auto& to) {
                         audioEdit.exportItem(now, to);
                     }));
}

// The launcher's clipboard into the selected cell.
Status Application::pasteClips() {
    const auto& cell = arrange().selectedCell();
    if (!cell) return Error("clip.paste", "select an empty cell in the launcher");
    std::vector<model::Id> channels;
    for (const views::TrackRow& row : arrange().trackLayout().rows())
        if (!row.lane() && row.type == model::StripType::Channel) channels.push_back(row.track);
    const auto copied = clipboard.in(*app);
    if (!copied) return copied.error();
    auto made = gui::pasteClips(commands, *copied, *cell, channels, clipboard.cut);
    if (!made) return std::move(made).error();
    if (clipboard.cut) clipboard = {};  // the clips have moved
    arrange().selectClips(std::move(*made));
    return {};
}

void Application::addItemActions() {
    actions.addUi("ui.midi.new", "Item: new MIDI item", [this] { return newMidiItem(); });

    // The clipboard keys take what was pressed last: the launcher's clips,
    // an automation lane's selected points (unless a marquee took items too),
    // else the items. A paste lands in the selected cell or at the playhead.
    using Focus = views::Selection::Focus;
    auto points = [this] {
        return selection.focusOn(Focus::Envelope) && !gestures().mixedSelection();
    };
    const auto clips = [this]() -> Result<std::vector<model::Id>> {
        if (selection.clips().empty()) return Error("action.selection", "select clips first");
        return selection.clips();
    };
    actions.addUi("ui.item.copy", "Item: copy selected (or automation points)",
                  [this, points, clips]() -> Status {
                      if (!selection.focusOn(Focus::Clips))
                          return points() ? gestures().copyPoints() : gestures().copySelection();
                      auto copied = clips();
                      if (!copied) return std::move(copied).error();
                      clipboard.fill(std::move(*copied), false, *app);
                      return {};
                  });
    actions.addUi("ui.item.cut", "Item: cut selected (or automation points)",
                  [this, points, clips]() -> Status {
                      if (!selection.focusOn(Focus::Clips))
                          return points() ? gestures().cutPoints() : gestures().cutSelection();
                      // A clip has no place to wait in, so a cut clip stays
                      // until the paste moves it.
                      auto cut = clips();
                      if (!cut) return std::move(cut).error();
                      const std::size_t n = cut->size();
                      clipboard.fill(std::move(*cut), true, *app);
                      notices.say(n == 1 ? "Cut 1 clip: paste moves it"
                                         : "Cut " + std::to_string(n) + " clips: paste moves them");
                      return {};
                  });
    actions.addUi("ui.item.paste", "Item: paste at the playhead (or automation points)",
                  [this, points]() -> Status {
                      if (selection.focusOn(Focus::Clips)) return pasteClips();
                      // Points are what is pasted too where nothing else is copied.
                      if (points() || (gestures().canPastePoints() && !gestures().canPaste()))
                          return gestures().pastePoints(playheadBeat());
                      std::optional<model::Id> track;
                      if (!selection.tracks().empty()) track = selection.tracks().front();
                      return gestures().paste(playheadBeat(), track);
                  });
    actions.addUi("ui.item.select_all", "Item: select all", [this] {
        std::vector<model::Id> all;
        for (const auto& item : app->head().items) all.push_back(item.id);
        gestures().select(std::move(all));
    });

    actions.addUi("ui.item.duplicate", "Item: duplicate selected after itself",
                  [this, clips]() -> Status {
                      if (!selection.focusOn(Focus::Clips)) return gestures().duplicateSelection();
                      const auto from = clips();
                      if (!from) return from.error();
                      auto made = duplicateClips(commands, *from);
                      if (!made) return std::move(made).error();
                      arrange().selectClips(std::move(*made));
                      return {};
                  });
    actions.addUi("ui.item.automation_follows", "Item: automation follows items", [this] {
        const bool on = !gestures().automationFollows;
        gestures().automationFollows = on;
        if (auto kept = preferences.change([&](Preferences& p) { p.automationFollowsItems = on; });
            !kept)
            notices.error(kept.error(), "Preferences");
    });
    actions.setChecked("ui.item.automation_follows",
                       [this](const actions::Context&) { return gestures().automationFollows; });
    actions.addUi("ui.item.consolidate", "Item: consolidate selected items",
                  [this] { gestures().consolidateSelection(); });
    // What a take that follows the song sounds as, written into its notes
    // (take.bake): one undo step.
    actions.addUi("ui.take.bake", "Take: bake what the selected items sound as into notes",
                  [this] { gestures().onBake(selection.items()); });
    actions.addUi("ui.item.export", "Item: export the selected item’s audio or MIDI…", [this] {
        if (selection.items().empty()) return notices.error("Export: select an item");
        exportItem(selection.items().front());
    });
    struct Print {
        const char *id, *name, *mode;
        bool deleteFx;
    };
    for (const Print& print :
         {Print{"item.apply-fx:take", "Item: render with FX as a new take", "take", false},
          Print{"item.apply-fx:replace", "Item: render with FX, replacing the audio", "replace",
                false},
          Print{"item.apply-fx:delete-fx", "Item: render with FX, deleting FX", "replace", true}}) {
        actions.addUi(print.id, print.name, [this, print] {
            audioEdit.renderFx(selection.items(), {}, print.mode, print.deleteFx);
        });
        actions.setEnabled(print.id,
                           [](const actions::Context& c) { return !c.selectedItems.empty(); });
    }
    actions.addUi("ui.item.cancel", "Item: cancel what runs in the background", [this]() -> Status {
        if (audioEdit.underway().empty())
            return Error("gui.item.idle", "nothing runs in the background");
        audioEdit.cancel();
        return {};
    });
    actions.setEnabled("ui.item.cancel",
                       [this](const actions::Context&) { return !audioEdit.underway().empty(); });
    actions.addUi("ui.item.mix-to-track", "Item: mix to new track",
                  [this] { audioEdit.mixToTrack(selection.items()); });
    actions.setEnabled("ui.item.mix-to-track",
                       [](const actions::Context& c) { return !c.selectedItems.empty(); });
    actions.addUi("ui.item.heal", "Item: heal selected audio splits",
                  [this] { return gestures().healSelection(); });
    actions.addUi("item.split:playhead", "Item: split selected at cursor",
                  [this] { return gestures().splitSelection(); });
    actions.addUi("ui.item.split-zero", "Item: split selected at prior zero crossing",
                  [this] { return gestures().splitSelection(true); });
    actions.addUi("ui.item.takes", "Item: show all takes (toggle)", [this]() -> Status {
        if (selection.items().empty()) return Error("action.selection", "select items first");
        views::TrackLayout& layout = arrange().trackLayout();
        for (model::Id item : selection.items())
            layout.setTakesExpanded(item, !layout.takesExpanded(item));
        return {};
    });

    actions.addUi("ui.env.points.delete", "Envelope: delete the selected points", [this] {
        return gestures().mixedSelection() ? gestures().deleteAll() : gestures().deletePoints();
    });
    actions.addUi("ui.env.points.copy", "Envelope: copy the selected points",
                  [this] { return gestures().copyPoints(); });
    actions.addUi("ui.env.points.cut", "Envelope: cut the selected points",
                  [this] { return gestures().cutPoints(); });
    actions.addUi("ui.env.points.paste", "Envelope: paste points at the playhead",
                  [this] { return gestures().pastePoints(playheadBeat()); });
}

// The start of the previous or next marker or region from the playhead.
Status Application::jumpToMark(bool forward) {
    const model::Session& s = app->head();
    const double now = commands.playhead();
    std::optional<double> best;
    auto consider = [&](double at, model::Timebase base) {
        const double t = base == model::Timebase::Time ? at : s.timeMap->secondsAt(at);
        if (forward ? t <= now + 1e-6 : t >= now - 1e-6) return;
        if (!best || (forward ? t < *best : t > *best)) best = t;
    };
    for (const auto& m : s.markers) consider(m.value->pos, m.value->timebase);
    for (const auto& r : s.regions) consider(r.value->start, r.value->timebase);
    if (!best) {
        notices.say(forward ? "No marker or region starts after the playhead"
                            : "No marker or region starts before the playhead");
        return {};
    }
    SUPPLE_TRY(commands.tryRun("transport.seek", json::Value::object({{"seconds", *best}})));
    return {};
}

void Application::addNavigationActions() {
    actions.addUi("ui.marker.prev", "Marker: go to the previous one",
                  [this] { return jumpToMark(false); });
    actions.addUi("ui.marker.next", "Marker: go to the next one",
                  [this] { return jumpToMark(true); });
    actions.addUi("ui.marker.add", "Marker: add at playhead", [this] { arrange().addMarker(); });
    actions.addUi("ui.region.add", "Region: add over loop range", [this]() -> Status {
        if (arrange().loopEnd() <= arrange().loopStart())
            return Error("action.selection", "draw a loop range on the ruler first");
        arrange().addRegion();
        return {};
    });
    actions.addUi("ui.arrange.zoom_in", "View: zoom in (about the playhead)",
                  [this] { arrange().zoomStep(true); });
    actions.addUi("ui.arrange.zoom_out", "View: zoom out (about the playhead)",
                  [this] { arrange().zoomStep(false); });
}

void Application::addScreensetActions() {
    actions.addUi("ui.screenset.save", "View: save screenset…", "name",
                  [this](const json::Value& v) { return screensets.save(textFrom(v)); });
    actions.addUi("ui.screenset.load", "View: recall screenset…", "name",
                  [this](const json::Value& v) { return screensets.load(textFrom(v)); });
    actions.addUi("ui.screenset.delete", "View: delete screenset…", "name",
                  [this](const json::Value& v) { return screensets.remove(textFrom(v)); });
    for (int slot = 1; slot <= 5; ++slot) {
        const std::string n = std::to_string(slot);
        actions.addUi("ui.screenset.save:" + n, "View: save screenset " + n,
                      [this, n] { return screensets.save(n); });
        actions.addUi("ui.screenset.load:" + n, "View: recall screenset " + n,
                      [this, n] { return screensets.load(n); });
    }
}

}  // namespace supple::gui
