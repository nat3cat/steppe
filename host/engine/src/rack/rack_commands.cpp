// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Racks and their channels (rack.md#editing).
#include <algorithm>
#include <map>
#include <optional>

#include "commands/command_helpers.h"
#include "rack/module_catalog.h"
#include "rack/rack_commands.h"
#include "rack/rack_graph.h"
#include "rack/rack_latency.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/model/session_edits.h"

namespace supple::engine {

// Called by track.remove: a track's racks go with it, except
// a rack that another channel hears (its Out as the channel's input, else a
// Note Out's MIDI). That rack moves home to the first such channel, keeping
// the name it showed. Returns a warning per rack, naming its rack sends:
// removed with it, or now following the new home.
std::vector<schema::Warning> removeRacksOn(model::EditTxn& t, const model::Session& s, Id track) {
    std::vector<schema::Warning> warnings;
    for (const auto& r : s.racks) {
        if (r.value->track != track) continue;
        std::optional<Id> audio, midi;
        std::string sends;  // "sd_2 to Verb (tr_2), ..."
        for (const auto& e : s.routes)
            if (const model::RackModule* m =
                    e.value->from.module ? s.modules.find(*e.value->from.module) : nullptr;
                m && m->rack == r.id && model::rackSendHome(s, *e.value))
                sends += (sends.empty() ? "" : ", ") + e.id.str() + " to " +
                         model::trackLabel(s, *e.value->to.track) + " (" +
                         e.value->to.track->str() + ")";
        const std::string rack = r.id.str() + " (" + model::rackLabel(s, r.id) + ")";
        for (const auto& e : s.routes) {
            const model::RackModule* from =
                e.value->from.module ? s.modules.find(*e.value->from.module) : nullptr;
            // Only a channel can be home: a buss hears a rack send, not the rack.
            const model::Track* target =
                e.value->to.track ? s.tracks.find(*e.value->to.track) : nullptr;
            if (!from || from->rack != r.id || !target || *e.value->to.track == track ||
                target->type != model::StripType::Channel)
                continue;
            std::optional<Id>& to = e.value->midi ? midi : audio;
            if (!to) to = *e.value->to.track;
        }
        if (const std::optional<Id> home = audio ? audio : midi) {
            const std::string shown = model::rackLabel(s, r.id);
            t.modify<model::Rack>(r.id, [&](model::Rack& x) {
                x.track = *home;
                x.name = shown;
            });
            warnings.push_back({"track.rack_moved",
                                rack + " moved to " + model::trackLabel(s, *home) + " (" +
                                    home->str() + ")" +
                                    (sends.empty() ? std::string()
                                                   : "; its rack sends " + sends + " follow " +
                                                         home->str() + "'s mute and solo"),
                                "/track"});
            continue;
        }
        model::removeRack(t, r.id);
        warnings.push_back(
            {"track.rack_removed",
             "removed " + rack + (sends.empty() ? std::string() : " and its rack sends " + sends),
             "/track"});
    }
    return warnings;
}

namespace {

using cmd::Context;
using cmd::Kind;
using model::Id;

struct RackAdd {
    std::optional<std::string> track, name;
};

struct RackRef {
    std::string rack;
};

struct RackSet {
    std::string rack;
    std::optional<std::string> name, track;
};

struct RackGet {
    std::string rack;
    std::optional<std::string> detail, module, direction, port;
    std::optional<int> depth;
};

json::Value outsOf(const model::Session& s, Id rack,
                   const RackGraph::Selection* selection = nullptr) {
    json::Value outs = json::Value::array();
    for (const auto& e : s.modules) {
        if (e.value->rack != rack || e.value->type != model::kOutModule) continue;
        if (selection && !selection->modules.contains(e.id)) continue;
        auto o =
            json::Value::object({{"module", e.id.str()}, {"label", model::moduleLabel(s, e.id)}});
        json::Value feeds = json::Value::array(), sends = json::Value::array();
        for (const auto& r : s.routes)
            if (r.value->from.module == e.id && r.value->to.track) {
                if (model::rackSendHome(s, *r.value)) {
                    auto send = json::Value::object(
                        {{"route", r.id.str()}, {"to", r.value->to.track->str()}});
                    sends.push_back(std::move(send));
                } else {
                    feeds.push_back(r.value->to.track->str());
                }
            }
        o["channels"] = std::move(feeds);
        if (!sends.asArray().empty()) o["sends"] = std::move(sends);
        outs.push_back(std::move(o));
    }
    return outs;
}

Result<json::Value> rackAdd(const RackAdd& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    if (s.racks.size() >= model::kMaxRacks)
        return Error("rack.limit",
                     "a project holds at most " + std::to_string(model::kMaxRacks) + " racks", "",
                     "remove a rack (rack.remove) first");
    model::EditTxn& t = e.txn();
    Id track;
    if (a.track) {
        auto id = Id::parse(*a.track);
        const model::Track* tr = id ? s.tracks.find(*id) : nullptr;
        if (!tr)
            return Error("track.unknown", "no track " + *a.track, "/track",
                         "give a channel's id (track.list)");
        if (tr->type != model::StripType::Channel)
            return Error("rack.home", *a.track + " is not a channel", "/track",
                         "a rack's Out feeds a channel: pick a channel or leave out track");
        track = *id;
    } else {
        model::Track strip = newStrip(e);
        strip.name = a.name.value_or("");
        track = model::addTrack(t, std::move(strip));
    }
    const Id rack = t.create(model::Rack{track, a.track ? a.name.value_or("") : ""});
    model::RackModule out;
    out.rack = rack;
    out.type = std::string(model::kOutModule);
    out.version = "1.0.0";
    out.x = 640;
    out.y = 40;
    const Id outId = t.create(out);
    model::RouteEnd from;
    from.module = outId;
    model::setRecordInput(t, track, from);
    return json::Value::object(
        {{"rack", rack.str()}, {"track", track.str()}, {"out", outId.str()}});
}

void addRackAdd(cmd::Registry& registry) {
    auto c =
        rackCommand<RackAdd>("rack.add", Kind::Edit, "Create a modular rack with an Out module.");
    c.exposure = cmd::Exposure::McpTool;
    c.mcpHint =
        "Omit track to create a channel. On an existing channel this replaces its input. "
        "Returns rack, track and out. Wire modules to out with rack.patch.";
    c.description =
        "A rack is a patching space homed on a channel (track, or a new channel named "
        "after name). It starts with an Out module, replacing the channel's previous "
        "audio, MIDI or rack input: what the "
        "patch sends to Out plays on the channel, before its inserts and console stage. "
        "The channel's MIDI items play into Notes modules. Add modules with module.add and "
        "connect them with cable.add.";
    c.args = schema::object<RackAdd>("rack_add_args")
                 .field("track", &RackAdd::track, idOf("tr", "Channel"))
                 .field("name", &RackAdd::name)
                 .build();
    c.examples = {{"A rack on the bass channel", j(R"({"track": "tr_1"})"),
                   j(R"({"rack": "rk_1", "track": "tr_1", "out": "mo_1"})"), "song"},
                  {"A rack on a new channel", j(R"({"name": "Drones"})"),
                   j(R"({"rack": "rk_1", "track": "tr_2", "out": "mo_1"})"), "song"}};
    c.errors = {{"rack.home", "a rack lives on a channel", "give a channel's id"},
                {"rack.limit", "too many racks", "remove a rack first"}};
    c.run = rackAdd;
    addChecked(registry, std::move(c));
}

void addRackRemove(cmd::Registry& registry) {
    auto c = rackCommand<RackRef>("rack.remove", Kind::Edit,
                                  "Remove a rack with its modules and cables.");
    c.description =
        "Channels that took one of its Out modules as input lose it; sends into its In "
        "modules go; plugin modules' plug-ins go with them.";
    c.args = schema::object<RackRef>("rack_ref")
                 .field("rack", &RackRef::rack, idOf("rk", "Rack"))
                 .build();
    c.examples = {{"Remove the rack", j(R"({"rack": "rk_1"})"), j("{}"), "song_with_rack"}};
    c.run = [](const RackRef& a, Context& ctx) -> Result<json::Value> {
        const model::Session s = app(ctx).view();
        auto id = existing<model::Rack>(s, a.rack, "/rack");
        if (!id) return std::move(id).error();
        model::removeRack(app(ctx).txn(), *id);
        return json::Value::object();
    };
    addChecked(registry, std::move(c));
}

Result<json::Value> rackSet(const RackSet& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto id = existing<model::Rack>(s, a.rack, "/rack");
    if (!id) return std::move(id).error();
    std::optional<Id> track;
    if (a.track) {
        auto t = Id::parse(*a.track);
        const model::Track* tr = t ? s.tracks.find(*t) : nullptr;
        if (!tr || tr->type != model::StripType::Channel)
            return Error("rack.home", *a.track + " is not a channel", "/track",
                         "a rack lives on a channel (track.list)");
        track = *t;
    }
    app(ctx).txn().modify<model::Rack>(*id, [&](model::Rack& r) {
        if (a.name) r.name = *a.name;
        if (track) r.track = *track;
    });
    return json::Value::object();
}

void addRackSet(cmd::Registry& registry) {
    auto c = rackCommand<RackSet>("rack.set", Kind::Edit,
                                  "Rename a rack or move it to another channel.");
    c.description =
        "name \"\" shows the home channel's name. track moves its home (its Out modules "
        "keep feeding the channels they feed; Notes modules without a source follow the "
        "new home's MIDI; its rack sends to busses and masters follow the new home's mute "
        "and solo). A frozen home's rack cannot move (track.frozen).";
    c.args = schema::object<RackSet>("rack_set_args")
                 .field("rack", &RackSet::rack, idOf("rk", "Rack"))
                 .field("name", &RackSet::name)
                 .field("track", &RackSet::track, idOf("tr", "Channel"))
                 .build();
    c.examples = {
        {"Name it", j(R"({"rack": "rk_1", "name": "Bells"})"), j("{}"), "song_with_rack"}};
    c.sets = cmd::Sets::Values;
    c.run = rackSet;
    addChecked(registry, std::move(c));
}

Result<json::Value> rackList(const cmd::NoArgs&, Context& ctx) {
    const model::Session s = app(ctx).view();
    json::Value racks = json::Value::array();
    for (const auto& r : s.racks) {
        auto e = json::Value::object({{"rack", r.id.str()},
                                      {"name", model::rackLabel(s, r.id)},
                                      {"track", r.value->track.str()}});
        std::int64_t modules = 0, cables = 0;
        for (const auto& m : s.modules) modules += m.value->rack == r.id;
        for (const auto& cb : s.cables) cables += model::rackOfEnd(s, cb.value->from) == r.id;
        e["modules"] = modules;
        e["cables"] = cables;
        e["outs"] = outsOf(s, r.id);
        racks.push_back(std::move(e));
    }
    return json::Value::object({{"racks", std::move(racks)}});
}

void addRackList(cmd::Registry& registry) {
    auto c = rackCommand<cmd::NoArgs>(
        "rack.list", Kind::Query,
        "List modular racks, their home channels, module counts and outputs.");
    c.exposure = cmd::Exposure::McpTool;
    c.mcpHint =
        "Use rack.get for a compact graph or to trace a signal path. rack.add creates a rack.";
    c.description =
        "Each Out lists the channels it is the input of (channels) and, when it has any, "
        "its rack sends to busses and masters (sends: {route, to}).";
    c.examples = {{"One rack", j("{}"),
                   j(R"({"racks": [{"rack": "rk_1", "name": "Bass", "track": "tr_1",
                         "modules": 3, "cables": 1, "outs": [{"module": "mo_1",
                         "label": "Out 1", "channels": ["tr_1"]}]}]})"),
                   "song_with_rack"}};
    c.run = rackList;
    addChecked(registry, std::move(c));
}

