// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// route.matrix: what can be routed where, as the routing matrix view shows it.
#include <algorithm>
#include <functional>

#include "commands/command_helpers.h"
#include "supple/model/signal_paths.h"

namespace supple::engine {
namespace {

struct MatrixArgs {
    std::string mode = "audio";
};

json::Value rule(const char* code, const char* message, const char* hint) {
    return json::Value::object({{"code", code}, {"message", message}, {"hint", hint}});
}

// "Notes", or "Notes 2" in a rack with several.
std::string noteModuleLabel(const model::Session& s, Id id) {
    const auto& module = *s.modules.find(id);
    if (!module.label.empty()) return module.label;
    const std::string name = module.type == model::kNotesOutModule ? "Note Out" : "Notes";
    std::size_t count = 0, ordinal = 0;
    for (const auto& entry : s.modules)
        if (entry.value->rack == module.rack && entry.value->type == module.type) {
            ++count;
            if (entry.id == id) ordinal = count;
        }
    return count > 1 ? name + " " + std::to_string(ordinal) : name;
}

// The tracks as the views show them, with their depth: each master's tree (under a
// parent, its channels before its busses), then the masters themselves.
std::vector<std::pair<Id, int>> tracksInViewOrder(const model::Session& s) {
    std::vector<std::pair<Id, int>> order;
    const std::function<void(Id, int)> children = [&](Id parent, int depth) {
        for (model::StripType type : {model::StripType::Channel, model::StripType::Buss})
            for (Id child : s.tracks.find(parent)->children)
                if (s.tracks.find(child)->type == type) {
                    order.emplace_back(child, depth);
                    children(child, depth + 1);
                }
    };
    for (Id master : s.project->masters) children(master, 0);
    for (Id master : s.project->masters) order.emplace_back(master, 0);
    return order;
}

class RouteMatrix {
  public:
    RouteMatrix(EngineApp& app, const model::Session& s, const std::string& mode)
        : app_(app),
          s_(s),
          hardware_(mode == "hardware_midi"),
          midi_(hardware_ || mode == "midi") {}

    json::Value write() {
        if (hardware_) addMidiInputs();
        for (const auto& [track, depth] : tracksInViewOrder(s_)) {
            if (midi_ && strip(track).type != model::StripType::Channel) continue;
            addTrackSource(track, depth);
            addRackSources(track, depth + 1);
            addTrackDestination(track);
            if (!midi_) addKeys(track);
            if (!hardware_) addRackDestinations(track);
        }
        if (hardware_) addMidiOutputs();
        json::Value out = json::Value::object();
        out["sends"] = sends();
        out["cycles"] = cycles();
        out["sources"] = std::move(sources_);
        out["destinations"] = std::move(destinations_);
        return out;
    }

  private:
    // A row or column shows a track, a module or a plug-in; what can reach it is a
    // matter of its track or rack.
    struct End {
        Id id, node;
    };
    const model::Track& strip(Id track) const { return *s_.tracks.find(track); }

    // --- rows ---

    void addTrackSource(Id id, int depth) {
        const model::Track& t = strip(id);
        auto row = json::Value::object({{"id", id.str()},
                                        {"name", model::trackLabel(s_, id)},
                                        {"type", std::string(model::stripTypeName(t.type))},
                                        {"depth", depth}});
        if (t.parent && !midi_) {
            row["parent"] = t.parent->str();
            row["parent_send"] = t.parentSend.enabled;
        }
        row["channels"] = midi_ ? 2 : t.channels;
        if (auto names = channelNames(t); !names.asObject().empty())
            row["channel_names"] = std::move(names);
        if (t.type == model::StripType::Master)
            row["rule"] =
                rule("route.strip_type", "masters are terminal (they may feed plug-in keys)",
                     "masters feed hardware outputs and renders; use a buss to group");
        rows_.push_back({id, id});
        sources_.push_back(std::move(row));
    }

