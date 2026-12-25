// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Project commands: project.get, save, open and new, and session.describe.
#include "commands/command_helpers.h"
#include "supple/json/get.h"

namespace supple::engine {
namespace {

struct ProjectTimecode {
    std::string rate, start;  // as project.timecode saves them, defaults included
};

struct ProjectInfo {
    std::string name, path, branch;
    std::vector<std::string> branches;
    double sampleRate = 0, tempo = 0;
    std::string meter;
    ProjectTimecode timecode;
    std::int64_t version = 0;
    std::int64_t generation = 0;
    std::int64_t recoverable = 0;          // recordings project.recover can bring back
    bool autosaveAvailable = false;        // a newer autosave exists (not loaded)
    std::int64_t recoverableSessions = 0;  // unsaved projects earlier runs left behind
    std::optional<std::vector<schema::Warning>> warnings;
};

schema::Schema<schema::Warning> warningSchema(std::string_view title) {
    return schema::object<schema::Warning>(std::string(title))
        .field("code", &schema::Warning::code)
        .field("message", &schema::Warning::message)
        .field("path", &schema::Warning::path)
        .build();
}

schema::Schema<ProjectInfo> projectInfoSchema() {
    return schema::object<ProjectInfo>("project_info")
        .field("name", &ProjectInfo::name)
        .field("path", &ProjectInfo::path)
        .field("branch", &ProjectInfo::branch)
        .field("branches", &ProjectInfo::branches,
               schema::arrayOf(schema::string())
                   .doc("Every branch the project holds; the file keeps them all"))
        .field("sample_rate", &ProjectInfo::sampleRate)
        .field("tempo", &ProjectInfo::tempo)
        .field("meter", &ProjectInfo::meter)
        .field("timecode", &ProjectInfo::timecode,
               schema::object<ProjectTimecode>("project_timecode")
                   .field("rate", &ProjectTimecode::rate)
                   .field("start", &ProjectTimecode::start)
                   .build()
                   .doc("The timecode frame rate and the label at project time 0"))
        .field("version", &ProjectInfo::version)
        .field("generation", &ProjectInfo::generation)
        .field("recoverable", &ProjectInfo::recoverable)
        .field("autosave_available", &ProjectInfo::autosaveAvailable)
        .field("recoverable_sessions", &ProjectInfo::recoverableSessions,
               schema::integer().doc("Unsaved projects earlier runs left behind "
                                     "(project.recoverable lists them)"))
        .field("warnings", &ProjectInfo::warnings, schema::arrayOf(warningSchema("load_warning")))
        .build();
}

ProjectInfo projectInfo(EngineApp& app, const model::Session& s) {
    const auto m = s.timeMap->meterAt(1);
    const fs::path project = app.projectPath();
    return ProjectInfo{s.project->name,
                       project.string(),
                       app.versions().branch(),
                       app.versions().branches(),
                       s.project->sampleRate,
                       s.timeMap->bpmAt(0),
                       std::to_string(m.numerator) + "/" + std::to_string(m.denominator),
                       {std::string(sync::rateName(s.project->timecode.rate)),
                        sync::format(s.project->timecode.start, s.project->timecode.rate)},
                       static_cast<std::int64_t>(s.version),
                       static_cast<std::int64_t>(app.projectGeneration()),
                       static_cast<std::int64_t>(app.recoverable().size()),
                       !app.newerAutosave(project).empty(),
                       app.recoverableSessionCount(),
                       std::nullopt};
}

void addProjectGet(cmd::Registry& registry) {
    Command<NoArgs, ProjectInfo> c("project.get", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Show the project: name, rate, tempo, meter, file, version and branch.";
    c.tags = {"project"};
    c.description =
        "recoverable: recordings a crash left out of the project (project.recoverable). "
        "autosave_available: a newer autosave exists next to the file; open it as a project "
        "if you want it (nothing is loaded silently).";
    c.result = projectInfoSchema();
    c.examples = {
        {"A new project", j("{}"),
         j(R"({"name": "", "path": "", "branch": "main", "branches": ["main"], "sample_rate": 48000.0, "tempo": 120.0, "meter": "4/4", "timecode": {"rate": "30", "start": "00:00:00:00"}, "version": 0, "recoverable": 0, "generation": "<any>", "autosave_available": false, "recoverable_sessions": 0})"),
         "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<ProjectInfo> {
        EngineApp& app = engine::app(ctx);
        return projectInfo(app, app.view());
    };
    addChecked(registry, std::move(c));
}

struct SaveArgs {
    std::optional<std::string> path;
    bool history = false, job = false;
};

struct SaveResult {
    std::optional<std::string> path, job;
    std::optional<std::vector<schema::Warning>> warnings;  // plug-in states not read
};

const schema::Schema<SaveResult>& saveResultSchema() {
    static const auto schema = schema::object<SaveResult>("save_result")
                                   .field("path", &SaveResult::path)
                                   .field("warnings", &SaveResult::warnings,
                                          schema::arrayOf(warningSchema("save_warning")))
                                   .field("job", &SaveResult::job)
                                   .build();
    return schema;
}

SaveResult saved(const EngineApp& app, const std::vector<schema::Warning>& warnings) {
    SaveResult result{.path = app.projectPath().string()};
    if (!warnings.empty()) result.warnings = warnings;
    return result;
}

Result<SaveResult> projectSave(const SaveArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    fs::path p = a.path ? fs::path(*a.path) : app.projectPath();
    if (p.empty())
        return Error("project.no_path", "the project has no file yet", "/path",
                     app.saving() ? "wait for the job that saves it first" : "give a path");
    if (a.job || (ctx.canAnswerLater() && app.saveMovesMedia(p))) {
        auto job = app.startSave(p, a.history, [&app](const std::vector<schema::Warning>& w) {
            return saveResultSchema().encode(saved(app, w));
        });
        if (!job) return std::move(job).error();
        if (a.job) return SaveResult{.job = std::move(*job)};
        return ctx.answerLater(
            {.job = std::move(*job), .finish = [](json::Value& answer, Context& notes) {
                 for (const json::Value& w : json::items(answer, "warnings"))
                     notes.warn(json::text(w, "code"), json::text(w, "message"),
                                json::text(w, "path"));
             }});
    }
    std::vector<schema::Warning> warnings;
    SUPPLE_TRY(app.save(p, &warnings, a.history));
    for (const auto& w : warnings) ctx.warn(w.code, w.message, w.path);
    return saved(app, warnings);
}

void addProjectSave(cmd::Registry& registry) {
    Command<SaveArgs, SaveResult> c("project.save", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Save the project (canonical JSON) to its file or a new path.";
    c.mcpHint = "Omit path to save in place. Supplying a new path makes it the project file.";
    c.description =
        "path: where to save (becomes the project's file); omit to save in place. The file "
        "keeps every branch with its unmerged steps (undoable after opening) and which branch "
        "is current; history: true also keeps undo history. warnings: running plug-ins "
        "whose current state could not be read; the file keeps the state each had before "
        "(fx.restart, then save again, or replace the plug-in); project.history_backup names "
        "the copy kept of a file whose branches could not be restored when opened. "
        "A first save and a save into another folder take the media along, which can take "
        "long. The project can be edited and played meanwhile: the file has it as it is when "
        "the copying ends, and a recording begun meanwhile ends first. A batch or a script "
        "waits, unless it asks for a job. "
        "project.recording: a first save, or a save into another folder, while recording; "
        "stop first. project.autosave_folder: the autosave folder beside the file "
        "(<file>-data) could not be read; nothing was written. project.too_large: more than can "
        "be opened again; the file before it is unchanged. project.saving: another such job "
        "still runs.";
    c.tags = {"project"};
    c.args = schema::object<SaveArgs>("save_args")
                 .field("path", &SaveArgs::path)
                 .field("history", &SaveArgs::history,
                        schema::boolean().doc("Also keep undo and redo history"))
                 .defaultValue(false)
                 .field("job", &SaveArgs::job,
                        schema::boolean().doc("Answer {job} at once and copy the media in the "
                                              "background: job.status has the reply, job.cancel "
                                              "stops it and leaves everything as it was."))
                 .defaultValue(false)
                 .build();
    c.result = saveResultSchema();
    c.examples = {{"Save next to the work directory", j(R"({"path": "example-project.json"})"),
                   j(R"({"path": "<any>"})"), "empty"}};
    c.run = projectSave;
    addChecked(registry, std::move(c));
}

struct PathArgs {
    std::optional<std::string> path;
    std::optional<std::string> expectHash;  // project.plugins' hash: open only those bytes
};

Result<ProjectInfo> projectOpen(const PathArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (!a.path)
        return Error("project.no_path", "give the project file to open", "/path",
                     "provide path naming an existing project JSON file");
    std::vector<schema::Warning> warnings;
    SUPPLE_TRY(app.open(*a.path, &warnings, a.expectHash.value_or("")));
    for (const auto& w : warnings) ctx.warn(w.code, w.message, w.path);
    auto info = projectInfo(app, app.head());
    if (!warnings.empty()) info.warnings = std::move(warnings);
    return info;
}

void addProjectOpen(cmd::Registry& registry) {
    Command<PathArgs, ProjectInfo> c("project.open", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Open a project file and its branches (replaces the current project).";
    c.tags = {"project"};
    c.args = schema::object<PathArgs>("path_args")
                 .field("path", &PathArgs::path)
                 .field("expect_hash", &PathArgs::expectHash,
                        schema::string().doc(
                            "The hash project.plugins returned: the file is opened only if "
                            "its bytes are those it checked (project.changed otherwise)"))
                 .build();
    c.mcpHint = "Use project.get to check the current project before replacing it.";
    c.description =
        "recoverable > 0: recordings a crash left out of the project; project.recoverable "
        "lists them and project.recover puts them back. autosave_available: a newer autosave "
        "exists next to the file (it is not loaded silently). branch: the branch current when "
        "saved. warnings: project.history when the saved branches could not be restored "
        "(main opens alone; the first save over the file keeps a copy of it); also project "
        "module copies that could not be read or compiled, and name types using a library "
        "version instead or left unavailable; project.suspect_plugin when a crash report "
        "points at a "
        "plug-in the project holds (it loads normally: the engine never prompts or changes "
        "how a plug-in loads by itself; plugin.override first to protect the run).";
    c.result = projectInfoSchema();
    c.errors = {{"file.open", "the file cannot be read", "check the path"},
                {"schema.invalid", "the file has problems", "details list each with its path"}};
    c.examples = {
        {"Open", j(R"({"path": "example-project.json"})"),
         j(R"({"name": "<any>", "path": "<any>", "branch": "main", "branches": ["main"], "sample_rate": "<any>", "tempo": "<any>", "meter": "<any>", "timecode": "<any>", "version": "<any>", "recoverable": 0, "generation": "<any>", "autosave_available": false, "recoverable_sessions": 0})"),
         "saved"}};
    c.run = projectOpen;
    addChecked(registry, std::move(c));
}

struct NewArgs {
    std::optional<std::string> name;
    std::optional<double> sampleRate;
};

void addProjectNew(cmd::Registry& registry) {
    Command<NewArgs, ProjectInfo> c("project.new", Kind::Action);
    c.summary = "Start a new, empty project (replaces the current one and its history).";
    c.description =
        "The new project has one master and no file until project.save {path}. Unsaved "
        "changes to the current project are lost: save first.";
    c.tags = {"project"};
    c.args = schema::object<NewArgs>("project_new_args")
                 .field("name", &NewArgs::name)
                 .field("sample_rate", &NewArgs::sampleRate,
                        schema::number().min(8000).max(384000).doc("Hz; default 48000."))
                 .build();
    c.result = projectInfoSchema();
    c.examples = {
        {"New", j(R"({"name": "Sketch"})"),
         j(R"({"name": "Sketch", "path": "", "branch": "main", "branches": ["main"], "sample_rate": 48000.0, "tempo": "<any>", "meter": "<any>", "timecode": "<any>", "version": 0, "recoverable": 0, "generation": "<any>", "autosave_available": false, "recoverable_sessions": 0})"),
         "song"}};
    c.run = [](const NewArgs& a, Context& ctx) -> Result<ProjectInfo> {
        EngineApp& app = engine::app(ctx);
        model::Project p;
        if (a.name) p.name = *a.name;
        if (a.sampleRate) p.sampleRate = *a.sampleRate;
        SUPPLE_TRY(app.newProject(std::move(p)));
        return projectInfo(app, app.head());
    };
    addChecked(registry, std::move(c));
}

void addSessionDescribe(cmd::Registry& registry) {
    Command<NoArgs, TextResult> c("session.describe", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Inspect the session, tracks, racks, Music Code, effects and routing.";
    c.description =
        "Use the IDs with rack.get, music.get or track.describe. The duration covers the "
        "arrangement.";
    c.tags = {"session"};
    c.result = schema::object<TextResult>("text").field("text", &TextResult::text).build();
    c.examples = {{"Describe", j("{}"), j(R"({"text": "<any>"})"), "song"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<TextResult> {
        return TextResult{describeSession(app(ctx).view())};
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerProjectCommands(cmd::Registry& registry) {
    addProjectGet(registry);
    addProjectSave(registry);
    addProjectOpen(registry);
    addProjectNew(registry);
    addSessionDescribe(registry);
}

}  // namespace supple::engine