Result<RackGraph::Selection> traceRack(EngineApp& e, const model::Session& s, Id rack,
                                       const RackGraph& graph, const RackGet& a) {
    auto start = existing<model::RackModule>(s, *a.module, "/module");
    if (!start) return std::move(start).error();
    const auto& m = *s.modules.find(*start);
    if (m.rack != rack)
        return Error("rack.focus", *a.module + " belongs to " + m.rack.str(), "/module",
                     "choose a module in " + rack.str());
    const auto direction = a.direction.value_or("both");
    if (direction == "feedback" && (a.port || a.depth))
        return Error("rack.focus", "feedback selects the whole loop group",
                     a.port ? "/port" : "/depth", "omit port and depth");
    if (a.port) {
        const auto type = typeOfModule(e, m);
        const bool wired =
            std::any_of(graph.edges.begin(), graph.edges.end(), [&](const auto& pair) {
                const auto& edge = pair.second;
                const auto& cb = *s.cables.find(pair.first);
                return (edge.to == *start && cb.to.key == *a.port) ||
                       (edge.from == *start && cb.from.key == *a.port);
            });
        if (!wired && (!type || (type->input(*a.port) < 0 && type->output(*a.port) < 0 &&
                                 type->param(*a.port) < 0)))
            return Error("rack.port", "unknown port or knob " + *a.port, "/port",
                         "use a port or knob key from detail full or a connected plugin parameter");
    }
    return graph.trace(s, *start, direction, a.port, a.depth);
}

