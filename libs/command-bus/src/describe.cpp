// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/ascii.h>
#include <supple/cmd/describe.h>
#include <algorithm>
#include "bus_detail.h"

namespace supple::cmd {
namespace {
std::string stringField(const json::Value& value, std::string_view key) {
    const auto* member = value.find(key);
    return member && member->isString() ? member->asString() : std::string{};
}
}  // namespace

json::Value groupIndex(const json::Value& groupsResult) {
    auto out = json::Value::object({{"columns", json::Value::array()}});
    for (auto column : {"group", "count", "summary"}) out["columns"].push_back(column);
    out["groups"] = json::Value::array();
    if (const auto* groups = groupsResult.find("groups"); groups && groups->isArray())
        for (const auto& item : groups->asArray()) {
            json::Value row = json::Value::array();
            row.push_back(stringField(item, "name"));
            const auto* count = item.find("count");
            row.push_back(count && count->isNumber() ? count->asInt() : 0LL);
            row.push_back(stringField(item, "summary"));
            out["groups"].push_back(std::move(row));
        }
    out["hint"] =
        "describe {group: <name>} lists a group's commands; describe {text: <words>} searches "
        "names and summaries; describe {command: <name>} gives one command's arguments.";
    return out;
}
json::Value rowIndex(const json::Value& listResult) {
    auto out = json::Value::object({{"columns", json::Value::array()}});
    for (auto column : {"name", "kind", "summary"}) out["columns"].push_back(column);
    out["namespaces"] = json::Value::object();
    bool truncated = false;
    std::size_t rows = 0;
    if (const auto* commands = listResult.find("commands"); commands && commands->isArray())
        for (const auto& item : commands->asArray()) {
            if (stringField(item, "exposure") == "internal") continue;
            if (rows == kIndexRowCap) {
                truncated = true;
                break;
            }
            ++rows;
            const auto name = stringField(item, "name");
            auto& group = out["namespaces"][Registry::groupOf(name)];
            if (!group.isArray()) group = json::Value::array();
            json::Value row = json::Value::array();
            row.push_back(name);
            row.push_back(stringField(item, "kind"));
            row.push_back(stringField(item, "summary"));
            group.push_back(std::move(row));
        }
    if (rows == 0) {
        std::string given, others;
        const auto* filters = listResult.find("filters");
        std::string group, text;
        if (filters && filters->isObject())
            for (const auto& member : filters->asObject()) {
                if (member.value.isString()) {
                    given +=
                        (given.empty() ? "" : ", ") + member.key + " " + member.value.asString();
                    if (member.key == "group") group = member.value.asString();
                    if (member.key == "text") text = member.value.asString();
                }
            }
        if (const auto* named = listResult.find("groups"); named && named->isArray())
            for (const auto& name : named->asArray())
                others += (others.empty() ? "" : ", ") + name.asString();
        std::string hint =
            "No command matches" + (given.empty() ? std::string() : " " + given) + ".";
        if (!text.empty())
            hint += " text searches command names and one-line summaries, in any case.";
        if (!others.empty())
            hint +=
                group.empty()
                    ? " Groups whose line mentions it: " + others + "."
                    : " Not in this group; in other groups whose line mentions it: " + others + ".";
        hint += group.empty() ? " describe {} lists the groups, describe {group: <name>} a group's "
                                "commands."
                              : " describe {group: " + group +
                                    "} alone lists the whole group; "
                                    "describe {} lists the groups.";
        out["hint"] = std::move(hint);
    }
    if (truncated) {
        out["truncated"] = true;
        out["hint"] =
            "More commands match than are shown: narrow the filter with group, kind, tag or a "
            "longer text.";
    }
    return out;
}
namespace {
// A pattern worth keeping in a compact view names its choices, like ^(audio|midi)$.
bool enumeratingPattern(const json::Value& pattern) {
    return pattern.isString() && pattern.asString().find('|') != std::string::npos;
}
// One schema as the compact view shows it; `depth` is how many more levels of object
// properties are spelled out (arrays and alternatives do not spend a level). Below that an
// object lists its field names under `fields`, or, without `shapes`, only its type.
json::Value compactSchema(const json::Value& schema, int depth, bool shapes) {
    if (!schema.isObject()) return schema;
    auto out = json::Value::object();
    for (auto key : {"title", "type", "description", "enum", "const"})
        if (const auto* value = schema.find(key)) out[key] = *value;
    if (const auto* pattern = schema.find("pattern"); pattern && enumeratingPattern(*pattern))
        out["pattern"] = *pattern;
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            auto list = json::Value::array();
            for (const auto& variant : alternatives->asArray())
                list.push_back(compactSchema(variant, depth, shapes));
            out[key] = std::move(list);
        }
    if (const auto* items = schema.find("items"))
        out["items"] = compactSchema(*items, depth, shapes);
    if (const auto* properties = schema.find("properties");
        properties && properties->isObject() && !properties->asObject().empty()) {
        if (depth > 0) {
            auto fields = json::Value::object();
            for (const auto& member : properties->asObject())
                fields[member.key] = compactSchema(member.value, depth - 1, shapes);
            out["properties"] = std::move(fields);
            if (const auto* required = schema.find("required");
                required && required->isArray() && !required->asArray().empty())
                out["required"] = *required;
        } else if (shapes) {
            auto names = json::Value::array();
            for (const auto& member : properties->asObject()) names.push_back(member.key);
            out["fields"] = std::move(names);
        }
    }
    return out;
}
// A field's type as one word or phrase: "integer", "array of object", "string (a|b)".
std::string typePhrase(const json::Value& schema) {
    if (!schema.isObject()) return "any";
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            std::string out;
            for (const auto& variant : alternatives->asArray())
                out += (out.empty() ? "" : " or ") + typePhrase(variant);
            return out.empty() ? "any" : out;
        }
    const auto* type = schema.find("type");
    if (!type || !type->isString()) return "any";
    std::string out = type->asString();
    if (out == "array") {
        if (const auto* items = schema.find("items")) out += " of " + typePhrase(*items);
    } else if (const auto* pattern = schema.find("pattern");
               pattern && enumeratingPattern(*pattern)) {
        auto choices = pattern->asString();
        if (choices.starts_with("^(") && choices.ends_with(")$"))
            choices = choices.substr(2, choices.size() - 4);
        out += " (" + choices + ")";
    }
    return out;
}
// The densest view: each object's top-level fields as [field, type, description] rows, the
// columns named once as describe's other answers do.
json::Value compactTable(const json::Value& schema) {
    if (!schema.isObject()) return schema;
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            auto out = json::Value::object();
            if (const auto* title = schema.find("title")) out["title"] = *title;
            auto list = json::Value::array();
            for (const auto& variant : alternatives->asArray())
                list.push_back(compactTable(variant));
            out[key] = std::move(list);
            return out;
        }
    const auto* properties = schema.find("properties");
    if (!properties || !properties->isObject() || properties->asObject().empty())
        return compactSchema(schema, 0, false);
    auto out = json::Value::object();
    for (auto key : {"title", "description"})
        if (const auto* value = schema.find(key)) out[key] = *value;
    out["columns"] = json::Value::array();
    for (auto column : {"field", "type", "description"}) out["columns"].push_back(column);
    out["rows"] = json::Value::array();
    for (const auto& member : properties->asObject()) {
        auto row = json::Value::array();
        row.push_back(member.key);
        row.push_back(typePhrase(member.value));
        row.push_back(stringField(member.value, "description"));
        out["rows"].push_back(std::move(row));
    }
    if (const auto* required = schema.find("required");
        required && required->isArray() && !required->asArray().empty())
        out["required"] = *required;
    return out;
}
}  // namespace
json::Value compactDescribe(json::Value described, std::size_t budget) {
    if (json::writeCompact(described).size() < budget) return described;
    const auto* full = described.find("result");
    if (!full || !full->isObject()) return described;
    const auto fullSize = json::writeCompact(*full).size();
    const auto name = stringField(described, "name");
    const auto* version = described.find("version");
    const auto qualified =
        version && version->isNumber() ? name + "@" + std::to_string(version->asInt()) : name;
    // Spell out as many levels as fit, then the top-level fields with nested objects' field
    // names, then each object's top-level fields as rows (kept even if still over).
    constexpr int kDeepest = 6;
    const auto group = Registry::groupOf(name);
    json::Value trial;
    for (int depth = kDeepest; depth >= 0; --depth) {
        const auto shape = depth > 1 ? "result: objects spelled out " + std::to_string(depth) +
                                           " levels deep, then their field names under `fields`"
                           : depth == 1
                               ? std::string(
                                     "result: top-level fields with types and descriptions, "
                                     "nested objects as their field names under `fields`")
                               : std::string(
                                     "result: each object's top-level fields as [field, type, "
                                     "description] rows");
        trial = described;
        trial["result"] = depth > 0 ? compactSchema(*full, depth, true) : compactTable(*full);
        trial["result_view"] = "compact";
        trial["hint"] = "Compact " + shape +
                        ". Full schema (replies are validated against it): exec "
                        "registry.describe {command: " +
                        qualified + "}, the registry export or the Markdown reference for group " +
                        group + ".";
        if (json::writeCompact(trial).size() < budget) break;
    }
    if (json::writeCompact(trial["result"]).size() >= fullSize) return described;
    return trial;
}
Error unknownGroup(std::string_view group, const json::Value& groupsResult) {
    // A musician can know the word (such as "send") without knowing
    // which group owns it. Suggest a group without silently redirecting.

    std::string names, suggestion;
    int best = 0;
    if (const auto* groups = groupsResult.find("groups"); groups && groups->isArray())
        for (const auto& item : groups->asArray()) {
            if (!names.empty()) names += ", ";
            const auto name = stringField(item, "name");
            names += name;
            const auto summary = stringField(item, "summary");
            int score = 0;
            if (ascii::equalsIgnoreCase(name, group))
                score = 3;
            else if (group.size() >= 3 && ascii::containsIgnoreCase(summary, group))
                score = ascii::startsWithIgnoreCase(summary, group) ? 2 : 1;
            if (score > best) {
                suggestion = "Try describe {group: " + name + "}. " + summary + " ";
                best = score;
            }
        }
    return Error(
        "command.unknown_group", "unknown command group \"" + std::string(group) + "\"", "/group",
        suggestion + "A group is the part of a command name before its first '.'. Choose from " +
            names + ". describe {} lists them with one line each.");
}
json::Value mcpTool(const CommandMetadata& info, json::Value input) {
    json::Value tool = json::Value::object();
    std::string name = info.name;
    std::replace(name.begin(), name.end(), '.', '_');
    tool["name"] = name;
    tool["title"] = info.summary;
    // Some clients index only the first line or omit the title altogether.
    const auto& usage = info.mcpHint.empty() ? info.description : info.mcpHint;
    std::string text = info.summary;
    if (!usage.empty() && usage != text) text += " " + usage;
    tool["description"] = std::move(text);
    if (const auto* properties = input.find("properties"); properties && properties->isObject()) {
        auto& fields = input["properties"].asObject();
        std::vector<std::string> recorded;
        for (const auto& field : fields)
            if (field.value.find("x-recorded")) recorded.push_back(field.key);
        for (const auto& key : recorded) fields.erase(key);
        for (auto& field : fields) {
            auto* unit = field.value.find("x-unit");
            if (!unit || !unit->isString()) continue;
            auto* description = field.value.find("description");
            std::string updated = description && description->isString()
                                      ? description->asString() + " "
                                      : std::string{};
            // core-schema's own description of a unit field already says strings are taken,
            // which makes its x-unit-strings flag redundant here.
            auto* strings = field.value.find("x-unit-strings");
            const bool said = strings && strings->isBool() && strings->asBool();
            updated += "(" + unit->asString() + (said ? ")" : "; accepts quantity strings)");
            field.value["description"] = std::move(updated);
            if (said) field.value.asObject().erase("x-unit-strings");
        }
    }
    // The schema's own name only repeats the tool's, in a list every client reads whole.
    if (input.isObject()) input.asObject().erase("title");
    tool["inputSchema"] = std::move(input);
    tool["annotations"] = json::Value::object();
    tool["annotations"]["readOnlyHint"] = info.kind == Kind::Query;
    tool["annotations"]["destructiveHint"] = info.kind == Kind::Action;
    tool["annotations"]["idempotentHint"] =
        info.name.ends_with(".set") || info.name.ends_with(".merge");
    return tool;
}

json::Value mcpToolList(const Registry& registry, bool allTools) {
    json::Value tools = json::Value::array();
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal ||
            (!allTools && info->exposure != Exposure::McpTool) || registry.find(info->name) != info)
            continue;
        tools.push_back(mcpTool(*info, info->argsSchema));
    }
    return tools;
}

}  // namespace supple::cmd
