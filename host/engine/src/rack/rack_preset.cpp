// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_preset.h"

#include <algorithm>
#include <cmath>

#include "automation/modulation_target.h"
#include "plugins/fx_presets.h"
#include "project/preset_store.h"
#include "rack/module_catalog.h"
#include "rack/module_library.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/json/parse.h"
#include "supple/json/pointer.h"
#include "supple/rack/stock.h"
#include "supple/script_compiler.h"

namespace supple::engine {
using model::Id;

namespace {

class PresetReader {
  public:
    explicit PresetReader(const std::string& label) : label_(label) {}

    Result<RackPreset> read(const json::Value& doc) const {
        if (!doc.isObject()) return invalid("", "not a JSON object");
        const auto* schema = doc.find("schema");
        if (!schema || !schema->isString() || schema->asString() != RackPreset::kSchema)
            return invalid("/schema", "schema is not " + std::string(RackPreset::kSchema));
        RackPreset p;
        SUPPLE_TRY(text(doc, "name", "", p.name));
        if (p.name.empty()) return invalid("/name", "it has no name");
        SUPPLE_TRY(text(doc, "description", "", p.description));
        SUPPLE_TRY(flag(doc, "align", "", p.align));
        const auto* modules = doc.find("modules");
        if (!modules || !modules->isArray() || modules->asArray().empty())
            return invalid("/modules", "it has no modules");
        if (modules->asArray().size() > model::kMaxRackModules)
            return invalid("/modules", "it has more modules than a rack holds");
        for (const auto& value : modules->asArray()) {
            auto m = module(value, "/modules/" + std::to_string(p.modules.size()));
            if (!m) return std::move(m).error();
            p.modules.push_back(std::move(*m));
        }
        if (const auto* sources = doc.find("sources")) {
            if (!sources->isObject()) return invalid("/sources", "sources is not an object");
            for (const auto& m : sources->asObject()) {
                auto source = moduleSource(m.value, json::pointerJoin("/sources", m.key));
                if (!source) return std::move(source).error();
                p.sources[m.key] = std::move(*source);
            }
        }
        if (const auto* cables = doc.find("cables")) {
            if (!cables->isArray()) return invalid("/cables", "cables is not an array");
            if (cables->asArray().size() > model::kMaxRackCables)
                return invalid("/cables", "it has more cables than a rack holds");
            for (const auto& value : cables->asArray()) {
                auto c =
                    cable(value, "/cables/" + std::to_string(p.cables.size()), p.modules.size());
                if (!c) return std::move(c).error();
                p.cables.push_back(std::move(*c));
            }
        }
        return p;
    }

  private:
    Error invalid(const std::string& at, const std::string& what) const {
        return Error("rack.preset_invalid", label_ + ": " + what, at,
                     "the file is not a rack preset this version reads; save the patch again "
                     "with rack.preset.save");
    }

    Status text(const json::Value& in, const char* key, const std::string& at,
                std::string& out) const {
        const auto* v = in.find(key);
        if (!v) return {};
        if (!v->isString()) return invalid(at + "/" + key, std::string(key) + " is not a string");
        out = v->asString();
        return {};
    }
    Status flag(const json::Value& in, const char* key, const std::string& at, bool& out) const {
        const auto* v = in.find(key);
        if (!v) return {};
        if (!v->isBool())
            return invalid(at + "/" + key, std::string(key) + " is not true or false");
        out = v->asBool();
        return {};
    }

