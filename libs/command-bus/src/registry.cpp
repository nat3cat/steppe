// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/ascii.h>
#include <supple/base/closest.h>
#include <supple/cmd/bus.h>
#include <supple/cmd/describe.h>
#include <supple/product.h>
#include <algorithm>
#include <set>
#include "bus_detail.h"

namespace supple::cmd {
namespace {
[[maybe_unused]] bool validName(std::string_view name) {
    if (name.empty()) return false;
    bool segmentStart = true;
    for (char ch : name) {
        if (ch == '.') {
            if (segmentStart) return false;
            segmentStart = true;
        } else if (segmentStart) {
            if (ch < 'a' || ch > 'z') return false;
            segmentStart = false;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-'))
            return false;
    }
    return !segmentStart;
}
json::Value exampleJson(const Example& example) {
    return json::Value::object({{"title", example.title},
                                {"args", example.args},
                                {"result", example.result},
                                {"fixture", example.fixture}});
}
}  // namespace

namespace detail {
std::string kindName(Kind kind) {
    switch (kind) {
        case Kind::Query:
            return "query";
        case Kind::Edit:
            return "edit";
        case Kind::Action:
            return "action";
    }
    return {};
}
std::string exposureName(Exposure exposure) {
    switch (exposure) {
        case Exposure::McpTool:
            return "mcp-tool";
        case Exposure::McpExec:
            return "mcp-exec";
        case Exposure::Internal:
            return "internal";
    }
    return {};
}
json::Value commandJson(const CommandInfo& info) {
    auto out = json::Value::object({{"name", info.name},
                                    {"version", info.version},
                                    {"kind", kindName(info.kind)},
                                    {"exposure", exposureName(info.exposure)},
                                    {"summary", info.summary},
                                    {"description", info.description},
                                    {"tags", json::Value::array()}});
    if (!info.mcpHint.empty()) out["mcp_hint"] = info.mcpHint;
    for (const auto& tag : info.tags) out["tags"].push_back(tag);
    out["args"] = info.argsSchema;
    out["result"] = info.resultSchema;
    out["errors"] = json::Value::array();
    for (const auto& error : info.errors) {
        auto item =
            json::Value::object({{"code", error.code}, {"when", error.when}, {"hint", error.hint}});
        out["errors"].push_back(std::move(item));
    }
    out["examples"] = json::Value::array();
    for (const auto& example : info.examples) out["examples"].push_back(exampleJson(example));
    return out;
}
Result<CommandName> parseCommandName(std::string_view command) {
    const auto at = command.find('@');
    if (at == std::string_view::npos) return CommandName{std::string(command), 0};
    std::string name(command.substr(0, at));
    auto suffix = command.substr(at + 1);
    if (suffix.empty() || suffix.front() == '0')
        return Error("command.version", "invalid command version", "/command",
                     "use @ followed by a positive integer");
    int version = 0;
    for (char ch : suffix) {
        if (ch < '0' || ch > '9' || version > 1000000)
            return Error("command.version", "invalid command version", "/command",
                         "use @ followed by a positive integer");
        version = version * 10 + (ch - '0');
    }
    return CommandName{std::move(name), version};
}
}  // namespace detail

Registry::Registry() { detail::addBuiltinCommands(*this); }
void Registry::addInfo(CommandInfo info) {
    assert(!info.argsSchema.isNull() && !info.resultSchema.isNull());
    info.resultSchema = detail::replySchema(std::move(info.resultSchema));
    assert(validName(info.name) && info.version > 0 && info.summary.size() <= 80);
    assert(info.exposure == Exposure::Internal || !info.examples.empty());
    auto key = std::pair{info.name, info.version};
    assert(!commands_.contains(key));
    commands_.emplace(std::move(key), std::make_shared<CommandInfo>(std::move(info)));
}
const CommandInfo* Registry::find(std::string_view name, int version) const {
    if (version) {
        auto it = commands_.find({std::string(name), version});
        return it == commands_.end() ? nullptr : it->second.get();
    }
    const CommandInfo* found = nullptr;
    auto it = commands_.lower_bound({std::string(name), 0});
    while (it != commands_.end() && it->first.first == name) {
        found = it->second.get();
        ++it;
    }
    return found;
}
std::vector<const CommandInfo*> Registry::all() const {
    std::vector<const CommandInfo*> out;
    out.reserve(commands_.size());
    for (const auto& [key, value] : commands_) {
        (void)key;
        out.push_back(value.get());
    }
    return out;
}
namespace {
json::Value groupsJson(const Registry& registry, std::string_view group) {
    auto result = json::Value::object({{"groups", json::Value::array()}});
    for (const auto& info : registry.groupInfos()) {
        if (!group.empty() && info.name != group) continue;
        auto item = json::Value::object({{"name", info.name},
                                         {"count", static_cast<long long>(info.commands)},
                                         {"summary", info.summary}});
        result["groups"].push_back(std::move(item));
    }
    return result;
}
}  // namespace
Result<json::Value> Registry::groupsResult(std::string_view group) const {
    auto result = groupsJson(*this, group);
    if (!group.empty() && result.find("groups")->asArray().empty())
        return unknownGroup(group, groupsJson(*this, {}));
    return result;
}
Result<json::Value> Registry::listResult(std::string_view tag, std::string_view kind,
                                         std::string_view text, std::string_view group) const {
    if (!kind.empty() && kind != "query" && kind != "edit" && kind != "action")
        return Error("command.invalid_args", "unknown kind \"" + std::string(kind) + "\"", "/kind",
                     "kind is one of query, edit, action (lowercase)");
    if (!group.empty() && groupsJson(*this, group).find("groups")->asArray().empty())
        return unknownGroup(group, groupsJson(*this, {}));
    if (!tag.empty()) {
        std::set<std::string> tags;
        for (auto* info : all()) tags.insert(info->tags.begin(), info->tags.end());
        if (!tags.count(std::string(tag))) {
            std::string names;
            for (const auto& known : tags) names += (names.empty() ? "" : ", ") + known;
            return Error("command.invalid_args", "unknown tag \"" + std::string(tag) + "\"", "/tag",
                         names.empty() ? "no command carries a tag; search with text instead"
                                       : "tag is one of " + names);
        }
    }
    auto result = json::Value::object({{"commands", json::Value::array()}});
    bool anyPublic = false;
    for (auto* info : all()) {
        if (!group.empty() && groupOf(info->name) != group) continue;
        if (!tag.empty() &&
            std::find(info->tags.begin(), info->tags.end(), tag) == info->tags.end())
            continue;
        if (!kind.empty() && detail::kindName(info->kind) != kind) continue;
        if (!text.empty() && !ascii::containsIgnoreCase(info->name, text) &&
            !ascii::containsIgnoreCase(info->summary, text))
            continue;
        if (info->exposure != Exposure::Internal) anyPublic = true;
        auto item = json::Value::object({{"name", info->name},
                                         {"version", info->version},
                                         {"kind", detail::kindName(info->kind)},
                                         {"summary", info->summary},
                                         {"exposure", detail::exposureName(info->exposure)}});
        result["commands"].push_back(std::move(item));
    }
    // The list holds internal commands too, which the index drops: a search that found only those
    // is as empty to the agent as one that found nothing.
    if (!anyPublic) {
        // Say which filters found nothing, so the hint can fit them.
        result["filters"] = json::Value::object();
        for (const auto& [key, value] : {std::pair<const char*, std::string_view>{"group", group},
                                         {"kind", kind},
                                         {"tag", tag},
                                         {"text", text}})
            if (!value.empty()) result["filters"][key] = std::string(value);
        // A word nothing's summary has may still be said by a group's line ("sidechain" is
        // route's): name those groups, those other than the one searched, for it is the wrong
        // group that the pointer is for.
        if (!text.empty()) {
            result["groups"] = json::Value::array();
            for (const auto& info : groupInfos())
                if (info.name != group && ascii::containsIgnoreCase(info.summary, text))
                    result["groups"].push_back(info.name);
        }
    }
    return result;
}
std::string Registry::groupOf(std::string_view commandName) {
    return std::string(commandName.substr(0, commandName.find('.')));
}
void Registry::describeGroup(std::string prefix, std::string summary) {
    assert(!prefix.empty() && prefix.find('.') == std::string::npos);
    assert(!summary.empty() && summary.size() <= kMaxGroupSummary);
    [[maybe_unused]] const bool added =
        groups_.emplace(std::move(prefix), std::move(summary)).second;
    assert(added);
}
std::vector<Registry::GroupInfo> Registry::groupInfos() const {
    std::map<std::string, std::size_t> counts;
    std::string last;
    for (const auto& [key, info] : commands_) {
        if (info->exposure == Exposure::Internal || key.first == last) continue;
        last = key.first;  // a command with several versions counts once
        ++counts[groupOf(key.first)];
    }
    std::vector<GroupInfo> out;
    for (const auto& [name, count] : counts) {
        const auto line = groups_.find(name);
        out.push_back({name, line == groups_.end() ? std::string() : line->second, count});
    }
    return out;
}
Result<const CommandInfo*> Registry::lookup(std::string_view name, int version) const {
    if (const auto* info = find(name, version)) return info;
    std::string versions;
    std::vector<std::string_view> names;
    for (const auto& [key, info] : commands_) {
        if (key.first == name)
            versions += (versions.empty() ? "" : ", ") + std::to_string(key.second);
        if (names.empty() || names.back() != key.first) names.push_back(key.first);
    }
    if (!versions.empty())
        return Error("command.version", "unknown version of \"" + std::string(name) + "\"",
                     "/command", "available versions: " + versions);
    std::string hint;
    for (int i = 0; i < 3 && !names.empty(); ++i) {
        auto choice = closestMatch(name, names);
        if (choice.empty()) break;
        if (!hint.empty()) hint += ", ";
        hint += choice;
        names.erase(std::remove(names.begin(), names.end(), choice), names.end());
    }
    return Error("command.unknown", "unknown command \"" + std::string(name) + "\"", "/command",
                 hint.empty() ? "describe {} lists the command groups, describe {group} a group's "
                                "commands, describe {text} searches (over a control socket: "
                                "registry.groups, registry.list)"
                              : "did you mean " + hint + "?");
}
json::Value Registry::exportJson() const {
    auto out = json::Value::object({{"schema", "supple.command-registry/1.0"},
                                    {"product", std::string(product::kName)},
                                    {"version", std::string(product::kVersion)},
                                    {"groups", json::Value::object()}});
    for (const auto& [name, summary] : groups_) out["groups"][name] = summary;
    out["commands"] = json::Value::object();
    for (auto* info : all())
        out["commands"][info->name + "@" + std::to_string(info->version)] =
            detail::commandJson(*info);
    return out;
}

}  // namespace supple::cmd
