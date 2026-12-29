// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whole patches in one edit: rack.patch builds named modules and cables,
// rack.arrange lays a rack out by signal flow (rack.md#editing).
#include <algorithm>
#include <map>
#include <optional>
#include <set>

#include "commands/command_helpers.h"
#include "rack/module_catalog.h"
#include "rack/module_params.h"
#include "rack/rack_align.h"
#include "rack/rack_commands.h"
#include "rack/rack_layout.h"
#include "supple/base/ascii.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/json/pointer.h"

namespace supple::engine {
namespace {

using cmd::Context;
using cmd::Kind;
using model::Id;

// ---------------------------------------------------------------- rack.arrange
struct ArrangeArgs {
    std::string rack;
    std::optional<std::vector<std::string>> modules;
    std::optional<double> x, y;
};

Result<std::vector<Id>> modulesToArrange(const model::Session& s, Id rack, const ArrangeArgs& a) {
    std::vector<Id> ids;
    for (std::size_t k = 0; a.modules && k < a.modules->size(); ++k) {
        const auto id = Id::parse((*a.modules)[k]);
        const model::RackModule* m = id ? s.modules.find(*id) : nullptr;
        if (!m || m->rack != rack)
            return Error("rack.module", (*a.modules)[k] + " is not a module of " + a.rack,
                         "/modules/" + std::to_string(k), "rack.get lists the rack's modules");
        if (std::find(ids.begin(), ids.end(), *id) == ids.end()) ids.push_back(*id);
    }
    if (!a.modules)
        for (const auto& m : s.modules)
            if (m.value->rack == rack) ids.push_back(m.id);
    return ids;
}

Result<json::Value> arrangeRack(const ArrangeArgs& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    auto rack = existing<model::Rack>(s, a.rack, "/rack");
    if (!rack) return std::move(rack).error();
    auto ids = modulesToArrange(s, *rack, a);
    if (!ids) return std::move(ids).error();
    std::vector<LayoutBox> boxes;
    std::map<Id, int> index;  // by a module's id and its plug-in's
    double left = 0, top = 0;
    for (Id id : *ids) {
        const model::RackModule& m = *s.modules.find(id);
        const auto [w, h] = moduleSize(typeOfModule(e, m).get());
        left = boxes.empty() ? m.x : std::min(left, m.x);
        top = boxes.empty() ? m.y : std::min(top, m.y);
        index[id] = static_cast<int>(boxes.size());
        if (m.fx) index[*m.fx] = index[id];
        boxes.push_back({w, h});
    }
    std::vector<std::pair<int, int>> edges;
    for (const auto& cable : s.cables) {
        const auto from = index.find(cable.value->from.object);
        const auto to = index.find(cable.value->to.object);
        if (from != index.end() && to != index.end()) edges.emplace_back(from->second, to->second);
    }
    const auto places = layoutBoxes(boxes, edges, a.x.value_or(left), a.y.value_or(top));
    json::Value moved = json::Value::object();
    for (std::size_t k = 0; k < ids->size(); ++k) {
        const double x = clampPlace(places[k].first), y = clampPlace(places[k].second);
        const Id id = (*ids)[k];
        moved[id.str()] = json::Value::object({{"x", x}, {"y", y}});
        const model::RackModule& m = *s.modules.find(id);
        if (x == m.x && y == m.y) continue;
        e.txn().modify<model::RackModule>(id, [&](model::RackModule& to) {
            to.x = x;
            to.y = y;
        });
    }
    return json::Value::object({{"modules", std::move(moved)}});
}

void addRackArrange(cmd::Registry& registry) {
    auto c = rackCommand<ArrangeArgs>("rack.arrange", Kind::Edit,
                                      "Lay out a rack's modules by signal flow.");
    c.description =
        "Moves the modules (default all the rack's) as rack.patch lays out new ones: left to "
        "right by signal flow along their cables, ordered within columns so cables cross less, "
        "wrapped to about a window's shape. From x, y (default the modules' top-left corner). "
        "One undo step; returns the new places.";
    c.args = schema::object<ArrangeArgs>("rack_arrange_args")
                 .field("rack", &ArrangeArgs::rack, idOf("rk", "Rack"))
                 .field("modules", &ArrangeArgs::modules, schema::arrayOf(idOf("mo", "Module")))
                 .field("x", &ArrangeArgs::x, rackCoordinate())
                 .field("y", &ArrangeArgs::y, rackCoordinate())
                 .build();
    c.examples = {{"Tidy up a rack", j(R"({"rack": "rk_1"})"),
                   j(R"({"modules": {"mo_1": {"x": 328, "y": 138},
                   "mo_2": {"x": 40, "y": 40}, "mo_3": {"x": 184, "y": 92}}})"),
                   "song_with_rack"}};
    c.errors = {{"rack.module", "a module that is not in the rack", "name modules of this rack"}};
    c.sets = cmd::Sets::Together;
    c.run = arrangeRack;
    addChecked(registry, std::move(c));
}

