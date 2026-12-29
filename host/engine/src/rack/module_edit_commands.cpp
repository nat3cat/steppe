// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The modules of a rack (rack.md#editing): finding types, and adding, removing,
// setting, copying and randomizing modules.
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>

#include "automation/modulation_target.h"
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "rack/module_catalog.h"
#include "rack/module_params.h"
#include "rack/rack_commands.h"
#include "supple/base/ascii.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/model/session_edits.h"

namespace supple::engine {
namespace {

using cmd::Context;
using cmd::Kind;
using model::Id;
namespace sd = script::detail;

auto notesSourceSchema() {
    return schema::Schema<std::string>(
        "notes_source",
        [](const json::Value& value, std::string& out, schema::DecodeCtx& ctx,
           const std::string& path) {
            const auto id = value.isString() ? Id::parse(value.asString()) : std::nullopt;
            if (!value.isString() ||
                (value.asString() != "none" && (!id || id->kind != model::Kind::Track))) {
                ctx.error("schema.type", "expected a Notes source track or none", path,
                          "use tr_N or none; null restores Home in module.set");
                return false;
            }
            out = value.asString();
            return true;
        },
        [](const std::string& value) { return json::Value(value); },
        j(R"({"oneOf":[{"type":"string","pattern":"^tr_[0-9]+$"},{"type":"string","enum":["none"]}]})"));
}

struct ModuleList {
    std::optional<std::string> query, tag;
};

struct ModuleDescribe {
    std::optional<std::string> type, module;
};

struct ModuleAdd {
    std::string rack;
    std::optional<std::string> type, label, preset;
    std::optional<double> x, y;
    std::optional<json::Value> params, presetParams;
    std::optional<std::string> source, device, plugin;
};

struct ModuleRef {
    std::string module;
};

struct ModuleSet {
    std::string module;
    std::optional<json::Value> params, presetParams;
    std::optional<std::string> label, preset;
    std::optional<double> x, y;
    std::optional<bool> bypass, sourceSends;
    schema::Clearable<std::string> source, device;
};

struct ModuleDuplicate {
    std::vector<std::string> modules;
    std::optional<double> dx, dy;
    std::optional<bool> cables;
};

struct ModuleRandomize {
    std::string module;
    std::optional<double> amount;
    std::optional<std::int64_t> seed;
};

Result<json::Value> moduleList(const ModuleList& a, Context& ctx) {
    const std::string query = a.query.value_or("");
    json::Value types = json::Value::array();
    for (const auto* entry : moduleCatalog(app(ctx)).list()) {
        const rack::ModuleType& t = *entry->type;
        json::Value tags = json::Value::array();
        std::string text = t.info().name + " " + t.id() + " " + t.info().description;
        bool tagged = !a.tag;
        for (const auto& tag : t.info().tags) {
            if (tag.empty()) continue;
            tags.push_back(tag);
            text += " " + tag;
            tagged |= a.tag && ascii::equalsIgnoreCase(*a.tag, tag);
        }
        if (!tagged || !ascii::containsIgnoreCase(text, query)) continue;
        types.push_back(json::Value::object({{"type", t.id()},
                                             {"name", t.info().name},
                                             {"tags", std::move(tags)},
                                             {"origin", std::string(rack::originName(t.origin()))},
                                             {"description", t.info().description}}));
    }
    return json::Value::object({{"types", std::move(types)}});
}

void addModuleList(cmd::Registry& registry) {
    auto c = rackCommand<ModuleList>(
        "module.list", Kind::Query,
        "Discover built-in and custom rack modules by name, type and tags.");
    c.exposure = cmd::Exposure::McpTool;
    c.mcpHint =
        "Search names, IDs, tags and descriptions with query. Use module.describe for ports "
        "and knobs.";
    c.description =
        "Host modules (Out, In, Notes, Transport) first, then stock, the user's library and "
        "the project's. query matches names, ids, tags and descriptions; tag one tag.";
    c.args = schema::object<ModuleList>("module_list_args")
                 .field("query", &ModuleList::query)
                 .field("tag", &ModuleList::tag)
                 .build();
    c.examples = {{"Find the VCA", j(R"({"query": "vca", "tag": "amplifier"})"),
                   j(R"({"types": [{"type": "com.suppleaudio.rack.vca", "name": "VCA",
                         "tags": ["amplifier", "utility"], "origin": "stock",
                         "description": "<any>"}]})"),
                   "empty"}};
    c.run = moduleList;
    addChecked(registry, std::move(c));
}

