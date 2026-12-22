// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// preset.*: the user's presets and factory patches.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_helpers.h"

namespace supple::sandbox {

namespace {
struct PresetSaveArgs {
    std::string instance, name;
    std::optional<std::vector<std::string>> tags;
    std::optional<std::string> notes;
};
struct PathResult {
    std::string path;
};
enum class PresetSource { User, Factory };
auto presetSourceSchema() {
    return schema::enumeration<PresetSource>(
        {{PresetSource::User, "user"}, {PresetSource::Factory, "factory"}});
}
struct PresetLoadArgs {
    std::string instance, name;
    PresetSource source = PresetSource::User;
};
struct PresetListArgs {
    std::optional<std::string> plugin;
    PresetSource source = PresetSource::User;
};
struct PresetEntry {
    std::string plugin, name;
    std::vector<std::string> tags;
    std::optional<bool> readOnly;
};
struct PresetListResult {
    std::vector<PresetEntry> presets;
};
}  // namespace

void registerPresetCommands(cmd::Registry& registry, const ExamplePlugins& ex) {
    const std::string F = ex.effect;
    // preset.save / preset.load / preset.list
    {
        Command<PresetSaveArgs, PathResult> c("preset.save", Kind::Action, Exposure::McpTool);
        c.summary = "Save an instance's current settings as a named preset.";
        c.description =
            "Stores the patch (semantic plugins) or the plugin state. Overwrites a preset of the "
            "same name for the same plugin. Names: 1-64 of A-Z a-z 0-9 space _ . + -.";
        c.tags = {"preset"};
        c.args = schema::object<PresetSaveArgs>("preset_save_args")
                     .field("instance", &PresetSaveArgs::instance, instanceField())
                     .field("name", &PresetSaveArgs::name, schema::string().minLength(1))
                     .field("tags", &PresetSaveArgs::tags, stringList())
                     .field("notes", &PresetSaveArgs::notes)
                     .build();
        c.result = schema::object<PathResult>("path").field("path", &PathResult::path).build();
        c.errors = {{"sandbox.preset_name", "the name has characters outside the allowed set",
                     "letters, digits, space _ . + -"}};
        c.examples = {{"Save", obj(R"({"instance": "in_2", "name": "Quiet", "tags": ["soft"]})"),
                       obj(R"({"path": "<any>"})"), "synth_loaded"}};
        c.run = [](const PresetSaveArgs& a, Context& ctx) -> Result<PathResult> {
            const auto tags = a.tags.value_or(std::vector<std::string>{});
            auto p = S(ctx).presetSave(a.instance, a.name, tags, a.notes.value_or(""));
            if (!p) return std::move(p).error();
            return PathResult{p->string()};
        };
        registry.add(std::move(c));
    }
    {
        Command<PresetLoadArgs, DescriptionResult> c("preset.load", Kind::Edit, Exposure::McpTool);
        c.summary = "Load a named preset into an instance.";
        c.description =
            "The preset must belong to the instance's plugin (see preset.list). source: factory "
            "applies a read-only factory patch; user (default) loads a saved preset.";
        c.tags = {"preset"};
        c.args = schema::object<PresetLoadArgs>("preset_load_args")
                     .field("instance", &PresetLoadArgs::instance, instanceField())
                     .field("name", &PresetLoadArgs::name, schema::string().minLength(1))
                     .field("source", &PresetLoadArgs::source, presetSourceSchema())
                     .defaultValue(PresetSource::User)
                     .build();
        c.result = schema::object<DescriptionResult>("description")
                       .field("description", &DescriptionResult::description)
                       .build();
        c.errors = {{"sandbox.unknown_preset", "no preset with that name for this plugin",
                     "closest names in the hint"}};
        c.examples = {{"Load", obj(R"({"instance": "in_2", "name": "Quiet"})"),
                       obj(R"({"description": "<any>"})"), "synth_with_preset"}};
        c.run = [](const PresetLoadArgs& a, Context& ctx) -> Result<DescriptionResult> {
            auto d = S(ctx).presetLoad(a.instance, a.name, a.source == PresetSource::Factory);
            if (!d) return std::move(d).error();
            return DescriptionResult{std::move(*d)};
        };
        registry.add(std::move(c));
    }
    {
        Command<PresetListArgs, PresetListResult> c("preset.list", Kind::Query, Exposure::McpTool);
        c.summary = "List user presets, or a plugin's read-only factory patches.";
        c.description =
            "source: user (default) lists saved presets. source: factory requires plugin and lists "
            "its immutable factory patches in declaration order.";
        c.tags = {"preset"};
        c.args = schema::object<PresetListArgs>("preset_list_args")
                     .field("plugin", &PresetListArgs::plugin)
                     .field("source", &PresetListArgs::source, presetSourceSchema())
                     .defaultValue(PresetSource::User)
                     .build();
        auto entry = schema::object<PresetEntry>("preset")
                         .field("plugin", &PresetEntry::plugin)
                         .field("name", &PresetEntry::name)
                         .field("tags", &PresetEntry::tags, stringList())
                         .field("read_only", &PresetEntry::readOnly)
                         .build();
        c.result = schema::object<PresetListResult>("preset_list")
                       .field("presets", &PresetListResult::presets, schema::arrayOf(entry))
                       .build();
        c.examples = {
            {"List the effect's presets", obj(R"({"plugin": ")" + F + R"("})"),
             obj(R"({"presets": [{"plugin": ")" + F + R"(", "name": "Quiet", "tags": ["soft"]}]})"),
             "synth_with_preset"}};
        c.run = [](const PresetListArgs& a, Context& ctx) -> Result<PresetListResult> {
            auto l = S(ctx).presetList(a.plugin.value_or(""), a.source == PresetSource::Factory);
            if (!l) return std::move(l).error();
            PresetListResult r;
            for (auto& p : *l)
                r.presets.push_back({p.plugin, p.name, p.tags,
                                     p.readOnly ? std::optional<bool>(true) : std::nullopt});
            return r;
        };
        registry.add(std::move(c));
    }
}

}  // namespace supple::sandbox
