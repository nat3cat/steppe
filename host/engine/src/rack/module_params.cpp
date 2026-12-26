// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/module_params.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "rack/module_catalog.h"
#include "rack/plugin_module.h"
#include "supple/base/units.h"
#include "supple/engine/racks.h"
#include "supple/json/pointer.h"

namespace supple::engine {
namespace sd = script::detail;

namespace {
// Bare numbers are physical values. Only a knob with a unit also accepts text.
std::optional<double> readKnobNumber(const sd::ParamModel& p, const json::Value& value) {
    if (value.isNumber() && std::isfinite(value.asDouble())) return value.asDouble();
    if (!value.isString()) return std::nullopt;
    const auto unit = units::unitFromName(p.unitName());
    if (!unit) return std::nullopt;
    auto parsed = units::parseQuantity(value.asString(), *unit);
    if (!parsed) return std::nullopt;
    return *parsed;
}

// A knob's number in a message: three significant digits.
std::string formatKnobNumber(double v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.3g", v);
    return text;
}
}  // namespace

Result<json::Value> pluginModuleParams(const json::Value& base, const json::Value& given,
                                       const std::string& path, const std::string& fx) {
    if (!given.isObject())
        return Error("rack.param", "params is an object of knob values", path,
                     "e.g. {\"per_voice\": true}");
    const std::string key(detail::kPerVoiceKey);
    const json::Value* was = base.isObject() ? base.find(key) : nullptr;
    bool on = was && was->isBool() && was->asBool();
    for (const auto& m : given.asObject()) {
        const std::string at = json::pointerJoin(path, m.key);
        if (m.key != key)
            return Error("rack.param",
                         "a plugin module's knobs are its plug-in's; its own is " + key, at,
                         "use fx.set or fx.preset.load on " + (fx.empty() ? "its fx" : fx) +
                             ", or give per_voice");
        if (!m.value.isBool())
            return Error("rack.param", key + " is a switch", at, "give true or false");
        on = m.value.asBool();
    }
    json::Value out = json::Value::object();
    if (on) out[key] = true;
    return out;
}

Result<json::Value> mergeParams(const rack::ModuleType& t, const json::Value& base,
                                const json::Value& given, const std::string& path) {
    if (!given.isObject())
        return Error("rack.param", "params is an object of knob values", path,
                     "e.g. {\"cutoff\": 800, \"shape\": \"saw\"}");
    using K = sd::ParamModel::Kind;
    const auto& params = t.params();
    std::vector<double> values;
    values.reserve(params.size());
    for (const auto& p : params)
        values.push_back(moduleParamValue(p, base.isObject() ? base.find(p.key) : nullptr));
    for (const auto& m : given.asObject()) {
        const auto index = static_cast<std::size_t>(t.param(m.key));
        const std::string at = json::pointerJoin(path, m.key);
        if (index >= params.size() || params[index].output || params[index].hidden)
            return Error("rack.param", t.info().name + " has no knob " + m.key, at,
                         t.info().name + " has " + moduleKeys(t, false, false, true));
        const auto& p = params[index];
        if (p.kind == K::Choice && !m.value.isNumber()) {
            if (m.value.isString()) {
                if (const auto k = sd::findChoice(p, m.value.asString())) {
                    values[index] = static_cast<double>(*k);
                    continue;
                }
            }
            std::string keys;
            for (std::size_t k = 0; k < p.choices.size(); ++k)
                keys += (keys.empty() ? "" : ", ") + sd::choiceKey(p, k);
            return Error("rack.param",
                         m.value.isString() ? m.value.asString() + " is not a choice of " + m.key
                                            : m.key + " needs a choice key or index",
                         at, m.key + " is one of " + keys);
        }
        if (p.kind == K::Toggle) {
            if (!m.value.isBool() && !m.value.isNumber())
                return Error("rack.param", m.key + " is a switch", at, "give true or false");
            values[index] = moduleParamValue(p, &m.value);
            continue;
        }
        const auto number = readKnobNumber(p, m.value);
        if (!number) {
            const std::string unit(p.unitName());
            return Error(
                "rack.param", m.key + " is a number", at,
                m.key + " runs " + formatKnobNumber(p.min) + " to " + formatKnobNumber(p.max) +
                    (unit.empty() ? "" : " " + unit) + ": give the number in that unit" +
                    (unit.empty() ? std::string()
                                  : ", or text like \"" + formatKnobNumber((p.min + p.max) / 2) +
                                        " " + unit + "\""));
        }
        // Reject out-of-range commands before the file reader can clamp them.
        const double slack = 1e-9 * std::max(1.0, std::abs(p.max - p.min));
        if (*number < p.min - slack || *number > p.max + slack) {
            const auto u = p.unitName().empty() ? "" : " " + std::string(p.unitName());
            return Error(
                "params.out_of_range",
                "'" + m.key + "' is " + formatKnobNumber(*number) + u + ", outside its range", at,
                "use a value from " + formatKnobNumber(p.min) + u + " to " +
                    formatKnobNumber(p.max) + u);
        }
        const json::Value physical(*number);
        values[index] = moduleParamValue(p, &physical);
    }
    json::Value out = json::Value::object();
    for (std::size_t i = 0; i < params.size(); ++i) {
        const auto& p = params[i];
        if (!p.output && values[i] != p.def) out[p.key] = moduleParamJson(p, values[i]);
    }
    return out;
}

Result<json::Value> presetParams(const rack::ModuleType& t, const std::string& name,
                                 const char* path) {
    std::string names;
    if (t.code())
        for (const auto& patch : t.code()->factoryPatches()) {
            if (patch.name == name) {
                json::Value out = json::Value::object();
                for (const auto& [id, value] : patch.values)
                    for (const auto& p : t.params())
                        if (p.id == id && !p.output && value != p.def)
                            out[p.key] = moduleParamJson(p, value);
                return out;
            }
            names += (names.empty() ? "" : ", ") + patch.name;
        }
    return Error("rack.preset", t.id() + " has no preset \"" + name + "\"", path,
                 names.empty() ? "it has no presets" : "presets: " + names);
}

json::Value recordedPresetParams(const rack::ModuleType& t, const json::Value& values) {
    json::Value out = json::Value::object();
    if (!values.isObject()) return out;
    for (const auto& p : t.params()) {
        const json::Value* given = p.output ? nullptr : values.find(p.key);
        if (!given) continue;
        const double value = moduleParamValue(p, given);
        if (value != p.def) out[p.key] = moduleParamJson(p, value);
    }
    return out;
}

Result<double> knobCableAmount(const rack::ModuleType& t, const std::string& module,
                               const std::string& key, std::optional<double> amount) {
    const int index = t.param(key);
    if (index < 0 || t.params()[static_cast<std::size_t>(index)].hidden)
        return Error("rack.port", module + " has no input or knob " + key, "/to",
                     module + " has inputs " + moduleKeys(t, true, false, false) + "; knobs " +
                         moduleKeys(t, false, false, true));
    const sd::ParamModel& p = t.params()[static_cast<std::size_t>(index)];
    if (p.kind == sd::ParamModel::Kind::Toggle || p.output)
        return Error("rack.port", key + " is a switch or a meter", "/to",
                     "cables move knobs: " + moduleKeys(t, false, false, true));
    if (amount) return *amount;
    return p.unit == sd::ParamModel::Unit::Hertz ? 1.0 : (p.max - p.min) / 2;
}

}  // namespace supple::engine