Result<json::Value> moduleDescribe(const ModuleDescribe& a, Context& ctx) {
    EngineApp& e = app(ctx);
    std::shared_ptr<const rack::ModuleType> type;
    if (a.module) {
        const model::Session s = e.view();
        auto id = existing<model::RackModule>(s, *a.module, "/module");
        if (!id) return std::move(id).error();
        type = typeOfModule(e, *s.modules.find(*id));
        if (!type)
            return Error("rack.unknown_type", "the type of " + *a.module + " is not installed",
                         "/module", "module.list shows what is");
    } else if (a.type) {
        auto t = moduleTypeOf(e, *a.type, "/type");
        if (!t) return std::move(t).error();
        type = *t;
    } else {
        return Error("module.describe", "give type or module", "", "e.g. {\"type\": \"vca\"}");
    }
    return describeModuleType(*type);
}

void addModuleDescribe(cmd::Registry& registry) {
    auto c = rackCommand<ModuleDescribe>(
        "module.describe", Kind::Query,
        "A module type's knobs, inputs and outputs, with units and help.");
    c.description =
        "type (an id or a short name, \"vca\") or module (a module's type). Knobs: key, "
        "name, kind (number, integer, choice, toggle), unit, min, max, default, choices "
        "(keys), group, help. Ports: key, name, signal (audio, pitch in octaves from C4, "
        "gate, cv -1..1, unipolar 0..1, phase 0..1), help, and an input's normal (its value "
        "with nothing connected). A cable into a knob moves it by amount per unit of "
        "signal: octaves for a frequency, the knob's own unit otherwise.";
    c.args = schema::object<ModuleDescribe>("module_describe_args")
                 .field("type", &ModuleDescribe::type)
                 .field("module", &ModuleDescribe::module, idOf("mo", "Module"))
                 .build();
    c.examples = {{"The VCA", j(R"({"type": "vca"})"),
                   j(R"({"type": "com.suppleaudio.rack.vca", "name": "VCA", "origin": "stock",
                         "vendor": "Supple Audio", "version": "1.0.0", "description": "<any>",
                         "tags": ["amplifier", "utility"], "width": "<any>", "height": "<any>",
                         "knobs": "<any>", "inputs": "<any>", "outputs": "<any>",
                         "presets": "<any>"})"),
                   "empty"}};
    c.run = moduleDescribe;
    addChecked(registry, std::move(c));
}

// A Notes module's source: a track, or none.
Status setSource(const model::Session& s, const std::optional<std::string>& source,
                 model::RackModule& m) {
    m.source.reset();
    m.sourceOff = source == "none";
    if (!source || m.sourceOff) return {};
    auto track = existing<model::Track>(s, *source, "/source");
    if (!track) return std::move(track).error();
    m.source = *track;
    return {};
}

// `m`'s knobs after a preset (every knob: its value, else the default) and
// `params` on top. The type may have another preset of the name when a branch
// is merged, so `presetParams` gets what this one had, or says it already.
Status setKnobs(EngineApp& e, model::RackModule& m, const std::optional<json::Value>& params,
                const std::optional<std::string>& preset,
                std::optional<json::Value>& presetParams) {
    if (!params && !preset) return {};
    const std::string fx = m.fx ? m.fx->str() : "";
    if (m.type == model::kPluginModule) {
        if (preset)
            return Error("rack.param", "a plugin module's knobs are its plug-in's", "/preset",
                         "use fx.set or fx.preset.load on " + (fx.empty() ? "its fx" : fx));
        auto own = pluginModuleParams(m.params, *params, "/params", fx);
        if (!own) return std::move(own).error();
        m.params = std::move(*own);
        return {};
    }
    const auto type = typeOfModule(e, m);
    if (!type)
        return Error("rack.unknown_type", "its type " + m.type + " is not installed",
                     params ? "/params" : "/preset", "module.list");
    if (preset) {
        if (!presetParams) {
            SUPPLE_TRY(e.history().unrecorded("what the preset sets"));
            auto values = engine::presetParams(*type, *preset, "/preset");
            if (!values) return std::move(values).error();
            presetParams = std::move(*values);
        }
        m.params = recordedPresetParams(*type, *presetParams);
    }
    if (params) {
        auto merged = mergeParams(*type, m.params, *params, "/params");
        if (!merged) return std::move(merged).error();
        m.params = std::move(*merged);
    }
    return {};
}