// Adds the rack's latency, its Outs', its Note Outs' and its Mod Outs' to `out`,
// null where a plug-in that is not running has not told; Full starts one to ask it.
void addLatencies(json::Value& out, json::Value& problems, EngineApp& e, const model::Session& s,
                  Id rack, bool ask, const std::optional<RackGraph::Selection>& selection) {
    detail::RackModuleLatencies moduleLatencies;
    auto prepared =
        e.engine() ? e.engine()->rackLatencies(rack, s.version) : std::optional<RackLatencyInfo>{};
    bool available = true;
    const double rate = e.engine() ? e.engine()->config().sampleRate : s.project->sampleRate;
    if (!prepared)
        for (const auto& module : s.modules) {
            if (module.value->rack != rack) continue;
            if (!module.value->fx) {
                if (const auto* entry = moduleCatalog(e).find(module.value->type);
                    entry && entry->type) {
                    const auto perOut = entry->type->outputLatencies(rate);
                    std::int64_t maxOut = 0;
                    for (std::int64_t v : perOut) maxOut = std::max(maxOut, v);
                    if (maxOut > 0) {
                        moduleLatencies.raw[module.id] = maxOut;
                        if (!module.value->bypass) moduleLatencies.outputs[module.id] = perOut;
                    }
                }
                continue;
            }
            if (module.value->bypass) continue;
            const auto* fx = s.fx.find(*module.value->fx);
            if (!fx || fx->offline) continue;
            if (fx->pdc == model::PdcMode::Ignore) {
                if (auto* instance = e.instanceOf(*module.value->fx);
                    instance && instance->active())
                    moduleLatencies.raw[module.id] =
                        e.instances().rememberedLatency(*module.value->fx);
                moduleLatencies.uniform[module.id] = 0;
                continue;
            }
            if (auto* instance = e.instanceOf(*module.value->fx); instance && instance->active()) {
                const auto remembered = e.instances().rememberedLatency(*module.value->fx);
                moduleLatencies.uniform[module.id] = remembered;
                moduleLatencies.raw[module.id] = remembered;
            } else if (ask) {
                auto latency = e.fx().latencySamples(*module.value->fx, *fx, true);
                if (latency) {
                    moduleLatencies.uniform[module.id] = *latency;
                    moduleLatencies.raw[module.id] = *latency;
                } else {
                    available = false;
                    problems.push_back(module.id.str() + ": " + latency.error().toString());
                }
            } else
                available = false;
        }
    const auto latencies = prepared ? *prepared
                                    : detail::rackLatencies(s, rack, moduleLatencies,
                                                            &moduleCatalog(e), nullptr, rate);
    out["latency_samples"] = available ? json::Value(latencies.latency) : json::Value();
    auto annotateModule = [&](json::Value& entry) {
        const json::Value* idVal = entry.find("module");
        if (!idVal) idVal = entry.find("id");
        if (!idVal || !idVal->isString()) return;
        const auto id = Id::parse(idVal->asString());
        if (!id) return;
        if (!available) {
            if (const auto* m = s.modules.find(*id); m && m->type == model::kAlignModule)
                entry["applied_samples"] = json::Value();
            return;
        }
        if (const auto al = latencies.aligns.find(*id); al != latencies.aligns.end()) {
            auto arr = json::Value::array();
            for (std::int64_t d : al->second.applied) arr.push_back(d);
            entry["applied_samples"] = std::move(arr);
        }
        if (const auto own = latencies.moduleLatencies.find(*id);
            own != latencies.moduleLatencies.end() && own->second > 0) {
            entry["latency_samples"] = own->second;
            if (const auto perOut = latencies.moduleOutputLatencies.find(*id);
                perOut != latencies.moduleOutputLatencies.end() && perOut->second.size() > 1) {
                const bool varies = std::any_of(perOut->second.begin(), perOut->second.end(),
                                                [&](std::int64_t v) { return v != own->second; });
                const auto* m = s.modules.find(*id);
                const auto type = m ? typeOfModule(e, *m) : nullptr;
                if (varies && type && type->outputs().size() == perOut->second.size()) {
                    auto map = json::Value::object();
                    for (std::size_t k = 0; k < perOut->second.size(); ++k)
                        map[type->output(static_cast<int>(k)).key] = perOut->second[k];
                    entry["output_latencies"] = std::move(map);
                }
            }
        }
    };
    if (out["modules"].isArray())
        for (auto& entry : out["modules"].asArray()) annotateModule(entry);
    else if (out["modules"].isObject())
        for (auto& [alias, entry] : out["modules"].asObject()) annotateModule(entry);
    for (auto& output : out["outs"].asArray()) {
        const auto module = *Id::parse(output["module"].asString());
        auto found = latencies.outputs.find(module);
        if (found != latencies.outputs.end() && available)
            output["latency_samples"] = found->second;
        else
            output["latency_samples"] = json::Value();
    }
    out["note_outs"] = json::Value::array();
    out["mod_outs"] = json::Value::array();
    for (const auto& [module, latency] : latencies.outputs) {
        if (selection && !selection->modules.contains(module)) continue;
        const auto* m = s.modules.find(module);
        if (!m) continue;
        if (m->type == model::kNotesOutModule) {
            auto output = json::Value::object(
                {{"module", module.str()},
                 {"latency_samples", available ? json::Value(latency) : json::Value()}});
            out["note_outs"].push_back(std::move(output));
        } else if (m->type == model::kModOutModule) {
            auto output = json::Value::object(
                {{"module", module.str()},
                 {"latency_samples", available ? json::Value(latency) : json::Value()}});
            auto inputs = json::Value::object();
            const auto vals = latencies.modOutInputs.find(module);
            const auto conn = latencies.modOutConnected.find(module);
            if (vals != latencies.modOutInputs.end() && conn != latencies.modOutConnected.end()) {
                for (int k = 0; k < rack::host::kModOutInputs; ++k) {
                    if (!conn->second[static_cast<std::size_t>(k)]) continue;
                    inputs["in_" + std::to_string(k + 1)] =
                        available ? json::Value(vals->second[static_cast<std::size_t>(k)])
                                  : json::Value();
                }
            }
            output["inputs"] = std::move(inputs);
            out["mod_outs"].push_back(std::move(output));
        }
    }
}

