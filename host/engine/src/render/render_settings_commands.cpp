// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render.settings and render.preset.*: the settings that apply and where they
// are kept (ADR-0055).
#include "commands/command_helpers.h"
#include "render/render_args.h"
#include "render/render_commands.h"
#include "render/render_settings.h"

namespace supple::engine {
namespace {

// The codes of the render default and preset files these read and write.
std::vector<cmd::ErrorSpec> presetErrors(bool read, bool write) {
    std::vector<cmd::ErrorSpec> out = {{"render.preset_name",
                                        "neither or both of name and default, or a bad name",
                                        "name a preset or pass default: true"}};
    if (read) {
        out.push_back({"file.open", "a preset file cannot be opened", "check the folder"});
        out.push_back({"file.read", "a preset file cannot be read", "check the file"});
        out.push_back({"file.too_large", "a preset file is too large", "delete it"});
        out.push_back({"json.parse.*", "a preset file is not JSON", "fix or delete it"});
    }
    if (write) {
        out.push_back({"render.preset_write", "the presets folder cannot be made",
                       "check the user data folder"});
        out.push_back({"file.write", "a preset file cannot be written", "check the disk"});
        out.push_back({"file.sync", "a preset file cannot be synced", "check the disk"});
        out.push_back(
            {"file.sync_directory", "the presets folder cannot be synced", "check the disk"});
        out.push_back(
            {"file.sync_published", "a preset was written but not synced", "check the disk"});
    }
    return out;
}

json::Value originsJson(const RenderOrigins& from) {
    json::Value out = json::Value::object();
    for (const auto name : rs::fieldNames())
        if (auto it = from.find(std::string(name)); it != from.end()) out[name] = it->second;
    return out;
}

struct PresetSaveArgs {
    std::optional<std::string> name;
    bool isDefault = false;
    std::optional<rs::Settings> settings;
};
struct PresetNameArgs {
    std::optional<std::string> name;
    bool isDefault = false;
};
struct PresetLoadArgs {
    std::optional<std::string> name;
    bool isDefault = false;
    std::optional<rs::Settings> settings;
};

Status presetTarget(const std::optional<std::string>& name, bool isDefault) {
    if (name.has_value() == isDefault)
        return Error("render.preset_name", "give name or default: true", "/name",
                     "name a preset, or pass default: true for your render default");
    return okStatus();
}

schema::Schema<std::string> nameField() {
    return schema::string().doc("A preset name (render.preset.list)");
}

json::Value presetJson(const RenderPreset& preset) {
    auto out = json::Value::object({{"name", preset.name}, {"factory", preset.factory}});
    if (preset.damaged) {  // {name, factory, damaged: {code, path}}
        json::Value damaged = json::Value::object();
        damaged["code"] = preset.damaged->code;
        damaged["path"] = preset.damaged->path;
        out["damaged"] = std::move(damaged);
        return out;
    }
    out["settings"] = rs::toJson(preset.settings);
    return out;
}

}  // namespace

namespace {
Result<json::Value> renderSettings(const RenderArgs& a, Context& ctx) {
    auto& app = engine::app(ctx);
    auto source = sessionToRender(app, a.sel.branch, a.sel.version);
    if (!source) return std::move(source).error();
    auto resolved = resolveRenderArgs(app, *source, a);
    if (!resolved) return std::move(resolved).error();
    auto out =
        json::Value::object({{"effective", rs::toJson(resolved->effective)},
                             {"project", rs::toJson(projectRenderSettings(*source->project))}});
    out["default"] = resolved->userDefault ? rs::toJson(*resolved->userDefault) : json::Value();
    out["from"] = originsJson(resolved->from);
    return out;
}

void addRenderSettings(cmd::Registry& registry) {
    Command<RenderArgs, json::Value> c("render.settings", Kind::Query);
    c.summary = "The render settings that apply, and the layer each one comes from.";
    c.description =
        "effective: what a render with these arguments would use (every member filled in); "
        "project: project.render as stored; default: the user's render default (null if "
        "none); from: per member, args, project, default or built-in. Change the "
        "project's settings with project.set {render} or render.preset.load.";
    c.tags = {"render"};
    c.args = renderArgsSchema();
    c.errors = presetErrors(true, false);  // the render default
    c.errors.insert(c.errors.begin(),
                    {{"render.source", "branch and version are both given", "give one of them"},
                     {"history.version", "no such version", "history.list shows the versions"},
                     {"branch.unknown", "no such branch", "branch.list shows the branches"},
                     {"render.args", "an argument does not apply to this call",
                      "drop the argument the path names"},
                     {"render.secondary", "secondary is neither {format, bit_depth} nor \"none\"",
                      "e.g. {\"format\": \"flac\", \"bit_depth\": 16}"}});
    c.examples = {{"What File → Mix would do", j("{}"),
                   j(R"({"effective":"<any>","project":"<any>","default":null,
                               "from":"<any>"})"),
                   "song"}};
    c.run = renderSettings;
    registry.add(std::move(c));
}

void addRenderPresetList(cmd::Registry& registry) {
    Command<cmd::NoArgs, json::Value> c("render.preset.list", Kind::Query);
    c.summary = "Render presets, factory then user's, with settings.";
    c.description =
        "default: the user's render default, or null. Presets live in the user's data "
        "folder (render-presets/), shared by every project. A user preset that cannot "
        "be read is {name, factory: false, damaged: {code, path}}, as render.preset.load "
        "answers it; "
        "render.preset.delete removes it.";
    c.tags = {"render"};
    c.errors = presetErrors(true, false);  // the render default; a damaged preset is listed
    c.errors.erase(c.errors.begin());      // no name to give
    c.examples = {{"List", j("{}"), j(R"({"presets":"<any>","default":null})"), "empty"}};
    c.run = [](const cmd::NoArgs&, Context& ctx) -> Result<json::Value> {
        auto& app = engine::app(ctx);
        auto presets = listRenderPresets(app);
        if (!presets) return std::move(presets).error();
        json::Value list = json::Value::array();
        for (const auto& preset : *presets) list.push_back(presetJson(preset));
        auto user = loadRenderDefault(app);
        if (!user) return std::move(user).error();
        return json::Value::object({{"presets", std::move(list)},
                                    {"default", *user ? rs::toJson(**user) : json::Value()}});
    };
    registry.add(std::move(c));
}

Result<json::Value> renderPresetSave(const PresetSaveArgs& a, Context& ctx) {
    auto& app = engine::app(ctx);
    SUPPLE_TRY(presetTarget(a.name, a.isDefault));
    rs::Settings settings;
    if (a.settings)
        settings = *a.settings;
    else {
        auto resolved = resolveRenderArgs(app, app.view(), RenderArgs{});
        if (!resolved) return std::move(resolved).error();
        settings = resolved->effective;
    }
    SUPPLE_TRY(saveRenderPreset(app, a.name, settings));
    json::Value out = json::Value::object();
    if (a.name)
        out["name"] = *a.name;
    else
        out["default"] = true;
    return out;
}

void addRenderPresetSave(cmd::Registry& registry) {
    Command<PresetSaveArgs, json::Value> c("render.preset.save", Kind::Action);
    c.summary = "Save render settings as a named preset or the user's default.";
    c.description =
        "settings: what to save (default: the effective settings now). Never saved: "
        "stems.tracks, matrix and custom bounds, which belong to one project. A file per "
        "preset in the user's data folder; factory presets cannot be overwritten.";
    c.tags = {"render"};
    c.args = schema::object<PresetSaveArgs>("render_preset_save_args")
                 .field("name", &PresetSaveArgs::name, nameField())
                 .field("default", &PresetSaveArgs::isDefault)
                 .defaultValue(false)
                 .field("settings", &PresetSaveArgs::settings, rs::settingsSchema())
                 .build();
    c.errors = presetErrors(true, true);  // the default read for the effective settings
    c.errors.push_back(
        {"render.preset_factory", "a factory preset has that name", "save under another name"});
    c.examples = {{"A preset of FLAC files",
                   j(R"({"name":"Archive","settings":{"outputs":[{"format":"flac"}]}})"),
                   j(R"({"name":"Archive"})"), "empty"}};
    c.run = renderPresetSave;
    registry.add(std::move(c));
}

const schema::Schema<PresetLoadArgs>& presetLoadSchema() {
    static const auto value =
        schema::object<PresetLoadArgs>("render_preset_load_args")
            .field("name", &PresetLoadArgs::name, nameField())
            .field("default", &PresetLoadArgs::isDefault)
            .defaultValue(false)
            .field("settings", &PresetLoadArgs::settings,
                   rs::settingsSchema().doc("Recorded in history: what the preset held, which a "
                                            "merge takes instead of the preset."))
            .build();
    return value;
}

Result<rs::Settings> settingsToLoad(EngineApp& app, const PresetLoadArgs& a) {
    if (a.settings) return *a.settings;
    SUPPLE_TRY(app.history().unrecorded("the preset"));
    SUPPLE_TRY(presetTarget(a.name, a.isDefault));
    if (a.name) return findRenderPreset(app, *a.name);
    auto user = loadRenderDefault(app);
    if (!user) return std::move(user).error();
    if (!*user)
        return Error("render.preset_unknown", "no user default saved", "/default",
                     "render.preset.save {default: true} first");
    return std::move(**user);
}

Result<json::Value> renderPresetLoad(const PresetLoadArgs& a, Context& ctx) {
    auto& app = engine::app(ctx);
    const auto settings = settingsToLoad(app, a);
    if (!settings) return settings.error();
    model::EditTxn& t = app.txn();
    model::Project p = t.project();
    p.render = rs::toJson(*settings);
    t.setProject(std::move(p));
    ctx.setResolvedArgs(presetLoadSchema().encode({a.name, a.isDefault, *settings}));
    return json::Value::object({{"render", rs::toJson(*settings)}});
}

void addRenderPresetLoad(cmd::Registry& registry) {
    Command<PresetLoadArgs, json::Value> c("render.preset.load", Kind::Edit);
    c.summary = "Replace the project's render settings with a preset (one undo step).";
    c.tags = {"render"};
    c.args = presetLoadSchema();
    c.errors = presetErrors(true, false);
    c.errors.push_back(
        {"render.preset_unknown", "no preset with that name", "render.preset.list shows them"});
    c.examples = {
        {"A factory preset", j(R"({"name":"WAV 24-bit"})"), j(R"({"render":"<any>"})"), "empty"}};
    c.run = renderPresetLoad;
    registry.add(std::move(c));
}

void addRenderPresetDelete(cmd::Registry& registry) {
    Command<PresetNameArgs, json::Value> c("render.preset.delete", Kind::Action);
    c.summary = "Delete one of the user's render presets, or the user's render default.";
    c.description =
        "It never reads the file, so a damaged preset (render.preset.list: damaged) is "
        "removed too.";
    c.tags = {"render"};
    c.args = schema::object<PresetNameArgs>("render_preset_delete_args")
                 .field("name", &PresetNameArgs::name, nameField())
                 .field("default", &PresetNameArgs::isDefault)
                 .defaultValue(false)
                 .build();
    c.errors = presetErrors(false, false);
    c.errors.push_back(
        {"render.preset_factory", "factory presets cannot be deleted", "delete one of your own"});
    c.errors.push_back(
        {"render.preset_write", "the preset file cannot be removed", "check the user data folder"});
    c.errors.push_back({"render.preset_unknown", "no preset with that name, or no default",
                        "render.preset.list shows them"});
    c.examples = {
        {"Delete a preset", j(R"({"name":"Archive"})"), j(R"({"deleted":true})"), "render_preset"}};
    c.run = [](const PresetNameArgs& a, Context& ctx) -> Result<json::Value> {
        auto& app = engine::app(ctx);
        SUPPLE_TRY(presetTarget(a.name, a.isDefault));
        SUPPLE_TRY(deleteRenderPreset(app, a.name));
        return json::Value::object({{"deleted", true}});
    };
    registry.add(std::move(c));
}

}  // namespace

void registerRenderSettingsCommands(cmd::Registry& registry) {
    addRenderSettings(registry);
    addRenderPresetList(registry);
    addRenderPresetSave(registry);
    addRenderPresetLoad(registry);
    addRenderPresetDelete(registry);
}
}  // namespace supple::engine