    Result<RackPreset::Module> module(const json::Value& in, const std::string& at) const {
        if (!in.isObject()) return invalid(at, "a module is not an object");
        RackPreset::Module m;
        const auto* type = in.find("type");
        if (!type || !type->isString() || type->asString().empty())
            return invalid(at + "/type", "a module has no type");
        m.type = type->asString();
        for (const auto& [key, out] : {std::pair{"x", &m.x}, std::pair{"y", &m.y}})
            if (const auto* v = in.find(key)) {
                if (!v->isNumber() || !std::isfinite(v->asDouble()) ||
                    std::abs(v->asDouble()) > model::kMaxRackCoordinate)
                    return invalid(at + "/" + key, std::string(key) + " is not a place in a rack");
                *out = v->asDouble();
            }
        SUPPLE_TRY(text(in, "label", at, m.label));
        SUPPLE_TRY(text(in, "version", at, m.version));
        if (in.find("device")) SUPPLE_TRY(text(in, "device", at, m.device.emplace()));
        SUPPLE_TRY(flag(in, "bypass", at, m.bypass));
        if (const auto* v = in.find("params")) {
            if (!v->isObject()) return invalid(at + "/params", "params is not an object");
            m.params = *v;
        }
        const bool plugin = m.type == model::kPluginModule;
        if (const auto* fx = in.find("fx"); fx && fx->isObject()) m.fx = *fx;
        if (plugin != m.fx.has_value() || (in.find("fx") && !m.fx))
            return invalid(at + "/fx", plugin ? "a plugin module has no plug-in"
                                              : "only a plugin module has a plug-in");
        return m;
    }

    Result<RackPreset::Source> moduleSource(const json::Value& in, const std::string& at) const {
        const json::Value* name = in.isObject() ? in.find("name") : nullptr;
        const json::Value* source = in.isObject() ? in.find("source") : nullptr;
        if (!name || !name->isString() || !detail::validModuleName(name->asString(), {}) ||
            !source || !source->isString() || source->asString().empty() ||
            source->asString().size() > scriptc::kMaxScriptBytes)
            return invalid(at, "a module's source is not {name, source}");
        return RackPreset::Source{name->asString(), source->asString()};
    }

    Result<RackPreset::Cable> cable(const json::Value& in, const std::string& at,
                                    std::size_t modules) const {
        if (!in.isObject()) return invalid(at, "a cable is not an object");
        RackPreset::Cable c;
        for (const auto& [key, out] : {std::pair{"from", &c.from}, std::pair{"to", &c.to}}) {
            const auto* v = in.find(key);
            const auto* index = v && v->isObject() ? v->find("module") : nullptr;
            const auto* port = v && v->isObject() ? v->find("port") : nullptr;
            if (!index || !index->isInt() || index->asInt() < 0 ||
                static_cast<std::size_t>(index->asInt()) >= modules || !port || !port->isString())
                return invalid(at + "/" + key, std::string("a cable's ") + key +
                                                   " is not {module: an index, port}");
            out->module = static_cast<std::size_t>(index->asInt());
            out->port = port->asString();
            SUPPLE_TRY(flag(*v, "plugin", at + "/" + key, out->plugin));
        }
        if (const auto* v = in.find("amount")) {
            if (!v->isNumber() || !std::isfinite(v->asDouble()))
                return invalid(at + "/amount", "amount is not a number");
            c.amount = v->asDouble();
        }
        if (const auto* v = in.find("base")) {
            if (!v->isNumber() || !std::isfinite(v->asDouble()))
                return invalid(at + "/base", "base is not a number");
            c.base = v->asDouble();
        }
        SUPPLE_TRY(text(in, "color", at, c.color));
        return c;
    }

