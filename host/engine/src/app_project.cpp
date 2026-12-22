// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's project files: save, open, templates, crash safe-load and branches.
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include "app/autosaves.h"
#include "app/midi_learn.h"
#include "app/param_links.h"
#include "app/plugin_suspects.h"
#include "app/scratch_session.h"
#include "app_internal.h"
#include "media_files.h"
#include "module_library.h"
#include "param_ref.h"
#include "rack_pool.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/diagnostics/reports.h"
#include "supple/engine/app.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// --- project files ----------------------------------------------------------------------

Status EngineApp::replaceProject(model::Session session, fs::path path,
                                 const std::function<Status()>& prepare,
                                 std::vector<schema::Warning>* warnings) {
    return replaceProject(model::VersionStore(std::move(session)), std::move(path), prepare,
                          warnings);
}

Status EngineApp::replaceProject(model::VersionStore store, fs::path path,
                                 const std::function<Status()>& prepare,
                                 std::vector<schema::Warning>* warnings) {
    // A recording that cannot be saved keeps the project open. From there on the old project goes
    // and nothing stops it.
    if (engine())
        if (auto stopped = transport_.stop(); !stopped) return std::move(stopped).error();
    projectGeneration_.fetch_add(1, std::memory_order_acq_rel);
    // A control still moving belongs to the old project's effects.
    learn_->clear();
    touched_.reset();
    if (commands_) {
        const auto jobs = commands_->jobs().list();
        for (const auto& job : jobs.find("jobs")->asArray())
            if (*job.find("status") == "running")
                (void)commands_->jobs().cancel(job.find("job")->asString());
    }
    stopJobs();
    host_.suspend();
    host_.forgetPosition();
    captures_.clear();  // the GUI asked first about an uncommitted one
    transport_.projectReplaced();
    const bool first = history_.empty();
    if (!first && file_.path.empty()) clearScratch();
    loadedHead_.reset();
    media_ = MediaCache{};
    plugins_.dropProbes();
    reportedFailures_.clear();
    renders_.clear();
    // The project's copies of the user's modules (ADR-0062), or none.
    const fs::path moduleFolder = projectModuleDir(path);
    std::vector<std::string> skipped;
    modules_ = detail::loadProjectModules(modules_, moduleFolder, &skipped);
    if (warnings && !skipped.empty()) {
        std::string message = "project module copies could not be loaded: ";
        for (std::size_t i = 0; i < skipped.size(); ++i) {
            if (i) message += "; ";
            message += skipped[i];
        }
        // An unreadable or broken source may not reveal its id. Name every
        // used type left without a project copy, and the version that will play.
        std::set<std::string> seen;
        for (const auto& m : store.head()->modules) {
            const std::string& id = m.value->type;
            if (!seen.insert(id).second) continue;
            const auto* entry = modules_->find(id);
            if (!entry)
                message += "; " + id + ": unavailable";
            else if (entry->type->origin() == rack::Origin::Library)
                message += "; " + id + ": using the library version instead of a project copy";
        }
        warnings->push_back({"project.modules", std::move(message), moduleFolder.string()});
    }
    if (pool_) suspects_->noteRan(pool_->ranInProcess());
    observedFx_ = {};
    pool_ = plugins_.makePool();
    pool_->racks().setCatalog(modules_);
    pendingDirtyStates_.clear();
    clearScripts_ = scripts_->active();
    if (!clearScripts_) scripts_->clear();
    history_.replace(std::move(store));
    // A saved project's journals stay on disk, offered on its next open; an unsaved one's went with
    // its folder above (ADR-0078, ADR-0080).
    file_ = ProjectFile{.path = std::move(path), .heads = versions().heads()};
    if (std::error_code ec; !file_.path.empty())
        if (const auto time = fs::last_write_time(file_.path, ec); !ec)
            file_.opened = {file_.path, time, std::nullopt};
    autosaveMarked_ = !autosaveDir().empty();
    autosaveMs_ = serviceClockMs();
    autosaveHeads_ = file_.heads;
    const Status prepared = prepare ? prepare() : Status{};
    if (file_.path.empty()) scratchSession_->hold();  // an unsaved project's folder is this run's
    const Status playing = host_.resume();
    if (first)
        headChanged();  // no one follows the events yet
    else
        headMoved(HeadMove::Project);
    if (!playing) {
        const std::string message =
            "the project is open, but audio could not start: " + playing.error().toString();
        emit("engine.error", json::Value(message));
        if (warnings) warnings->push_back({playing.error().code, message, playing.error().path});
    }
    return prepared;
}

