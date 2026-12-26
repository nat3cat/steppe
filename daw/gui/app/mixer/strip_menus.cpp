// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/strip_menus.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "plugins/param_menu.h"
#include "supple/json/get.h"
#include "supple/model/env_curve.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {
namespace {

using json::Value;
using Channels = std::vector<int>;

// The device's ports as engine.inputs lists them ("audio" or "outputs").
struct Ports {
    std::vector<std::pair<int, std::string>> list;
    Ports(const Value& inputs, std::string_view key) {
        for (const Value& port : json::items(inputs, key))
            if (port.find("channel"))
                list.emplace_back(static_cast<int>(json::integer(port, "channel")),
                                  json::text(port, "port"));
    }
    std::string name(int channel, std::string_view unnamed) const {
        for (const auto& [ch, port] : list)
            if (ch == channel && !port.empty()) return port;
        return std::string(unnamed) + std::to_string(channel);
    }
};

// "M Series Pro:capture_AUX0" -> "AUX0": the strip's button is ~58 px wide, so
// it shows the port's own name and the menu shows the full port.
std::string shortPort(const std::string& port) {
    const std::size_t colon = port.rfind(':');
    std::string tail = colon == std::string::npos ? port : port.substr(colon + 1);
    for (const std::string_view prefix : {"capture_", "playback_", "monitor_"})
        if (tail.starts_with(prefix)) tail.erase(0, prefix.size());
    return tail.empty() ? port : tail;
}

Value list(const Channels& channels) {
    Value out = Value::array();
    for (const int ch : channels) out.push_back(Value(static_cast<std::int64_t>(ch)));
    return out;
}

// What a track records: device channels, or a rack's Out module.
const model::RouteEnd* recordInput(const model::Session& s, const model::Id& track) {
    const model::Track* tr = s.tracks.find(track);
    const model::Route* route = tr && tr->record.input ? s.routes.find(*tr->record.input) : nullptr;
    return route ? &route->from : nullptr;
}

std::string outLabel(const model::Session& s, const model::Id& module) {
    return model::rackLabel(s, s.modules.find(module)->rack) + " \u00bb " +
           model::moduleLabel(s, module);
}

}  // namespace

StripMenus::StripMenus(ui::Root& root, AppActions& actions, InputsSource inputs)
    : root_(root),
      actions_(actions),
      commands_(actions.commands()),
      app_(actions.app()),
      edit_(actions.commands(), actions.selection()),
      source_(std::move(inputs)) {}

const Value& StripMenus::inputs(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - askedAt_ < std::chrono::milliseconds(500)) return inputs_;
    askedAt_ = now;
    if (source_) {
        inputs_ = source_();
    } else {
        auto r = commands_.tryRun("engine.inputs");
        inputs_ = r ? std::move(*r) : Value::object();
    }
    return inputs_;
}

std::function<void()> StripMenus::here(std::function<void()> run) const {
    return [this, project = app_.projectGeneration(), run = std::move(run)] {
        if (app_.projectGeneration() != project)
            return commands_.notices().error("The project changed: open the menu again");
        run();
    };
}

std::string StripMenus::inputLabel(const model::Id& track) const {
    const model::Session& s = app_.head();
    if (const auto* from = recordInput(s, track)) {
        if (from->module && s.modules.find(*from->module)) return outLabel(s, *from->module);
        const Ports ports(inputs_, "audio");
        std::string text;
        for (const int ch : from->hwChannels.value_or(Channels{}))
            text += (text.empty() ? "" : "+") + shortPort(ports.name(ch, ""));
        if (!text.empty()) return text;
    }
    if (const model::Route* r = model::midiInputRoute(s, track))
        return *r->from.midiDevice == "*" ? "midi *" : *r->from.midiDevice;
    return "in \u2014";
}

std::string StripMenus::outputLabel(const model::Id& track) const {
    const model::Track* tr = app_.head().tracks.find(track);
    std::string text;
    for (const int ch : tr ? model::hardwareOutputs(*tr, track) : Channels{})
        text += (text.empty() ? "" : "/") + std::to_string(ch);
    return "out " + (text.empty() ? "\u2014" : text);
}

