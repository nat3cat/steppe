// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// modulation.*: routes from a rack's Mod Out to parameters outside the rack
// (docs/specs/automation.md#modulation). modulate_command.cpp makes a whole one.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "automation/modulation_target.h"
#include "commands/command_helpers.h"
#include "rack/rack_pool.h"
#include "supple/model/freeze.h"

namespace supple::engine {
namespace {

struct ModAddArgs {
    SourceArg source;
    TargetArg target;
    double depth = 0;
    std::optional<bool> enabled, lane;
};

struct ModSetArgs {
    std::string modulation;
    std::optional<SourceArg> source;
    std::optional<TargetArg> target;
    std::optional<double> depth;
    std::optional<bool> enabled, lane;
};

struct ModRef {
    std::string modulation;
};

struct ModAdded {
    std::string modulation;
    // A plug-in target's canonical reference and display name.
    std::optional<std::string> param, param_name;
};

struct ModListArgs {
    std::optional<std::string> track, fx, rack;
};

// A cable into a route's Mod Out input: what the route carries.
struct FedBy {
    std::string module, output, type;
};

// Where a take FX target is: its take, and the item or clip.
struct ModOwner {
    std::optional<std::string> item, clip;
    std::string take;
};

struct ModEntry {
    std::string modulation;
    SourceArg source;
    TargetArg target;
    double depth = 0;
    bool enabled = true, lane = true;
    std::string range;  // bipolar (-1..1) or unipolar (0..1)
    std::vector<FedBy> fedBy;
    std::optional<std::string> inert;  // why the plan cannot apply it: source, target, envelope,
                                       // latency, take
    std::optional<std::string> param_name;  // a plug-in target's display name
    std::optional<ModOwner> owner;          // a take FX target's take and item or clip
};

struct ModList {
    std::vector<ModEntry> modulations;
};

struct ModTelemetryArgs {
    std::optional<std::string> track;
};

struct ModReading {
    std::string modulation;
    std::optional<double> offset;
    std::optional<double> low, high;  // none while nothing feeds its Mod Out input
};

struct ModTelemetry {
    std::vector<ModReading> modulations;
};

// What a parameter of the mixer can take: a strip's volume, pan or width, or a send's
// volume.
Status checkMixerTarget(const model::Session& s, const model::EnvTarget& target) {
    const std::string& param = target.param;
    if (target.object.kind == model::Kind::Track) {
        const model::Track* track = s.tracks.find(target.object);
        if (!track)
            return Error("modulation.target", "no " + target.object.str(), "/target/track",
                         "track.list names the tracks");
        if (param != "volume" && param != "pan" && param != "width")
            return Error("modulation.target", "a track's " + param + " cannot be modulated",
                         "/target/param",
                         "modulate volume, pan or width; switches such as mute and solo "
                         "cannot be modulated");
        if (param == "width" && track->type == model::StripType::Master)
            return Error("modulation.target", "a master has no width", "/target/param",
                         "modulate the master's volume or pan");
        if (track->freeze) return model::frozenError(s, target.object, "/target");
        return {};
    }
    const model::Route* route = s.routes.find(target.object);
    if (!route)
        return Error("modulation.target", "no " + target.object.str(), "/target/route",
                     "route.list names the routes");
    const bool send = !route->midi && ((route->from.track && route->to.track) ||
                                       model::rackSendHome(s, *route).has_value());
    if (!send)
        return Error("modulation.target",
                     target.object.str() + " is not an audio send between strips or a rack send",
                     "/target/route", "modulate the level of an audio send to a buss or master");
    if (param != "volume")
        return Error("modulation.target", "a send's " + param + " cannot be modulated",
                     "/target/param", "modulate the send's volume");
    if (auto owner = model::frozenOwner(s, target.object))
        return model::frozenError(s, *owner, "/target");
    return {};
}

// A plug-in's parameter that a route can reach, directly or through an active envelope.
Result<PluginParam> checkPluginTarget(EngineApp& app, const model::Session& s,
                                      const model::EnvTarget& target, detail::Ambiguity ambiguity) {
    const model::FxInstance* fx = s.fx.find(target.object);
    if (!fx)
        return Error("modulation.target", "no " + target.object.str(), "/target/fx",
                     "fx.list names the plug-ins on each track");
    if (!model::trackOfChainFx(s, target.object) && !model::trackOfTakeFx(s, target.object))
        return Error(
            "modulation.target",
            target.object.str() + " is not in a track's chain, input chain or a take's chain",
            "/target/fx", "modulate a plug-in on a track or a take, not one in a rack");
    if (auto owner = model::frozenOwner(s, target.object))
        return model::frozenError(s, *owner, "/target");
    auto found = modulatableParam(app, *fx, target.param, ambiguity);
    if (!found) {
        Error e = std::move(found).error();
        e.code = "modulation.target";
        e.path = "/target/param";
        return e;
    }
    if (found->envelope && !activeEnvelopeOn(app, s, target.object, *fx, found->info.id))
        return Error("modulation.envelope",
                     found->info.name +
                         " is not modulatable: a route reaches it through an active envelope, "
                         "and it has none",
                     "/target/param",
                     "add one with env.add {fx: \"" + target.object.str() + "\", param: \"" +
                         target.param +
                         "\", points: [{bar: 1, value: ...}]}, or use modulate, which adds it");
    return found;
}

// The depth is the offset at a signal of 1, in the target's unit.
Status checkDepth(const model::Modulation& m) {
    const bool plugin = m.target.object.kind == model::Kind::Fx;
    const bool volume = m.target.param == "volume";
    const double bound = plugin ? 1.0 : volume ? 48.0 : 200.0;
    if (std::isfinite(m.depth) && std::abs(m.depth) <= bound) return {};
    return Error("modulation.depth",
                 plugin   ? "a plug-in parameter's depth is -1..1"
                 : volume ? "a volume's depth is -48..48 dB"
                          : "a pan or width's depth is -200..200 percent",
                 "/depth",
                 plugin ? "give the offset at a signal of 1 as a fraction of the parameter's "
                          "range, -1..1"
                        : "give the offset at a signal of 1 in the target's unit (dB for "
                          "volume, percent for pan and width)");
}

// Checks the route against what the model cannot know (the instance's parameters) and
// what a better call can fix. A plug-in parameter gets its canonical spelling in `m`;
// its description is returned. `self` is the route being changed.
Result<std::optional<PluginParam>> checkRoute(EngineApp& app, const model::Session& s,
                                              model::Modulation& m, std::optional<Id> self,
                                              detail::Ambiguity ambiguity) {
    const model::RackModule* module = s.modules.find(m.source.module);
    if (!module || module->type != model::kModOutModule)
        return Error("modulation.source", m.source.module.str() + " is not a Mod Out module",
                     "/source/module",
                     "add one with module.add {rack, type: \"mod_out\"}, or use rack.get to "
                     "find a rack's Mod Out");
    std::optional<PluginParam> plugin;
    if (m.target.object.kind == model::Kind::Fx) {
        auto found = checkPluginTarget(app, s, m.target, ambiguity);
        if (!found) return std::move(found).error();
        plugin = std::move(*found);
        m.target.param = plugin->canonical;
    } else {
        SUPPLE_TRY(checkMixerTarget(s, m.target));
    }
    SUPPLE_TRY(checkDepth(m));
    // One parameter whatever its spelling: an older route may store a name.
    const auto sameTarget = [&](const model::EnvTarget& other) {
        if (other == m.target) return true;
        if (!plugin || other.object != m.target.object) return false;
        auto found = modulatableParam(app, *s.fx.find(other.object), other.param);
        return found && found->info.id == plugin->info.id;
    };
    for (const auto& e : s.modulations)
        if (e.id != self && e.value->source == m.source && sameTarget(e.value->target))
            return Error("modulation.duplicate",
                         e.id.str() + " already takes " + m.source.module.str() + "." +
                             m.source.input + " to " + m.target.object.str() + " " + m.target.param,
                         "/target",
                         "change " + e.id.str() + "'s depth with modulation.set instead");
    return plugin;
}

// After the edit: a cycle is the model's to find; say it at the target.
Status checkCycle(EngineApp& app) {
    Status ok = model::checkInvariants(app.txn().preview());
    if (ok || ok.error().code != "modulation.cycle") return ok;
    Error e = ok.error();
    e.path = "/target";
    return e;
}

// The cables into a route's Mod Out input, with each source module's type.
std::vector<FedBy> fedBy(const model::Session& s, const model::ModSource& source) {
    std::vector<FedBy> out;
    for (const auto& c : s.cables) {
        const model::Cable& cable = *c.value;
        if (cable.to.object != source.module || cable.to.key != source.input) continue;
        const model::RackModule* from = s.modules.find(cable.from.object);
        out.push_back({cable.from.object.str(), cable.from.key, from ? from->type : ""});
    }
    return out;
}

// The signal range a Mod Out input carries: unipolar when every cable into it comes
// from a unipolar, gate or phase output, bipolar otherwise.
std::string rangeOf(EngineApp& app, const model::Session& s, const model::ModSource& source) {
    const rack::Catalog& catalog = *app.instances().racks().catalog();
    bool any = false;
    for (const auto& c : s.cables) {
        const model::Cable& cable = *c.value;
        if (cable.to.object != source.module || cable.to.key != source.input) continue;
        any = true;
        const model::RackModule* from = s.modules.find(cable.from.object);
        const auto* entry = from ? catalog.find(from->type) : nullptr;
        if (!entry) return "bipolar";
        bool unipolar = false;
        for (const auto& port : entry->type->ports())
            if (port.output && port.key == cable.from.key)
                unipolar = port.signal == rack::sd::PortModel::Signal::Unipolar ||
                           port.signal == rack::sd::PortModel::Signal::Gate ||
                           port.signal == rack::sd::PortModel::Signal::Phase;
        if (!unipolar) return "bipolar";
    }
    return any ? "unipolar" : "bipolar";
}

// Several routes from the same kind of source onto one target are allowed, and their
// offsets add: says which routes were there before `added`.
void warnStacked(Context& ctx, const model::Session& s, Id added, const std::string& target) {
    const model::Modulation& m = *s.modulations.find(added);
    std::set<std::string> kinds;
    for (const FedBy& f : fedBy(s, m.source)) kinds.insert(f.type);
    std::string others, kind;
    for (const auto& e : s.modulations) {
        if (e.id == added || !e.value->enabled || !(e.value->target == m.target)) continue;
        const auto feeds = fedBy(s, e.value->source);
        const auto same = std::find_if(feeds.begin(), feeds.end(),
                                       [&](const FedBy& f) { return kinds.contains(f.type); });
        if (same == feeds.end()) continue;
        others += (others.empty() ? "" : ", ") + e.id.str();
        kind = same->type.substr(same->type.rfind('.') + 1);
    }
    if (others.empty()) return;
    ctx.warn("modulation.stacked",
             added.str() + " is a second " + kind + " route onto " + target + ": " + others +
                 " already modulates it, and their offsets add (keep one, modulation.remove "
                 "the other, or set each depth for the sum)",
             "/target");
}

Result<ModAdded> modulationAdd(const ModAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    SUPPLE_TRY(checkOneTarget(a.target));
    if (s.modulations.size() >= model::kMaxModulations)
        return Error("modulation.limit",
                     "a project holds at most " + std::to_string(model::kMaxModulations) +
                         " modulation routes",
                     "", "remove routes you no longer need with modulation.remove");
    model::Modulation m;
    m.source = {*Id::parse(a.source.module), a.source.input};
    m.target = targetOf(a.target);
    m.depth = a.depth;
    m.enabled = a.enabled.value_or(true);
    m.lane = a.lane.value_or(true);
    auto plugin = checkRoute(app, s, m, std::nullopt, detail::Ambiguity::Refuse);
    if (!plugin) return std::move(plugin).error();
    ModAdded out;
    std::string target = m.target.object.str() + " " + m.target.param;
    if (*plugin) {
        out.param = m.target.param;
        out.param_name = (*plugin)->info.name;
        target = m.target.object.str() + " \"" + (*plugin)->info.name + "\"";
    }
    const bool enabled = m.enabled;
    const Id id = app.txn().create(std::move(m));
    SUPPLE_TRY(checkCycle(app));
    out.modulation = id.str();
    if (enabled) warnStacked(ctx, app.view(), id, target);
    return out;
}

void addModulationAdd(cmd::Registry& registry) {
    Command<ModAddArgs, ModAdded> c("modulation.add", Kind::Edit);
    c.summary = "Route a rack's Mod Out to a plug-in parameter or mixer level.";
    c.description =
        "The plug-in sits in a track's chain or input chain, or in a take's chain (an "
        "item's or a clip's: copies of the take keep the route). "
        "depth is the offset at a signal of 1: for a plug-in parameter a fraction of its "
        "CLAP range (-1..1). A parameter fx.describe marks modulatable takes the offset "
        "directly; one marked modulatable_by_envelope (automatable, continuous, not "
        "modulatable, or any VST3's) takes it through its active envelope, which must exist "
        "(modulation.envelope; modulate adds one), and for a VST3 depth is a fraction of "
        "its normalized range; "
        "for a track's or send's volume in dB (-48..48); for a track's pan or width in "
        "percent (-200..200). The offset adds to the value automation or the fader gives, "
        "and the sum stays in the target's range. Another enabled route onto the same target "
        "from the same kind of source (the module cabled into the Mod Out input) is allowed "
        "with the warning modulation.stacked, which names the routes already there: their "
        "offsets add.";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModAddArgs>("modulation_add_args")
                 .field("source", &ModAddArgs::source, sourceSchema())
                 .field("target", &ModAddArgs::target, targetSchema())
                 .field("depth", &ModAddArgs::depth)
                 .field("enabled", &ModAddArgs::enabled)
                 .field("lane", &ModAddArgs::lane,
                        schema::boolean().doc("Show the target's automation lane in the "
                                              "timeline while the route exists (default "
                                              "true). It never changes the sound."))
                 .build();
    c.result = schema::object<ModAdded>("modulation_added")
                   .field("modulation", &ModAdded::modulation)
                   .field("param", &ModAdded::param,
                          schema::string().doc("A plug-in target's canonical reference: "
                                               "its semantic key or decimal id."))
                   .field("param_name", &ModAdded::param_name,
                          schema::string().doc("A plug-in target's display name."))
                   .build();
    c.examples = {{"Add", j(R"({"source": {"module": "mo_2", "input": "in_1"},
                             "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.25})"),
                   j(R"({"modulation": "mr_1", "param": "gain", "param_name": "<any>"})"),
                   "song_with_mod_out"}};
    c.errors = routeErrors(true);
    c.run = modulationAdd;
    addChecked(registry, std::move(c), {.editsRoutes = true});
}

Result<Empty> modulationSet(const ModSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Modulation>(s, a.modulation, "/modulation");
    if (!id) return std::move(id).error();
    model::Modulation m = *s.modulations.find(*id);
    if (a.source) m.source = {*Id::parse(a.source->module), a.source->input};
    if (a.target) {
        SUPPLE_TRY(checkOneTarget(*a.target));
        m.target = targetOf(*a.target);
    }
    if (a.depth) m.depth = *a.depth;
    if (a.enabled) m.enabled = *a.enabled;
    if (a.lane) m.lane = *a.lane;
    if (a.source || a.target || a.depth)
        if (auto ok = checkRoute(app, s, m, *id,
                                 a.target ? detail::Ambiguity::Refuse : detail::Ambiguity::First);
            !ok)
            return std::move(ok).error();
    app.txn().put<model::Modulation>(*id, std::move(m));
    SUPPLE_TRY(checkCycle(app));
    return Empty{};
}

void addModulationSet(cmd::Registry& registry) {
    Command<ModSetArgs, Empty> c("modulation.set", Kind::Edit);
    c.summary = "Change a modulation route's source, target, depth, enabled or lane.";
    c.description =
        "Omitted fields keep their values. A depth drag sends Origin.gesture, so the drag "
        "is one undo step.";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModSetArgs>("modulation_set_args")
                 .field("modulation", &ModSetArgs::modulation, idArg("mr", "Modulation route"))
                 .field("source", &ModSetArgs::source, sourceSchema())
                 .field("target", &ModSetArgs::target, targetSchema())
                 .field("depth", &ModSetArgs::depth)
                 .field("enabled", &ModSetArgs::enabled)
                 .field("lane", &ModSetArgs::lane,
                        schema::boolean().doc("Show or hide the target's automation lane "
                                              "for this route. It never changes the sound."))
                 .build();
    c.examples = {
        {"Deepen", j(R"({"modulation": "mr_1", "depth": 0.5})"), j("{}"), "song_with_modulation"}};
    c.errors = routeErrors(false);
    c.errors.push_back({"modulation.unknown", "no such route", "use modulation.list"});
    c.sets = cmd::Sets::Values;
    c.run = modulationSet;
    addChecked(registry, std::move(c), {.editsRoutes = true});
}

void addModulationRemove(cmd::Registry& registry) {
    Command<ModRef, Empty> c("modulation.remove", Kind::Edit);
    c.summary = "Remove a modulation route.";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModRef>("modulation_ref")
                 .field("modulation", &ModRef::modulation, idArg("mr", "Modulation route"))
                 .build();
    c.errors = {{"modulation.unknown", "no such route", "use modulation.list"}};
    c.examples = {{"Remove", j(R"({"modulation": "mr_1"})"), j("{}"), "song_with_modulation"}};
    c.run = [](const ModRef& a, Context& ctx) -> Result<Empty> {
        EngineApp& app = engine::app(ctx);
        auto id = existing<model::Modulation>(app.view(), a.modulation, "/modulation");
        if (!id) return std::move(id).error();
        app.txn().remove<model::Modulation>(*id);
        return Empty{};
    };
    addChecked(registry, std::move(c), {.editsRoutes = true});
}

// Why the plan cannot apply routes to a target. A plug-in without a live instance is
// asked through a scratch one, so each target is asked once.
class InertTargets {
  public:
    InertTargets(EngineApp& app, const model::Session& s) : app_(app), s_(s) {}

