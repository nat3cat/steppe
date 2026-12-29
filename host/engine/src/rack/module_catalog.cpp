// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/module_catalog.h"

#include <algorithm>

#include "rack/rack_pool.h"
#include "supple/base/ascii.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"

namespace supple::engine {
namespace sd = script::detail;

std::string moduleKey(const rack::ModuleType& t) { return t.id().substr(t.id().rfind('.') + 1); }

const rack::Catalog& moduleCatalog(EngineApp& a) { return *a.instances().racks().catalog(); }

const rack::Catalog::Entry* findModuleType(const rack::Catalog& c, std::string_view name) {
    if (const auto* e = c.find(name)) return e;
    if (name == "notes_out") return c.find(model::kNotesOutModule);
    if (name == "mod_out") return c.find(model::kModOutModule);
    const std::string stock = "com.suppleaudio.rack." + std::string(name);
    if (const auto* e = c.find(stock)) return e;
    const std::string lower = ascii::lower(name);
    const rack::Catalog::Entry* found = nullptr;
    for (const auto* e : c.list()) {
        if (ascii::equalsIgnoreCase(e->type->info().name, name) || moduleKey(*e->type) == lower) {
            if (found) return nullptr;  // ambiguous
            found = e;
        }
    }
    return found;
}

Result<std::shared_ptr<const rack::ModuleType>> moduleTypeOf(EngineApp& a, std::string_view name,
                                                             const char* path) {
    if (const auto* e = findModuleType(moduleCatalog(a), name)) return e->type;
    std::string names;
    int n = 0;
    for (const auto* e : moduleCatalog(a).list()) {
        if (n++ == 12) {
            names += ", …";
            break;
        }
        names += (names.empty() ? "" : ", ") + moduleKey(*e->type);
    }
    return Error("rack.unknown_type", "no module type " + std::string(name), path,
                 "types: " + names + " (module.list)");
}

std::shared_ptr<const rack::ModuleType> typeOfModule(EngineApp& a, const model::RackModule& m) {
    const auto* e = moduleCatalog(a).find(m.type);
    return e ? e->type : nullptr;
}

std::string moduleKeys(const rack::ModuleType& t, bool inputs, bool outputs, bool params) {
    std::string out;
    auto add = [&](const std::string& k) { out += (out.empty() ? "" : ", ") + k; };
    if (inputs)
        for (int k : t.inputs()) add(t.ports()[static_cast<std::size_t>(k)].key);
    if (outputs)
        for (int k : t.outputs()) add(t.ports()[static_cast<std::size_t>(k)].key);
    if (params)
        for (const auto& p : t.params())
            if (!p.output && !p.hidden) add(p.key);
    return out.empty() ? "none" : out;
}

std::pair<double, double> moduleSize(const rack::ModuleType* t) {
    if (!t) return {120, 120};
    return {t->layout().width, t->layout().height};
}

double clampPlace(double v) {
    return std::clamp(v, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
}

std::pair<double, double> freeRackPlace(EngineApp& a, const model::Session& s, model::Id rack) {
    double right = 0;
    bool any = false;
    for (const auto& e : s.modules) {
        if (e.value->rack != rack) continue;
        const auto type = typeOfModule(a, *e.value);
        right = std::max(right, e.value->x + moduleSize(type.get()).first);
        any = true;
    }
    return {any ? right + 16 : 40, 40};
}

namespace {
std::string_view signalName(sd::PortModel::Signal s) {
    switch (s) {
        case sd::PortModel::Signal::Audio:
            return "audio";
        case sd::PortModel::Signal::Pitch:
            return "pitch";
        case sd::PortModel::Signal::Gate:
            return "gate";
        case sd::PortModel::Signal::Cv:
            return "cv";
        case sd::PortModel::Signal::Unipolar:
            return "unipolar";
        case sd::PortModel::Signal::Phase:
            return "phase";
    }
    return "audio";
}

std::string_view kindName(sd::ParamModel::Kind k) {
    using K = sd::ParamModel::Kind;
    return k == K::Choice    ? "choice"
           : k == K::Toggle  ? "toggle"
           : k == K::Integer ? "integer"
                             : "number";
}
}  // namespace

json::Value describeModuleType(const rack::ModuleType& t) {
    auto out = json::Value::object({{"type", t.id()},
                                    {"name", t.info().name},
                                    {"origin", std::string(rack::originName(t.origin()))},
                                    {"vendor", t.info().vendor},
                                    {"version", t.info().version},
                                    {"description", t.info().description}});
    if (!t.path().empty()) out["path"] = t.path();
    if (t.code() && !t.code()->factoryPatches().empty()) {
        json::Value presets = json::Value::array();
        for (const auto& patch : t.code()->factoryPatches()) presets.push_back(patch.name);
        out["presets"] = std::move(presets);
    }
    json::Value tags = json::Value::array();
    for (const auto& tag : t.info().tags)
        if (!tag.empty()) tags.push_back(tag);
    out["tags"] = std::move(tags);
    out["width"] = t.layout().width;
    out["height"] = t.layout().height;
    json::Value knobs = json::Value::array();
    for (const auto& p : t.params()) {
        if (p.output || p.hidden) continue;
        auto k = json::Value::object(
            {{"key", p.key}, {"name", p.name}, {"kind", std::string(kindName(p.kind))}});
        if (const auto unit = p.unitName(); !unit.empty()) k["unit"] = std::string(unit);
        if (p.kind != sd::ParamModel::Kind::Choice && p.kind != sd::ParamModel::Kind::Toggle) {
            k["min"] = p.min;
            k["max"] = p.max;
        }
        k["default"] = moduleParamJson(p, p.def);
        if (p.kind == sd::ParamModel::Kind::Choice) {
            json::Value choices = json::Value::array();
            for (std::size_t i = 0; i < p.choices.size(); ++i)
                choices.push_back(sd::choiceKey(p, i));
            k["choices"] = std::move(choices);
        }
        if (!p.group.empty()) k["group"] = p.group;
        if (!p.description.empty()) k["help"] = p.description;
        knobs.push_back(std::move(k));
    }
    out["knobs"] = std::move(knobs);
    for (const bool output : {false, true}) {
        json::Value ports = json::Value::array();
        for (int k : output ? t.outputs() : t.inputs()) {
            const sd::PortModel& p = t.ports()[static_cast<std::size_t>(k)];
            auto x = json::Value::object(
                {{"key", p.key}, {"name", p.name}, {"signal", std::string(signalName(p.signal))}});
            if (!p.description.empty()) x["help"] = p.description;
            if (!output && p.normal != 0) x["normal"] = p.normal;
            if (!p.group.empty()) x["group"] = p.group;
            ports.push_back(std::move(x));
        }
        out[output ? "outputs" : "inputs"] = std::move(ports);
    }
    return out;
}

}  // namespace supple::engine
