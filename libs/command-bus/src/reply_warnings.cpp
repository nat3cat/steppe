// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include "bus_detail.h"

namespace supple::cmd {
namespace {
json::Value warningSchema() {
    return schema::typeExport(
        "object");  // the shared contract is documented once, outside tool schemas
}
json::Value warningArray() {
    auto out = schema::typeExport("array");
    out["items"] = warningSchema();
    return out;
}
}  // namespace

json::Value detail::replySchema(json::Value raw) {
    if (auto* alternatives = raw.find("oneOf"); alternatives && alternatives->isArray()) {
        for (auto& variant : raw["oneOf"].asArray()) variant = replySchema(std::move(variant));
        return raw;
    }
    if (auto* alternatives = raw.find("anyOf"); alternatives && alternatives->isArray()) {
        for (auto& variant : raw["anyOf"].asArray()) variant = replySchema(std::move(variant));
        return raw;
    }
    const auto* type = raw.find("type");
    if (!type || !type->isString()) return raw;  // any JSON, including replies with diagnostics
    if (type->asString() != "object") {
        auto wrapped = json::Value::object(
            {{"type", "object"},
             {"properties", json::Value::object({{"result", raw}, {"warnings", warningArray()}})},
             {"required", json::Array{"result", "warnings"}},
             {"additionalProperties", false}});
        auto out = json::Value::object();
        out["oneOf"] = json::Value::array();
        out["oneOf"].push_back(std::move(raw));
        out["oneOf"].push_back(std::move(wrapped));
        return out;
    }
    if (!raw.find("properties")) raw["properties"] = json::Value::object();
    auto* existing = raw["properties"].find("warnings");
    auto combined = warningArray();
    if (existing) {
        const auto old = *existing;
        const auto* oldType = old.find("type");
        if (oldType && *oldType == "array") {
            combined = old;
            combined.asObject().erase("maxItems");
            combined.asObject().erase("uniqueItems");
            if (const auto* items = old.find("items")) {
                const auto* itemType = items->find("type");
                if (itemType && *itemType == "object") {
                    combined["items"] = warningSchema();
                } else {
                    combined["items"] = json::Value::object();
                    combined["items"]["anyOf"] = json::Value::array();
                    combined["items"]["anyOf"].push_back(*items);
                    combined["items"]["anyOf"].push_back(warningSchema());
                }
            }
        } else {
            // A command-owned scalar/object warning keeps its value. Only
            // warning-bearing replies turn it into the first array entry.
            combined["items"] = json::Value::object();
            combined["items"]["anyOf"] = json::Value::array();
            combined["items"]["anyOf"].push_back(old);
            combined["items"]["anyOf"].push_back(warningSchema());
            auto variants = json::Value::array();
            variants.push_back(old);
            variants.push_back(std::move(combined));
            combined = json::Value::object();
            combined["anyOf"] = std::move(variants);
        }
    }
    raw["properties"]["warnings"] = std::move(combined);
    return raw;
}

void detail::appendWarnings(json::Value& result, const std::vector<Warning>& warnings) {
    if (warnings.empty()) return;
    if (!result.isObject()) {
        auto wrapped = json::Value::object({{"result", std::move(result)}});
        result = std::move(wrapped);
    }
    if (!result.find("warnings")) result["warnings"] = json::Value::array();
    if (!result["warnings"].isArray()) {
        auto previous = std::move(result["warnings"]);
        result["warnings"] = json::Value::array();
        result["warnings"].push_back(std::move(previous));
    }
    const std::size_t commandWarnings = result["warnings"].size();
    for (const auto& warning : warnings) {
        auto& entries = result["warnings"].asArray();
        const bool alreadyReported = std::any_of(
            entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(commandWarnings),
            [&](const json::Value& entry) {
                const auto* code = entry.find("code");
                const auto* message = entry.find("message");
                const auto* path = entry.find("path");
                return code && message && path && *code == warning.code &&
                       *message == warning.message && *path == warning.path;
            });
        if (alreadyReported) continue;
        auto value = json::Value::object(
            {{"code", warning.code}, {"message", warning.message}, {"path", warning.path}});
        if (!warning.reason.empty()) value["reason"] = warning.reason;
        result["warnings"].push_back(std::move(value));
    }
}

}  // namespace supple::cmd