    const std::string& label_;
};

json::Value endJson(const RackPreset::End& end) {
    auto out = json::Value::object(
        {{"module", static_cast<std::int64_t>(end.module)}, {"port", end.port}});
    if (end.plugin) out["plugin"] = true;
    return out;
}

}  // namespace

Result<RackPreset> RackPreset::parse(std::string_view text, const std::string& label) {
    auto doc = json::parse(text);
    if (!doc) return std::move(doc).error();
    return PresetReader(label).read(*doc);
}

Result<RackPreset> RackPreset::read(const std::filesystem::path& file) {
    auto text = readTextFile(file, PresetStore::kMaxBytes);
    if (!text) return std::move(text).error();
    return parse(*text, file.filename().string());
}

json::Value RackPreset::toJson() const {
    auto doc = json::Value::object({{"schema", std::string(kSchema)}, {"name", name}});
    if (!description.empty()) doc["description"] = description;
    if (align) doc["align"] = true;
    auto& ms = doc["modules"] = json::Value::array();
    for (const Module& m : modules) {
        auto o = json::Value::object({{"type", m.type}, {"x", m.x}, {"y", m.y}});
        if (!m.version.empty()) o["version"] = m.version;
        if (!m.label.empty()) o["label"] = m.label;
        if (m.params) o["params"] = *m.params;
        if (m.bypass) o["bypass"] = true;
        if (m.device) o["device"] = *m.device;
        if (m.fx) o["fx"] = *m.fx;
        ms.push_back(std::move(o));
    }
    auto& cs = doc["cables"] = json::Value::array();
    for (const Cable& c : cables) {
        auto o = json::Value::object({{"from", endJson(c.from)}, {"to", endJson(c.to)}});
        if (c.amount) o["amount"] = *c.amount;
        if (!c.color.empty()) o["color"] = c.color;
        if (c.base) o["base"] = *c.base;
        cs.push_back(std::move(o));
    }
    if (!sources.empty()) {
        auto& ss = doc["sources"] = json::Value::object();
        for (const auto& [type, source] : sources)
            ss[type] = json::Value::object({{"name", source.name}, {"source", source.source}});
    }
    return doc;
}

Result<RackPreset> rackPresetOf(EngineApp& app, const model::Session& s, const std::vector<Id>& ids,
                                std::vector<schema::Warning>& unread) {
    RackPreset p;
    if (!ids.empty()) p.align = s.racks.find(s.modules.find(ids.front())->rack)->align;
    double left = model::kMaxRackCoordinate, top = model::kMaxRackCoordinate;
    for (Id id : ids) {
        left = std::min(left, s.modules.find(id)->x);
        top = std::min(top, s.modules.find(id)->y);
    }
    std::map<Id, std::size_t> index;  // by a module's id and its plug-in's
    for (Id id : ids) {
        const model::RackModule& m = *s.modules.find(id);
        const std::size_t k = p.modules.size();
        index[id] = k;
        RackPreset::Module out;
        out.type = m.type;
        out.version = m.version;
        out.label = m.label;
        out.x = m.x - left;
        out.y = m.y - top;
        if (m.params.isObject() && !m.params.asObject().empty()) out.params = m.params;
        out.bypass = m.bypass;
        out.device = m.device;
        if (m.fx) {
            index[*m.fx] = k;
            auto fx = detail::encodeEffects(app, s, {*m.fx}, &unread);
            if (!fx) return std::move(fx).error().at("/modules/" + std::to_string(k));
            out.fx = std::move(fx->front());
        }
        p.modules.push_back(std::move(out));
        // A module of the user's (library or project): its source travels too.
        const auto type = typeOfModule(app, m);
        if (!type || type->source().empty() || p.sources.contains(m.type)) continue;
        if (type->origin() != rack::Origin::Library && type->origin() != rack::Origin::Project)
            continue;
        const std::string library = detail::moduleName(*type);
        p.sources[m.type] = {library.empty() ? libraryNameFor(m.type) : library, type->source()};
    }
    for (const auto& e : s.cables) {
        const model::Cable& cable = *e.value;
        const auto from = index.find(cable.from.object), to = index.find(cable.to.object);
        if (from == index.end() || to == index.end()) continue;
        p.cables.push_back({{from->second, cable.from.key},
                            {to->second, cable.to.key, cable.to.object.kind == model::Kind::Fx},
                            cable.amount,
                            cable.color,
                            {}});
        if (const auto* carrier = carrierOf(app, s, cable))
            p.cables.back().base = carrier->points.front().value;
    }
    return p;
}

const std::vector<RackPreset>& factoryRackPresets() {
    static const std::vector<RackPreset> all = [] {
        std::vector<RackPreset> v;
        for (const rack::FactoryPatch& p : rack::factoryPatches())
            if (auto preset = RackPreset::parse(p.text, std::string(p.file) + ".json"))
                v.push_back(std::move(*preset));
        return v;
    }();
    return all;
}

const RackPreset* factoryRackPreset(std::string_view name) {
    const auto& all = factoryRackPresets();
    const auto it =
        std::find_if(all.begin(), all.end(), [&](const auto& p) { return p.name == name; });
    return it == all.end() ? nullptr : &*it;
}

}  // namespace supple::engine