Result<json::Value> rackGet(const RackGet& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    auto id = existing<model::Rack>(s, a.rack, "/rack");
    if (!id) return std::move(id).error();
    auto out = json::Value::object({{"rack", id->str()},
                                    {"name", model::rackLabel(s, *id)},
                                    {"track", s.racks.find(*id)->track.str()}});
    const ModuleDetail detail = a.detail == "full"    ? ModuleDetail::Full
                                : a.detail == "graph" ? ModuleDetail::Graph
                                                      : ModuleDetail::Brief;
    const bool compact = detail == ModuleDetail::Graph;
    const RackGraph graph(s, *id);
    std::optional<RackGraph::Selection> selection;
    if (!a.module && (a.direction || a.port || a.depth))
        return Error("rack.focus", "a signal path needs a starting module", "/module",
                     "give a module id from rack.get");
    if (a.module) {
        auto path = traceRack(e, s, *id, graph, a);
        if (!path) return std::move(path).error();
        selection = std::move(*path);
        auto focus = json::Value::object({{"module", *a.module},
                                          {"direction", a.direction.value_or("both")},
                                          {"truncated", selection->truncated}});
        if (a.port) focus["port"] = *a.port;
        if (a.depth) focus["depth"] = *a.depth;
        out["focus"] = std::move(focus);
    }
    const auto aliases = compact ? rackAliases(s, *id) : std::map<Id, std::string>{};
    auto modules = compact ? json::Value::object() : json::Value::array();
    auto problems = json::Value::array();
    for (const auto& m : s.modules) {
        if (m.value->rack != *id || (selection && !selection->modules.contains(m.id))) continue;
        auto entry = moduleJson(e, s, m.id, detail);
        if (compact)
            modules[aliases.at(m.id)] = std::move(entry);
        else
            modules.push_back(std::move(entry));
        if (!typeOfModule(e, *m.value))
            problems.push_back(m.id.str() + ": type " + m.value->type + " is not installed");
    }
    auto cables = compact ? json::Value::object() : json::Value::array();
    if (compact) out["feedback"] = json::Value::array();
    for (const auto& [cid, edge] : graph.edges) {
        if (selection && !selection->cables.contains(cid)) continue;
        const auto& cb = *s.cables.find(cid);
        if (compact) {
            auto pair = json::Value::array();
            pair.push_back(aliases.at(edge.from) + "." + cb.from.key);
            pair.push_back(aliases.at(edge.to) +
                           (cb.to.object.kind == model::Kind::Fx ? ".@" : ".") + cb.to.key);
            if (cb.amount) pair.push_back(*cb.amount);
            cables[cid.str()] = std::move(pair);
            if (edge.feedback) out["feedback"].push_back(cid.str());
        } else {
            auto x = json::Value::object(
                {{"cable", cid.str()}, {"from", cb.from.str()}, {"to", cb.to.str()}});
            if (cb.amount) x["amount"] = *cb.amount;
            if (!cb.color.empty()) x["color"] = cb.color;
            x["feedback"] = edge.feedback;
            cables.push_back(std::move(x));
        }
    }
    out["modules"] = std::move(modules);
    out["cables"] = std::move(cables);
    out["outs"] = outsOf(s, *id, selection ? &*selection : nullptr);
    addLatencies(out, problems, e, s, *id, detail == ModuleDetail::Full, selection);
    out["problems"] = std::move(problems);
    return out;
}