// Whether the rack has room for one more module of `type`.
Status checkRoom(const model::Session& s, Id rack, const std::string& type) {
    std::size_t modules = 0, same = 0;
    for (const auto& m : s.modules)
        if (m.value->rack == rack) {
            ++modules;
            same += m.value->type == type;
        }
    if (modules >= model::kMaxRackModules)
        return Error("rack.limit", "a rack holds at most 512 modules", "/rack",
                     "remove modules (module.remove) or use another rack");
    if (type == model::kOutModule && same >= model::kMaxRackOuts)
        return Error("rack.limit", "a rack holds at most 32 Out modules", "/type",
                     "mix into fewer Outs (a Mixer module)");
    if (type == model::kInModule && same >= model::kMaxRackIns)
        return Error("rack.limit", "a rack holds at most 32 In modules", "/type",
                     "send more tracks into one In");
    return {};
}

schema::Schema<json::Value> presetParamsSchema() {
    return schema::any().doc(
        "Recorded in history: the knobs that the preset set, which a merge takes instead of the "
        "preset.");
}

const schema::Schema<ModuleAdd>& moduleAddSchema() {
    static const auto value =
        schema::object<ModuleAdd>("module_add_args")
            .field("rack", &ModuleAdd::rack, idOf("rk", "Rack"))
            .field("type", &ModuleAdd::type)
            .field("label", &ModuleAdd::label)
            .field("preset", &ModuleAdd::preset, schema::string().minLength(1))
            .field("preset_params", &ModuleAdd::presetParams, presetParamsSchema())
            .field("x", &ModuleAdd::x, rackCoordinate())
            .field("y", &ModuleAdd::y, rackCoordinate())
            .field("params", &ModuleAdd::params)
            .field("source", &ModuleAdd::source, notesSourceSchema())
            .field("device", &ModuleAdd::device)
            .field("plugin", &ModuleAdd::plugin)
            .build();
    return value;
}