void StripMenus::openInputs(const model::Id& track, const ui::Rect& anchor) {
    const Value& device = inputs(true);
    const model::Session& s = app_.head();
    const model::Track* tr = s.tracks.find(track);
    const auto* from = recordInput(s, track);
    const Channels current = from && from->hwChannels ? Channels(*from->hwChannels) : Channels{};
    const model::Route* midi = model::midiInputRoute(s, track);
    const std::string recorded = midi ? *midi->from.midiDevice : std::string();
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::string shortcut, bool checked, Value fields) {
        fields["track"] = track.str();
        items.push_back({.label = std::move(label),
                         .shortcut = std::move(shortcut),
                         .run = here([this, fields = std::move(fields)] { edit_.run(fields); }),
                         .checked = checked});
    };
    add("No input", "", tr && !tr->record.input && !tr->record.midiInput,
        Value::object(
            {{"record_input", Value()}, {"record_midi", Value()}, {"record_rack", Value()}}));
    items.push_back(ui::MenuItem::divider());
    if (!json::flag(device, "running")) {
        // The device only reports its ports while the engine holds it open
        // (engine.inputs), so say so rather than showing a stale list; what
        // is chosen can still be taken off.
        items.push_back({.label = "engine stopped \u2014 start the engine to list its inputs",
                         .enabled = false});
    } else {
        const Ports ports(device, "audio");
        for (const auto& [ch, port] : ports.list)
            add(ports.name(ch, "input "), "in " + std::to_string(ch), current == Channels{ch},
                Value::object({{"record_input", list({ch})}}));
        // The adjacent pairs are what a stereo take uses ([n, n+1]).
        for (std::size_t i = 0; i + 1 < ports.list.size(); ++i) {
            const int first = ports.list[i].first, second = ports.list[i + 1].first;
            add(ports.name(first, "input ") + " + " + ports.name(second, "input "),
                "stereo " + std::to_string(first) + "-" + std::to_string(second),
                current == Channels{first, second},
                Value::object({{"record_input", list({first, second})}}));
        }
        const json::Array& devices = json::items(device, "midi");
        if (!devices.empty() || !recorded.empty()) {
            items.push_back(ui::MenuItem::divider());
            add("any MIDI device", "midi", recorded == "*", Value::object({{"record_midi", "*"}}));
            for (const Value& d : devices)
                if (const std::string name = d.isString() ? d.asString() : ""; !name.empty())
                    add(name, "midi", recorded == name, Value::object({{"record_midi", name}}));
        }
        if (ports.list.empty() && devices.empty())
            items.push_back({.label = "the device reports no inputs", .enabled = false});
    }
    // What becomes of the MIDI a pass brings, from the input or sent here by another track or a
    // rack, whose notes are recorded in the MIDI modes alone.
    const bool sent = std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& route) {
        return route.value->to.track == track && route.value->midi &&
               (route.value->from.module || route.value->from.track);
    });
    if (tr && (midi || sent)) {
        using model::RecordMode;
        const RecordMode mode = tr->record.mode;
        const auto choice = [&](std::string label, RecordMode m, std::string_view name) {
            add(std::move(label), "", mode == m,
                Value::object({{"record_mode", std::string(name)}}));
        };
        items.push_back(ui::MenuItem::divider());
        items.push_back({.label = "Recorded MIDI", .enabled = false});
        choice(midi ? "New take for each pass" : "Not the notes sent here", RecordMode::Input,
               "input");
        if (sent || mode == RecordMode::MidiReplace)
            choice(midi ? "New take for each pass, with the notes sent here"
                        : "New take for each pass",
                   RecordMode::MidiReplace, "midi_replace");
        choice("Add to the notes (overdub)", RecordMode::MidiOverdub, "midi_overdub");
    }
    // Racks' Out modules feed channels as an input does (ADR-0062), listed
    // whatever the device; and a new rack on this channel.
    if (tr && tr->type == model::StripType::Channel) {
        items.push_back(ui::MenuItem::divider());
        const auto first = static_cast<std::ptrdiff_t>(items.size());
        for (const auto& module : s.modules) {
            if (module.value->type != model::kOutModule) continue;
            add(outLabel(s, module.id), "rack", from && from->module == module.id,
                Value::object({{"record_rack", module.id.str()}}));
            const model::Rack* rack = s.racks.find(module.value->rack);
            if (const model::Track* home = rack ? s.tracks.find(rack->track) : nullptr)
                items.back().swatch = root_.theme().trackColor(home->color);
        }
        std::sort(items.begin() + first, items.end(),
                  [](const auto& a, const auto& b) { return a.label < b.label; });
        items.push_back({.label = "New rack on this channel",
                         .run = here([this, track] {
                             actions_.run("ui.rack.add", Value::object({{"track", track.str()}}));
                         })});
    }
    root_.openMenu("tcp.input." + track.str(), std::move(items), anchor);
}

