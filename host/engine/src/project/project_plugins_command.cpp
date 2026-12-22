// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.plugins: what a project or a recovery would load, read without loading it.
#include "commands/command_helpers.h"

namespace supple::engine {
namespace {

struct PluginsArgs {
    std::optional<std::string> path;
    std::optional<bool> templateProject;  // path is a project template (folder or file)
    std::optional<std::string> session;   // what project.recover {session} would open
    std::optional<bool> autosave;         // what project.recover {autosave} would open
    std::optional<std::string> autosaveFile;
};

Status checkSource(const PluginsArgs& a) {
    const bool autosave = a.autosave.value_or(false);
    if (int(a.path.has_value()) + int(a.session.has_value()) + int(autosave) != 1)
        return Error("project.plugins_args", "give exactly one of path, session and autosave: true",
                     "/path", "path for a project file, session or autosave for a recovery");
    if (a.autosaveFile && !autosave)
        return Error("project.plugins_args", "autosave_file needs autosave: true", "/autosave_file",
                     "add autosave: true");
    if (a.templateProject.value_or(false) && !a.path)
        return Error("project.plugins_args", "template needs path", "/template", "give path");
    return {};
}

json::Value installedJson(const host::PluginInfo& p) {
    return json::Value::object({{"id", p.id},
                                {"name", p.name},
                                {"vendor", p.vendor},
                                {"version", p.version},
                                {"path", p.path.string()}});
}

json::Value strings(const std::vector<std::string>& values) {
    json::Value out = json::Value::array();
    for (const auto& v : values) out.push_back(v);
    return out;
}

json::Value pluginJson(const ProjectPlugin& p) {
    json::Value suspect;
    if (!p.suspectBuild.empty())
        suspect = json::Value::object({{"build", p.suspectBuild},
                                       {"attribution", p.attribution},
                                       {"incidents", strings(p.incidents)}});
    return json::Value::object(
        {{"format", p.format},
         {"id", p.id},
         {"name", p.name},
         {"vendor", p.vendor},
         {"version", p.version},
         {"uses", p.uses},
         {"branches", strings(p.branches)},
         {"resolved", p.resolved ? installedJson(*p.resolved) : json::Value()},
         {"mode", std::string(loadModeName(p.mode))},
         {"stock", p.stock},
         {"bridgeable", p.bridgeable},
         {"suspect", std::move(suspect)}});
}

Result<json::Value> projectPlugins(const PluginsArgs& a, Context& ctx) {
    SUPPLE_TRY(checkSource(a));
    EngineApp& app = engine::app(ctx);
    std::vector<schema::Warning> warnings;
    auto found =
        a.path ? app.projectPlugins(*a.path, a.templateProject.value_or(false), &warnings)
               : app.recoverPlugins(a.session.value_or(""), a.autosaveFile.value_or(""), &warnings);
    if (!found) return a.path ? std::move(found).error().at("/path") : std::move(found).error();
    for (const auto& w : warnings) ctx.warn(w.code, w.message, w.path);
    auto out = json::Value::object({{"source", found->source}});
    if (!found->autosave.empty()) out["autosave"] = found->autosave;
    out["path"] = found->path;
    out["hash"] = found->hash;
    out["catalogue_empty"] = found->catalogueEmpty;
    out["plugins"] = json::Value::array();
    for (const auto& p : found->plugins) out["plugins"].push_back(pluginJson(p));
    return out;
}

void addProjectPlugins(cmd::Registry& registry) {
    Command<PluginsArgs, json::Value> c("project.plugins", Kind::Query);
    c.summary = "Plug-ins a project or recovery names, and any a crash report suspects.";
    c.description =
        "Reads the file as project.open would and loads nothing: no plug-in, no probe. Every "
        "branch's head is read, not the history steps behind them. plugins lists each "
        "(format, id) once with the name, vendor and version the file saves, uses (its fx in "
        "the saved branch), branches, mode (this run's plugin.override), stock and bridgeable, "
        "and resolved: the installed plug-in (id, name, vendor, version, path) from the "
        "catalogue as it stands, or null (not installed, or the catalogue is empty: "
        "catalogue_empty says it is, and no scan was started; plugin.scan first). suspect is "
        "null, or says that a crash report points at it and the installed file is that build "
        "(build same), that version when the report names no build (version), or could not "
        "be checked against it (unreadable): attribution (fault_in_image or active_token) and "
        "the incidents, newest first. A plug-in is never loaded to find out. hash is the "
        "SHA-256 of the file's bytes: pass it to project.open as expect_hash so the check and "
        "the load read the same file. template: true reads a project template (a folder or "
        "file) instead. Recovery is checked the same way, before it opens anything: session "
        "reads the autosave project.recover {session} would open, autosave: true the one "
        "project.recover {autosave: true} would (autosave_file names one, as there). The "
        "result's source says which, and autosave names the file read: pass it to "
        "project.recover as autosave_file so the check and the load read one file. Give "
        "exactly one of path, session and autosave. project.open and project.recover also "
        "warn (project.suspect_plugin) of a plug-in still on the normal load.";
    c.tags = {"project"};
    c.args = schema::object<PluginsArgs>("project_plugins_args")
                 .field("path", &PluginsArgs::path)
                 .field("template", &PluginsArgs::templateProject)
                 .field("session", &PluginsArgs::session,
                        schema::string().doc("A session project.recoverable lists"))
                 .field("autosave", &PluginsArgs::autosave,
                        schema::boolean().doc("The open project's newer autosave"))
                 .field("autosave_file", &PluginsArgs::autosaveFile,
                        schema::string().doc("With autosave: which one, as offered"))
                 .build();
    c.errors = {{"file.open", "the file cannot be read", "check the path"},
                {"schema.invalid", "the file has problems", "details list each with its path"},
                {"project.plugins_args", "the source is not exactly one of path, session, autosave",
                 "give one"},
                {"recover.unknown_session", "no unsaved project of that name was left behind",
                 "project.recoverable lists them"},
                {"recover.no_autosave", "no autosave is newer than the saved file",
                 "open the project as saved"}};
    c.examples = {
        {"Which plug-ins", j(R"({"path": "example-project.json"})"),
         j(R"({"source": "file", "path": "<any>", "hash": "<any>", "catalogue_empty": "<any>", "plugins": "<any>"})"),
         "saved"}};
    c.run = projectPlugins;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerProjectPluginsCommand(cmd::Registry& registry) { addProjectPlugins(registry); }

}  // namespace supple::engine
