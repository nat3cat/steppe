// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/base_actions.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "arrange/clip_clipboard.h"
#include "mixer/track_menu.h"
#include "shell/app_actions.h"

namespace supple::gui {
namespace {

using json::Value;

// A command with its arguments given.
actions::Action bound(std::string id, std::string name, std::string command, Value args) {
    return {.id = std::move(id),
            .name = std::move(name),
            .command = std::move(command),
            .args = std::move(args)};
}

// An action's own code: it returns a Status or a command's result.
template <class Run>
auto doing(Run run) {
    return [run = std::move(run)](const actions::Context&) -> Result<Value> {
        if constexpr (std::is_same_v<std::invoke_result_t<const Run&>, Status>) {
            SUPPLE_TRY(run());
            return Value::object();
        } else {
            return run();
        }
    };
}

template <class When>
auto when(When holds) {
    return [holds = std::move(holds)](const actions::Context&) -> bool { return holds(); };
}

void addTransport(AppActions& a) {
    actions::ActionRegistry& add = a.registry();
    add.add({.id = "transport.toggle",
             .name = "Transport: play/stop",
             .description = "Start playback, or stop it when playing.",
             .builtin = doing([&a]() -> Result<Value> {
                 auto now = a.commands().tryRun("transport.get");
                 if (!now) return now;
                 const bool playing = (*now)["playing"].asBool();
                 return a.commands().tryRun(playing ? "transport.stop" : "transport.play");
             })});
    add.add({.id = "transport.loop.toggle",
             .name = "Transport: toggle loop",
             .builtin = doing([&a]() -> Result<Value> {
                 auto now = a.commands().tryRun("transport.get");
                 if (!now) return now;
                 const bool on = (*now)["loop"]["enabled"].asBool();
                 return a.commands().tryRun("transport.loop", Value::object({{"enabled", !on}}));
             })});
    add.add(bound("transport.seek:start", "Transport: go to start", "transport.seek",
                  Value::object({{"seconds", 0.0}})));
    add.add({.id = "transport.seek:end",
             .name = "Transport: go to end",
             .builtin = doing([&a] {
                 double last = 0;
                 const model::Session& s = a.app().head();
                 for (const auto& item : s.items)
                     last = std::max(last, model::itemSpan(s, *item.value).endSec);
                 return a.commands().tryRun("transport.seek", Value::object({{"seconds", last}}));
             })});
}

void addPlayrate(AppActions& a) {
    a.registry().add(bound("transport.playrate.reset", "Transport: reset playrate to 1.0",
                           "transport.playrate.set", Value::object({{"rate", 1.0}})));
    struct Step {
        const char *id, *name;
        double cents;
    };
    for (const Step& step :
         {Step{"transport.playrate.semitone-up", "Transport: increase playrate one semitone", 100},
          Step{"transport.playrate.semitone-down", "Transport: decrease playrate one semitone",
               -100},
          Step{"transport.playrate.ten-cents-up", "Transport: increase playrate ten cents", 10},
          Step{"transport.playrate.ten-cents-down", "Transport: decrease playrate ten cents", -10}})
        a.registry().add({.id = step.id,
                          .name = step.name,
                          .builtin = doing([&a, cents = step.cents] {
                              const double rate =
                                  a.app().head().project->playrate.rate * std::exp2(cents / 1200.0);
                              return a.commands().tryRun(
                                  "transport.playrate.set",
                                  Value::object({{"rate", std::clamp(rate, 0.25, 4.0)}}));
                          })});
    a.registry().add({.id = "transport.playrate.preserve-pitch",
                      .name = "Transport: toggle playrate preserve pitch",
                      .builtin = doing([&a] {
                          const bool on = a.app().head().project->playrate.preservePitch;
                          return a.commands().tryRun("transport.playrate.set",
                                                     Value::object({{"preserve_pitch", !on}}));
                      })});
}

void addTracks(AppActions& a) {
    for (const std::string type : {"channel", "buss", "master"})
        a.registry().add(bound("track.add:" + type, "Track: add " + type, "track.add",
                               Value::object({{"type", type}})));
    a.registry().add(
        {.id = "track.remove:selected",
         .name = "Track: delete selected",
         .description = "Delete every selected track (not the main master), one undo step.",
         .builtin = doing([&a]() -> Status {
             const auto& tracks = a.selection().tracks();
             if (tracks.empty()) return Error("action.selection", "select tracks first");
             return removeTracks(a.commands(), tracks);
         })});
    a.registry().add(
        {.id = "track.duplicate:selected",
         .name = "Track: duplicate selected",
         .description =
             "Duplicate every selected channel and buss with its FX, items, sends and automation, "
             "one undo step; the copies become the selection.",
         .builtin = doing([&a]() -> Status {
             const auto& tracks = a.selection().tracks();
             if (tracks.empty()) return Error("action.selection", "select tracks first");
             auto copies = duplicateTracks(a.commands(), tracks);
             if (!copies) return std::move(copies).error();
             if (!copies->empty()) a.selection().selectTracks(std::move(*copies));
             return {};
         })});
}

// Each selected item rendered through its effects, which then go: the takes'
// chains with the render, the tracks' once every item went through them.
Status renderAndDropFx(AppActions& a) {
    const model::Session s = a.app().head();
    std::vector<model::Id> tracks;
    for (const model::Id& id : a.selection().items()) {
        const model::Item* item = s.items.find(id);
        if (!item) continue;
        SUPPLE_TRY(a.commands().tryRun("item.apply-fx",
                                       Value::object({{"item", id.str()}, {"mode", "replace"}})));
        if (std::ranges::find(tracks, item->track) == tracks.end()) tracks.push_back(item->track);
    }
    for (const model::Id& id : tracks)
        if (const model::Track* track = s.tracks.find(id))
            for (const model::Id& fx : track->chain)
                SUPPLE_TRY(a.commands().tryRun("fx.remove", Value::object({{"fx", fx.str()}})));
    return {};
}

Status removeHeardTakes(AppActions& a) {
    const model::Session s = a.app().head();
    for (const model::Id& id : a.selection().items())
        if (const model::Item* item = s.items.find(id); item && item->activeTake)
            SUPPLE_TRY(a.commands().tryRun("take.remove",
                                           Value::object({{"take", item->activeTake->str()}})));
    return {};
}

void addItems(AppActions& a) {
    // What the item menu has as well: one undo step for all.
    struct Each {
        const char *id, *name, *command, *mode;
    };
    for (const Each& each :
         {Each{"item.remove:selected", "Item: remove selected", "item.remove", nullptr},
          Each{"item.explode-takes:tracks", "Item: explode takes onto new tracks",
               "item.explode-takes", "tracks"},
          Each{"item.explode-takes:serial", "Item: explode takes in sequence", "item.explode-takes",
               "serial"},
          Each{"item.apply-fx:take", "Item: render with FX as a new take", "item.apply-fx", "take"},
          Each{"item.apply-fx:replace", "Item: render with FX, replacing the audio",
               "item.apply-fx", "replace"}}) {
        Value args = Value::object({{"item", "$each.item"}});
        if (each.mode) args["mode"] = each.mode;
        a.registry().add(bound(each.id, each.name, each.command, std::move(args)));
    }
    auto overItems = [&a](const char* label, Status (*edit)(AppActions&)) {
        return doing([&a, label, edit]() -> Status {
            if (a.selection().items().empty())
                return Error("action.selection", "select items first");
            return a.commands().tryTransact(label, [&] { return edit(a); });
        });
    };
    a.registry().add(
        {.id = "item.apply-fx:delete-fx",
         .name = "Item: render with FX, deleting FX",
         .description =
             "Render each selected item through its FX in place, then delete the FX the renders "
             "went through (the takes' and the tracks' chains), one undo step.",
         .builtin = overItems("Render items", renderAndDropFx)});
    a.registry().add(
        {.id = "take.remove:active",
         .name = "Item: delete the heard take",
         .description = "Delete each selected item's heard take (an item goes with its last).",
         .builtin = overItems("Delete take", removeHeardTakes)});
}

// Delete: what was selected last, wherever that was.
Result<Value> deleteSelection(AppActions& a) {
    using Focus = views::Selection::Focus;
    switch (a.selection().focus()) {
        case Focus::Envelope:
            return a.tryRun("ui.env.points.delete");
        case Focus::Clips:  // clips or nothing
            SUPPLE_TRY(removeClips(a.commands(), a.selection().clips()));
            a.selection().selectClips({});
            return Value::object();
        case Focus::Tracks:
            if (!a.selection().tracks().empty()) return a.tryRun("track.remove:selected");
            break;
        case Focus::Items:
            break;
    }
    return a.tryRun("item.remove:selected");
}

void addProject(AppActions& a) {
    struct Timebase {
        model::Timebase value;
        const char *name, *label;
    };
    using enum model::Timebase;
    for (const Timebase& entry : {Timebase{Beats, "beats", "Project: items follow the beat"},
                                  Timebase{Time, "time", "Project: items follow time"},
                                  Timebase{BeatsPosition, "beats_position",
                                           "Project: items follow the beat (start only)"}}) {
        auto timebase = bound(std::string("project.timebase:") + entry.name, entry.label,
                              "project.set", Value::object({{"timebase", entry.name}}));
        timebase.checked =
            when([&a, value = entry.value] { return a.app().head().project->timebase == value; });
        a.registry().add(std::move(timebase));
    }
    // The pan law of the channels and busses that follow the project (ADR-0066).
    auto setPanLaw = [&a](double db, bool boost) {
        return a.commands().tryRun(
            "project.set",
            Value::object({{"pan_law", Value::object({{"db", db}, {"boost", boost}})}}));
    };
    struct Law {
        double db;
        const char *id, *label;
    };
    for (const Law& law : {Law{0.0, "project.pan_law:0", "Project: pan law: 0 dB"},
                           Law{-2.5, "project.pan_law:-2.5", "Project: pan law: \u22122.5 dB"},
                           Law{-3.0, "project.pan_law:-3", "Project: pan law: \u22123 dB"},
                           Law{-4.5, "project.pan_law:-4.5", "Project: pan law: \u22124.5 dB"},
                           Law{-6.0, "project.pan_law:-6", "Project: pan law: \u22126 dB"}})
        a.registry().add(
            {.id = law.id,
             .name = law.label,
             .description = "Pan channels and busses that follow the project with this law: the "
                            "centre's cut, or with gain compensation the sides' boost.",
             .builtin = doing([&a, setPanLaw, db = law.db] {
                 return setPanLaw(db, a.app().head().project->panLaw.boost);
             }),
             .checked =
                 when([&a, db = law.db] { return a.app().head().project->panLaw.db == db; })});
    a.registry().add(
        {.id = "project.pan_law.boost",
         .name = "Project: gain compensation (boost pans)",
         .description = "Keep a centred source at 0 dB and boost the sides by the pan law instead "
                        "of cutting the centre (channels and busses that follow the project).",
         .builtin = doing([&a, setPanLaw] {
             const model::PanLaw law = a.app().head().project->panLaw;
             return setPanLaw(law.db, !law.boost);
         }),
         .checked = when([&a] { return a.app().head().project->panLaw.boost; })});
}

// External sync's source (ADR-0071): the tempo button's menu entries.
void addSync(AppActions& a) {
    struct Source {
        const char *source, *label;
    };
    for (const auto& [source, label] :
         {Source{"off", "Transport: external sync off"},
          Source{"midi_clock", "Transport: follow MIDI clock"},
          Source{"mtc", "Transport: follow MTC"}, Source{"ltc", "Transport: follow LTC"}}) {
        auto follow = bound(std::string("sync.source:") + source, label, "sync.set",
                            Value::object({{"source", source}}));
        follow.description =
            "Follow an external master (or none): the transport and a live chase rate follow "
            "it; Sync settings... chooses its input.";
        follow.checked = when([&a, source] { return a.app().sync().settings().source == source; });
        a.registry().add(std::move(follow));
    }
}

}  // namespace

void addBaseActions(AppActions& actions) {
    addTransport(actions);
    addPlayrate(actions);
    addTracks(actions);
    addItems(actions);
    actions.registry().add(
        {.id = "edit.delete",
         .name = "Edit: delete the selection",
         .description =
             "Remove the selected automation points when an automation lane was clicked last, the "
             "selected clips (or nothing) when a launcher cell was, the selected tracks when "
             "tracks were selected last, else the selected items.",
         .builtin = doing([&actions] { return deleteSelection(actions); })});
    addProject(actions);
    addSync(actions);
}

}  // namespace supple::gui
