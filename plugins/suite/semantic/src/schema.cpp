// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a plug-in tells a host about its patch: the semantic schema document
// and the patch's JSON Schema.
#include <cmath>

#include "quantity.h"
#include "supple/suite/semantics.h"

namespace supple::suite {

namespace {

json::Value array(const std::vector<std::string>& texts) {
    json::Value out = json::Value::array();
    for (const std::string& t : texts) out.push_back(t);
    return out;
}

json::Value flags(const ParamDef& p) {
    std::vector<std::string> out;
    if (p.isOutput()) {
        out.push_back("readonly");
    } else {
        if (p.is(pflag::kAutomatable)) out.push_back("automatable");
        if (p.is(pflag::kModulatable)) out.push_back("modulatable");
    }
    if (p.is(pflag::kHidden)) out.push_back("hidden");
    if (p.is(pflag::kOffAtMin)) out.push_back("off_at_min");
    if (p.is(pflag::kBypass)) out.push_back("bypass");
    return array(out);
}

// What routes do to a parameter: the amount's unit, which sources may move
// it, and how far.
json::Value route(const ParamDef& p, const ParamMeaning& pm) {
    json::Value out = json::Value::object();
    if (const char* unit = routeAmountUnit(p)) out["unit"] = unit;
    out["per_voice"] = pm.routable == Routable::Voice;
    if (pm.routeMin < pm.routeMax) {
        out["min"] = pm.routeMin;
        out["max"] = pm.routeMax;
    }
    return out;
}

// What a caller needs to know to fill a property in.
std::string aboutProperty(const PropertyDef& def, const std::vector<std::string>& factoryFiles) {
    std::string about = def.description ? def.description : "";
    if (!def.isFile()) return about;
    if (!about.empty()) about += " ";
    about += "The path of a file";
    if (def.extensions && *def.extensions) about += " (" + std::string(def.extensions) + ")";
    for (size_t k = 0; k < factoryFiles.size(); ++k)
        about += (k == 0 ? ", or one of the plugin's own: \"" : ", \"") + factoryFiles[k] + "\"";
    return about + "; \"\" for none.";
}

}  // namespace

// When a parameter applies, in patch values: {"param": "band1.type", "in":
// ["bell", "notch"]} or {"param": "voices", "above": 1} for each condition.
json::Value PatchCodec::conditions(const ParamMeaning& pm) const {
    json::Value when = json::Value::array();
    for (const ActiveCondition& c : pm.activeWhen) {
        const ParamDef& on = definition_.params().at(c.param);
        auto condition = json::Value::object({{"param", meaning_.params[c.param].key}});
        const auto bound = [&](double plain) {
            const double v = physical(c.param, plain);
            return on.kind == ParamKind::Integer
                       ? json::Value(static_cast<long long>(std::llround(v)))
                       : json::Value(reported(v));
        };
        if (!c.values.empty()) {
            json::Value in = json::Value::array();
            for (int v : c.values) in.push_back(valueJson(c.param, toHost(on, v)));
            condition["in"] = std::move(in);
        }
        if (std::isfinite(c.above)) condition["above"] = bound(c.above);
        if (std::isfinite(c.below)) condition["below"] = bound(c.below);
        when.push_back(std::move(condition));
    }
    return when;
}

json::Value PatchCodec::paramsDescription(const state::Snapshot* current) const {
    json::Value params = json::Value::object();
    const ParamTable& table = definition_.params();
    const std::vector<bool> applies =
        current ? activity(*current) : std::vector<bool>(table.count(), true);
    for (size_t i = 0; i < table.count(); ++i) {
        const ParamDef& p = table.at(i);
        const ParamMeaning& pm = meaning_.params[i];
        auto e = json::Value::object(
            {{"id", static_cast<long long>(p.id)}, {"name", std::string(p.name)}});
        if (p.group && *p.group) e["group"] = std::string(p.group);
        const char* type = p.kind == ParamKind::Toggle    ? "bool"
                           : p.kind == ParamKind::Choice  ? "enum"
                           : p.kind == ParamKind::Integer ? "int"
                                                          : "float";
        e["type"] = type;
        if (p.kind == ParamKind::Continuous || p.kind == ParamKind::Integer) {
            if (const char* unit = physicalUnit(p).name) e["unit"] = unit;
            if (p.kind == ParamKind::Integer) {
                e["min"] = static_cast<long long>(std::llround(physical(i, p.min)));
                e["max"] = static_cast<long long>(std::llround(physical(i, p.max)));
            } else {
                e["min"] = physical(i, p.min);
                e["max"] = physical(i, p.max);
            }
        }
        if (p.kind == ParamKind::Choice) e["choices"] = array(pm.choiceKeys);
        if (!p.isOutput()) e["default"] = valueJson(i, hostDefault(p));
        if (p.kind == ParamKind::Continuous) e["curve"] = curveText(p);
        if (!pm.tags.empty()) e["tags"] = array(pm.tags);
        if (p.description && *p.description) e["description"] = std::string(p.description);
        e["flags"] = flags(p);
        if (!pm.activeWhen.empty()) e["active_when"] = conditions(pm);
        if (pm.routable != Routable::No && meaning_.routes >= 0) e["route"] = route(p, pm);
        if (!applies[i]) e["active"] = false;
        params[pm.key] = std::move(e);
    }
    return params;
}

json::Value PatchCodec::jsonSchema() const {
    json::Value s = json::Value::object();
    s["$schema"] = "https://json-schema.org/draft/2020-12/schema";
    s["title"] = definition_.info().name + " patch";
    s["type"] = "object";
    s["required"] = array({"schema"});
    json::Value& props = s["properties"];
    props["schema"]["const"] = meaning_.patchType;
    props["name"]["type"] = "string";
    props["name"]["maxLength"] = 128;
    props["author"]["type"] = "string";
    props["tags"]["type"] = "array";
    props["tags"]["items"]["type"] = "string";
    props["notes"]["type"] = "string";
    json::Value& params = props["params"];
    params["type"] = "object";
    params["additionalProperties"] = false;
    json::Value& each = params["properties"];
    each = json::Value::object();
    const ParamTable& table = definition_.params();
    for (size_t i = 0; i < table.count(); ++i) {
        const ParamDef& p = table.at(i);
        if (p.isOutput()) continue;
        json::Value v = json::Value::object();
        if (p.kind == ParamKind::Toggle) {
            v["type"] = "boolean";
        } else if (p.kind == ParamKind::Choice) {
            v["enum"] = array(meaning_.params[i].choiceKeys);
        } else {
            v["type"] = p.kind == ParamKind::Integer ? "integer" : "number";
            v["minimum"] = physical(i, p.min);
            v["maximum"] = physical(i, p.max);
            if (const char* unit = physicalUnit(p).name) v["unit"] = unit;
        }
        if (p.description && *p.description) v["description"] = std::string(p.description);
        each[meaning_.params[i].key] = std::move(v);
    }
    if (meaning_.routes >= 0) {
        json::Value& routes = props["routes"];
        routes["type"] = "object";
        routes["description"] =
            "Modulation routes by \"source>parameter\": {\"amount\": in the parameter's unit, a "
            "frequency's in octaves; \"via\": a source that scales it}.";
        routes["propertyNames"]["pattern"] = "^[a-z][a-z0-9_]*>[a-z][a-z0-9_.]*$";
        json::Value& route = routes["additionalProperties"];
        route["type"] = "object";
        route["required"] = array({"amount"});
        route["properties"]["amount"]["type"] = array({"number", "string"});
        route["properties"]["via"]["type"] = "string";
        route["additionalProperties"] = false;
    }
    if (hasProperties()) {
        json::Value& properties = props["properties"];
        properties["type"] = "object";
        properties["additionalProperties"] = false;
        json::Value& byKey = properties["properties"];
        byKey = json::Value::object();
        for (size_t i = 0; i < definition_.properties().count(); ++i) {
            if (static_cast<int>(i) == meaning_.routes) continue;
            const PropertyDef& def = definition_.properties().at(i);
            auto v = json::Value::object(
                {{"type", "string"}, {"maxLength", static_cast<long long>(def.limit)}});
            if (std::string about = aboutProperty(def, factoryFiles_); !about.empty())
                v["description"] = std::move(about);
            byKey[meaning_.properties[i].key] = std::move(v);
        }
    }
    s["additionalProperties"] = false;
    return s;
}

json::Value PatchCodec::schemaDocument(const state::Snapshot* current) const {
    json::Value doc = json::Value::object();
    doc["schema"] = "supple.semantic-schema/1.0";
    doc["plugin"]["id"] = definition_.info().id;
    doc["plugin"]["name"] = definition_.info().name;
    doc["plugin"]["version"] = definition_.info().version;
    doc["patch_type"] = meaning_.patchType;
    doc["params"] = paramsDescription(current);
    // The sources the routes may name.
    if (meaning_.routes >= 0) {
        json::Value sources = json::Value::object();
        for (const SourceMeaning& s : meaning_.sources) {
            auto e = json::Value::object({{"name", s.name}, {"per_voice", s.perVoice}});
            json::Value range = json::Value::array();
            range.push_back(s.bipolar ? -1 : 0);
            range.push_back(1);
            e["range"] = std::move(range);
            if (!s.description.empty()) e["description"] = s.description;
            sources[s.key] = std::move(e);
        }
        doc["sources"] = std::move(sources);
    }
    doc["patch"] = jsonSchema();
    doc["docs"] = meaning_.docs;
    return doc;
}

}  // namespace supple::suite