    std::optional<std::string> why(const model::EnvTarget& target,
                                   const std::optional<model::TakeFxOwner>& take) {
        if (target.object.kind != model::Kind::Fx) {
            // A frozen strip plays its print; its level is outside it.
            const auto node = model::modulationTargetNode(s_, target);
            const model::Track* track = node ? s_.tracks.find(*node) : nullptr;
            return track && track->freeze ? std::optional<std::string>("target") : std::nullopt;
        }
        // The plan binds nothing for a take that does not play, so nothing else can be why.
        if (take && !model::takeFxPlays(s_, *take)) return "take";
        if (app_.instances().modulationDisabled(target.object)) return "latency";
        const auto [it, fresh] = asked_.try_emplace({target.object, target.param});
        if (fresh) it->second = unplayable(target);
        return it->second;
    }

  private:
    std::optional<std::string> unplayable(const model::EnvTarget& target) const {
        const model::FxInstance* fx = s_.fx.find(target.object);
        if (!fx) return "target";
        if (model::frozenOwner(s_, target.object)) return std::nullopt;  // its print holds it
        auto found = modulatableParam(app_, *fx, target.param);
        if (!found) return "target";
        if (found->envelope && !activeEnvelopeOn(app_, s_, target.object, *fx, found->info.id))
            return "envelope";
        return std::nullopt;
    }