Result<json::Value> addModule(const ModuleAdd& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    auto rack = existing<model::Rack>(s, a.rack, "/rack");
    if (!rack) return std::move(rack).error();
    model::RackModule m;
    m.rack = *rack;
    ModuleAdd recorded = a;  // with ids for the names, which may mean something else later
    std::optional<model::PluginRef> plugin;
    // A plugin module: plugin, with no type or the plugin type.
    const bool pluginType = a.type && (*a.type == "plugin" || *a.type == model::kPluginModule);
    if (a.plugin ? a.type && !pluginType : !a.type || pluginType)
        return Error("command.invalid_args",
                     a.plugin ? "give a type or a plugin, not both"
                              : "a module needs a type, or a plug-in to host",
                     a.plugin || !a.type ? "/type" : "/plugin",
                     "give type (module.list) for a module, or plugin (a plugin.list id) "
                     "for a plug-in");
    if (a.plugin) {
        auto info = e.plugins().find(*a.plugin);
        if (!info)
            return Error("fx.unknown_plugin", "no plug-in " + *a.plugin, "/plugin",
                         "give a plug-in id from plugin.list");
        plugin = detail::pluginRef(*info);
        recorded.plugin = info->id;
        m.type = std::string(model::kPluginModule);
        m.version = "1.0.0";
    } else {
        auto type = moduleTypeOf(e, *a.type, "/type");
        if (!type) return std::move(type).error();
        m.type = (*type)->id();
        m.version = (*type)->info().version;
        recorded.type = m.type;
    }
    SUPPLE_TRY(checkRoom(s, *rack, m.type));
    if ((a.source || a.device) && m.type != model::kNotesModule)
        return Error("rack.param", "source and device are a Notes module's", "/source",
                     "add a Notes module (type notes) to play a track's MIDI");
    SUPPLE_TRY(setSource(s, a.source, m));
    m.device = a.device;
    m.label = a.label.value_or("");
    SUPPLE_TRY(setKnobs(e, m, a.params, a.preset, recorded.presetParams));
    ctx.setResolvedArgs(moduleAddSchema().encode(recorded));
    const auto place = freeRackPlace(e, s, *rack);
    m.x = a.x.value_or(place.first);
    m.y = a.y.value_or(place.second);
    model::EditTxn& t = e.txn();
    if (plugin) {
        model::FxInstance fx;
        fx.plugin = *plugin;
        m.fx = t.create(fx);
    }
    const Id id = t.create(m);
    const json::Value made = moduleJson(e, t.preview(), id, ModuleDetail::Full);
    json::Value result = json::Value::object();
    for (const char* k : {"module", "type", "x", "y", "width", "height", "inputs", "outputs",
                          "knobs", "fx", "plugin", "problem"})
        if (const auto* v = made.find(k)) result[k] = *v;
    return result;
}

void addModuleAdd(cmd::Registry& registry) {
    auto c = rackCommand<ModuleAdd>("module.add", Kind::Edit,
                                    "Add a module to a rack: a type with knob values.");
    c.description =
        "type: an id or a short name (\"vca\", \"notes\"; module.list). x, y: its top-left "
        "corner in the rack (default: right of the others). params: knob values by key in "
        "the knob's units (a choice by its key, a switch as a bool). Notes: source (the "
        "track whose MIDI it plays; default the rack's channel) and device (a live MIDI "
        "input it always plays; \"\" any). plugin (instead of type): a plug-in id "
        "(plugin.list) for a plugin module, which shows the plug-in's name and opens its "
        "editor; its ports are in_l, in_r, out_l, out_r and, for instruments, pitch, gate, "
        "velocity and pressure; key_l and key_r are its key (sidechain) input: a cable there "
        "keys a ducker or a gate; in_more, key_more and out_more carry what it has past the pair "
        "(a surround plug-in's third channel on, then its further outputs), one voice each; its "
        "one knob of its own is params.per_voice (each voice its "
        "own note: pitch glides, pressure and cables per voice). preset: a factory preset "
        "(module.describe), params on top. Returns its size and keys.";
    c.args = moduleAddSchema();
    c.examples = {
        {"A VCA, half open", j(R"({"rack": "rk_1", "type": "vca", "params": {"level": -6}})"),
         j(R"({"module": "mo_4", "type": "com.suppleaudio.rack.vca", "x": "<any>",
                         "y": 40.0, "width": "<any>", "height": "<any>",
                         "inputs": ["in", "cv"], "outputs": ["out", "rest", "factor"],
                         "knobs": ["level", "response"]})"),
         "song_with_rack"},
        {"An instrument plug-in, played by cables from Notes",
         j(R"({"rack": "rk_1", "plugin": "com.suppleaudio.test.sine"})"),
         j(R"({"module": "mo_4", "type": "com.suppleaudio.rack.plugin",
                         "x": "<any>", "y": "<any>", "width": "<any>", "height": "<any>",
                         "inputs": ["in_l", "in_r", "pitch", "gate", "velocity", "pressure",
                                    "in_more", "key_l", "key_r", "key_more"],
                         "outputs": ["out_l", "out_r", "out_more"], "knobs": [], "fx": "fx_1",
                         "plugin": "Test Sine"})"),
         "song_with_rack"}};
    c.errors = {{"rack.unknown_type", "no such module type", "module.list"},
                {"rack.param", "a knob or value the type does not have", "module.describe"},
                {"rack.limit", "too many modules", "remove modules first"}};
    c.run = addModule;
    addChecked(registry, std::move(c));
}

