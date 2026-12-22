// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Project templates: whole projects with their media, to start new ones from.
#include <set>

#include "commands/command_helpers.h"
#include "project/preset_store.h"
#include "supple/base/files.h"

namespace supple::engine {
namespace {

// A template is a folder, <dir>/<name>/project.json with media/; an older one
// is a single file, <dir>/<name>.json, with absolute media paths.
struct TemplateLocation {
    fs::path folder, legacy;
    bool folderExists() const {
        std::error_code ec;
        return fs::is_regular_file(folder / "project.json", ec);
    }
    bool legacyExists() const {
        std::error_code ec;
        return fs::is_regular_file(legacy, ec);
    }
};

// The single files; the names are checked alike for both.
PresetStore legacyTemplates(const EngineApp& app) {
    return {app.options().projectTemplateDir,
            {"project template", "template.name", "template.exists", "template.unknown",
             "project.template.list"}};
}

// A template being replaced waits as .staging/old-<tag>/<name> until the new one,
// .staging/new-<tag>, has its place. A run that ended in between left both: the old one goes back,
// as if the save had not been asked for.
void restoreReplacedTemplates(const fs::path& templates) {
    const fs::path staging = templates / ".staging";
    std::error_code ec;
    for (const auto& entry : listFolder(staging, ec)) {
        const fs::path& old = entry.path();
        const std::string name = old.filename().string();
        if (!name.starts_with("old-")) continue;
        const auto restore = [&](const fs::path& folder, const fs::path& to) {
            std::error_code failed;
            fs::rename(folder, to, failed);
            if (!failed) fs::remove_all(staging / ("new-" + name.substr(4)), failed);
        };
        std::error_code kind;
        if (fs::is_regular_file(old / "project.json", kind)) {
            // An earlier version left it, without its name.
            fs::path to = templates / "Restored template";
            for (int n = 2; fs::exists(to, kind); ++n)
                to = templates / ("Restored template " + std::to_string(n));
            restore(old, to);
            continue;
        }
        for (const auto& replaced : listFolder(old, kind)) {
            const fs::path to = templates / replaced.path().filename();
            if (fs::is_regular_file(to / "project.json", kind))
                fs::remove_all(replaced.path(), kind);  // the new one is there
            else
                restore(replaced.path(), to);
        }
        fs::remove(old, kind);
    }
    fs::remove(staging, ec);  // only when empty
}

Result<TemplateLocation> projectTemplateAt(const EngineApp& app, const std::string& name) {
    auto legacy = legacyTemplates(app).path(name);
    if (!legacy) return std::move(legacy).error();
    if (name.front() == '.')
        return Error("template.name", "a template name cannot start with a dot", "/name",
                     "use a name that starts with a letter or digit");
    restoreReplacedTemplates(app.options().projectTemplateDir);
    return TemplateLocation{app.options().projectTemplateDir / name, std::move(*legacy)};
}

// Writes the template into a staging folder, then puts it in place (a
// replaced template is removed only once the new one is there).
Status publishProjectTemplate(EngineApp& app, const TemplateLocation& at, bool replace,
                              std::vector<schema::Warning>* warnings) {
    if ((at.folderExists() || at.legacyExists()) && !replace)
        return Error("template.exists",
                     "a project template named " + at.folder.filename().string() + " exists",
                     "/name", "choose another name or set replace: true");
    const std::string tag = uniqueFileTag();
    const fs::path staging = at.folder.parent_path() / ".staging";
    const fs::path fresh = staging / ("new-" + tag), old = staging / ("old-" + tag),
                   replaced = old / at.folder.filename();
    std::error_code ec;
    fs::create_directories(staging, ec);
    if (auto written = app.writeTemplate(fresh, warnings); !written) {
        fs::remove_all(fresh, ec);
        return written;
    }
    const bool moved = fs::exists(at.folder, ec);
    if (moved) fs::create_directories(old, ec);
    if (moved && !ec) fs::rename(at.folder, replaced, ec);
    if (!ec) fs::rename(fresh, at.folder, ec);
    if (ec) {
        const std::string why = ec.message();
        std::error_code ignored;
        if (moved && !fs::exists(at.folder, ignored)) fs::rename(replaced, at.folder, ignored);
        fs::remove(old, ignored);  // only when empty
        fs::remove_all(fresh, ignored);
        return Error("template.write", "cannot save " + at.folder.string() + ": " + why, "/name",
                     "check the templates folder's permissions and free space");
    }
    fs::remove_all(old, ec);
    fs::remove(at.legacy, ec);
    fs::remove(staging, ec);  // only when empty
    return {};
}

struct ProjectTemplateSaveArgs {
    std::string name;
    bool replace = false;
};

struct TemplateSaveResult {
    std::string path;
    std::optional<std::vector<schema::Warning>> warnings;  // plug-in states not read
};

struct ProjectTemplateLoadResult {
    std::string name;
};

struct ProjectTemplateEntry {
    std::string name, path;
};

struct ProjectTemplateListResult {
    std::vector<ProjectTemplateEntry> templates;
};

struct NameArgs {
    std::string name;
};

struct PathResult {
    std::string path;
};

void addProjectTemplateSave(cmd::Registry& registry) {
    cmd::Command<ProjectTemplateSaveArgs, TemplateSaveResult> c("project.template.save",
                                                                cmd::Kind::Action);
    c.summary = "Save the whole project as a named project template.";
    c.description =
        "Writes the project as it is now (tracks, FX and their states, routing, items, "
        "settings; not the history) to a folder of its own in the user's templates "
        "directory, with a copy of every audio file it uses. The project keeps its own file. "
        "replace: true replaces a template of that name. warnings: running plug-ins whose "
        "current state could not be read; the template has the state each had before.";
    c.tags = {"project", "presets"};
    c.args = schema::object<ProjectTemplateSaveArgs>("project_template_save_args")
                 .field("name", &ProjectTemplateSaveArgs::name, schema::string().minLength(1))
                 .field("replace", &ProjectTemplateSaveArgs::replace)
                 .defaultValue(false)
                 .build();
    c.result = schema::object<TemplateSaveResult>("project_template_save_result")
                   .field("path", &TemplateSaveResult::path)
                   .field("warnings", &TemplateSaveResult::warnings,
                          schema::arrayOf(schema::object<schema::Warning>("save_warning")
                                              .field("code", &schema::Warning::code)
                                              .field("message", &schema::Warning::message)
                                              .field("path", &schema::Warning::path)
                                              .build()))
                   .build();
    c.errors = {
        {"template.exists", "the name already exists", "choose another name or set replace: true"},
        {"media.missing", "an audio file the project uses is gone",
         "restore it, or remove the items that use it"}};
    c.examples = {
        {"Save the band setup", j(R"({"name":"Band"})"), j(R"({"path":"<any>"})"), "song"}};
    c.run = [](const ProjectTemplateSaveArgs& a, cmd::Context& ctx) -> Result<TemplateSaveResult> {
        auto& app = ctx.service<EngineApp>();
        SUPPLE_TRY(legacyTemplates(app).checkNewName(a.name));
        auto at = projectTemplateAt(app, a.name);
        if (!at) return std::move(at).error();
        std::vector<schema::Warning> warnings;
        SUPPLE_TRY(publishProjectTemplate(app, *at, a.replace, &warnings));
        for (const auto& w : warnings) ctx.warn(w.code, w.message, w.path);
        TemplateSaveResult result{at->folder.string(), {}};
        if (!warnings.empty()) result.warnings = std::move(warnings);
        return result;
    };
    addChecked(registry, std::move(c));
}

Result<ProjectTemplateLoadResult> projectTemplateLoad(const NameArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    auto at = projectTemplateAt(app, a.name);
    if (!at) return std::move(at).error();
    if (!at->folderExists() && !at->legacyExists())
        return Error("template.unknown", "no project template " + a.name, "/name",
                     "use project.template.list to find a saved name");
    std::vector<schema::Warning> warnings;
    SUPPLE_TRY(app.openTemplate(at->folderExists() ? at->folder : at->legacy, &warnings));
    for (const auto& w : warnings) ctx.warn(w.code, w.message, w.path);
    return ProjectTemplateLoadResult{app.head().project->name};
}

void addProjectTemplateLoad(cmd::Registry& registry) {
    cmd::Command<NameArgs, ProjectTemplateLoadResult> c("project.template.load", cmd::Kind::Action);
    c.summary = "Start a new, unsaved project from a project template.";
    c.description =
        "Replaces the current project and its history, like project.new: unsaved changes are "
        "lost, so save first. The new project has no file until project.save {path} and "
        "gets its own copy of the template's audio; the template itself is never changed.";
    c.tags = {"project", "presets"};
    c.args = schema::object<NameArgs>("project_template_load_args")
                 .field("name", &NameArgs::name, schema::string().minLength(1))
                 .build();
    c.result = schema::object<ProjectTemplateLoadResult>("project_template_load_result")
                   .field("name", &ProjectTemplateLoadResult::name)
                   .build();
    c.examples = {{"Start from the band setup", j(R"({"name":"Band"})"), j(R"({"name":"<any>"})"),
                   "song_with_project_template"}};
    c.run = projectTemplateLoad;
    addChecked(registry, std::move(c));
}

Result<ProjectTemplateListResult> projectTemplateList(const NoArgs&, cmd::Context& ctx) {
    const fs::path& dir = ctx.service<EngineApp>().options().projectTemplateDir;
    restoreReplacedTemplates(dir);
    ProjectTemplateListResult result;
    std::error_code ec;
    const auto entries = listFolder(dir, ec);
    std::set<std::string> folders;
    for (const auto& e : entries) {
        const std::string name = e.path().filename().string();
        std::error_code kind;
        if (name.front() == '.') continue;  // .staging
        if (e.is_directory(kind) && fs::is_regular_file(e.path() / "project.json", kind)) {
            folders.insert(name);
            result.templates.push_back({name, e.path().string()});
        }
    }
    for (const auto& e : entries) {  // older single files
        std::error_code kind;
        const std::string stem = e.path().stem().string();
        if (e.is_regular_file(kind) && e.path().extension() == ".json" && stem.front() != '.' &&
            !folders.contains(stem))
            result.templates.push_back({stem, e.path().string()});
    }
    std::sort(result.templates.begin(), result.templates.end(),
              [](const auto& x, const auto& y) { return x.name < y.name; });
    return result;
}

void addProjectTemplateList(cmd::Registry& registry) {
    cmd::Command<NoArgs, ProjectTemplateListResult> c("project.template.list", cmd::Kind::Query);
    c.summary = "List saved project templates by name and path.";
    c.tags = {"project", "presets"};
    c.args = schema::object<NoArgs>("project_template_list_args").build();
    auto entry = schema::object<ProjectTemplateEntry>("project_template_entry")
                     .field("name", &ProjectTemplateEntry::name)
                     .field("path", &ProjectTemplateEntry::path)
                     .build();
    c.result =
        schema::object<ProjectTemplateListResult>("project_template_list_result")
            .field("templates", &ProjectTemplateListResult::templates, schema::arrayOf(entry))
            .build();
    c.examples = {{"None yet", j("{}"), j(R"({"templates":[]})"), "empty"}};
    c.run = projectTemplateList;
    addChecked(registry, std::move(c));
}

Result<PathResult> projectTemplateDelete(const NameArgs& a, cmd::Context& ctx) {
    auto at = projectTemplateAt(ctx.service<EngineApp>(), a.name);
    if (!at) return std::move(at).error();
    if (!at->folderExists()) {
        auto file = legacyTemplates(app(ctx)).remove(a.name);
        if (!file) return std::move(file).error();
        return PathResult{file->string()};
    }
    std::error_code ec;
    fs::remove_all(at->folder, ec);
    if (ec)
        return Error("template.unknown",
                     "cannot delete " + at->folder.string() + ": " + ec.message(), "/name",
                     "check the templates folder's permissions");
    fs::remove(at->legacy, ec);
    return PathResult{at->folder.string()};
}

void addProjectTemplateDelete(cmd::Registry& registry) {
    cmd::Command<NameArgs, PathResult> c("project.template.delete", cmd::Kind::Action);
    c.summary = "Delete a saved project template by name.";
    c.tags = {"project", "presets"};
    c.args = schema::object<NameArgs>("project_template_delete_args")
                 .field("name", &NameArgs::name, schema::string().minLength(1))
                 .build();
    c.result = schema::object<PathResult>("project_template_delete_result")
                   .field("path", &PathResult::path)
                   .build();
    c.errors = {
        {"template.unknown", "no template has that name", "use a name from project.template.list"}};
    c.examples = {{"Delete the band setup", j(R"({"name":"Band"})"), j(R"({"path":"<any>"})"),
                   "song_with_project_template"}};
    c.run = projectTemplateDelete;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerProjectTemplateCommands(cmd::Registry& registry) {
    addProjectTemplateSave(registry);
    addProjectTemplateLoad(registry);
    addProjectTemplateList(registry);
    addProjectTemplateDelete(registry);
}

}  // namespace supple::engine