void addRackGet(cmd::Registry& registry) {
    auto c = rackCommand<RackGet>(
        "rack.get", Kind::Query,
        "Inspect a rack graph. Trace signal paths upstream, downstream or in feedback.");
    c.exposure = cmd::Exposure::McpTool;
    c.mcpHint =
        "Use detail graph for compact named modules and cable IDs, full for port keys. "
        "Focus with module, direction, port and depth. For signal measurements see rack.probe.";
    c.description =
        "Brief lists modules, changed knobs, cables, output routes, latency and problems. "
        "Full adds port and knob keys and may probe cold plugins. Otherwise unknown latency is "
        "null. "
        "plugin_bypassed and plugin_offline: fx.set has bypassed or unloaded the module's plugin. "
        "Graph omits layout and keys modules by alias, with id for edits. Cables are keyed by "
        "ID as [from,to,amount?]. Ends use alias.key or alias.@key for plugin parameters. "
        "Aliases are local to this snapshot. The feedback array lists previous-frame cable IDs. "
        "In any view, module traces wired paths including modulation. The default (both) walks "
        "each direction separately. Feedback selects the module's whole loop group. "
        "focus.truncated reports cables omitted by depth. Output lists (outs, note_outs, mod_outs) "
        "follow the selection. latency_samples covers the whole rack; latent modules include "
        "latency_samples (and output_latencies when ports differ) and Align modules include "
        "applied_samples. For measured activity see rack.probe.";
    c.args =
        schema::object<RackGet>("rack_get_args")
            .field("rack", &RackGet::rack, idOf("rk", "Rack"))
            .field(
                "detail", &RackGet::detail,
                schema::string().pattern("^(brief|full|graph)$", "brief (default), full or graph"))
            .field("module", &RackGet::module, idOf("mo", "Start module"))
            .field("direction", &RackGet::direction,
                   schema::string()
                       .pattern("^(upstream|downstream|both|feedback)$",
                                "upstream, downstream, both (default) or feedback")
                       .doc("Requires module. Choose upstream, downstream, both (default) or "
                            "feedback."))
            .field("depth", &RackGet::depth,
                   schema::integerOf<int>().min(1).doc(
                       "Maximum cable hops from module. Omit for all. Excludes feedback mode."))
            .field("port", &RackGet::port,
                   schema::string().minLength(1).doc(
                       "First hop only, by port or knob key (without @). Excludes feedback mode."))
            .build();
    c.errors = {{"module.unknown", "no such module", "get the rack without a focus"},
                {"rack.focus", "invalid signal path options", "give a module in this rack"},
                {"rack.port", "unknown port or knob", "inspect detail full"}};
    c.examples = {
        {"What the rack holds", j(R"({"rack": "rk_1"})"), j(R"({"rack": "rk_1",
                     "name": "Bass", "track": "tr_1", "modules": "<any>",
                     "cables": [{"cable": "cb_1", "from": "mo_3.out", "to": "mo_1.l",
                     "feedback": false}], "outs": "<any>", "latency_samples": 0,
                     "note_outs": [], "mod_outs": [], "problems": []})"),
         "song_with_rack"},
        {"Trace the signal entering the left Out",
         j(R"({"rack":"rk_1","detail":"graph","module":"mo_1","port":"l","direction":"upstream","depth":2})"),
         j(R"({"rack":"rk_1","name":"Bass","track":"tr_1",
               "focus":{"module":"mo_1","direction":"upstream","truncated":false,"port":"l","depth":2},
               "feedback":[],
               "modules":{"out_1":{"id":"mo_1","type":"out"},"vca":{"id":"mo_3","type":"vca"}},
               "cables":{"cb_1":["vca.out","out_1.l"]},
               "outs":[{"module":"mo_1","label":"Out 1","channels":["tr_1"],"latency_samples":0}],
               "latency_samples":0,"note_outs":[],"mod_outs":[],"problems":[]})"),
         "song_with_rack"}};
    c.run = rackGet;
    addChecked(registry, std::move(c));
}
}  // namespace

void registerRackCommands(cmd::Registry& registry) {
    addRackAdd(registry);
    addRackRemove(registry);
    addRackSet(registry);
    addRackList(registry);
    addRackGet(registry);
    registerModuleEditCommands(registry);
    registerCableCommands(registry);
    registerRackPresetCommands(registry);
    registerRackPatchCommands(registry);
}

}  // namespace supple::engine