void addModuleRemove(cmd::Registry& registry) {
    auto c =
        rackCommand<ModuleRef>("module.remove", Kind::Edit, "Remove a module with its cables.");
    c.description =
        "Also its knob envelopes; an Out module's channels lose it as input; an In "
        "module's sends go; a plugin module's plug-in goes.";
    c.args = schema::object<ModuleRef>("module_ref")
                 .field("module", &ModuleRef::module, idOf("mo", "Module"))
                 .build();
    c.examples = {{"Remove the VCA", j(R"({"module": "mo_3"})"), j("{}"), "song_with_rack"}};
    c.run = [](const ModuleRef& a, Context& ctx) -> Result<json::Value> {
        const model::Session s = app(ctx).view();
        auto id = existing<model::RackModule>(s, a.module, "/module");
        if (!id) return std::move(id).error();
        model::removeModule(app(ctx).txn(), *id);
        return json::Value::object();
    };
    addChecked(registry, std::move(c));
}

// Tells the automation of the knobs that an edit gave a value (`given`), or that have another one.
void recordKnobs(Context& ctx, Id id, const model::RackModule& before, const json::Value* given) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    std::set<std::string> knobs;
    for (const auto& env : s.envelopes)
        if (env.value->target.object == id) knobs.insert(env.value->target.param);
    for (const std::string& knob : knobs) {
        const auto value = moduleKnobValue(*e.modules(), *s.modules.find(id), knob);
        if (value &&
            ((given && given->find(knob)) || value != moduleKnobValue(*e.modules(), before, knob)))
            recordMove(ctx, {id, knob}, *value);
    }
}

const schema::Schema<ModuleSet>& moduleSetSchema() {
    static const auto value =
        schema::object<ModuleSet>("module_set_args")
            .field("module", &ModuleSet::module, idOf("mo", "Module"))
            .field("params", &ModuleSet::params)
            .field("label", &ModuleSet::label)
            .field("preset", &ModuleSet::preset, schema::string().minLength(1))
            .field("preset_params", &ModuleSet::presetParams, presetParamsSchema())
            .field("x", &ModuleSet::x, rackCoordinate())
            .field("y", &ModuleSet::y, rackCoordinate())
            .field("bypass", &ModuleSet::bypass)
            .field("source", &ModuleSet::source, schema::clearable(notesSourceSchema()))
            .field("device", &ModuleSet::device, schema::clearable(schema::string()))
            .field("source_sends", &ModuleSet::sourceSends)
            .build();
    return value;
}

Result<json::Value> moduleSet(const ModuleSet& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    auto id = existing<model::RackModule>(s, a.module, "/module");
    if (!id) return std::move(id).error();
    model::RackModule m = *s.modules.find(*id);
    ModuleSet recorded = a;
    SUPPLE_TRY(setKnobs(e, m, a.params, a.preset, recorded.presetParams));
    if (a.preset) ctx.setResolvedArgs(moduleSetSchema().encode(recorded));
    if ((a.source || a.device || a.sourceSends) && m.type != model::kNotesModule)
        return Error("rack.param", "source, device and source_sends are a Notes module's",
                     a.source   ? "/source"
                     : a.device ? "/device"
                                : "/source_sends",
                     "only Notes modules play a track's MIDI");
    if (a.sourceSends) m.sourceSends = *a.sourceSends;
    if (a.source) SUPPLE_TRY(setSource(s, *a.source, m));
    if (a.device) m.device = *a.device;
    if (a.label) m.label = *a.label;
    if (a.x) m.x = *a.x;
    if (a.y) m.y = *a.y;
    if (a.bypass) m.bypass = *a.bypass;
    e.txn().put<model::RackModule>(*id, std::move(m));
    if (a.params || a.preset)
        recordKnobs(ctx, *id, *s.modules.find(*id), a.params ? &*a.params : nullptr);
    return json::Value::object();
}

