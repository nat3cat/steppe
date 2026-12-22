// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// param.* and patch.*.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_helpers.h"

namespace supple::sandbox {

namespace {
struct ParamGetArgs {
    std::string instance;
    std::optional<std::vector<std::string>> keys;
};
struct ParamSetArgs {
    std::string instance;
    json::Value values;
};
struct ValuesResult {
    json::Value values;
};

enum class PatchDetail { Changed, Full };
struct PatchGetArgs {
    std::string instance;
    PatchDetail detail = PatchDetail::Changed;
};
struct PatchResult {
    json::Value patch;
};
struct PatchArgs {
    std::string instance;
    json::Value patch;
};
struct MergeResult {
    json::Value changed;
    std::string description;
    std::optional<std::vector<std::string>> inactive;
};
}  // namespace

void registerParamCommands(cmd::Registry& registry) {
    // param.get
    {
        Command<ParamGetArgs, ValuesResult> c("param.get", Kind::Query, Exposure::McpTool);
        c.summary = "Read parameter values (physical value and display text).";
        c.description =
            "keys: semantic keys (e.g. \"filter.cutoff\"); omit for all. Third-party plugins: CLAP "
            "ids or names; values are CLAP values.";
        c.tags = {"params"};
        c.args = schema::object<ParamGetArgs>("param_get_args")
                     .field("instance", &ParamGetArgs::instance, instanceField())
                     .field("keys", &ParamGetArgs::keys, stringList())
                     .build();
        c.result = schema::object<ValuesResult>("param_values")
                       .field("values", &ValuesResult::values)
                       .build();
        c.errors = {{"sandbox.unknown_param", "no parameter with that key",
                     "closest key in the hint; see plugin.describe"}};
        c.examples = {{"Read one value", obj(R"({"instance": "in_2", "keys": ["gain"]})"),
                       obj(R"({"values": {"gain": {"value": 0.0, "text": "<any>"}}})"),
                       "synth_loaded"}};
        c.run = [](const ParamGetArgs& a, Context& ctx) -> Result<ValuesResult> {
            std::vector<std::string> keys = a.keys.value_or(std::vector<std::string>{});
            auto v = S(ctx).paramGet(a.instance, keys);
            if (!v) return std::move(v).error();
            return ValuesResult{std::move(*v)};
        };
        registry.add(std::move(c));
    }

    // param.set
    {
        Command<ParamSetArgs, ValuesResult> c("param.set", Kind::Edit, Exposure::McpTool);
        c.summary = "Set parameters in physical units; returns the values as applied.";
        c.description =
            "values: {key: number | \"unit string\" | enum key | bool}, e.g. {\"filter.cutoff\": "
            "\"1.2 kHz\", \"filter.mode\": \"lowpass\"}. All values are validated first; nothing "
            "changes if any is invalid. Third-party plugins: CLAP id or name keys with CLAP values "
            "or {\"text\": \"...\"}. A value that does not apply with the new values says "
            "\"active\": false (plugin.describe detail full says what makes it apply). Use "
            "patch.merge to change several sections at once.";
        c.tags = {"params"};
        c.args = schema::object<ParamSetArgs>("param_set_args")
                     .field("instance", &ParamSetArgs::instance, instanceField())
                     .field("values", &ParamSetArgs::values, schema::any().doc("Key -> value."))
                     .build();
        c.result = schema::object<ValuesResult>("param_values")
                       .field("values", &ValuesResult::values)
                       .build();
        c.errors = {
            {"sandbox.unknown_param", "no parameter with that key", "closest key in the hint"},
            {"params.out_of_range", "a value is outside its range",
             "the hint gives the valid range"},
            {"params.parse", "a unit string could not be read",
             "the hint shows the expected form"}};
        c.examples = {{"Set a level with a unit string",
                       obj(R"({"instance": "in_2", "values": {"gain": "-6 dB"}})"),
                       obj(R"({"values": {"gain": {"value": -6.0, "text": "<any>"}}})"),
                       "synth_loaded"}};
        c.run = [](const ParamSetArgs& a, Context& ctx) -> Result<ValuesResult> {
            auto v = S(ctx).paramSet(a.instance, a.values);
            if (!v) return std::move(v).error();
            return ValuesResult{std::move(*v)};
        };
        registry.add(std::move(c));
    }

    // patch.get
    {
        Command<PatchGetArgs, PatchResult> c("patch.get", Kind::Query, Exposure::McpTool);
        c.summary = "Get an instance's patch document (changed values or all).";
        c.description =
            "detail changed (default): only values that differ from the defaults, still a "
            "complete patch. detail full: every value. Semantic plugins only.";
        c.tags = {"patch"};
        c.args = schema::object<PatchGetArgs>("patch_get_args")
                     .field("instance", &PatchGetArgs::instance, instanceField())
                     .field("detail", &PatchGetArgs::detail,
                            schema::enumeration<PatchDetail>(
                                {{PatchDetail::Changed, "changed"}, {PatchDetail::Full, "full"}}))
                     .defaultValue(PatchDetail::Changed)
                     .build();
        c.result = schema::object<PatchResult>("patch").field("patch", &PatchResult::patch).build();
        c.errors = {{"sandbox.not_semantic", "the plugin has no semantic patch",
                     "use param.get / presets"}};
        c.examples = {{"Get the changed values", obj(R"({"instance": "in_2"})"),
                       obj(R"({"patch": "<any>"})"), "synth_loaded"}};
        c.run = [](const PatchGetArgs& a, Context& ctx) -> Result<PatchResult> {
            auto p = S(ctx).patchGet(a.instance, a.detail == PatchDetail::Changed);
            if (!p) return std::move(p).error();
            return PatchResult{std::move(*p)};
        };
        registry.add(std::move(c));
    }

    // patch.set
    {
        Command<PatchArgs, DescriptionResult> c("patch.set", Kind::Edit, Exposure::McpTool);
        c.summary = "Replace an instance's whole patch; returns a description of the result.";
        c.description =
            "patch: a complete patch document (see plugin.describe detail full for its schema); "
            "missing values take their defaults. Validated fully before anything changes. For "
            "partial edits use patch.merge.";
        c.tags = {"patch"};
        c.args = schema::object<PatchArgs>("patch_set_args")
                     .field("instance", &PatchArgs::instance, instanceField())
                     .field("patch", &PatchArgs::patch)
                     .build();
        c.result = schema::object<DescriptionResult>("description")
                       .field("description", &DescriptionResult::description)
                       .build();
        c.errors = {
            {"sandbox.not_semantic", "the plugin has no semantic patch", "use presets"},
            {"schema.invalid", "the patch has problems", "details list each with its path"}};
        c.examples = {
            {"Reset to defaults",
             obj(R"({"instance": "in_2", "patch": {"schema": "supple.test-gain-patch/1.0"}})"),
             obj(R"({"description": "<any>"})"), "synth_loaded"}};
        c.run = [](const PatchArgs& a, Context& ctx) -> Result<DescriptionResult> {
            auto d = S(ctx).patchSet(a.instance, a.patch);
            if (!d) return std::move(d).error();
            return DescriptionResult{std::move(*d)};
        };
        registry.add(std::move(c));
    }

    // patch.merge
    {
        Command<PatchArgs, MergeResult> c("patch.merge", Kind::Edit, Exposure::McpTool);
        c.summary = "Merge a partial patch (RFC 7396) into an instance.";
        c.description =
            "patch: only the values to change, e.g. {\"params\": {\"filter.cutoff\": \"800 Hz\"}}; "
            "null removes a value (back to its default). Returns the effective change (a minimal "
            "merge patch; {} if nothing changed) and a description of the new sound. inactive "
            "names the params it set that do not apply with the new values: they are kept, and "
            "heard once what their active_when names allows it (plugin.describe detail full).";
        c.tags = {"patch"};
        c.args = schema::object<PatchArgs>("patch_merge_args")
                     .field("instance", &PatchArgs::instance, instanceField())
                     .field("patch", &PatchArgs::patch)
                     .build();
        c.result = schema::object<MergeResult>("patch_merge")
                       .field("changed", &MergeResult::changed)
                       .field("description", &MergeResult::description)
                       .field("inactive", &MergeResult::inactive,
                              stringList().doc("Params set that do not apply now"))
                       .build();
        c.errors = {{"sandbox.not_semantic", "the plugin has no semantic patch", "use param.set"},
                    {"params.out_of_range", "a value is outside its range",
                     "the hint gives the valid range"}};
        c.examples = {{"Turn it down",
                       obj(R"({"instance": "in_2", "patch": {"params": {"gain": "-12 dB"}}})"),
                       obj(R"({"changed": {"params": {"gain": -12.0}}, "description": "<any>"})"),
                       "synth_loaded"}};
        c.run = [](const PatchArgs& a, Context& ctx) -> Result<MergeResult> {
            auto m = S(ctx).patchMerge(a.instance, a.patch);
            if (!m) return std::move(m).error();
            MergeResult r{std::move(m->changed), std::move(m->description), std::nullopt};
            if (!m->inactive.empty()) r.inactive = std::move(m->inactive);
            return r;
        };
        registry.add(std::move(c));
    }
}

}  // namespace supple::sandbox