Status EngineApp::newProject(model::Project project) {
    return replaceProject(model::Session::create(std::move(project)), {});
}

fs::path EngineApp::projectModuleDir(const fs::path& project) const {
    if (project.empty()) return {};
    fs::path dir = project.parent_path() / "modules";
    std::error_code ec;
    if (fs::equivalent(dir, moduleDir(), ec)) return {};  // the library itself
    return dir;
}

fs::path EngineApp::resolve(const fs::path& path) const {
    return path.is_relative() ? options_.workdir / path : path;
}

namespace {
// Whether two spellings name one file, as the file system says: through
// `.`, links or a case-insensitive file system. Spelling alone decides
// nothing: a/link/../b is not a/b when link points into another folder.
// A path where no file is names the same file as no other path:
// equivalent() is then false, or reports an error, which is taken as no.
bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

bool holds(const std::vector<fs::path>& files, const fs::path& file) {
    return std::any_of(files.begin(), files.end(),
                       [&](const fs::path& f) { return sameFile(f, file); });
}
}  // namespace

// The file at `path` may be the only copy of branches that could not be restored from it when it
// was opened: a copy goes beside it before the project, with main alone, is written over it.
Status EngineApp::keepUnreadBranches(const fs::path& path, std::vector<schema::Warning>* warnings) {
    std::error_code ec;
    if (file_.branchesUnread.empty() || !fs::exists(path, ec) ||
        !fs::equivalent(path, file_.branchesUnread, ec))
        return okStatus();
    auto bytes = readFile(path, std::size_t(1) << 30);
    auto copy = bytes ? writeCopy(path.parent_path(), path.filename().string() + ".pre-branches",
                                  ".bak", *bytes)
                      : Result<fs::path>(bytes.error());
    if (!copy)
        return Error("project.history_backup",
                     "could not keep a copy of the file before saving over its unreadable "
                     "branches: " +
                         copy.error().message,
                     path.string(), "make the project folder writable, or save to another file");
    if (warnings)
        warnings->push_back(
            {"project.history_backup",
             "kept the file with its unreadable branches as " + copy->filename().string(),
             copy->string()});
    file_.branchesUnread.clear();
    return okStatus();
}

