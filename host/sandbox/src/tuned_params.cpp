// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "tuned_params.h"

#include <string_view>
#include <utility>

#include "optimize_range.h"
#include "schema_params.h"
#include "supple/base/closest.h"

namespace supple::sandbox {

namespace {
constexpr std::size_t kMaxParams = 32;

bool hasFlag(const json::Value& entry, std::string_view flag) {
    if (const auto* f = entry.find("flags"); f && f->isArray())
        for (const auto& v : f->asArray())
            if (v.isString() && v.asString() == flag) return true;
    return false;
}

bool tunable(const json::Value& e) {
    const auto* type = e.find("type");
    const auto* active = e.find("active");
    return type && type->isString() && type->asString() == "float" && hasFlag(e, "modulatable") &&
           !hasFlag(e, "readonly") && !(active && active->isBool() && !active->asBool());
}
}  // namespace

Result<std::vector<Tuned>> resolveParams(Session& s, const std::string& instance,
                                         const json::Value& schema, const json::Value& request) {
    const json::Value* table = schema.find("params");
    if (!table || !table->isObject())
        return Error("optimize.not_semantic", "the plugin publishes no parameter schema",
                     "/instance", "optimize needs a plugin with the semantic-params extension");
    std::vector<std::pair<std::string, json::Value>> wanted;  // key, request entry
    bool windowed = false;  // "auto": narrow each range around the current value
    if (request.isString() && request.asString() == "auto") {
        windowed = true;
        // "auto" leaves out what detail::autoExcluded() names.
        for (const auto& m : table->asObject())
            if (tunable(m.value) && !detail::autoExcluded(m.key))
                wanted.emplace_back(m.key, json::Value::object());
    } else if (request.isArray()) {
        for (std::size_t i = 0; i < request.size(); ++i) {
            const json::Value& r = request.at(i);
            if (r.isString())
                wanted.emplace_back(r.asString(), json::Value::object());
            else if (r.isObject() && r.find("key") && r.find("key")->isString())
                wanted.emplace_back(r.find("key")->asString(), r);
            else
                return Error("optimize.params", "each parameter is a key or {key, min?, max?}",
                             "/params/" + std::to_string(i),
                             R"(e.g. ["filter1.cutoff", {"key": "env2.decay", "max": 800}])");
        }
    } else {
        return Error("optimize.params", "params is \"auto\" or a list of keys", "/params",
                     R"("auto", or ["filter1.cutoff", "filter1.resonance"])");
    }
    if (wanted.empty())
        return Error("optimize.params", "no tunable parameters", "/params",
                     "continuous, modulatable parameters of slots present in the patch");
    if (wanted.size() > kMaxParams)
        return Error("optimize.too_many",
                     std::to_string(wanted.size()) + " parameters (at most 32)", "/params",
                     "name the parameters that matter instead of \"auto\"");
    std::vector<std::string> keys;
    for (const auto& [k, r] : wanted) keys.push_back(k);
    auto current = s.paramGet(instance, keys);
    if (!current) return std::move(current).error().at("/params");
    std::vector<Tuned> out;
    std::vector<std::string_view> names;
    for (const auto& m : table->asObject()) names.push_back(m.key);
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const auto& [key, req] = wanted[i];
        const std::string path = "/params/" + std::to_string(i);
        const json::Value* e = table->find(key);
        if (!e) {
            const std::string best = closestMatch(key, names);
            return Error("optimize.unknown_param", "unknown parameter \"" + key + "\"", path,
                         best.empty() ? "see plugin.describe" : "did you mean \"" + best + "\"?");
        }
        if (!tunable(*e))
            return Error(
                "optimize.not_tunable",
                key + " is not tunable (continuous, modulatable and active are required)", path,
                "structure and stepped values are the agent's choice, not the optimizer's");
        Tuned t;
        t.key = key;
        auto sp = schemaParam(*e);
        if (!sp) return std::move(sp).error().at(path);
        t.spec = sp->spec;
        t.unit = sp->unitName;
        const json::Value* cur = current->find(key);
        t.initial = cur && cur->find("value") && cur->find("value")->isNumber()
                        ? cur->find("value")->asDouble()
                        : t.spec.min;
        auto bound = [&](const char* name, double def) -> Result<double> {
            const json::Value* v = req.find(name);
            if (!v) return def;
            auto phys = v->isNumber() ? Result<double>(v->asDouble())
                        : v->isString()
                            ? units::parseQuantity(v->asString(), t.spec.unit)
                            : Result<double>(Error("optimize.range",
                                                   "bound needs a number or unit string", {},
                                                   "see plugin.describe for the parameter's "
                                                   "unit and range"));
            if (!phys) return std::move(phys).error().at(path + "/" + name);
            if (*phys < t.spec.min || *phys > t.spec.max)
                return Error("optimize.range",
                             std::string(name) + " is outside the parameter's range",
                             path + "/" + name,
                             units::formatQuantity(t.spec.min, t.spec.unit) + " .. " +
                                 units::formatQuantity(t.spec.max, t.spec.unit));
            return params::toNormalized(t.spec, *phys);
        };
        auto lo = bound("min", 0.0), hi = bound("max", 1.0);
        if (!lo) return std::move(lo).error();
        if (!hi) return std::move(hi).error();
        t.lo = std::min(*lo, *hi);
        t.hi = std::max(*lo, *hi);
        if (windowed) {
            // "auto" searches around the current value: the agent's patch is the
            // starting point, not a random draw (optimize_range.h).
            const auto [wlo, whi] = detail::autoWindow(t.spec, t.initial);
            if (whi > wlo) {
                t.lo = wlo;
                t.hi = whi;
            }
        }
        out.push_back(std::move(t));
    }
    return out;
}

}  // namespace supple::sandbox