    // The auxiliary channels that multi-out plug-ins write, by their ports' names
    // (ADR-0020); the first plug-in to name one wins.
    json::Value channelNames(const model::Track& t) const {
        json::Value names = json::Value::object();
        for (Id fx : t.chain) {
            const model::FxInstance& plugin = *s_.fx.find(fx);
            const auto& pins = plugin.pins.out;
            if (pins.size() <= 2) continue;
            const auto ports = app_.fx().ports(fx, plugin);
            if (!ports) continue;
            std::size_t pin = 2;
            for (const host::AudioPortInfo& port : ports->aux)
                for (std::uint32_t ch = 0; ch < port.channels && pin < pins.size(); ++ch, ++pin) {
                    const int channel = pins[pin];
                    if (channel < 3 || channel > t.channels || port.name.empty()) continue;
                    if (const auto key = std::to_string(channel); !names.find(key))
                        names[key] = port.name;
                }
        }
        return names;
    }

    std::string moduleName(Id rack, Id module) const {
        return model::rackLabel(s_, rack) + " » " +
               (midi_ ? noteModuleLabel(s_, module) : model::moduleLabel(s_, module));
    }

    // The Outs or Note Outs of the racks on the track.
    void addRackSources(Id track, int depth) {
        for (const auto& module : s_.modules) {
            const Id rack = module.value->rack;
            if (module.value->type != (midi_ ? model::kNotesOutModule : model::kOutModule) ||
                s_.racks.find(rack)->track != track)
                continue;
            auto row = json::Value::object({{"id", module.id.str()},
                                            {"name", moduleName(rack, module.id)},
                                            {"type", midi_ ? "note_out" : "rack_out"},
                                            {"depth", depth},
                                            {"channels", 2}});
            if (!midi_) {
                row["rack"] = rack.str();
                row["track"] = track.str();
                row["rule"] = rule("route.strip_type", "a rack's Out sends to busses and masters",
                                   "a channel takes it as its input (track.set record_rack)");
            }
            rows_.push_back({module.id, rack});
            sources_.push_back(std::move(row));
        }
    }

    void addMidiInputs() {
        const auto ports = app_.midiPortsState(false);
        for (const auto& port : ports.asArray()) {
            const std::string& name = port.find("name")->asString();
            inputs_.push_back(name);
            if (port.find("index")->asInt() >= 0) openInputs_.push_back(name);
            sources_.push_back(json::Value::object({{"id", "midi_in:" + name},
                                                    {"name", name},
                                                    {"type", "midi_input"},
                                                    {"depth", 0},
                                                    {"channels", 2}}));
        }
    }

    // --- columns ---

    void addTrackDestination(Id id) {
        const auto type = strip(id).type;
        auto column = json::Value::object({{"id", id.str()},
                                           {"name", model::trackLabel(s_, id)},
                                           {"kind", "track"},
                                           {"type", std::string(model::stripTypeName(type))}});
        if (!midi_ && type == model::StripType::Channel)
            column["rule"] = rule("route.strip_type", "a channel accepts only hardware audio",
                                  "add a buss and route the channels into it; use fx for a key");
        else
            columns_.push_back({id, id});
        destinations_.push_back(std::move(column));
    }

    void addKeys(Id track) {
        for (Id fx : strip(track).chain) {
            const model::FxInstance& plugin = *s_.fx.find(fx);
            const auto key = app_.fx().sidechainChannels(plugin);
            if (!key || *key == 0) continue;
            columns_.push_back({fx, track});
            destinations_.push_back(json::Value::object(
                {{"id", fx.str()},
                 {"name", (plugin.label.empty() ? plugin.plugin.name : plugin.label) + " (key)"},
                 {"kind", "key"},
                 {"track", track.str()}}));
        }
    }