    EngineApp& app_;
    const model::Session& s_;
    std::map<std::pair<Id, std::string>, std::optional<std::string>> asked_;
};

Result<ModList> modulationList(const ModListArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    std::optional<Id> track, fx, rack;
    if (a.track) {
        auto id = existing<model::Track>(s, *a.track, "/track");
        if (!id) return std::move(id).error();
        track = *id;
    }
    if (a.fx) {
        auto id = existing<model::FxInstance>(s, *a.fx, "/fx");
        if (!id) return std::move(id).error();
        fx = *id;
    }
    if (a.rack) {
        auto id = existing<model::Rack>(s, *a.rack, "/rack");
        if (!id) return std::move(id).error();
        rack = *id;
    }
    InertTargets inert(app, s);
    ModList out;
    model::ModulationNodes nodes(s);
    for (const auto& e : s.modulations) {
        const model::Modulation& m = *e.value;
        const model::RackModule* module = s.modules.find(m.source.module);
        if (track && nodes.of(m.target) != track) continue;
        if (fx && m.target.object != *fx) continue;
        if (rack && (!module || module->rack != *rack)) continue;
        ModEntry row;
        row.modulation = e.id.str();
        row.source = {m.source.module.str(), m.source.input};
        row.target = targetArg(m.target);
        row.depth = m.depth;
        row.enabled = m.enabled;
        row.lane = m.lane;
        row.range = rangeOf(app, s, m.source);
        row.fedBy = fedBy(s, m.source);
        std::optional<model::TakeFxOwner> take;
        if (const model::FxInstance* plugin = s.fx.find(m.target.object)) {
            if (auto found = modulatableParam(app, *plugin, m.target.param))
                row.param_name = found->info.name;
            take = model::takeFxOwner(s, m.target.object);
        }
        if (take) {
            row.owner = ModOwner{{}, {}, take->take.str()};
            (take->owner.kind == model::Kind::Clip ? row.owner->clip : row.owner->item) =
                take->owner.str();
        }
        row.inert = inert.why(m.target, take);
        if (!row.inert && row.fedBy.empty()) row.inert = "source";
        out.modulations.push_back(std::move(row));
    }
    return out;
}

void addModulationList(cmd::Registry& registry) {
    Command<ModListArgs, ModList> c("modulation.list", Kind::Query);
    c.summary = "List modulation routes by target or source rack.";
    c.description =
        "Each route with its source signal's range (bipolar -1..1, or unipolar 0..1 when "
        "every cable into the Mod Out input is unipolar, a gate or a phase), fed_by (each "
        "cable into that input: its module, output and module type) and, when the plan "
        "cannot apply it, inert: source (nothing is cabled into the input), target (the "
        "parameter cannot take it, or the target's track is frozen and its level is "
        "outside the print), envelope (a parameter reached through its envelope, which is "
        "gone or off), latency (its "
        "plug-in changed latency while modulated; editing a route into it turns them back "
        "on) or take (its plug-in is in the chain of a take that does not play: not its "
        "item's or clip's active take, or its item is muted; in a comp, each piece's copy of "
        "a take answers for that piece). owner: for a plug-in in a take's chain, the item or "
        "clip and the take that "
        "hold it; track lists those too.";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModListArgs>("modulation_list_args")
                 .field("track", &ModListArgs::track, idArg("tr", "Target track"))
                 .field("fx", &ModListArgs::fx, idArg("fx", "Target plug-in instance"))
                 .field("rack", &ModListArgs::rack, idArg("rk", "Source rack"))
                 .build();
    auto entry =
        schema::object<ModEntry>("modulation_entry")
            .field("modulation", &ModEntry::modulation)
            .field("source", &ModEntry::source, sourceSchema())
            .field("target", &ModEntry::target, targetSchema())
            .field("depth", &ModEntry::depth)
            .field("enabled", &ModEntry::enabled)
            .field("lane", &ModEntry::lane,
                   schema::boolean().doc("The route asks for its target's lane to be shown "
                                         "(a display flag; the sound is the same either way)"))
            .field("range", &ModEntry::range)
            .field("fed_by", &ModEntry::fedBy,
                   schema::arrayOf(schema::object<FedBy>("modulation_fed_by")
                                       .field("module", &FedBy::module)
                                       .field("output", &FedBy::output)
                                       .field("type", &FedBy::type)
                                       .build()))
            .field("inert", &ModEntry::inert)
            .field("param_name", &ModEntry::param_name,
                   schema::string().doc("A plug-in target's display name."))
            .field("owner", &ModEntry::owner,
                   schema::object<ModOwner>("modulation_owner")
                       .field("item", &ModOwner::item)
                       .field("clip", &ModOwner::clip)
                       .field("take", &ModOwner::take)
                       .build()
                       .doc("A take FX target's take, and the item or clip that holds it"))
            .build();
    c.result = schema::object<ModList>("modulation_list")
                   .field("modulations", &ModList::modulations, schema::arrayOf(entry))
                   .build();
    c.examples = {{"List", j("{}"), j(R"({"modulations": [{"modulation": "mr_1",
                   "source": {"module": "mo_2", "input": "in_1"},
                   "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.25,
                   "enabled": true, "lane": true, "range": "bipolar", "fed_by": [],
                   "inert": "source", "param_name": "<any>"}]})"),
                   "song_with_modulation"}};
    c.run = modulationList;
    addChecked(registry, std::move(c));
}