// ---------------------------------------------------------------- rack.patch
struct PatchArgs {
    std::string rack;
    json::Value modules = json::Value::object();
    std::optional<std::vector<json::Value>> cables;
    std::optional<double> x, y;
};

const schema::Schema<PatchArgs>& patchSchema() {
    static const auto value = schema::object<PatchArgs>("rack_patch_args")
                                  .field("rack", &PatchArgs::rack, idOf("rk", "Rack"))
                                  .field("modules", &PatchArgs::modules)
                                  .field("cables", &PatchArgs::cables)
                                  .field("x", &PatchArgs::x, rackCoordinate())
                                  .field("y", &PatchArgs::y, rackCoordinate())
                                  .build();
    return value;
}

bool validLocalName(const std::string& name) {
    if (name.empty() || name.size() > 32 || name[0] < 'a' || name[0] > 'z') return false;
    const bool characters = std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
    return characters && !Id::parse(name);  // "mo_3" names a module already there
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// "bass_env2" as words: "bass", "env", "2".
std::vector<std::string> wordsOf(const std::string& name) {
    std::vector<std::string> words(1);
    for (char c : name) {
        std::string& word = words.back();
        if (c == '_') {
            if (!word.empty()) words.emplace_back();
            continue;
        }
        if (isDigit(c) && !word.empty() && !isDigit(word.back()))
            words.emplace_back(1, c);
        else
            word += c;
    }
    if (words.back().empty()) words.pop_back();
    return words;
}

// The label a patch's name gives its module (rack.md#editing): none when the name
// is the type's ("vco"), the type's name and a number for the type's with a
// number ("vco2", "vco_2": "VCO 2"), else the name made readable ("bass_env":
// "Bass env", "osc1": "Osc 1"), a word that is a type's key spelled as that
// type's name ("lfo": "LFO").
std::string labelFromName(const rack::Catalog& catalog, const std::string& name,
                          const rack::ModuleType* type) {
    if (type) {
        const std::string key = moduleKey(*type);
        if (name == key) return {};
        if (name.starts_with(key)) {
            std::string rest = name.substr(key.size());
            if (rest[0] == '_') rest.erase(0, 1);
            if (!rest.empty() && std::all_of(rest.begin(), rest.end(), isDigit))
                return type->info().name + " " + rest;
        }
    }
    std::string out;
    for (std::string& word : wordsOf(name)) {
        if (const auto* e = findModuleType(catalog, word); e && moduleKey(*e->type) == word)
            if (const std::string& spelled = e->type->info().name; ascii::lower(spelled) == word)
                word = spelled;
        if (out.empty()) word[0] = ascii::upper(word[0]);
        out += (out.empty() ? "" : " ") + word;
    }
    return out;
}

// Modules go through module.add and cables through cable.add, so a patch is
// checked, and refused, as they are.
class PatchBuilder {
  public:
    PatchBuilder(const PatchArgs& args, Context& ctx)
        : args_(args), ctx_(ctx), app_(app(ctx)), s_(app_.view()) {}

    Result<json::Value> run() {
        auto rack = existing<model::Rack>(s_, args_.rack, "/rack");
        if (!rack) return std::move(rack).error();
        SUPPLE_TRY(readModules());
        SUPPLE_TRY(readCables());
        place(*rack);
        auto modules = addModules();
        if (!modules) return modules;
        auto cables = addCables();
        if (!cables) return cables;
        ctx_.setResolvedArgs(recorded());
        warnApart(ctx_, s_, *rack);
        auto out =
            json::Value::object({{"modules", std::move(*modules)}, {"cables", std::move(*cables)}});
        if (envelopes_.size() > 0) out["envelopes"] = std::move(envelopes_);
        return out;
    }

  private:
    struct Module {
        std::string name;
        json::Value spec;
        std::shared_ptr<const rack::ModuleType> type;  // null: module.add refuses it
        std::optional<std::pair<double, double>> place;
        std::string id, fx;  // once added
    };
    struct End {
        std::string name, key;
    };
    struct Wire {
        End from, to;
        std::optional<double> amount;
        std::optional<std::string> color;
    };

    Module* find(const std::string& name) {
        const auto it = std::find_if(modules_.begin(), modules_.end(),
                                     [&](const Module& m) { return m.name == name; });
        return it == modules_.end() ? nullptr : &*it;
    }

    Status readModules() {
        static const std::set<std::string> fields = {"type",          "plugin", "params", "preset",
                                                     "preset_params", "label",  "x",      "y",
                                                     "source",        "device"};
        if (!args_.modules.isObject())
            return Error("rack.patch", "modules is an object of modules by name", "/modules",
                         "{\"osc\": {\"type\": \"vco\"}}");
        for (const auto& m : args_.modules.asObject()) {
            const std::string at = json::pointerJoin("/modules", m.key);
            if (!validLocalName(m.key))
                return Error("rack.patch", "\"" + m.key + "\" is not a module name", at,
                             "use 1-32 lower-case letters, digits or '_', starting with a "
                             "letter, not an id: \"osc\", \"env_2\"");
            if (!m.value.isObject())
                return Error("rack.patch", m.key + " is not an object", at,
                             "{\"type\": \"vco\", \"params\": {...}}");
            for (const auto& f : m.value.asObject())
                if (!fields.contains(f.key))
                    return Error("rack.patch", m.key + " has no field " + f.key,
                                 json::pointerJoin(at, f.key),
                                 "fields: type or plugin, params, preset, label, x, y, source, "
                                 "device");
            Module module;
            module.name = m.key;
            module.spec = m.value;
            const json::Value* type = m.value.find("type");
            if (m.value.find("plugin"))
                module.type = pluginModuleType();
            else if (type && type->isString())
                if (const auto* entry = findModuleType(moduleCatalog(app_), type->asString()))
                    module.type = entry->type;
            SUPPLE_TRY(resolveNames(module));
            modules_.push_back(std::move(module));
        }
        if (modules_.empty())
            return Error("rack.patch", "no modules", "/modules", "name at least one module");
        return {};
    }

    // A type, a plug-in or a preset may be another under its name when a branch is merged, so the
    // step records which it was. module.add refuses what isn't there.
    Status resolveNames(Module& m) const {
        const json::Value *plugin = m.spec.find("plugin"), *preset = m.spec.find("preset");
        if (plugin && plugin->isString()) {
            if (const auto info = app_.plugins().find(plugin->asString()))
                m.spec["plugin"] = info->id;
        } else if (m.type) {
            m.spec["type"] = m.type->id();
            if (preset && preset->isString() && !m.spec.find("preset_params")) {
                SUPPLE_TRY(app_.history().unrecorded("what the preset sets"));
                if (auto values = presetParams(*m.type, preset->asString(), ""))
                    m.spec["preset_params"] = std::move(*values);
            }
        }
        return okStatus();
    }

    // The arguments with those names resolved.
    json::Value recorded() const {
        PatchArgs args = args_;
        for (const Module& m : modules_) args.modules[m.name] = m.spec;
        return patchSchema().encode(args);
    }

    static std::optional<End> readEnd(const json::Value* v) {
        if (!v || !v->isString()) return std::nullopt;
        const std::string& text = v->asString();
        const auto dot = text.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 == text.size()) return std::nullopt;
        return End{text.substr(0, dot), text.substr(dot + 1)};
    }

    Status readCables() {
        for (std::size_t k = 0; args_.cables && k < args_.cables->size(); ++k) {
            auto wire = readCable((*args_.cables)[k], "/cables/" + std::to_string(k));
            if (!wire) return std::move(wire).error();
            wires_.push_back(std::move(*wire));
        }
        return {};
    }

    // [from, to, amount?, color?] or an object of the same.
    Result<Wire> readCable(const json::Value& entry, const std::string& at) {
        const auto part = [&](std::size_t k, const char* key) -> const json::Value* {
            if (!entry.isArray()) return entry.isObject() ? entry.find(key) : nullptr;
            return k < entry.size() && entry.size() <= 4 ? &entry.asArray()[k] : nullptr;
        };
        const auto from = readEnd(part(0, "from")), to = readEnd(part(1, "to"));
        if (!from || !to)
            return Error("rack.patch", "a cable is [from, to, amount?] or {from, to, ...}", at,
                         "ends are \"name.port\": [\"osc.saw\", \"amp.in\"]");
        Wire wire{*from, *to, {}, {}};
        if (const auto* amount = part(2, "amount"); amount && !amount->isNull()) {
            if (!amount->isNumber())
                return Error("rack.patch", "amount is a number", at + "/amount",
                             "the knob's movement at a signal of 1");
            wire.amount = amount->asDouble();
        }
        if (const auto* color = part(3, "color"); color && !color->isNull()) {
            if (!color->isString())
                return Error("rack.patch", "color is a string", at + "/color",
                             "a track colour or \"#rrggbb\"");
            wire.color = color->asString();
        }
        for (const End* end : {&wire.from, &wire.to})
            if (!find(end->name) && !Id::parse(end->name))
                return Error("rack.patch", "no module named " + end->name, at,
                             "name a module of this patch or give a module's id (mo_N)");
        return wire;
    }

    // Lays out the modules without a place of their own.
    void place(Id rack) {
        std::vector<Module*> free;
        std::vector<LayoutBox> boxes;
        std::map<std::string, int> index;
        for (Module& m : modules_) {
            if (m.spec.find("x") && m.spec.find("y")) continue;
            const auto [width, height] = moduleSize(m.type.get());
            index[m.name] = static_cast<int>(free.size());
            free.push_back(&m);
            boxes.push_back({width, height});
        }
        std::vector<std::pair<int, int>> edges;
        for (const Wire& w : wires_) {
            const auto from = index.find(w.from.name), to = index.find(w.to.name);
            if (from != index.end() && to != index.end())
                edges.emplace_back(from->second, to->second);
        }
        const auto corner = freeRackPlace(app_, s_, rack);
        const auto places = layoutBoxes(boxes, edges, args_.x.value_or(corner.first),
                                        args_.y.value_or(corner.second));
        for (std::size_t k = 0; k < free.size(); ++k) free[k]->place = places[k];
    }

    Result<json::Value> addModules() {
        json::Value ids = json::Value::object();
        for (Module& m : modules_) {
            json::Value args = m.spec;
            args["rack"] = args_.rack;
            if (m.place && !m.spec.find("x")) args["x"] = clampPlace(m.place->first);
            if (m.place && !m.spec.find("y")) args["y"] = clampPlace(m.place->second);
            if (!m.spec.find("label") && !m.spec.find("plugin"))
                if (auto label = labelFromName(moduleCatalog(app_), m.name, m.type.get());
                    !label.empty())
                    args["label"] = std::move(label);
            auto added = invokeCommand("module.add", std::move(args), ctx_,
                                       json::pointerJoin("/modules", m.name));
            if (!added) return added;
            m.id = (*added)["module"].asString();
            if (const auto* fx = added->find("fx")) m.fx = fx->asString();
            ids[m.name] = m.id;
        }
        return ids;
    }

    // An end of a new module by its id: a plugin module's knobs are its plug-in's.
    std::string endText(const End& end, bool to) {
        const Module* m = find(end.name);
        if (!m) return end.name + "." + end.key;
        const bool knob = to && !m->fx.empty() && pluginModuleType()->input(end.key) < 0;
        return (knob ? m->fx : m->id) + "." + end.key;
    }

    Result<json::Value> addCables() {
        json::Value cables = json::Value::array();
        for (const Wire& w : wires_) {
            auto args = json::Value::object(
                {{"from", endText(w.from, false)}, {"to", endText(w.to, true)}});
            if (w.amount) args["amount"] = *w.amount;
            if (w.color) args["color"] = *w.color;
            auto added = invokeCommand("cable.add", std::move(args), ctx_,
                                       "/cables/" + std::to_string(cables.size()));
            if (!added) return added;
            cables.push_back((*added)["cable"].asString());
            if (const auto* envelope = added->find("envelope")) envelopes_.push_back(*envelope);
        }
        return cables;
    }

    const PatchArgs& args_;
    Context& ctx_;
    EngineApp& app_;
    const model::Session s_;
    std::vector<Module> modules_;
    std::vector<Wire> wires_;
    json::Value envelopes_ = json::Value::array();  // made to carry cables (cable.add)
};