    // The In or Notes modules of the racks on the track, a rack after another.
    void addRackDestinations(Id track) {
        for (const auto& rack : s_.racks) {
            if (rack.value->track != track) continue;
            for (const auto& module : s_.modules) {
                if (module.value->rack != rack.id ||
                    module.value->type != (midi_ ? model::kNotesModule : model::kInModule))
                    continue;
                columns_.push_back({module.id, rack.id});
                destinations_.push_back(
                    json::Value::object({{"id", module.id.str()},
                                         {"name", moduleName(rack.id, module.id)},
                                         {"kind", "module"},
                                         {"rack", rack.id.str()},
                                         {"track", track.str()}}));
            }
        }
    }

    void addMidiOutputs() {
        const auto ports = app_.midiPortsState(true);
        for (const auto& port : ports.asArray()) {
            const std::string& name = port.find("name")->asString();
            // Whether it sends clock now (ADR-0070).
            bool clock = false;
            if (const auto* sent = port.find("sends"))
                for (const auto& kind : sent->asArray()) clock |= kind.asString() == "clock";
            if (port.find("index")->asInt() >= 0) openOutputs_.push_back(name);
            destinations_.push_back(json::Value::object({{"id", "midi_out:" + name},
                                                         {"name", name},
                                                         {"kind", "midi_output"},
                                                         {"clock", clock}}));
        }
    }

    // --- the routes there are ---

    bool shown(const model::Route& r) const {
        if (r.midi.has_value() != midi_ || (r.to.midiDevice && !hardware_)) return false;
        return r.from.track || (midi_ && r.from.module) || (hardware_ && r.from.midiDevice) ||
               (!midi_ && model::rackSendHome(s_, r));
    }
    json::Value sends() const {
        json::Value out = json::Value::array();
        const auto inputNames = midiPortNames(s_, false), outputNames = midiPortNames(s_, true);
        for (const auto& e : s_.routes) {
            const model::Route& r = *e.value;
            if (!shown(r)) continue;
            std::vector<std::string> to;
            if (r.to.midiDevice) {  // a name may stand for several ports, or for none that is there
                const std::string& wanted = *r.to.midiDevice;
                const auto ports = midiOutputPorts(openOutputs_, wanted, outputNames);
                for (std::size_t p = 0; p < openOutputs_.size(); ++p)
                    if (ports >> p & 1) to.push_back("midi_out:" + openOutputs_[p]);
                if (to.empty()) to.push_back("midi_out:" + wanted);
            } else {
                to.push_back(r.to.fx       ? r.to.fx->str()
                             : r.to.module ? r.to.module->str()
                             : r.to.track  ? r.to.track->str()
                                           : "");
            }
            const auto add = [&](const std::string& from) {
                for (const std::string& end : to)
                    out.push_back(
                        json::Value::object({{"id", e.id.str()}, {"from", from}, {"to", end}}));
            };
            if (r.from.track)
                add(r.from.track->str());
            else if (r.from.module)
                add(r.from.module->str());
            else {  // a device input may name several ports
                const std::string& wanted = *r.from.midiDevice;
                const auto ports = midiInputPorts(openInputs_, wanted, inputNames);
                const auto plays = [&](const std::string& name) {
                    const auto open = std::find(openInputs_.begin(), openInputs_.end(), name);
                    return open == openInputs_.end() ? midiPortMask({name}, wanted) != 0
                                                     : (ports >> (open - openInputs_.begin()) & 1);
                };
                for (const std::string& name : inputs_)
                    if (plays(name)) add("midi_in:" + name);
            }
        }
        return out;
    }

    // --- the pairs that would feed back ---

