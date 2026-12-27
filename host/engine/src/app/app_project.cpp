// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's project files: save, open, templates, crash safe-load and branches.
#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string_view>
#include "app/autosaves.h"
#include "app/midi_learn.h"
#include "app/param_links.h"
#include "app/plan_media.h"
#include "app/plugin_suspects.h"
#include "app/project_file.h"
#include "app/project_scripts.h"
#include "app/recording_hashes.h"
#include "app/save_job.h"
#include "app/scratch_session.h"
#include "commands/param_ref.h"
#include "midi/item_edges.h"
#include "project/media_files.h"
#include "project/media_stage.h"
#include "project/pending_folder.h"
#include "rack/module_catalog.h"
#include "rack/module_library.h"
#include "rack/rack_pool.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/commands/script_library.h"
#include "supple/engine/app.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

namespace {
// Such a file stops nothing, and what plays it is silent: said once, with the names.
void warnMissingMedia(const model::Session& s, const fs::path& folder,
                      std::vector<schema::Warning>& to) {
    std::set<std::string> names;
    for (const Id id : detail::missingMedia(s, folder))
        names.insert(fs::path(s.media.find(id)->path).filename().string());
    if (names.empty()) return;
    std::string list;
    std::size_t named = 0;
    for (const std::string& name : names) {
        if (++named > 5) {
            list += " and " + std::to_string(names.size() - 5) + " more";
            break;
        }
        list += (list.empty() ? "" : ", ") + name;
    }
    const bool one = names.size() == 1;
    const std::string them = one ? "it" : "them";
    to.push_back({"project.media_missing",
                  (one ? "an audio file is missing: "
                       : std::to_string(names.size()) + " audio files are missing: ") +
                      list + ". What plays " + them +
                      " is silent until project.media.locate finds " + them,
                  "/media"});
}
}  // namespace

// --- project files ----------------------------------------------------------------------

Status EngineApp::replaceProject(model::Session session, FileOnDisk file,
                                 const std::function<Status()>& prepare,
                                 std::vector<schema::Warning>* warnings) {
    return replaceProject(model::VersionStore(std::move(session)), std::move(file), prepare,
                          warnings);
}

Status EngineApp::replaceProject(model::VersionStore store, FileOnDisk file,
                                 const std::function<Status()>& prepare,
                                 std::vector<schema::Warning>* warnings) {
    // A recording that cannot be saved keeps the project open. From there on the old project goes
    // and nothing stops it.
    if (engine())
        if (auto stopped = transport_.stop(); !stopped) return std::move(stopped).error();
    SUPPLE_TRY(finishSave());
    finishAutosave();
    projectGeneration_.fetch_add(1, std::memory_order_acq_rel);
    // A control still moving belongs to the old project's effects.
    learn_->clear();
    if (commands_) {
        const auto jobs = commands_->jobs().list();
        for (const auto& job : jobs.find("jobs")->asArray())
            if (*job.find("status") == "running")
                (void)commands_->jobs().cancel(job.find("job")->asString());
    }
    stopJobs();
    host_.suspend();
    captures_.clear();  // the GUI asked first about an uncommitted one
    transport_.projectReplaced();
    const bool first = history_.empty();
    if (!first && file_->path.empty()) clearScratch();
    loadedHead_.reset();
    media_.clear();
    plugins_.dropProbes();
    failures_.clear();
    renders_.clear();
    // The project's copies of the user's modules (ADR-0062), or none.
    const fs::path moduleFolder = projectModuleDir(file.path);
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
    nameProjectScripts(file.path, store.head()->project->mediaDir, warnings);
    edits_.clear();
    clearScripts_ = scripts_->active();
    if (!clearScripts_) scripts_->clear();
    history_.replace(std::move(store));
    // A saved project's journals stay on disk, offered on its next open; an unsaved one's went with
    // its folder above (ADR-0078, ADR-0014).
    *file_ = ProjectFile{std::move(file), versions().heads(), {}, {}};
    written_ = {file_->heads, serviceClockMs()};
    const Status prepared = prepare ? prepare() : Status{};
    readLeftNotes();
    // Only below the project's own folder: the media folder its file names could be any other.
    if (detail::resolvedInside(projectDir().empty() ? options_.workdir : projectDir(), mediaDir()))
        removeLeftPending(mediaDir());
    if (warnings) warnMissingMedia(head(), projectDir(), *warnings);
    if (file_->path.empty()) scratchSession_->hold();  // an unsaved project's folder is this run's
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
    if (commands_) hashes_->startMissing(mediaDir());
    return prepared;
}

const fs::path& EngineApp::projectPath() const { return file_->path; }

