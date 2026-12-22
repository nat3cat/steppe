// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A session's parameters and patches.
#include <optional>
#include <utility>

#include "schema_params.h"
#include "session_impl.h"
#include "supple/clap/semantic_params.h"

namespace supple::sandbox {

namespace {
// Moves error paths from under `from` to under `to` (recursively), e.g. the
// plugin's "/params/cutoff" becomes the command's "/values/cutoff".
Error rebase(Error e, std::string_view from, std::string_view to) {
    if (e.path.rfind(from, 0) == 0) e.path = std::string(to) + e.path.substr(from.size());
    for (auto& d : e.details) d = rebase(std::move(d), from, to);
    return e;
}

Error prefixed(Error e, std::string_view prefix) {
    if (!e.path.empty() || e.details.empty()) e.path = std::string(prefix) + e.path;
    for (auto& d : e.details) d = prefixed(std::move(d), prefix);
    return e;
}
}  // namespace

// --- parameters ----------------------------------------------------------------------

Result<json::Value> Session::paramGet(std::string_view id, std::span<const std::string> keys) {
    auto lr = loaded(id);
    if (!lr) return std::move(lr).error();
    Loaded& l = **lr;
    host::Instance& in = *l.instance;
    json::Value out = json::Value::object();
    if (l.info.semantic) {
        // The keys, units and curves here do not depend on the patch; the only
        // part of the schema that follows it is each parameter's "active" flag,
        // which param.get does not report (plugin.describe does, and refreshes
        // the cache through Session::schema).
        const json::Value* params = l.schema.find("params");
        auto text = in.getPatch(false);
        if (!text) return std::move(text).error();
        auto doc = json::parse(*text);
        if (!doc) return std::move(doc).error();
        const json::Value* values = doc->find("params");
        std::vector<std::string> wanted(keys.begin(), keys.end());
        if (wanted.empty() && params && params->isObject())
            for (const auto& m : params->asObject()) wanted.push_back(m.key);
        for (std::size_t i = 0; i < wanted.size(); ++i) {
            const std::string& key = wanted[i];
            const json::Value* entry = params ? params->find(key) : nullptr;
            if (!entry) {
                std::vector<std::string> names;
                if (params && params->isObject())
                    for (const auto& m : params->asObject()) names.push_back(m.key);
                return Error("sandbox.unknown_param",
                             label(l.id, l.info) + " has no parameter '" + key + "'",
                             "/keys/" + std::to_string(i),
                             closestHint(key, names, "plugin.describe"));
            }
            json::Value item = json::Value::object();
            const auto pid = static_cast<std::uint32_t>(entry->find("id")->asInt());
            auto clap = in.paramValue(pid);
            if (values && values->find(key)) {
                item["value"] = *values->find(key);  // flat patch: the patch value
            } else if (clap) {
                // Structured patch: the physical value from the CLAP value.
                auto sp = schemaParam(*entry);
                if (!sp) return std::move(sp).error().at("/keys/" + std::to_string(i));
                item["value"] = params::toJson(sp->spec, physicalFromClap(*sp, *clap));
            }
            if (!item.find("value"))
                return Error(
                    "sandbox.plugin_contract",
                    label(l.id, l.info) + " did not provide a current value for '" + key + "'",
                    "/params/" + key + "/value",
                    "Restart or replace the plugin; its patch and CLAP value are both "
                    "unavailable.");
            if (clap) {
                auto t = in.paramText(pid, *clap);
                if (t) item["text"] = *t;
            }
            out[key] = std::move(item);
        }
        return out;
    }
    const auto infos = in.params();
    auto describeOne = [&](const host::ParamInfo& p) -> Result<json::Value> {
        auto item = json::Value::object({{"name", p.name}});
        auto v = in.paramValue(p.id);
        if (!v)
            return Error(
                "sandbox.plugin_contract",
                label(l.id, l.info) + " did not provide a current value for '" + p.name + "'",
                "/params/" + std::to_string(p.id) + "/value",
                "Restart or replace the plugin; clap.params.get_value failed.");
        if (v) {
            item["value"] = *v;
            auto t = in.paramText(p.id, *v);
            if (t) item["text"] = *t;
        }
        item["min"] = p.min;
        item["max"] = p.max;
        return item;
    };
    if (keys.empty()) {
        for (const auto& p : infos) {
            auto item = describeOne(p);
            if (!item) return std::move(item).error();
            out[std::to_string(p.id)] = std::move(*item);
        }
        return out;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const host::ParamInfo* found = nullptr;
        for (const auto& p : infos)
            if (std::to_string(p.id) == keys[i] || p.name == keys[i]) found = &p;
        if (!found) {
            std::vector<std::string> names;
            for (const auto& p : infos) names.push_back(p.name);
            return Error("sandbox.unknown_param",
                         label(l.id, l.info) + " has no parameter '" + keys[i] + "'",
                         "/keys/" + std::to_string(i), closestHint(keys[i], names, "param.get"));
        }
        auto item = describeOne(*found);
        if (!item) return std::move(item).error();
        out[keys[i]] = std::move(*item);
    }
    return out;
}

Result<json::Value> Session::paramSet(std::string_view id, const json::Value& values) {
    auto lr = loaded(id);
    if (!lr) return std::move(lr).error();
    Loaded& l = **lr;
    if (!values.isObject() || values.asObject().empty())
        return Error("sandbox.param_values", "values must be a non-empty object", "/values",
                     R"(e.g. {"cutoff": "800 Hz", "resonance": 0.3})");
    std::vector<std::string> keys;
    for (const auto& m : values.asObject()) keys.push_back(m.key);
    if (l.info.semantic) {
        auto merge = json::Value::object({{"params", values}});
        auto st = l.instance->setPatch(json::writeCompact(merge), CLAP_SUPPLE_SET_MERGE);
        if (!st) return rebase(std::move(st).error(), "/params", "/values");
        auto set = paramGet(id, keys);
        if (!set) return set;
        // A value that does nothing now says so.
        const json::Value* entries = schema(id).find("params");
        for (const std::string& key : keys)
            if (!applies(entries ? entries->find(key) : nullptr)) (*set)[key]["active"] = false;
        return set;
    }
    // Third-party: resolve and validate everything first, then apply.
    const auto infos = l.instance->params();
    std::vector<std::pair<std::uint32_t, double>> apply;
    for (const auto& m : values.asObject()) {
        const std::string path = "/values/" + json::pointerEscape(m.key);
        const host::ParamInfo* p = nullptr;
        for (const auto& c : infos)
            if (std::to_string(c.id) == m.key || c.name == m.key) p = &c;
        if (!p) {
            std::vector<std::string> names;
            for (const auto& c : infos) names.push_back(c.name);
            return Error("sandbox.unknown_param",
                         label(l.id, l.info) + " has no parameter '" + m.key + "'", path,
                         closestHint(m.key, names, "param.get"));
        }
        double v = 0;
        if (m.value.isNumber()) {
            v = m.value.asDouble();
        } else if (m.value.isObject() && m.value.find("text") && m.value.find("text")->isString()) {
            auto parsed = l.instance->paramFromText(p->id, m.value.find("text")->asString());
            if (!parsed)
                return Error("sandbox.param_text",
                             "'" + m.value.find("text")->asString() + "' is not a valid " + p->name,
                             path + "/text",
                             "the plugin formats values like '" +
                                 l.instance->paramText(p->id, p->def).valueOr("?") + "'");
            v = *parsed;
        } else {
            return Error("sandbox.param_value", "value must be a number or {\"text\": \"...\"}",
                         path,
                         "CLAP value in [" + json::formatDouble(p->min) + ", " +
                             json::formatDouble(p->max) + "]");
        }
        if (!(v >= p->min && v <= p->max))
            return Error(
                "sandbox.param_range", p->name + " value out of range", path,
                "[" + json::formatDouble(p->min) + ", " + json::formatDouble(p->max) + "]");
        apply.emplace_back(p->id, v);
    }
    for (const auto& [pid, v] : apply) SUPPLE_TRY(l.instance->setParam(pid, v));
    return paramGet(id, keys);
}

// --- patches -------------------------------------------------------------------------

Result<json::Value> Session::patchGet(std::string_view id, bool changedOnly) {
    auto l = semantic(id);
    if (!l) return std::move(l).error();
    auto text = (*l)->instance->getPatch(changedOnly);
    if (!text) return std::move(text).error();
    return json::parse(*text);
}

Result<std::string> Session::patchSet(std::string_view id, const json::Value& patch) {
    auto l = semantic(id);
    if (!l) return std::move(l).error();
    auto st = (*l)->instance->setPatch(json::writeCompact(patch), CLAP_SUPPLE_SET_REPLACE);
    if (!st) return prefixed(std::move(st).error(), "/patch");
    return (*l)->instance->describe(true);
}

Result<Session::MergeResult> Session::patchMerge(std::string_view id,
                                                 const json::Value& mergePatch) {
    auto l = semantic(id);
    if (!l) return std::move(l).error();
    host::Instance& in = *(*l)->instance;
    auto before = patchGet(id, false);
    if (!before) return std::move(before).error();
    auto st = in.setPatch(json::writeCompact(mergePatch), CLAP_SUPPLE_SET_MERGE);
    if (!st) return prefixed(std::move(st).error(), "/patch");
    auto after = patchGet(id, false);
    if (!after) return std::move(after).error();
    MergeResult r;
    auto changed = json::createMergePatch(*before, *after);
    r.changed = changed ? std::move(*changed) : json::Value::object();
    auto d = in.describe(true);
    if (!d) return std::move(d).error();
    r.description = std::move(*d);
    if (const json::Value* set = mergePatch.find("params"); set && set->isObject()) {
        const json::Value* entries = schema(id).find("params");
        for (const auto& m : set->asObject())
            if (!applies(entries ? entries->find(m.key) : nullptr)) r.inactive.push_back(m.key);
    }
    return r;
}

Result<std::string> Session::describe(std::string_view id, bool changedOnly) {
    auto l = semantic(id);
    if (!l) return std::move(l).error();
    return (*l)->instance->describe(changedOnly);
}

}  // namespace supple::sandbox