void addRackPatch(cmd::Registry& registry) {
    auto c = rackCommand<PatchArgs>(
        "rack.patch", Kind::Edit,
        "Build a modular rack patch with named modules and cables in one edit.");
    c.exposure = cmd::Exposure::McpTool;
    c.mcpHint =
        "Use rack.add for a new rack. If mo_1 is its Out, try modules {\"osc\":{\"type\":\"vco\"}} "
        "and cables "
        "[[\"osc.saw\",\"mo_1.l\"]].";
    c.description =
        "modules: {name: {type | plugin, params?, preset?, label?, x?, y?, source?, device?}} as "
        "module.add takes them; a name is lower-case letters, digits and '_'. cables: [{from, "
        "to, amount?, color?}] or [from, to, amount?], an end \"name.port\" or \"name.knob\" "
        "(a plugin module's knob is its plug-in's: \"synth.cutoff\"), or an existing module's "
        "\"mo_N.port\" (the rack's Out from rack.add). Modules without x, y are laid out left "
        "to right by signal flow from x, y (default right of the rack's modules), as "
        "rack.arrange does. A name labels its module unless label is given: \"kick\" is "
        "Kick, \"vco2\" is VCO 2, a type's own key (\"vco\") none. Everything is checked as "
        "module.add and cable.add check it; one error changes nothing. Returns the ids by name, "
        "and envelopes, those cable.add made. Warns as cable.add does (rack.apart), of the whole "
        "patch.";
    c.args = patchSchema();
    c.examples = {{"A tremolo into the Out",
                   j(R"({"rack": "rk_1", "modules": {"osc": {"type": "vco"},
               "lfo": {"type": "lfo", "params": {"rate": 5}}, "amp": {"type": "vca"}},
               "cables": [["osc.saw", "amp.in"], ["lfo.out", "amp.level", 6],
                          {"from": "amp.out", "to": "mo_1.l"}]})"),
                   j(R"({"modules": {"osc": "mo_4", "lfo": "mo_5", "amp": "mo_6"},
               "cables": ["cb_2", "cb_3", "cb_4"]})"),
                   "song_with_rack"}};
    c.errors = {{"rack.patch", "a name, an end or a field the patch cannot use",
                 "names: lower-case letters, digits and '_'; ends: name.port"}};
    c.run = [](const PatchArgs& a, Context& ctx) { return PatchBuilder(a, ctx).run(); };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerRackPatchCommands(cmd::Registry& registry) {
    addRackArrange(registry);
    addRackPatch(registry);
}

}  // namespace supple::engine