Result<ModTelemetry> modulationTelemetry(const ModTelemetryArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    std::optional<Id> track;
    if (a.track) {
        auto id = existing<model::Track>(s, *a.track, "/track");
        if (!id) return std::move(id).error();
        track = *id;
    }
    const auto live = app.modulationOffsets();
    ModTelemetry out;
    model::ModulationNodes nodes(s);
    for (const auto& e : s.modulations) {
        const model::Modulation& m = *e.value;
        if (track && nodes.of(m.target) != track) continue;
        ModReading row;
        row.modulation = e.id.str();
        if (const auto it = live.find(e.id); it != live.end()) row.offset = it->second;
        // A Mod Out input nothing feeds carries nothing: no span.
        if (!fedBy(s, m.source).empty()) {
            const bool unipolar = rangeOf(app, s, m.source) == "unipolar";
            row.low = unipolar ? std::min(0.0, m.depth) : -std::abs(m.depth);
            row.high = unipolar ? std::max(0.0, m.depth) : std::abs(m.depth);
        }
        out.modulations.push_back(std::move(row));
    }
    return out;
}

void addModulationTelemetry(cmd::Registry& registry) {
    Command<ModTelemetryArgs, ModTelemetry> c("modulation.telemetry", Kind::Query);
    c.summary = "Read each modulation route's live offset and span.";
    c.description =
        "offset: the route's target's current offset, the sum of every route on it, as the "
        "engine last applied it (a plug-in parameter's as a fraction of its range, a "
        "volume's in dB, a pan's or width's in percent); absent while no running plan "
        "applies the route. low and high: what this route alone can add, depth times its "
        "signal range (bipolar -1..1, unipolar 0..1), in the same unit; absent while "
        "nothing is cabled into its Mod Out input.";
    c.tags = {"modulation", "rack"};
    c.args = schema::object<ModTelemetryArgs>("modulation_telemetry_args")
                 .field("track", &ModTelemetryArgs::track, idArg("tr", "Target track"))
                 .build();
    auto entry = schema::object<ModReading>("modulation_reading")
                     .field("modulation", &ModReading::modulation)
                     .field("offset", &ModReading::offset)
                     .field("low", &ModReading::low)
                     .field("high", &ModReading::high)
                     .build();
    c.result = schema::object<ModTelemetry>("modulation_telemetry")
                   .field("modulations", &ModTelemetry::modulations, schema::arrayOf(entry))
                   .build();
    c.examples = {{"Stopped, nothing cabled into the route's input yet", j("{}"),
                   j(R"({"modulations": [{"modulation": "mr_1"}]})"), "song_with_modulation"}};
    c.run = modulationTelemetry;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerModulationCommands(cmd::Registry& registry) {
    addModulationAdd(registry);
    addModulationSet(registry);
    addModulationRemove(registry);
    addModulationList(registry);
    addModulationTelemetry(registry);
}

}  // namespace supple::engine