Status EngineApp::save(const fs::path& where, std::vector<schema::Warning>* warnings,
                       bool history) {
    const fs::path path = resolve(where);
    if (!history_.open()) learn_->commit(true);  // a control just moved: its values in the file
    // What running plug-ins hold now (a sampler's loaded files), as hosts
    // save it, whether or not they said it changed.
    std::vector<model::Id> running;
    for (const auto& e : head().fx) running.push_back(e.id);
    captureFxStates(running, warnings);
    SUPPLE_TRY(model::checkInvariants(head()));
    SUPPLE_TRY(checkpointRecordingJournals());
    const bool relocated = !file_.path.empty() || !scratchSession_->folder().empty();
    const bool fromScratch = file_.path.empty() && !scratchSession_->folder().empty();
    if (fromScratch && engine() && engine()->recording())
        return Error("project.recording", "a recording is running", {},
                     "stop it before the project's first save (its files move then)");
    // The file holds the work of every autosave already beside it (and of
    // those this project numbered before them): one numbered above that is
    // newer than it (ADR-0078). File times decide nothing here.
    std::uint64_t through = 0;
    {
        std::error_code ec;
        const fs::path data = path.parent_path() / (path.filename().string() + "-data");
        for (fs::directory_iterator it(data, ec), end; !ec && it != end; it.increment(ec))
            if (const auto n = autosaveIndex(it->path().filename().string()))
                through = std::max(through, *n);
        // A folder it cannot read may hold autosaves above what it read: a
        // count short of them would offer them over this file once the folder
        // reads again. No folder (or a file in its place) holds none.
        if (ec && ec != std::errc::no_such_file_or_directory && ec != std::errc::not_a_directory)
            return Error("project.autosave_folder",
                         "could not read the autosave folder beside the file: " + ec.message(),
                         data.string(),
                         "make the folder readable (or move it aside), then save again; or save "
                         "to another file");
        if (path == file_.path && file_.through) through = std::max(through, *file_.through);
    }
    auto publish = [&]() -> Status {
        SUPPLE_TRY(keepUnreadBranches(path, warnings));
        SUPPLE_TRY(publishRecoveryKeeps(path, warnings));
        // A job only renames its file into the media folder: the name reaches
        // the disk here, before the project that uses it.
        const fs::path media = path.parent_path() / head().project->mediaDir;
        std::error_code ec;
        if (fs::is_directory(media, ec)) SUPPLE_TRY(syncParentDirectories(media / "any"));
        auto written =
            writeFileAtomic(path, model::serializeProjectFile(versions(), history, through));
        if (!written && written.error().code != "file.sync_published") return written;
        auto confirmed = written ? syncFile(path) : written;
        if (confirmed) confirmed = syncParentDirectories(path);
        if (!confirmed)
            return Status{
                Error("project.sync", confirmed.error().message, path.string(),
                      "the project may already exist; originals and copied media are kept; "
                      "check storage before retrying the save")};
        return okStatus();
    };
    const fs::path media = path.parent_path() / head().project->mediaDir;
    const fs::path oldMedia = mediaDir();
    std::error_code sameError;
    const bool sameMedia =
        media == oldMedia || (fs::exists(media, sameError) && fs::exists(oldMedia, sameError) &&
                              fs::equivalent(media, oldMedia, sameError));
    // A recording writes into the project's media folder until it stops: a
    // save as into another folder would copy its first part while the rest
    // goes on into the old one. As a first save, it waits for the stop.
    if (!fromScratch && !file_.path.empty() && !sameMedia && engine() && engine()->recording())
        return Error("project.recording", "a recording is running", {},
                     "stop it before saving as into another folder (its files are copied then), "
                     "or save in place");
    std::vector<fs::path> createdMedia;  // what this save created in the new media folder
    if (fromScratch) {
        SUPPLE_TRY(moveScratchMedia(media, publish, warnings));
    } else {
        // Saved as into another folder: that folder gets its own copy of the
        // media (the old project keeps its files).
        if (!file_.path.empty()) {
            Status copied = detail::copyFolder(mediaDir(), media, &createdMedia);
            // Until a file holds them, a failure keeps them ours: a retry
            // would take them for files that were there before it.
            for (const fs::path& file : createdMedia)
                if (!holds(file_.unpublishedCopies, file)) file_.unpublishedCopies.push_back(file);
            SUPPLE_TRY(std::move(copied));
        }
        SUPPLE_TRY(publish());
        createdMedia = std::move(file_.unpublishedCopies);
        file_.unpublishedCopies.clear();
    }
    // The user's modules it plays go with it, as its media do (ADR-0062):
    // those of every version the store keeps, not only the current head's,
    // since the file keeps branches and may keep undo (ADR-0076). A version
    // the save squashes away costs at most an unused copy.
    if (const fs::path dir = projectModuleDir(path); !dir.empty()) {
        std::set<std::string> seen;
        std::vector<std::string> types;
        versions().forEachVersion([&](const model::Version& v) {
            for (const auto& e : v.session->modules)
                if (seen.insert(e.value->type).second) types.push_back(e.value->type);
        });
        if (Status copied = detail::saveProjectModules(*modules_, types, dir); !copied && warnings)
            warnings->push_back(
                {"project.modules",
                 "the project's module copies were not written: " + copied.error().message,
                 dir.string()});
    }
    file_.path = path;
    // A first save or a save as gives the project a file: an autosave
    // offered from now on is offered against the file as it is now, and a
    // later save to the same path keeps that (recoverAutosave).
    file_.through = through;
    if (std::error_code ec; !file_.opened || file_.opened->path != path)
        if (const auto time = fs::last_write_time(path, ec); !ec)
            file_.opened = {path, time, through};
    // The journals of the takes this file holds are retired where the save
    // put them: moved with a first save, copied by a save as into another
    // folder (whose old copy stays the old project's, as its WAVs do). A
    // file the copy found already there is not this save's: it stays.
    std::vector<fs::path> retire;
    for (const fs::path& journal : file_.journals) {
        const fs::path rel = journal.lexically_relative(oldMedia);
        if (!relocated || sameMedia || rel.empty() || *rel.begin() == "..") {
            retire.push_back(journal);
            continue;
        }
        const fs::path moved = media / rel;
        if (fromScratch || holds(createdMedia, moved)) retire.push_back(moved);
    }
    file_.journals = std::move(retire);
    dropSavedRecordingJournals();
    if (fromScratch)
        scratchSession_->release();  // its media moved; its autosaves are older than the file
    if (fromScratch && engine()) headChanged();  // plays the media from where they are now
    autosaveMarked_ = true;                      // the file itself is the newest copy
    autosaveMs_ = serviceClockMs();
    autosaveHeads_ = versions().heads();
    file_.heads = autosaveHeads_;
    return okStatus();
}

