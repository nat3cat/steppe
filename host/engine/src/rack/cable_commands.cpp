// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The cables of a rack (rack.md#editing).
#include <optional>

#include "automation/modulation_target.h"
#include "commands/command_helpers.h"
#include "rack/module_catalog.h"
#include "rack/module_params.h"
#include "rack/plugin_cables.h"
#include "rack/rack_align.h"
#include "rack/rack_commands.h"
#include "rack/rack_graph.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

using cmd::Context;
using cmd::Kind;
using model::Id;

auto endSchema() {
    return schema::string().pattern(std::string(model::kCableEndPattern),
                                    "a module's port or knob: \"mo_3.out\"");
}

struct CableAdd {
    std::string from, to;
    std::optional<double> amount;
    std::optional<std::string> color;
};

struct CableRemove {
    std::optional<std::string> cable, from, to;
};

struct CableSet {
    std::string cable;
    std::optional<double> amount;
    std::optional<std::string> color;
};

Status checkColor(const std::optional<std::string>& color, const char* path) {
    if (color && !color->empty() && !model::validTrackColor(*color))
        return Error("cable.color", "unknown colour \"" + *color + "\"", path,
                     "red, orange, yellow, green, teal, blue, violet, grey or \"#rrggbb\"");
    return {};
}

Result<json::Value> cableAdd(const CableAdd& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    SUPPLE_TRY(checkColor(a.color, "/color"));
    auto from = model::CableEnd::parse(a.from);
    auto to = model::CableEnd::parse(a.to);
    if (!from || from->object.kind != model::Kind::Module)
        return Error("rack.port", a.from + " is not a module's output", "/from",
                     "e.g. \"mo_3.out\"");
    if (!to)
        return Error("rack.port", a.to + " is not a module's input or knob", "/to",
                     "e.g. \"mo_4.in\" or \"mo_4.cutoff\"");
    auto fromId = existing<model::RackModule>(s, from->object.str(), "/from");
    if (!fromId) return std::move(fromId).error();
    const model::RackModule& src = *s.modules.find(*fromId);
    const auto srcType = typeOfModule(e, src);
    if (srcType && srcType->output(from->key) < 0)
        return Error(
            "rack.port", from->object.str() + " has no output " + from->key, "/from",
            from->object.str() + " has outputs " + moduleKeys(*srcType, false, true, false));
    model::Cable cable;
    cable.from = *from;
    cable.to = *to;
    if (a.color) cable.color = *a.color;
    FxQueries::ModTarget plugin;
    if (to->object.kind == model::Kind::Fx) {
        const auto owner = model::moduleOfFx(s, to->object);
        if (!owner)
            return Error("rack.port", to->object.str() + " is not a plugin module's", "/to",
                         "cables reach the plug-ins of plugin modules");
        SUPPLE_TRY(e.fx().validateMod(to->object, *s.fx.find(to->object), to->key, "/to", {},
                                      nullptr, &plugin));
        cable.to.key = plugin.canonical;
        cable.amount = a.amount.value_or(kPluginCableAmount);
    } else {
        auto toId = existing<model::RackModule>(s, to->object.str(), "/to");
        if (!toId) return std::move(toId).error();
        const auto dstType = typeOfModule(e, *s.modules.find(*toId));
        if (!dstType) {
            SUPPLE_TRY(e.history().unrecorded("the range of what the cable moves"));
            cable.amount = a.amount;
        } else if (dstType->input(to->key) >= 0) {
            if (a.amount)
                return Error("rack.port", "amount is a modulation cable's", "/amount",
                             to->key + " is an input; leave out amount, or reach a knob");
        } else {
            auto amount = knobCableAmount(*dstType, to->object.str(), to->key, a.amount);
            if (!amount) return std::move(amount).error();
            cable.amount = *amount;
        }
    }
    if (model::rackOfEnd(s, cable.from) != model::rackOfEnd(s, cable.to))
        return Error("cable.rack", "the ends are in different racks", "/to",
                     "racks meet through tracks: an Out module feeds a channel, a send "
                     "reaches an In module");
    for (const auto& cb : s.cables)
        if (cb.value->from == cable.from && cb.value->to == cable.to)
            return Error("cable.exists", cb.id.str() + " joins them already", "/to",
                         "change it with cable.set {cable: \"" + cb.id.str() + "\"}");
    if (cable.to.object.kind == model::Kind::Fx)
        SUPPLE_TRY(detail::checkPluginCables(cable.to.object.str(),
                                             detail::cablesInto(s, cable.to.object) + 1, "/to"));
    std::size_t inRack = 0;
    const auto rack = model::rackOfEnd(s, cable.from);
    for (const auto& cb : s.cables) inRack += model::rackOfEnd(s, cb.value->from) == rack;
    if (inRack >= model::kMaxRackCables)
        return Error("rack.limit", "a rack holds at most 4096 cables", "/from",
                     "remove cables first");
    std::optional<Id> carrier;
    if (plugin.envelope) {
        auto made = addCarrier(e, to->object, plugin);
        if (!made) return std::move(made).error().at("/to");
        carrier = *made;
    }
    const Id id = e.txn().create(cable);
    const auto preview = e.txn().preview();
    const RackGraph graph(preview, *rack, moduleCatalog(e), absentPlugins(e, preview, *rack));
    auto out =
        json::Value::object({{"cable", id.str()}, {"feedback", graph.edges.at(id).feedback}});
    if (carrier) out["envelope"] = carrier->str();
    if (!ctx.nested()) warnApart(ctx, s, *rack);  // else more is still to come
    return out;
}