void StripMenus::openOutputs(const model::Id& track, const ui::Rect& anchor) {
    const Value& device = inputs(true);
    const model::Track* tr = app_.head().tracks.find(track);
    if (!tr || tr->type != model::StripType::Master) return;
    const Channels current = model::hardwareOutputs(*tr, track);
    // The device's port names where it reports them (JACK), else "output N".
    const Ports ports(device, "outputs");
    std::vector<ui::MenuItem> items;
    bool listed = false;
    auto add = [&](const Channels& channels) {
        std::string label = "None", shortcut;
        if (channels.size() == 1) {
            label = ports.name(channels[0], "output ");
            shortcut = "mono " + std::to_string(channels[0]);
        } else if (channels.size() == 2) {
            label = ports.name(channels[0], "output ") + " + " + ports.name(channels[1], "output ");
            shortcut = "stereo " + std::to_string(channels[0]) + "-" + std::to_string(channels[1]);
        }
        listed = listed || channels == current;
        items.push_back({.label = std::move(label),
                         .shortcut = std::move(shortcut),
                         .run = here([this, args = Value::object({{"track", track.str()},
                                                                  {"hw_output", list(channels)}})] {
                             edit_.run(args);
                         }),
                         .checked = channels == current});
    };
    add({});
    items.push_back(ui::MenuItem::divider());
    if (!json::flag(device, "running")) {
        // The device's outputs are known only while the engine holds it open.
        items.push_back({.label = "engine stopped \u2014 start the engine to list its outputs",
                         .enabled = false});
    } else {
        const int n = static_cast<int>(ports.list.size());
        for (int ch = 1; ch + 1 <= n; ch += 2) add({ch, ch + 1});
        items.push_back(ui::MenuItem::divider());
        for (int ch = 1; ch <= n; ++ch) add({ch});
        // Set elsewhere (an agent, another device): still shown, and checked.
        if (!listed) add(current);
    }
    root_.openMenu("output." + track.str(), std::move(items), anchor);
}

void StripMenus::openEnvelopes(const model::Id& track, const ui::Rect& anchor) {
    const model::Session& s = app_.head();
    const model::Track* tr = s.tracks.find(track);
    const auto* group = s.groups.find(track);
    if (!tr && !(group && group->vca)) return;
    std::vector<ui::MenuItem> items, removals;
    // One lane: `args` is where env.add makes it, flat at `value`.
    auto lane = [&](const model::EnvTarget& target, const std::string& label, Value args,
                    double value) {
        const bool shown = laneShown(s, target);
        items.push_back({.label = label,
                         .run = here([this, target, shown, args = std::move(args), value] {
                             const auto r = setLaneShown(commands_, target, !shown, args, value);
                             if (!r) commands_.notices().error(r.error());
                         }),
                         .checked = shown});
        for (const auto& e : s.envelopes)
            if (e.value->target == target)
                removals.push_back({.label = "Remove " + label,
                                    .run = here([this, id = e.id] {
                                        commands_.run("env.remove",
                                                      Value::object({{"env", id.str()}}));
                                    })});
    };
    auto title = [&s](const model::EnvTarget& target) {
        model::Envelope envelope;
        envelope.target = target;
        return (target.object.kind == model::Kind::Route ? views::envTitle(envelope, s)
                                                         : views::envTitle(envelope)) +
               " envelope";
    };
    std::vector<const char*> params{"volume", "mute"};
    if (tr) params = {"volume", "pan", "mute"};
    if (tr && tr->type != model::StripType::Master)
        params.insert(params.end(), {"width", "pan_left", "pan_right", "pan_boost"});
    if (track == model::kMaster) params.push_back("playrate");
    for (const char* param : params)
        lane({track, param}, title({track, param}),
             Value::object({{tr ? "track" : "group", track.str()}}),
             model::mixerValue(s, {track, param}));
    // The strip's effects' automated parameters (created from the FX window).
    bool ruled = false;
    auto rule = [&] {
        if (!std::exchange(ruled, true)) items.push_back(ui::MenuItem::divider());
    };
    for (const auto& e : s.envelopes) {
        const model::EnvTarget& target = e.value->target;
        const model::FxInstance* fx =
            target.object.kind == model::Kind::Fx ? s.fx.find(target.object) : nullptr;
        if (!tr || !fx ||
            (std::ranges::find(tr->chain, target.object) == tr->chain.end() &&
             std::ranges::find(tr->inputChain, target.object) == tr->inputChain.end()))
            continue;
        rule();
        lane(target,
             (fx->label.empty() ? fx->plugin.name : fx->label) + ": " + views::fxParamTitle(target),
             Value::object({{"fx", target.object.str()}}), 0);
    }
    // The strip's sends: their level, pan and mute, automated like the fader's.
    ruled = false;
    for (const auto& r : s.routes) {
        if (!tr || r.value->from.track != track) continue;
        rule();
        const Value args = Value::object({{"route", r.id.str()}});
        lane({r.id, "volume"}, title({r.id, "volume"}), args, r.value->volumeDb);
        lane({r.id, "pan"}, title({r.id, "pan"}), args, r.value->pan.resolve(tr->pan));
        lane({r.id, "mute"}, title({r.id, "mute"}), args, r.value->mute ? 1.0 : 0.0);
    }
    if (!removals.empty()) {
        items.push_back(ui::MenuItem::divider());
        for (auto& r : removals) items.push_back(std::move(r));
    }
    root_.openMenu("tcp.env." + track.str(), std::move(items), anchor);
}

}  // namespace supple::gui