// --- crash safe-load (topic 7d) ---------------------------------------------------------

ProjectPlugins EngineApp::currentPlugins() const {
    ProjectPlugins report;
    report.catalogueEmpty = plugins_.known().empty();
    report.plugins = suspects_->list(headsOf(versions()), versions().branch());
    return report;
}

Result<ProjectPlugins> EngineApp::projectPlugins(const fs::path& where, bool asTemplate,
                                                 std::vector<schema::Warning>* warnings) {
    const fs::path path = resolve(where);
    std::error_code ec;
    const fs::path file = asTemplate && fs::is_directory(path, ec) ? path / "project.json" : path;
    auto text = readTextFile(file, std::size_t(1) << 30);
    if (!text) return std::move(text).error();
    ProjectPlugins out;
    out.path = file.string();
    out.hash = "sha256:" + sha256Hex(*text);
    out.source = asTemplate ? "template" : "file";
    if (asTemplate) {
        auto session = model::parseProject(*text, warnings);
        if (!session) return std::move(session).error();
        out.plugins = suspects_->list(
            {{"main", std::make_shared<const model::Session>(std::move(*session))}}, "main");
    } else {
        auto opened = model::parseProjectFile(*text, warnings, replayableStep);
        if (!opened) return std::move(opened).error();
        out.plugins = suspects_->list(headsOf(opened->store), opened->store.branch());
    }
    out.catalogueEmpty = plugins_.known().empty();
    suspects_->annotate(out.plugins);
    return out;
}

void EngineApp::settleCleanSuspects() {
    suspects_->noteRan(pool_->ranInProcess());
    suspects_->settleClean();
}