    // The pairs whose destination already reaches the source, with the path, as
    // route.add finds it. A column is searched once: the direct paths, then those
    // through what follows a channel's notes.
    json::Value cycles() const {
        model::SignalPaths paths(s_);
        json::Value out = json::Value::array();
        for (const End& column : columns_) {
            std::vector<std::optional<std::vector<Id>>> blocked(rows_.size());
            const auto search = [&](Id to, bool follower) {
                for (std::size_t i = 0; i < rows_.size(); ++i) {
                    const Id from = rows_[i].node;
                    if (blocked[i] || (from == to && (!midi_ || follower))) continue;
                    if (column.id.kind != model::Kind::Fx && from.kind == model::Kind::Track &&
                        strip(from).type == model::StripType::Master)
                        continue;
                    blocked[i] = paths.cycle(from, to);
                }
            };
            search(column.node, false);
            if (midi_ && column.id.kind == model::Kind::Track)
                for (Id follower : model::midiFollowers(s_, column.node))
                    search(s_.modules.find(follower)->rack, true);
            for (std::size_t i = 0; i < rows_.size(); ++i) {
                if (!blocked[i]) continue;
                std::string path;
                for (Id id : *blocked[i]) path += (path.empty() ? "" : " -> ") + id.str();
                out.push_back(json::Value::object({{"from", rows_[i].id.str()},
                                                   {"to", column.id.str()},
                                                   {"path", path},
                                                   {"names", cycleText(s_, *blocked[i], false)}}));
            }
        }
        return out;
    }

    EngineApp& app_;
    const model::Session& s_;
    const bool hardware_, midi_;
    std::vector<End> rows_, columns_;
    // The hardware inputs in the list, and the ports among them that are open.
    std::vector<std::string> inputs_, openInputs_, openOutputs_;
    json::Value sources_ = json::Value::array(), destinations_ = json::Value::array();
};

}  // namespace

void registerRouteMatrixCommand(cmd::Registry& registry) {
    Command<MatrixArgs, json::Value> c("route.matrix", Kind::Query);
    c.summary = "Read audio or MIDI endpoints, existing sends and blocked pairs.";
    c.description =
        "mode: audio (default), midi or hardware_midi (channels/Note Out and hardware inputs "
        "to channels/hardware outputs). MIDI sources are channels and Note Out; destinations "
        "are "
        "channels and Notes, with no audio controls. Audio sources: tracks in tree order "
        "(depth, parent, parent_send). destinations: tracks "
        "(kind track), plug-in keys (kind key: fx with a sidechain input) and racks' In "
        "modules (kind module: mo_N, named \"<rack> \u00bb <In>\", with rack and home "
        "track), each track's keys and In modules after it. Each channel's rack Out "
        "modules follow it among sources (type rack_out, named \"<rack> \u00bb <Out>\", "
        "with rack and home track): they send only to busses and masters (their rule), "
        "added after the decode, never encoded. A pair is blocked when the "
        "source's rule applies (masters feed only keys), the destination's rule applies "
        "(channels take only hardware audio), it is the same track, or it is listed in "
        "cycles (the destination already feeds the source; for an In module, its rack's Outs "
        "reach the source; path names its ids, names the same by name). sends: existing routes "
        "per pair (to: a track, an fx or an In "
        "module). Otherwise route.add accepts the pair (an In module: route.add {from, to: "
        "mo_N}). A source's channels past 2 are auxiliary; "
        "channel_names names those a multi-out plug-in writes ({\"3\": \"Kick\"}), and "
        "route.add {channels: {from: [3, 4], to: [1, 2]}} sends that pair.";
    c.tags = {"route"};
    auto matrixArgs = schema::object<MatrixArgs>("route_matrix_args");
    matrixArgs.field(
        "mode", &MatrixArgs::mode,
        schema::string().pattern("^(audio|midi|hardware_midi)$", "audio, midi or hardware_midi"));
    matrixArgs.defaultValue(std::string("audio"));
    c.args = matrixArgs.build();
    c.examples = {
        {"A song's routing", j("{}"),
         j(R"({"sources":"<any>","destinations":"<any>","sends":"<any>","cycles":"<any>"})"),
         "song"}};
    c.run = [](const MatrixArgs& a, Context& ctx) -> Result<json::Value> {
        const model::Session s = app(ctx).view();
        return RouteMatrix(app(ctx), s, a.mode).write();
    };
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