void addModuleSet(cmd::Registry& registry) {
    auto c = rackCommand<ModuleSet>("module.set", Kind::Edit,
                                    "Set a module's knobs, label, place or bypass.");
    c.description =
        "params merge into its knobs (a number in the knob's unit, or text in it, \"80 %\" "
        "or \"1.2 kHz\"; a percent knob such as a Macro's runs 0 to 100; a number outside the "
        "knob's range is refused with params.out_of_range, never clamped; a choice by key; a "
        "default value is dropped from the file). A knob edit is heard at once, without a "
        "recompile, and is recorded where the knob's envelope is in a writing mode (env.set). "
        "Notes source/device accept null to clear them (source returns to the home "
        "track; device to none). source: none disables the track feed while keeping routes and "
        "device. source_sends: false stops it hearing MIDI sends into its source track (its "
        "own sends and device still play). bypass passes each input to the output of its kind. "
        "label "
        "names it "
        "(an Out module's label is what channels' input menus list). preset: a factory "
        "preset by name (module.describe lists them): every knob to it, then params on top.";
    c.args = moduleSetSchema();
    c.examples = {
        {"Turn the VCA down", j(R"({"module": "mo_3", "params": {"level": -12}})"), j("{}"),
         "song_with_rack"},
        {"Name the Out", j(R"({"module": "mo_1", "label": "Bells"})"), j("{}"), "song_with_rack"}};
    c.sets = cmd::Sets::Values;
    c.details = {"preset_params"};
    c.run = moduleSet;
    addChecked(registry, std::move(c));
}