void addCableAdd(cmd::Registry& registry) {
    auto c =
        rackCommand<CableAdd>("cable.add", Kind::Edit, "Connect an output to an input or a knob.");
    c.description =
        "from: \"mo_N.<output>\"; to: \"mo_N.<input>\" or \"mo_N.<knob>\" (a modulation "
        "cable: amount is the knob's movement at a signal of 1, in octaves for a frequency, "
        "the knob's unit otherwise; default an octave or half the range), or a plugin "
        "module's plug-in parameter \"fx_N.<key>\" (amount a fraction "
        "of its range, default 0.5; fx.describe marks the parameters that take it). One "
        "marked modulatable_by_envelope, as all of a VST3's are, moves around its envelope's "
        "value; without an envelope it gets one with a point where it stands (envelope). "
        "A numeric CLAP id is also "
        "accepted (fx_3.12), with no leading zeros except 0; a numeric semantic key takes "
        "precedence. Several cables "
        "into one input sum; a mono cable reaches every voice of a poly module. feedback: "
        "it closes a loop, so it carries the previous frame (a one-sample delay). A warning "
        "rack.apart says where signals that set out together now meet at different times, one of "
        "them late by a plug-in's or a module's latency: module.align makes up for it.";
    c.args = schema::object<CableAdd>("cable_add_args")
                 .field("from", &CableAdd::from, endSchema())
                 .field("to", &CableAdd::to, endSchema())
                 .field("amount", &CableAdd::amount)
                 .field("color", &CableAdd::color)
                 .build();
    c.examples = {
        {"Notes' gate opens the VCA", j(R"({"from": "mo_2.gate", "to": "mo_3.cv"})"),
         j(R"({"cable": "cb_2", "feedback": false})"), "song_with_rack"},
        {"Modulate a knob", j(R"({"from": "mo_2.modwheel", "to": "mo_3.level", "amount": 12})"),
         j(R"({"cable": "cb_2", "feedback": false})"), "song_with_rack"}};
    c.errors = {
        {"rack.port", "no such output, input or knob", "rack.get detail full"},
        {"rack.limit", "the rack or the plug-in takes no more cables",
         "remove a cable, or sum sources in a mixer module first"},
        {"rack.modulation", "the plug-in's parameter cannot be modulated",
         "fx.describe marks the ones that can"},
        {"env.exists", "the envelope that would carry the cable is off", "turn it on with env.set"},
        {"cable.exists", "the two ends are joined already", "cable.set"},
        {"cable.rack", "the ends are in different racks", "use In and Out modules"}};
    c.run = cableAdd;
    addChecked(registry, std::move(c));
}

Result<json::Value> cableRemove(const CableRemove& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    std::optional<Id> id;
    if (a.cable) {
        auto found = existing<model::Cable>(s, *a.cable, "/cable");
        if (!found) return std::move(found).error();
        id = *found;
    } else if (a.from && a.to) {
        for (const auto& cb : s.cables)
            if (cb.value->from.str() == *a.from && cb.value->to.str() == *a.to) id = cb.id;
        if (!id)
            return Error("cable.unknown", "no cable joins " + *a.from + " and " + *a.to, "/to",
                         "rack.get lists the rack's cables");
    } else {
        return Error("cable.remove", "give cable, or from and to", "",
                     "e.g. {\"cable\": \"cb_1\"}");
    }
    app(ctx).txn().remove<model::Cable>(*id);
    return json::Value::object();
}

void addCableRemove(cmd::Registry& registry) {
    auto c = rackCommand<CableRemove>("cable.remove", Kind::Edit,
                                      "Remove a cable, by id or by its two ends.");
    c.args = schema::object<CableRemove>("cable_remove_args")
                 .field("cable", &CableRemove::cable, idOf("cb", "Cable"))
                 .field("from", &CableRemove::from, endSchema())
                 .field("to", &CableRemove::to, endSchema())
                 .build();
    c.examples = {{"Unplug", j(R"({"cable": "cb_1"})"), j("{}"), "song_with_rack"},
                  {"Unplug by ends", j(R"({"from": "mo_3.out", "to": "mo_1.l"})"), j("{}"),
                   "song_with_rack"}};
    c.run = cableRemove;
    addChecked(registry, std::move(c));
}

Result<json::Value> cableSet(const CableSet& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto id = existing<model::Cable>(s, a.cable, "/cable");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkColor(a.color, "/color"));
    model::Cable cable = *s.cables.find(*id);
    if (a.amount) {
        if (!cable.amount)
            return Error("rack.port", "amount is a modulation cable's", "/amount",
                         a.cable + " reaches an input, not a knob");
        cable.amount = *a.amount;
    }
    if (a.color) cable.color = *a.color;
    app(ctx).txn().put<model::Cable>(*id, std::move(cable));
    return json::Value::object();
}

void addCableSet(cmd::Registry& registry) {
    auto c = rackCommand<CableSet>("cable.set", Kind::Edit,
                                   "Set a modulation cable's amount or a cable's colour.");
    c.args = schema::object<CableSet>("cable_set_args")
                 .field("cable", &CableSet::cable, idOf("cb", "Cable"))
                 .field("amount", &CableSet::amount)
                 .field("color", &CableSet::color)
                 .build();
    c.examples = {
        {"Colour it", j(R"({"cable": "cb_1", "color": "violet"})"), j("{}"), "song_with_rack"}};
    c.sets = cmd::Sets::Values;
    c.run = cableSet;
    addChecked(registry, std::move(c));
}
}  // namespace

void registerCableCommands(cmd::Registry& registry) {
    addCableAdd(registry);
    addCableRemove(registry);
    addCableSet(registry);
}

}  // namespace supple::engine
