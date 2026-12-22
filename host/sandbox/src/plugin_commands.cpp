// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// plugin.list, plugin.load, plugin.remove and plugin.describe.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_helpers.h"
#include "supple/commands/scan.h"

namespace supple::sandbox {

namespace {
struct PluginListArgs {
    std::optional<std::string> filter;
    bool rescan = false;
};
using plugin_commands::Listing;
using plugin_commands::PluginList;

struct LoadArgs {
    std::string plugin;
    std::optional<std::int64_t> position;
};
struct LoadResult {
    std::string instance, name;
    bool semantic = false;
    std::vector<std::string> chain;
};

struct InstanceArgs {
    std::string instance;
};
struct ChainResult {
    std::vector<std::string> chain;
};

enum class Detail { Summary, Full };
struct DescribeArgs {
    std::string instance;
    Detail detail = Detail::Summary;
};
struct DescribeResult {
    std::string plugin, name;
    json::Value params;
    std::optional<std::string> patchType;
    std::optional<json::Value> patchSchema;
    std::string description;
    std::optional<std::string> docs;
    bool statusAvailable = false;
    std::optional<json::Value> problems;
    std::optional<std::vector<std::string>> inactive;
    std::optional<json::Value> noteNames;
};

std::string rangeText(const json::Value& e) {
    const std::string type = e.find("type") ? e.find("type")->asString() : "";
    if (type == "enum") {
        std::string s;
        for (const auto& c : e.find("choices")->asArray())
            s += (s.empty() ? "" : "|") + c.asString();
        return s;
    }
    if (type == "bool") return "on|off";
    std::string s = json::writeCompact(*e.find("min")) + ".." + json::writeCompact(*e.find("max"));
    if (const auto* u = e.find("unit")) s += " " + u->asString();
    if (const auto* c = e.find("curve"); c && c->asString() != "linear") s += ", " + c->asString();
    return s;
}

Result<DescribeResult> describePlugin(Session& s, const DescribeArgs& a) {
    auto inst = s.instance(a.instance);
    if (!inst) return std::move(inst).error();
    host::Instance& in = **inst;
    DescribeResult r;
    r.plugin = in.info().id;
    r.name = in.info().name;
    // A failed query is reported, not fatal: the description still helps.
    auto status = in.pluginStatus();
    if (!status)
        r.problems = host::statusFailure(status.error());
    else if (!status->isNull()) {
        r.statusAvailable = true;
        r.problems = *status->find("problems");
    }
    if (auto names = in.noteNames(); names && !names->empty()) {
        static constexpr const char* kPitch[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                                 "F#", "G",  "G#", "A",  "A#", "B"};
        json::Value arr = json::Value::array();
        for (const auto& n : *names) {
            auto e = json::Value::object({{"key", static_cast<std::int64_t>(n.key)}});
            if (n.key >= 0 && n.key <= 127)
                e["note"] = std::string(kPitch[n.key % 12]) + std::to_string(n.key / 12 - 1);
            e["name"] = n.name;
            if (n.channel >= 0) e["channel"] = static_cast<std::int64_t>(n.channel);
            if (n.port >= 0) e["port"] = static_cast<std::int64_t>(n.port);
            arr.push_back(std::move(e));
        }
        r.noteNames = std::move(arr);
    }
    const bool full = a.detail == Detail::Full;
    if (in.info().semantic) {
        // The values first: reading them may refresh the schema cache, so take
        // the (current) schema reference after it.
        auto values = s.paramGet(a.instance);
        if (!values) return std::move(values).error();
        const json::Value& schema = s.schema(a.instance);
        json::Value params = json::Value::object();
        std::vector<std::string> inactive;
        if (const json::Value* entries = schema.find("params"); entries && entries->isObject()) {
            for (const auto& m : entries->asObject()) {
                const json::Value* active = m.value.find("active");
                const bool applies = !(active && active->isBool() && !active->asBool());
                if (!applies) inactive.push_back(m.key);
                const json::Value* cur = values->find(m.key);
                if (!cur || !cur->find("value"))
                    return Error(
                        "sandbox.plugin_contract",
                        r.name + " did not provide a current value for '" + m.key + "'",
                        "/params/" + m.key + "/value",
                        "Restart or replace the plugin; its parameter query is incomplete.");
                if (full) {
                    json::Value e = m.value;
                    if (cur) {
                        e["value"] = *cur->find("value");
                        if (const auto* t = cur->find("text")) e["text"] = *t;
                    }
                    params[m.key] = std::move(e);
                } else if (applies) {
                    const std::string group =
                        m.value.find("group") ? m.value.find("group")->asString() : "main";
                    std::string line = m.key + " = " +
                                       (cur && cur->find("text") ? cur->find("text")->asString()
                                                                 : std::string("?")) +
                                       "  (" + rangeText(m.value) + ")";
                    if (!params.find(group)) params[group] = json::Value::array();
                    params[group].push_back(std::move(line));
                }
            }
        }
        r.params = std::move(params);
        if (!inactive.empty()) r.inactive = std::move(inactive);
        if (const auto* t = schema.find("patch_type"); t && t->isString())
            r.patchType = t->asString();
        if (full && schema.find("patch")) r.patchSchema = *schema.find("patch");
        if (const auto* d = schema.find("docs"); d && d->isString() && !d->asString().empty())
            r.docs = d->asString();
        auto d = s.describe(a.instance, !full);
        if (d) r.description = *d;
        return r;
    }
    json::Value params = json::Value::object();
    for (const auto& p : in.params()) {
        const auto v = in.paramValue(p.id);
        if (!v)
            return Error("sandbox.plugin_contract",
                         r.name + " did not provide a current value for '" + p.name + "'",
                         "/params/" + std::to_string(p.id) + "/value",
                         "Restart or replace the plugin; clap.params.get_value failed.");
        const std::string text = v ? in.paramText(p.id, *v).valueOr("") : "";
        if (full) {
            auto e = json::Value::object({{"name", p.name}});
            if (!p.module.empty()) e["module"] = p.module;
            e["min"] = p.min;
            e["max"] = p.max;
            e["default"] = p.def;
            if (v) e["value"] = *v;
            e["text"] = text;
            params[std::to_string(p.id)] = std::move(e);
        } else {
            const std::string group = p.module.empty() ? "main" : p.module;
            if (!params.find(group)) params[group] = json::Value::array();
            params[group].push_back(p.name + " = " + text + "  (id " + std::to_string(p.id) + ")");
        }
    }
    r.params = std::move(params);
    r.description = in.info().description;
    return r;
}
}  // namespace

void registerPluginCommands(cmd::Registry& registry, const ExamplePlugins& ex) {
    const std::string I = ex.instrument, F = ex.effect;
    // plugin.list
    {
        Command<PluginListArgs, PluginList> c("plugin.list", Kind::Query, Exposure::McpTool);
        c.summary = "List the CLAP and VST3 plugins the sandbox can load.";
        c.description =
            "Scans the plugin path once. rescan: true reads new and changed plugins, and tries "
            "those that failed again. filter matches the id or name, case-insensitively. Load "
            "one with plugin.load.";
        c.tags = {"plugin"};
        c.args = schema::object<PluginListArgs>("plugin_list_args")
                     .field("filter", &PluginListArgs::filter,
                            schema::string().doc("Text to match in the id or name."))
                     .field("rescan", &PluginListArgs::rescan)
                     .defaultValue(false)
                     .build();
        c.result = plugin_commands::listSchema(Listing::Sandbox);
        c.examples = {{"List everything", obj("{}"),
                       obj(R"({"plugins": "<any>", "scan": "<any>"})"), "empty"}};
        c.run = [](const PluginListArgs& a, Context& ctx) -> Result<PluginList> {
            auto list = S(ctx).plugins(a.rescan ? host::Rescan::Failed : host::Rescan::No);
            if (!list) return std::move(list).error();
            return pluginList(Listing::Sandbox, *list, S(ctx).pluginScanReport(),
                              a.filter.value_or(""));
        };
        registry.add(std::move(c));
    }

    // plugin.load
    {
        Command<LoadArgs, LoadResult> c("plugin.load", Kind::Edit, Exposure::McpTool);
        c.summary = "Load a plugin into the chain and return its instance id.";
        c.description =
            "plugin is an id from plugin.list or a .clap path. An instrument goes first in the "
            "chain, anything else last, unless position says otherwise (instruments must stay "
            "first). Then describe it with plugin.describe.";
        c.tags = {"plugin", "chain"};
        c.args = schema::object<LoadArgs>("plugin_load_args")
                     .field("plugin", &LoadArgs::plugin,
                            schema::string().minLength(1).doc("Plugin id or .clap path."))
                     .field("position", &LoadArgs::position,
                            schema::integer().min(0).doc("Chain index (0 = first)."))
                     .build();
        c.result = schema::object<LoadResult>("plugin_load")
                       .field("instance", &LoadResult::instance)
                       .field("name", &LoadResult::name)
                       .field("semantic", &LoadResult::semantic)
                       .field("chain", &LoadResult::chain, stringList())
                       .build();
        c.errors = {
            {"sandbox.unknown_plugin", "no plugin with that id or path",
             "closest ids in the hint; see plugin.list"},
            {"sandbox.chain_order", "an instrument would not be first, or a second instrument",
             "remove the existing instrument or load an effect"},
            {"sandbox.position", "position past the end of the chain", "0 .. chain length"}};
        c.examples = {
            {"Load an instrument", obj(R"({"plugin": ")" + I + R"("})"),
             obj(R"({"instance": "in_1", "name": "<any>", "semantic": "<any>", "chain": ["in_1"]})"),
             "empty"},
            {"Add an effect after the instrument", obj(R"({"plugin": ")" + F + R"("})"),
             obj(R"({"instance": "in_3", "name": "<any>", "semantic": "<any>", "chain": ["in_1", "in_2", "in_3"]})"),
             "synth_loaded"}};
        c.run = [](const LoadArgs& a, Context& ctx) -> Result<LoadResult> {
            Session& s = S(ctx);
            std::optional<std::size_t> pos;
            if (a.position) pos = static_cast<std::size_t>(*a.position);
            auto id = s.load(a.plugin, pos);
            if (!id) return std::move(id).error();
            host::Instance* in = s.instance(*id).value();
            return LoadResult{*id, in->info().name, in->info().semantic, s.chain()};
        };
        registry.add(std::move(c));
    }

    // plugin.remove
    {
        Command<InstanceArgs, ChainResult> c("plugin.remove", Kind::Edit, Exposure::McpTool);
        c.summary = "Remove a plugin instance from the chain.";
        c.description = "Unloads the instance; its id is not reused.";
        c.tags = {"plugin", "chain"};
        c.args = schema::object<InstanceArgs>("instance_args")
                     .field("instance", &InstanceArgs::instance, instanceField())
                     .build();
        c.result = schema::object<ChainResult>("chain")
                       .field("chain", &ChainResult::chain, stringList())
                       .build();
        c.errors = {
            {"sandbox.unknown_instance", "no such instance", "the hint lists loaded instances"}};
        c.examples = {{"Remove the effect", obj(R"({"instance": "in_2"})"),
                       obj(R"({"chain": ["in_1"]})"), "synth_loaded"}};
        c.run = [](const InstanceArgs& a, Context& ctx) -> Result<ChainResult> {
            SUPPLE_TRY(S(ctx).remove(a.instance));
            return ChainResult{S(ctx).chain()};
        };
        registry.add(std::move(c));
    }

    // plugin.describe
    {
        Command<DescribeArgs, DescribeResult> c("plugin.describe", Kind::Query, Exposure::McpTool);
        c.summary = "Describe an instance: parameters, patch format, and current problems.";
        c.description =
            "detail summary: parameters grouped as compact 'key = value (range)' lines plus a "
            "prose description of the current sound. detail full: every parameter's schema entry "
            "with current value and text, and the patch JSON Schema. inactive lists the "
            "parameters that do not apply with the current values (summary leaves them out): "
            "their entries carry \"active\": false, and active_when says what makes them apply "
            "(another parameter's values), or their module is not in the patch (add it with "
            "patch.merge). Semantic plugins are programmed with param.set (physical units) or "
            "patch.merge.";
        c.tags = {"plugin", "params"};
        c.args = schema::object<DescribeArgs>("plugin_describe_args")
                     .field("instance", &DescribeArgs::instance, instanceField())
                     .field("detail", &DescribeArgs::detail,
                            schema::enumeration<Detail>(
                                {{Detail::Summary, "summary"}, {Detail::Full, "full"}}))
                     .defaultValue(Detail::Summary)
                     .build();
        c.result = schema::object<DescribeResult>("plugin_description")
                       .field("plugin", &DescribeResult::plugin)
                       .field("name", &DescribeResult::name)
                       .field("params", &DescribeResult::params)
                       .field("patch_type", &DescribeResult::patchType)
                       .field("patch_schema", &DescribeResult::patchSchema)
                       .field("description", &DescribeResult::description)
                       .field("docs", &DescribeResult::docs)
                       .field("status_available", &DescribeResult::statusAvailable,
                              schema::boolean().doc("The instance supplied its current problems"))
                       .field("problems", &DescribeResult::problems,
                              schema::any().doc("Current plugin problems: code, message, scope, "
                                                "line when known, hint, silent; scope host when "
                                                "unreadable"))
                       .field("inactive", &DescribeResult::inactive,
                              stringList().doc("Parameters that do not apply now"))
                       .field("note_names", &DescribeResult::noteNames,
                              schema::any().doc(
                                  "Active MIDI note map (CLAP note-name), when the plugin "
                                  "declares one: array of {key, note, name[, channel, port]}."))
                       .build();
        c.examples = {
            {"Summarize the effect", obj(R"({"instance": "in_2"})"),
             obj(R"({"plugin": ")" + F +
                 R"(", "name": "<any>", "params": "<any>", "patch_type": "<any>", "description": "<any>", "status_available": false})"),
             "synth_loaded"}};
        c.run = [](const DescribeArgs& a, Context& ctx) { return describePlugin(S(ctx), a); };
        registry.add(std::move(c));
    }
}

}  // namespace supple::sandbox