bool EngineApp::projectUnsaved() const {
    return file_->path.empty() || file_->heads != versions().heads();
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

void EngineApp::nameProjectScripts(const fs::path& project, const std::string& mediaDir,
                                   std::vector<schema::Warning>* warnings) {
    auto scripts = projectScripts(project, mediaDir, scriptDir());
    std::vector<fs::path> folders{scriptDir()};
    folders.insert(folders.end(), scripts.folders.begin(), scripts.folders.end());
    if (auto named = plugins_.setScriptFolders(std::move(folders)); !named)
        scripts.warnings.push_back({named.error().code,
                                    "the plug-in list could not be read again for the project's "
                                    "DSP scripts: " +
                                        named.error().message,
                                    named.error().path});
    if (warnings)
        warnings->insert(warnings->end(), std::make_move_iterator(scripts.warnings.begin()),
                         std::make_move_iterator(scripts.warnings.end()));
}

fs::path EngineApp::resolve(const fs::path& path) const {
    return path.is_relative() ? options_.workdir / path : path;
}

MediaMove EngineApp::mediaMove(const fs::path& project) const {
    MediaMove move{.from = mediaDir(), .to = project.parent_path() / head().project->mediaDir};
    move.first = file_->path.empty() && !scratchSession_->folder().empty();
    // Those of an unsaved project without a folder stay in the work directory, named absolutely.
    move.elsewhere = (move.first || !file_->path.empty()) && move.to != move.from &&
                     !sameFile(move.to, move.from);
    return move;
}

bool EngineApp::saveMovesMedia(const fs::path& path) const {
    return mediaMove(resolve(path)).elsewhere;
}

// A recording writes into the project's media folder until it stops. Its file would move with a
// first save, and be copied half written by a save into another folder.
Status EngineApp::mayMove(const MediaMove& move) const {
    if (!engine() || !engine()->recording() || (!move.first && !move.elsewhere)) return okStatus();
    return Error("project.recording", "a recording is running", {},
                 move.first ? "stop it before the project's first save (its files move then)"
                            : "stop it before saving as into another folder (its files are copied "
                              "then), or save in place");
}

Result<std::vector<fs::path>> EngineApp::filesToMove(const MediaMove& move) const {
    if (!move.elsewhere) return std::vector<fs::path>();
    return move.first ? scratchSession_->filesToMove(move.from, move.to, namedMedia())
                      : detail::filesToCopy(move.from, move.to);
}

Status EngineApp::save(const fs::path& where, std::vector<schema::Warning>* warnings,
                       bool history) {
    const fs::path path = resolve(where);
    SUPPLE_TRY(mayMove(mediaMove(path)));
    // The save asked for last says where the project is. How the other one went is for its job to
    // tell. (In place, this one has nothing to do with it.)
    if (path != file_->path) (void)finishSave();
    return writeProject(path, warnings, history, nullptr);
}

Status EngineApp::writeProject(const fs::path& path, std::vector<schema::Warning>* warnings,
                               bool history, MediaStage* made) {
    // The file counts the autosaves beside it as its own, and what comes after a save must be
    // numbered above them.
    finishAutosave();
    if (!history_.open()) learn_->commit(true);  // a control just moved: its values in the file
    auto held = edits_.unsaid(file_->held, warnings);
    SUPPLE_TRY(model::checkInvariants(head()));
    SUPPLE_TRY(checkpointJournals(file_->journals));
    // The file holds the work of every autosave already beside it, and of those this project
    // numbered before them.
    auto beside = highestAutosave(path);
    if (!beside) return std::move(beside).error();
    const std::uint64_t through =
        std::max(*beside, path == file_->path ? file_->through.value_or(0) : 0);

    const MediaMove move = mediaMove(path);
    SUPPLE_TRY(mayMove(move));
    const fs::path &media = move.to, &oldMedia = move.from;
    const bool fromScratch = move.first, relocated = move.elsewhere;
    auto publish = [&]() -> Status {
        SUPPLE_TRY(file_->keepUnreadBranches(path, warnings));
        SUPPLE_TRY(file_->publishKeeps(path, warnings));
        // A job only renames its file into the media folder: the name reaches
        // the disk here, before the project that uses it.
        std::error_code ec;
        if (fs::is_directory(media, ec)) SUPPLE_TRY(syncParentDirectories(media / "any"));
        auto text = projectText(
            [&] { return model::serializeProjectFile(versions(), history, through, held); },
            options_.maxProjectBytes);
        if (!text) return std::move(text).error();
        return publishProject(path, *text);
    };
    std::vector<fs::path> copied;  // what this save put in the new media folder
    const auto originals = fromScratch ? MediaStage::Originals::Go : MediaStage::Originals::Stay;
    std::optional<MediaStage> here;
    MediaStage& stage = made && made->is(oldMedia, media, originals)
                            ? *made
                            : here.emplace(oldMedia, media, originals);
    if (fromScratch) {
        SUPPLE_TRY(moveScratchMedia(stage, publish, warnings));
    } else {
        if (!file_->path.empty()) SUPPLE_TRY(file_->copyMedia(stage));
        SUPPLE_TRY(publish());
        stage.keep();
        copied = std::exchange(file_->unpublishedCopies, {});
    }
    saveUsedModules(path, warnings);

    if (path != file_->path) {
        // The scripts beside its earlier file stay there. The open project goes on playing them,
        // but the one saved now is without them.
        const auto earlier = plugins_.scriptFolders();
        nameProjectScripts(path, head().project->mediaDir, warnings);
        std::set<std::string> used;
        for (const auto& fx : head().fx) used.insert(fx.value->plugin.id);
        const auto had = dsp_commands::idsIn(earlier, used);
        const auto has = dsp_commands::idsIn(plugins_.scriptFolders(), used);
        std::string left;
        for (const auto& id : had)
            if (!has.contains(id)) left += (left.empty() ? "" : ", ") + id;
        if (!left.empty()) {
            auto folders = plugins_.scriptFolders();
            for (const auto& folder : earlier)
                if (std::find(folders.begin(), folders.end(), folder) == folders.end())
                    folders.push_back(folder);
            (void)plugins_.setScriptFolders(std::move(folders));
            if (warnings)
                warnings->push_back(
                    {"project.scripts",
                     "these DSP scripts are only beside the project's earlier file. They play "
                     "until this project is closed, and not when the one saved now is opened: "
                     "collect the project (project.collect), or copy their folder beside it: " +
                         left,
                     file_->path.parent_path().string()});
        }
    }
    file_->path = path;
    file_->through = through;
    file_->held = std::move(held);
    // The file as it is now is what an autosave offered from now on is offered against. A later
    // save to the same path keeps that (autosaveCandidates).
    if (!file_->opened || file_->opened->path != path) file_->noteOpened();
    if (relocated)
        file_->moveJournals(oldMedia, media, [&](const fs::path& moved) {
            return fromScratch || holds(copied, moved);
        });
    file_->forgetJournals(retireJournals(file_->journals));
    if (fromScratch) {
        scratchSession_->release();   // its media moved; its autosaves are older than the file
        if (engine()) headChanged();  // plays the media from where they are now
    }
    file_->heads = versions().heads();
    written_ = {file_->heads, serviceClockMs()};
    return okStatus();
}

// The user's modules the project plays go with it, as its media do: those of every version, since
// the file keeps branches and may keep undo (ADR-0008). A version the save squashes away costs at
// most an unused copy.
void EngineApp::saveUsedModules(const fs::path& project, std::vector<schema::Warning>* warnings) {
    const fs::path dir = projectModuleDir(project);
    if (dir.empty()) return;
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

// --- crash safe-load ---------------------------------------------------------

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
    auto text = readTextFile(file, model::kMaxProjectBytes);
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
    SUPPLE_TRY(finishSave());  // it may write this very file
    auto text = readTextFile(path, model::kMaxProjectBytes);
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
    if (warnings) detail::warnItemEdges(*opened, *warnings);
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
    FileOnDisk file;
    file.path = path;
    file.through = opened->autosavedThrough;
    file.noteOpened();
    if (opened->branchesDropped) file.branchesUnread = path;
    SUPPLE_TRY(replaceProject(std::move(opened->store), std::move(file), {}, warnings));
    // The plug-ins it names can be scripts beside it, found from here on.
    if (warnings) warnParamLinks(*current, plugins_, fx_, *warnings);
    return okStatus();
}

void EngineApp::mediaCameBack() {
    planMedia_->lookAgain();
    headChanged();
    emit("media.located", json::Value::object());
}

Status EngineApp::writeTemplate(const fs::path& folder, std::vector<schema::Warning>* warnings) {
    const model::Session s = model::withHeld(head(), edits_.unsaid(file_->held, warnings));
    SUPPLE_TRY(model::checkInvariants(s));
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
    auto text =
        projectText([&] { return model::serializeProject(*copy); }, options_.maxProjectBytes);
    if (!text) return std::move(text).error();
    return writeFileAtomic(folder / "project.json", *text);
}

Status EngineApp::openTemplate(const fs::path& where, std::vector<schema::Warning>* warnings) {
    const fs::path path = resolve(where);
    std::error_code ec;
    const bool folder = fs::is_directory(path, ec);
    auto text = readTextFile(folder ? path / "project.json" : path, model::kMaxProjectBytes);
    if (!text) return std::move(text).error();
    const auto opened = model::parseProjectFile(*text, warnings, replayableStep);
    if (!opened) return opened.error();
    if (warnings) detail::warnItemEdges(*opened, *warnings);
    const auto s = opened->store.head("main");
    if (!folder) return replaceProject(*s, {});  // an older template: absolute paths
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
    return replaceProject(*s, {}, [this, from] { return detail::copyFolder(from, mediaDir()); });
}

// --- branches ----------------------------------------------------------------------------

Status EngineApp::replayFits(const model::Version& source, const model::Session& replayed,
                             const std::map<Id, Id>& remap) {
    const model::Version* parent =
        source.parents.empty() ? nullptr : versions().version(source.parents.front());
    return replayedLinksFit(source, parent ? parent->session.get() : nullptr, replayed, remap, fx_);
}

std::pair<double, double> EngineApp::moduleSize(const model::RackModule& module) {
    return engine::moduleSize(typeOfModule(*this, module).get());
}

}  // namespace supple::engine