Result<json::Value> moduleDuplicate(const ModuleDuplicate& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    std::vector<Id> ids;
    for (std::size_t k = 0; k < a.modules.size(); ++k) {
        const std::string path = "/modules/" + std::to_string(k);
        auto id = existing<model::RackModule>(s, a.modules[k], path);
        if (!id) return std::move(id).error();
        ids.push_back(*id);
    }
    if (ids.empty()) return Error("module.duplicate", "give modules", "/modules", "");
    double low = -1e300;
    for (Id id : ids) {
        const auto& m = *s.modules.find(id);
        low = std::max(low, m.y + moduleSize(typeOfModule(e, m).get()).second);
    }
    const double dx = a.dx.value_or(0.0);
    double dy = 0;
    if (a.dy)
        dy = *a.dy;
    else {
        double top = 1e300;
        for (Id id : ids) top = std::min(top, s.modules.find(id)->y);
        dy = low - top + 40;
    }
    model::EditTxn& t = e.txn();
    std::map<Id, Id> copies;  // modules and their plug-ins (cables reach both)
    json::Value made = json::Value::array(), cables = json::Value::array();
    for (Id id : ids) {
        model::RackModule m = *s.modules.find(id);
        m.x = std::clamp(m.x + dx, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
        m.y = std::clamp(m.y + dy, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
        if (m.fx) {
            const Id original = *m.fx;
            model::FxInstance fx = *s.fx.find(original);
            std::shared_ptr<const model::Blob> blob;
            SUPPLE_TRY(detail::captureLiveState(e, original, fx, blob));
            if (blob) t.putBlob(*fx.state, std::move(blob));
            m.fx = t.create(std::move(fx), original);
            copies[original] = *m.fx;
        }
        if (!m.label.empty() && m.type == model::kOutModule) m.label += " copy";
        copies[id] = t.create(m, id);
        made.push_back(copies[id].str());
    }
    json::Value envelopes = json::Value::array();
    std::set<const model::Envelope*> carried;
    if (a.cables.value_or(true))
        for (const auto& cb : s.cables) {
            auto from = copies.find(cb.value->from.object);
            auto to = copies.find(cb.value->to.object);
            if (from == copies.end() || to == copies.end()) continue;
            model::Cable copy = *cb.value;
            copy.from.object = from->second;
            copy.to.object = to->second;
            // What carries it into its plug-in's parameter is part of the cable.
            if (const auto* carrier = carrierOf(e, s, *cb.value);
                carrier && carried.insert(carrier).second) {
                model::Envelope envelope = *carrier;
                envelope.target.object = to->second;
                const auto found = std::ranges::find_if(
                    s.envelopes, [&](const auto& lane) { return lane.value.get() == carrier; });
                envelopes.push_back(t.create(std::move(envelope), (*found).id).str());
            }
            cables.push_back(t.create(copy, cb.id).str());
        }
    auto out = json::Value::object({{"modules", std::move(made)}, {"cables", std::move(cables)}});
    if (envelopes.size() > 0) out["envelopes"] = std::move(envelopes);
    return out;
}

void addModuleDuplicate(cmd::Registry& registry) {
    auto c = rackCommand<ModuleDuplicate>("module.duplicate", Kind::Edit,
                                          "Duplicate modules, with the cables between them.");
    c.description =
        "The copies sit dx, dy from the originals (default 0, 40 below the lowest). "
        "cables (default true): cables among the given modules are copied too. Plugin "
        "modules copy their plug-in with its state, and a cable into a plug-in's parameter the "
        "envelope that carries it (envelopes).";
    c.args = schema::object<ModuleDuplicate>("module_duplicate_args")
                 .field("modules", &ModuleDuplicate::modules, schema::arrayOf(idOf("mo", "Module")))
                 .field("dx", &ModuleDuplicate::dx, rackCoordinate())
                 .field("dy", &ModuleDuplicate::dy, rackCoordinate())
                 .field("cables", &ModuleDuplicate::cables)
                 .build();
    c.examples = {{"Copy the VCA", j(R"({"modules": ["mo_3"]})"),
                   j(R"({"modules": ["mo_4"], "cables": []})"), "song_with_rack"}};
    c.run = moduleDuplicate;
    addChecked(registry, std::move(c));
}

void addModuleRandomize(cmd::Registry& registry) {
    auto c = rackCommand<ModuleRandomize>("module.randomize", Kind::Edit,
                                          "Move a module's knobs at random, by an amount.");
    c.description =
        "amount 0..1 (default 0.25): how far each knob may move, as a share of its range "
        "(choices change with that probability); switches stay. seed makes it repeatable. "
        "Returns the knobs it set.";
    c.args = schema::object<ModuleRandomize>("module_randomize_args")
                 .field("module", &ModuleRandomize::module, idOf("mo", "Module"))
                 .field("amount", &ModuleRandomize::amount, schema::number().range(0, 1))
                 .field("seed", &ModuleRandomize::seed)
                 .build();
    c.examples = {{"Nudge the VCA", j(R"({"module": "mo_3", "seed": 7})"),
                   j(R"({"params": "<any>"})"), "song_with_rack"}};
    c.run = [args = c.args](const ModuleRandomize& a, Context& ctx) -> Result<json::Value> {
        EngineApp& e = app(ctx);
        const model::Session s = e.view();
        auto id = existing<model::RackModule>(s, a.module, "/module");
        if (!id) return std::move(id).error();
        const model::RackModule& m = *s.modules.find(*id);
        const auto type = typeOfModule(e, m);
        if (!type)
            return Error(m.fx ? "rack.param" : "rack.unknown_type", "its knobs are not known",
                         "/module",
                         m.fx ? "a plugin module's knobs are its plug-in's" : "module.list");
        // An older build drew for the knobs that the type had then.
        if (const auto* step = e.history().merged(); !a.seed || (step && step->minor))
            SUPPLE_TRY(e.history().unrecorded("what was drawn"));
        const double amount = a.amount.value_or(0.25);
        // The seed is recorded, so a replay on another branch gives the same
        // knobs; the standard's distributions differ between platforms.
        ModuleRandomize seeded = a;
        if (!a.seed) {
            seeded.seed = static_cast<std::int64_t>(s.version * 1315423911u + id->n);
            ctx.setResolvedArgs(args.encode(seeded));
        }
        std::mt19937_64 rng(static_cast<std::uint64_t>(*seeded.seed));
        const auto unit = [&] { return static_cast<double>(rng() >> 11) * 0x1p-53; };
        json::Value given = json::Value::object();
        for (const auto& p : type->params()) {
            if (p.output || p.hidden || p.kind == sd::ParamModel::Kind::Toggle) continue;
            const double now = moduleParamValue(p, m.params.find(p.key));
            if (p.kind == sd::ParamModel::Kind::Choice) {
                if (unit() < amount && p.choices.size() > 1) {
                    const auto k = static_cast<std::size_t>(unit() * double(p.choices.size()));
                    given[p.key] = sd::choiceKey(p, std::min(k, p.choices.size() - 1));
                }
                continue;
            }
            double v = now + (unit() * 2 - 1) * amount * (p.max - p.min);
            v = std::clamp(v, p.min, p.max);
            if (p.kind == sd::ParamModel::Kind::Integer) v = std::round(v);
            given[p.key] = v;
        }
        auto params = mergeParams(*type, m.params, given, "/params");
        if (!params) return std::move(params).error();
        e.txn().modify<model::RackModule>(*id, [&](model::RackModule& x) { x.params = *params; });
        recordKnobs(ctx, *id, m, nullptr);
        return json::Value::object({{"params", *params}});
    };
    addChecked(registry, std::move(c));
}
}  // namespace

json::Value moduleJson(EngineApp& a, const model::Session& s, Id id, ModuleDetail detail) {
    const model::RackModule& m = *s.modules.find(id);
    const auto type = typeOfModule(a, m);
    auto e = json::Value::object();
    if (detail == ModuleDetail::Graph) {
        e["id"] = id.str();
        constexpr std::string_view stock = "com.suppleaudio.rack.";
        e["type"] = m.type.starts_with(stock) ? m.type.substr(stock.size()) : m.type;
        // An ASCII alias alone would discard a musician's non-ASCII label.
        if (std::any_of(m.label.begin(), m.label.end(), [](unsigned char c) { return c >= 128; }))
            e["label"] = m.label;
    } else {
        e["module"] = id.str();
        e["type"] = m.type;
        e["name"] = type ? type->info().name : m.type;
        const std::string label = model::moduleLabel(s, id);
        if (!label.empty()) e["label"] = label;
        e["x"] = m.x;
        e["y"] = m.y;
        const auto [w, h] = moduleSize(type.get());
        e["width"] = w;
        e["height"] = h;
    }
    if (m.params.isObject() && m.params.size()) e["params"] = m.params;
    if (m.bypass) e["bypass"] = true;
    if (m.sourceOff)
        e["source"] = "none";
    else if (m.source)
        e["source"] = m.source->str();
    if (!m.sourceSends) e["source_sends"] = false;
    if (m.device) e["device"] = *m.device;
    if (m.fx) {
        e["fx"] = m.fx->str();
        if (const model::FxInstance* fx = s.fx.find(*m.fx)) {
            e["plugin"] = fx->plugin.name;
            // What fx.set says of it, which has the same effect as the module's own bypass.
            if (fx->offline) e["plugin_offline"] = true;
            if (model::staysBypassed(s, *m.fx)) e["plugin_bypassed"] = true;
        }
    }
    if (!type) e["problem"] = "its type " + m.type + " is not installed: it is silent";
    if (detail == ModuleDetail::Full && type) {
        json::Value ins = json::Value::array(), outs = json::Value::array(),
                    knobs = json::Value::array();
        for (int k : type->inputs()) ins.push_back(type->ports()[static_cast<std::size_t>(k)].key);
        for (int k : type->outputs())
            outs.push_back(type->ports()[static_cast<std::size_t>(k)].key);
        for (const auto& p : type->params())
            if (!p.output && !p.hidden) knobs.push_back(p.key);
        e["inputs"] = std::move(ins);
        e["outputs"] = std::move(outs);
        e["knobs"] = std::move(knobs);
    }
    return e;
}

void registerModuleEditCommands(cmd::Registry& registry) {
    addModuleList(registry);
    addModuleDescribe(registry);
    addModuleAdd(registry);
    addModuleRemove(registry);
    addModuleSet(registry);
    addModuleDuplicate(registry);
    addModuleRandomize(registry);
}

}  // namespace supple::engine
