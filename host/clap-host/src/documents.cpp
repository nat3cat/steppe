// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "documents.h"

#include <cmath>
#include <optional>
#include <set>
#include <utility>

#include "supple/json/get.h"
#include "supple/json/json.h"

namespace supple::host::documents {

namespace {

std::optional<double> finite(const json::Value& object, std::string_view key) {
    const auto* value = object.find(key);
    if (!value || !value->isNumber() || !std::isfinite(value->asDouble())) return {};
    return value->asDouble();
}
bool whole(double value) { return std::trunc(value) == value; }

// The array under `key` of a document of this schema.
const json::Value* list(const json::Value& document, std::string_view schema,
                        std::string_view key) {
    const auto* found = document.find(key);
    return json::text(document, "schema") == schema && found && found->isArray() ? found : nullptr;
}

bool validRange(const json::Value& entry, bool integers) {
    const auto min = finite(entry, "min"), max = finite(entry, "max");
    return min && max && *min <= *max && (!integers || (whole(*min) && whole(*max)));
}

bool validChoices(const json::Value& entry) {
    std::set<std::string> seen;
    for (const auto& choice : json::items(entry, "choices"))
        if (!choice.isString() || choice.asString().empty() ||
            !seen.insert(choice.asString()).second)
            return false;
    return !seen.empty();
}

bool validProblem(const json::Value& problem) {
    for (const char* key : {"code", "message", "scope", "hint"})
        if (json::text(problem, key).empty()) return false;
    const auto* silent = problem.find("silent");
    const auto* line = problem.find("line");
    return silent && silent->isBool() && (!line || (line->isInt() && line->asInt() > 0));
}

}  // namespace

bool validSemanticSchema(const json::Value& schema, std::span<const ParamInfo> params) {
    std::set<std::uint32_t> expected, seen;
    for (const auto& p : params) expected.insert(p.id);
    const auto* entries = schema.find("params");
    if (!entries || !entries->isObject()) return false;
    for (const auto& [key, entry] : entries->asObject()) {
        const auto id = finite(entry, "id");
        if (key.empty() || json::text(entry, "name").empty() || !id || *id < 0 ||
            *id > UINT32_MAX || !whole(*id) || !seen.insert(static_cast<std::uint32_t>(*id)).second)
            return false;
        const auto type = json::text(entry, "type");
        const bool valid = type == "float" || type == "int" ? validRange(entry, type == "int")
                           : type == "enum"                 ? validChoices(entry)
                                                            : type == "bool";
        if (!valid) return false;
    }
    return seen == expected;
}

Error rejection(std::string_view text, std::string_view what) {
    Error e("host.semantic.rejected", std::string(what) + " was rejected by the plugin");
    if (const auto parsed = json::parse(text); parsed && parsed->isArray())
        for (const auto& item : parsed->asArray())
            e.details.emplace_back(json::text(item, "code"), json::text(item, "message"),
                                   json::text(item, "path"), json::text(item, "hint"));
    if (e.details.size() == 1) return Error(e.details.front());
    return e;
}

Result<json::Value> status(std::string_view text) {
    auto document = json::parse(text);
    if (!document) return std::move(document).error();
    const auto* problems = list(*document, "supple.plugin-status/1.0", "problems");
    bool valid = problems != nullptr;
    for (const auto& problem : json::items(*document, "problems"))
        valid = valid && validProblem(problem);
    if (valid) return document;
    return Error("host.status_contract", "The plugin returned an invalid status document.", {},
                 "Restart or replace the plugin; it must implement supple.plugin-status/1.0.");
}

Result<json::Value> factoryPatches(std::string_view text) {
    auto document = json::parse(text);
    if (!document) return std::move(document).error();
    const auto* patches = list(*document, "supple.factory-patches/1.0", "patches");
    bool valid = patches != nullptr;
    std::set<std::string> names;
    for (const auto& patch : json::items(*document, "patches")) {
        const auto name = json::text(patch, "name");
        const auto* schema = patch.find("schema");
        valid = valid && !name.empty() && name.size() <= 64 && names.insert(name).second &&
                schema && schema->isString();
    }
    if (valid) return *patches;
    return Error("host.factory_patches_contract", "The plugin returned invalid factory patches.",
                 {}, "Restart or replace the plugin; it must report supple.factory-patches/1.0.");
}

Result<json::Value> trace(std::string_view text, const std::string& plugin) {
    auto document = json::parse(text);
    if (!document || list(*document, "supple.trace/1.0", "traces")) return document;
    return Error("host.trace", plugin + " wrote a trace that is not supple.trace/1.0", {},
                 "report the plugin's trace to its developer");
}

Result<Instance::Picture> picture(std::string_view bytes, const std::string& plugin) {
    constexpr std::size_t kHeader = 8, kMaxSide = 16384;
    if (bytes.size() < kHeader)
        return Error("host.picture", plugin + " wrote a picture without its size");
    const auto u32 = [&](std::size_t at) {  // little-endian
        std::size_t value = 0;
        for (std::size_t k = 4; k-- > 0;)
            value = value << 8 | static_cast<std::uint8_t>(bytes[at + k]);
        return value;
    };
    const std::size_t width = u32(0), height = u32(4);
    if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide ||
        bytes.size() != kHeader + width * height * 4)
        return Error("host.picture", plugin + " wrote a picture whose size and pixels disagree");
    Instance::Picture p;
    p.width = static_cast<int>(width);
    p.height = static_cast<int>(height);
    p.rgba.assign(bytes.begin() + kHeader, bytes.end());
    return p;
}

}  // namespace supple::host::documents