Status EngineApp::open(const fs::path& where, std::vector<schema::Warning>* warnings,
                       std::string_view expectHash) {
    const fs::path path = resolve(where);
    auto text = readTextFile(path, std::size_t(1) << 30);
    if (!text) return std::move(text).error();
    if (!expectHash.empty() && "sha256:" + sha256Hex(*text) != expectHash)
        return Error("project.changed",
                     path.filename().string() + " changed since its plug-ins were checked", "/path",
                     "run project.plugins again and decide again, or open without expect_hash");
    auto opened = model::parseProjectFile(*text, warnings, replayableStep);
    if (!opened) return std::move(opened).error();
    // A plug-in an earlier crash report points at is warned of, never refused or changed here:
    // the engine does not prompt and does not override itself (the frontend or the agent asked
    // first with project.plugins, and plugin.override).
    suspects_->warnOf(opened->store, warnings);
    if (opened->branchesDropped && warnings) {
        const Error& why = *opened->branchesDropped;
        warnings->push_back({"project.history",
                             "opened main alone: the saved branches could not be restored (" +
                                 why.message + (why.path.empty() ? "" : " at " + why.path) +
                                 "). Saving over this file first keeps a copy of it as " +
                                 path.filename().string() + ".pre-branches.bak",
                             why.path.empty() ? "/branches" : why.path});
    }
    const auto current = opened->store.head();
    const model::Session* s = current.get();
    if (warnings) warnParamLinks(*s, plugins_, fx_, *warnings);
    const bool dropped = opened->branchesDropped.has_value();
    const auto through = opened->autosavedThrough;
    SUPPLE_TRY(replaceProject(std::move(opened->store), path, {}, warnings));
    file_.through = through;
    if (file_.opened) file_.opened->through = through;
    if (dropped) file_.branchesUnread = path;
    return okStatus();
}

Status EngineApp::writeTemplate(const fs::path& folder, std::vector<schema::Warning>* warnings) {
    std::vector<model::Id> running;
    for (const auto& e : head().fx) running.push_back(e.id);
    captureFxStates(running, warnings);
    SUPPLE_TRY(model::checkInvariants(head()));
    const model::Session& s = head();
    model::EditTxn txn(s, s.version);
    for (const auto& e : s.media) {
        auto name =
            detail::copyIntoFolder(detail::mediaFile(s, *e.value, projectDir()), folder / "media");
        if (!name) return std::move(name).error();
        txn.modify<model::MediaSource>(e.id, [&](model::MediaSource& m) { m.path = *name; });
    }
    model::Project project = txn.project();
    project.mediaDir = "media";
    txn.setProject(std::move(project));
    auto copy = txn.commit();
    if (!copy) return std::move(copy).error();
    return writeFileAtomic(folder / "project.json", model::serializeProject(*copy));
}

Status EngineApp::openTemplate(const fs::path& where, std::vector<schema::Warning>* warnings) {
    const fs::path path = resolve(where);
    std::error_code ec;
    const bool folder = fs::is_directory(path, ec);
    auto text = readTextFile(folder ? path / "project.json" : path, std::size_t(1) << 30);
    if (!text) return std::move(text).error();
    auto s = model::parseProject(*text, warnings);
    if (!s) return std::move(s).error();
    if (!folder) return replaceProject(std::move(*s), {});  // an older template: absolute paths
    const fs::path from = path / s->project->mediaDir;
    if (scratchSession_->folder().empty()) {
        // No folder for an unsaved project (a headless engine): the copies go
        // to <workdir>/media, named absolutely.
        const fs::path to = options_.workdir / "media";
        model::EditTxn txn(*s, s->version);
        for (const auto& e : s->media) {
            if (fs::path(e.value->path).is_absolute()) continue;
            auto name = detail::copyIntoFolder(from / e.value->path, to);
            if (!name) return std::move(name).error();
            txn.modify<model::MediaSource>(
                e.id, [&](model::MediaSource& m) { m.path = (to / *name).string(); });
        }
        auto copy = txn.commit();
        if (!copy) return std::move(copy).error();
        return replaceProject(std::move(*copy), {});
    }
    // The new project's folder is emptied when the old project goes, so the
    // copies are made after that, with the names the template gives them.
    return replaceProject(std::move(*s), {},
                          [this, from] { return detail::copyFolder(from, mediaDir()); });
}

// --- branches ----------------------------------------------------------------------------

Status EngineApp::replayFits(const model::Version& source, const model::Session& replayed,
                             const std::map<Id, Id>& remap) {
    const model::Version* parent =
        source.parents.empty() ? nullptr : versions().version(source.parents.front());
    return replayedLinksFit(source, parent ? parent->session.get() : nullptr, replayed, remap, fx_);
}

}  // namespace supple::engine
