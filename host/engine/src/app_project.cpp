// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's project files: save, open, templates, crash safe-load and branches.
#include <supple/engine/music.h>
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include "app_internal.h"
#include "media_files.h"
#include "midi_turns.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/diagnostics/reports.h"
#include "supple/engine/app.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "suspects.h"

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
    Backend* running = engine_ ? backend_ : nullptr;
    const auto config = engine_ ? engine_->config() : BackendConfig{};
    // Preserve the caller's Automatic/explicit choice, not the resolved count:
    // a project replacement also starts a new engine with the current preference.
    const auto settings = engine_ ? restartOptions_ : EngineOptions{};
    if (engine_) {
        auto stopped = transport("stop");
        if (!stopped) return stopped.error();
    }
    projectGeneration_.fetch_add(1, std::memory_order_acq_rel);
    keptCapture_.reset();  // the old project's (the GUI asks first: captureUncommitted)
    pendingCommit_.reset();
    commitPins_.clear();  // leases in the old project's history
    stopAudition();       // a file audition belongs to the old project's media folder (ADR-0094)
    // A control still moving belongs to the old project's effects.
    learnCommits_.clear();
    learnState_.clear();
    touched_.reset();
    if (commands_) {
        const auto jobs = commands_->jobs().list();
        for (const auto& job : jobs.find("jobs")->asArray())
            if (*job.find("status") == "running")
                SUPPLE_TRY(commands_->jobs().cancel(job.find("job")->asString()));
    }
    stopJobs();
    if (engine_) {
        engine_->stop();
        dropEngine();
        protections_->stop();
        processFaultBase_.reset();
        faultWatch_.clear();
        backend_ = nullptr;
    }
    if (versions_ && projectPath_.empty()) clearScratch();
    loadedHead_.reset();
    media_ = MediaCache{};
    scratch_.clear();
    reportedFailures_.clear();
    recordingFiles_.clear();
    recordingErrorsReported_.clear();
    // Not saved: a saved project's journals stay, offered on its next open;
    // an unsaved one's went with its folder above (ADR-0078, ADR-0080).
    recordingJournalsPending_.clear();
    unpublishedCopies_.clear();
    endMasterRecording();
    autoWrite_.clear();
    renderQueue_.clear();
    {
        std::lock_guard lock(rendersMutex_);
        renders_.clear();
    }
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
    harvestRan();  // what this project ran in process counts for the run
    observedFx_ = {};
    pool_ = std::make_unique<InstancePool>(
        [this](const model::PluginRef& ref) { return findPlugin(ref.id); }, options_.identity);
    pool_->setMainThreadWake(mainWake_);
    pool_->setDefaultIsolation(pluginIsolation_);
    pool_->setOverrides(overrides_);
    pool_->racks().setCatalog(modules_);
    pendingDirtyStates_.clear();
    if (scripts_) {
        clearScripts_ = scripts_->active();
        if (!clearScripts_) scripts_->clear();
    }
    versions_ = std::make_unique<model::VersionStore>(std::move(store));
    projectPath_ = std::move(path);
    openedFile_.reset();
    autosavedThrough_.reset();  // open() sets the file's
    if (std::error_code ec; !projectPath_.empty())
        if (const auto time = fs::last_write_time(projectPath_, ec); !ec)
            openedFile_.emplace(OpenedFile{projectPath_, time, std::nullopt});
    branchesBackupFor_.clear();
    recoveryKeep_.clear();
    autosaveMarked_ = !autosaveDir().empty();
    autosaveMs_ = serviceClockMs();
    autosaveHeads_ = versions_->heads();
    fileHeads_ = autosaveHeads_;
    const Status prepared = prepare ? prepare() : Status{};
    if (projectPath_.empty()) holdScratch();  // an unsaved project's folder is this run's
    if (running) SUPPLE_TRY(startEngine(*running, config, settings));
    headChanged();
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

Status EngineApp::save(const fs::path& where, std::vector<schema::Warning>* warnings,
                       bool history) {
    const fs::path path = resolve(where);
    if (!txn_) commitLearned(true);  // a control just moved: its values in the file
    // What running plug-ins hold now (a sampler's loaded files), as hosts
    // save it, whether or not they said it changed.
    std::vector<model::Id> running;
    for (const auto& e : head().fx) running.push_back(e.id);
    captureFxStates(running, warnings);
    SUPPLE_TRY(model::checkInvariants(head()));
    SUPPLE_TRY(checkpointRecordingJournals());
    const bool relocated = !projectPath_.empty() || !options_.scratchDir.empty();
    const bool fromScratch = projectPath_.empty() && !options_.scratchDir.empty();
    if (fromScratch && engine_ && engine_->recording())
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
        if (path == projectPath_ && autosavedThrough_)
            through = std::max(through, *autosavedThrough_);
    }
    auto publish = [&]() -> Status {
        // This file's branches could not be restored when it was opened:
        // keep it before writing main alone over it.
        std::error_code ec;
        if (!branchesBackupFor_.empty() && fs::exists(path, ec) &&
            fs::equivalent(path, branchesBackupFor_, ec)) {
            const std::string name = path.filename().string();
            // The only copy of those branches: written like a save (temporary
            // file, fsync, then published) before the file is replaced, so a
            // power loss leaves it whole or absent. Published only under a
            // free name, atomically: another app that opened the same file
            // may be keeping its own copy under the same name right now.
            auto bytes = readFile(path, std::size_t(1) << 30);
            fs::path backup;
            Status kept = bytes ? Status(Error("file.exists", "")) : Status(bytes.error());
            for (int n = 1; bytes && !kept && kept.error().code == "file.exists" && n < 10000;
                 ++n) {
                backup = path.parent_path() /
                         (n == 1 ? name + ".pre-branches.bak"
                                 : name + ".pre-branches-" + std::to_string(n) + ".bak");
                if (fs::exists(backup, ec)) continue;
                kept = writeFileNew(backup, *bytes);
            }
            if (!kept)
                return Error("project.history_backup",
                             "could not keep a copy of the file before saving over its unreadable "
                             "branches: " +
                                 kept.error().message,
                             backup.string(),
                             "make the project folder writable, or save to another file");
            if (warnings)
                warnings->push_back(
                    {"project.history_backup",
                     "kept the file with its unreadable branches as " + backup.filename().string(),
                     backup.string()});
            branchesBackupFor_.clear();
        }
        SUPPLE_TRY(publishRecoveryKeeps(path, warnings));
        // A job only renames its file into the media folder: the name reaches
        // the disk here, before the project that uses it.
        const fs::path media = path.parent_path() / head().project->mediaDir;
        if (fs::is_directory(media, ec)) SUPPLE_TRY(syncParentDirectories(media / "any"));
        auto written =
            writeFileAtomic(path, model::serializeProjectFile(*versions_, history, through));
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
    if (!fromScratch && !projectPath_.empty() && !sameMedia && engine_ && engine_->recording())
        return Error("project.recording", "a recording is running", {},
                     "stop it before saving as into another folder (its files are copied then), "
                     "or save in place");
    std::vector<fs::path> createdMedia;  // what this save created in the new media folder
    if (fromScratch) {
        SUPPLE_TRY(moveScratchMedia(media, publish, warnings));
    } else {
        // Saved as into another folder: that folder gets its own copy of the
        // media (the old project keeps its files).
        if (!projectPath_.empty()) {
            Status copied = detail::copyFolder(mediaDir(), media, &createdMedia);
            // Until a file holds them, a failure keeps them ours: a retry
            // would take them for files that were there before it.
            for (const fs::path& file : createdMedia)
                if (!holds(unpublishedCopies_, file)) unpublishedCopies_.push_back(file);
            SUPPLE_TRY(std::move(copied));
        }
        SUPPLE_TRY(publish());
        createdMedia = std::move(unpublishedCopies_);
        unpublishedCopies_.clear();
    }
    // The user's modules it plays go with it, as its media do (ADR-0062):
    // those of every version the store keeps, not only the current head's,
    // since the file keeps branches and may keep undo (ADR-0076). A version
    // the save squashes away costs at most an unused copy.
    if (const fs::path dir = projectModuleDir(path); !dir.empty()) {
        std::set<std::string> seen;
        std::vector<std::string> types;
        versions_->forEachVersion([&](const model::Version& v) {
            for (const auto& e : v.session->modules)
                if (seen.insert(e.value->type).second) types.push_back(e.value->type);
        });
        if (Status copied = detail::saveProjectModules(*modules_, types, dir); !copied && warnings)
            warnings->push_back(
                {"project.modules",
                 "the project's module copies were not written: " + copied.error().message,
                 dir.string()});
    }
    projectPath_ = path;
    // A first save or a save as gives the project a file: an autosave
    // offered from now on is offered against the file as it is now, and a
    // later save to the same path keeps that (recoverAutosave).
    autosavedThrough_ = through;
    if (std::error_code ec; !openedFile_ || openedFile_->path != path)
        if (const auto time = fs::last_write_time(path, ec); !ec)
            openedFile_.emplace(OpenedFile{path, time, through});
    // The journals of the takes this file holds are retired where the save
    // put them: moved with a first save, copied by a save as into another
    // folder (whose old copy stays the old project's, as its WAVs do). A
    // file the copy found already there is not this save's: it stays.
    std::vector<fs::path> retire;
    for (const fs::path& journal : recordingJournalsPending_) {
        const fs::path rel = journal.lexically_relative(oldMedia);
        if (!relocated || sameMedia || rel.empty() || *rel.begin() == "..") {
            retire.push_back(journal);
            continue;
        }
        const fs::path moved = media / rel;
        if (fromScratch || holds(createdMedia, moved)) retire.push_back(moved);
    }
    recordingJournalsPending_ = std::move(retire);
    dropSavedRecordingJournals();
    if (fromScratch) releaseScratch();  // its media moved; its autosaves are older than the file
    if (fromScratch && sourcePreparation_) {
        // The source worker was stopped for the move and its request dropped: ask for the media
        // where they are now.
        pendingSourceKey_.clear();
        headChanged();
    }
    autosaveMarked_ = true;  // the file itself is the newest copy
    autosaveMs_ = serviceClockMs();
    autosaveHeads_ = versions_->heads();
    fileHeads_ = autosaveHeads_;
    return okStatus();
}

// --- crash safe-load (topic 7d) ---------------------------------------------------------

std::vector<EngineApp::ProjectPlugin> EngineApp::gatherPlugins(const std::vector<NamedHead>& heads,
                                                               const std::string& current) const {
    using Key = std::pair<std::string, std::string>;
    std::map<Key, ProjectPlugin> byKey;
    for (const auto& [branch, session] : heads)
        for (const auto& entry : session->fx) {
            const model::PluginRef& ref = entry.value->plugin;
            std::optional<host::PluginInfo> resolved;
            if (catalogue_)
                if (auto found = findPlugin(std::span<const host::PluginInfo>(*catalogue_), ref.id))
                    resolved = std::move(*found);
            const Key key =
                resolved ? Key(resolved->format, resolved->id) : Key(ref.format, ref.id);
            auto [it, added] = byKey.try_emplace(key);
            ProjectPlugin& p = it->second;
            if (added) {
                p.format = key.first;
                p.id = key.second;
                p.name = ref.name.empty() && resolved ? resolved->name : ref.name;
                p.vendor = ref.vendor.empty() && resolved ? resolved->vendor : ref.vendor;
                p.version = ref.version.empty() && resolved ? resolved->version : ref.version;
                p.resolved = std::move(resolved);
                p.mode = overrides_.mode(key.first, key.second);
                p.stock = p.resolved && pool_ && pool_->isStock(*p.resolved);
                p.bridgeable = p.resolved && !p.stock && !host::bridgeExecutable().empty();
            }
            if (branch == current) ++p.uses;
            if (std::ranges::find(p.branches, branch) == p.branches.end())
                p.branches.push_back(branch);
        }
    std::vector<ProjectPlugin> out;
    for (auto& [key, p] : byKey) out.push_back(std::move(p));
    return out;
}

EngineApp::ProjectPlugins EngineApp::currentPlugins() const {
    ProjectPlugins report;
    report.catalogueEmpty = !catalogue_ || catalogue_->empty();
    std::vector<NamedHead> heads;
    for (const auto& name : versions_->branches())
        if (auto head = versions_->head(name)) heads.emplace_back(name, std::move(head));
    report.plugins = gatherPlugins(heads, versions_->branch());
    return report;
}

void EngineApp::annotateSuspects(std::vector<ProjectPlugin>& plugins) {
    auto found = diagnostics::suspects(diagnosticsDir());
    if (!found || found->empty()) return;
    detail::SuspectCheck check(std::move(*found));
    for (auto& p : plugins) {
        if (!p.resolved) continue;  // not installed: nothing to load, nothing to protect
        const auto verdict = check.check(*p.resolved);
        if (!verdict.applies()) continue;
        p.suspectBuild = std::string(detail::buildName(verdict.build));
        p.attribution = verdict.attribution;
        p.incidents = verdict.incidents;
    }
}

void EngineApp::warnSuspects(const std::vector<ProjectPlugin>& plugins,
                             std::vector<schema::Warning>* warnings) {
    for (const auto& p : plugins) {
        // A bridge or a disable already protects this run; a settled one is not a suspect.
        if (p.suspectBuild.empty() || p.mode != LoadMode::Normal) continue;
        const std::string who = (p.name.empty() ? p.id : p.name) + " (" + p.id + ")";
        const std::string how = p.suspectBuild == "unreadable"
                                    ? ", and the installed file could not be checked against it"
                                : p.suspectBuild == "version" ? ", for the version installed"
                                                              : ", for the build installed";
        const std::string remedy =
            p.stock ? "it looks like a product fault, so only disabling it is offered: "
                      "plugin.override {plugin, mode: \"disable\"}"
                    : (p.bridgeable ? "plugin.override {plugin, mode: \"bridge\" or \"disable\"}"
                                    : "plugin.override {plugin, mode: \"disable\"}") +
                          std::string(" before opening protects this run");
        std::string message = who + " may crash: crash report " + p.incidents.front() +
                              " points at it (" + p.attribution + how +
                              "); it loads normally here. " + remedy +
                              "; crash.settle the report once the plug-in is trusted.";
        if (options_.warnSuspectsOnStderr && suspectsWarned_.insert(p.format + "/" + p.id).second)
            std::fprintf(stderr, "%s\n", message.c_str());
        if (warnings)
            warnings->push_back({"project.suspect_plugin", std::move(message), "/plugins/" + p.id});
    }
}

void EngineApp::warnStoreSuspects(const model::VersionStore& store,
                                  std::vector<schema::Warning>* out) {
    auto suspected = diagnostics::suspects(diagnosticsDir());
    if (!suspected || suspected->empty()) return;
    std::vector<NamedHead> heads;
    bool holdsPlugins = false;
    for (const auto& name : store.branches())
        if (auto head = store.head(name)) {
            holdsPlugins = holdsPlugins || !head->fx.empty();
            heads.emplace_back(name, std::move(head));
        }
    if (!holdsPlugins) return;
    // The load scans the catalogue for these plug-ins anyway; the check needs it first.
    if (!catalogue_) (void)plugins();
    auto list = gatherPlugins(heads, store.branch());
    annotateSuspects(list);
    warnSuspects(list, out);
}

Result<EngineApp::ProjectPlugins> EngineApp::projectPlugins(
    const fs::path& where, bool asTemplate, std::vector<schema::Warning>* warnings) {
    const fs::path path = resolve(where);
    std::error_code ec;
    const fs::path file = asTemplate && fs::is_directory(path, ec) ? path / "project.json" : path;
    auto text = readTextFile(file, std::size_t(1) << 30);
    if (!text) return std::move(text).error();
    ProjectPlugins out;
    out.path = file.string();
    out.hash = "sha256:" + sha256Hex(*text);
    out.source = asTemplate ? "template" : "file";
    std::vector<NamedHead> heads;
    std::string current = "main";
    if (asTemplate) {
        auto session = model::parseProject(*text, warnings);
        if (!session) return std::move(session).error();
        heads.emplace_back(current, std::make_shared<const model::Session>(std::move(*session)));
    } else {
        auto opened = model::parseProjectFile(*text, warnings, replayableStep);
        if (!opened) return std::move(opened).error();
        current = opened->store.branch();
        for (const auto& name : opened->store.branches())
            if (auto head = opened->store.head(name)) heads.emplace_back(name, std::move(head));
    }
    out.catalogueEmpty = !catalogue_ || catalogue_->empty();
    out.plugins = gatherPlugins(heads, current);
    annotateSuspects(out.plugins);
    return out;
}

void EngineApp::harvestRan() {
    if (!pool_) return;
    for (auto& ran : pool_->ranInProcess()) {
        // An earlier project of the run may have run it already: the first sighting stands.
        auto known = std::ranges::find_if(ranBefore_, [&](const InstancePool::Ran& seen) {
            return seen.info.format == ran.info.format && seen.info.id == ran.info.id;
        });
        if (known == ranBefore_.end())
            ranBefore_.push_back(std::move(ran));
        else if (ran.since < known->since)
            known->since = ran.since;
    }
}

void EngineApp::settleCleanSuspects() {
    harvestRan();
    if (ranBefore_.empty()) return;
    auto found = diagnostics::suspects(diagnosticsDir());
    if (!found || found->empty()) return;
    detail::SuspectCheck check(std::move(*found));
    for (const auto& ran : ranBefore_) {
        // Only the build the report named, or the version when it named none: a plug-in whose
        // file could not be checked ran fine, but is not known to be the one that crashed.
        const auto verdict = check.check(ran.info);
        if (verdict.build != detail::SuspicionVerdict::Build::Same &&
            verdict.build != detail::SuspicionVerdict::Build::Version)
            continue;
        // Only a report older than this run's first sight of the plug-in active: another process
        // sharing the folder may have crashed in it since, and a clean run here cannot clear that.
        for (std::size_t i = 0; i < verdict.incidents.size(); ++i)
            if (verdict.incidentTimes[i] < ran.since)
                (void)diagnostics::settle(verdict.incidents[i], diagnosticsDir());
    }
    ranBefore_.clear();
}

// Envelopes and routes store a plug-in parameter by its canonical reference
// (session-model "Plug-in parameter references"); older files may hold
// another spelling (an id or a name on a semantic plug-in, a name on
// another). They still bind, but a reference that resolves to nothing, one
// that is ambiguous, one in another spelling than the canonical (no lookup
// by parameter finds it), and two envelopes on one parameter are said at
// open. A missing plug-in is not probed.
void EngineApp::warnStoredParamRefs(const model::Session& s,
                                    std::vector<schema::Warning>& warnings) {
    struct Resolved {
        std::optional<std::uint32_t> id;
        std::string name;
    };
    const auto resolve = [&](const model::EnvTarget& t, const std::string& path,
                             bool envelope) -> std::optional<Resolved> {
        const model::FxInstance* fx = s.fx.find(t.object);
        if (!fx) return std::nullopt;
        auto info = findPlugin(fx->plugin.id);
        if (!info) return std::nullopt;
        auto list = fxParams(*fx);
        auto schema = fxSchema(*fx);
        if (!list || !schema) return std::nullopt;
        const json::Value* described = schema->isObject() ? &*schema : nullptr;
        auto strict = detail::resolveParam(*list, described, t.param, info->name);
        if (strict && strict->canonical != t.param) {
            // Re-added under the same spelling, env.add converts plain points
            // to the key's units; under the key they would be read as its
            // units (review round 79 J1).
            const std::string what =
                envelope
                    ? "a write, touch or latch pass is not recorded into it and the FX window's "
                      "lane lookup does not find it; remove it (env.remove) and add it again "
                      "with the same points under the same spelling, \"" +
                          t.param + "\" (env.add stores it as " + strict->canonical +
                          (strict->respelled()
                               ? ", converting the points to its units; added under " +
                                     strict->canonical + " itself they would be read as " +
                                     strict->canonical + "'s units"
                               : "") +
                          ")"
                    : "the FX window does not show it on its parameter; remove it "
                      "(modulation.remove) and add it again (modulation.add) to store it as " +
                          strict->canonical;
            warnings.push_back({"param.spelling",
                                t.object.str() + " " + t.param + " (" + strict->name() +
                                    ") is stored in an older spelling, so " + what,
                                path});
        }
        if (strict) return Resolved{strict->id, strict->name()};
        if (strict.error().code == "param.ambiguous") {
            auto first = detail::resolveParam(*list, described, t.param, info->name,
                                              detail::Ambiguity::First);
            warnings.push_back({"param.ambiguous",
                                t.object.str() + " " + t.param + ": " + strict.error().message +
                                    "; the first, " + first->canonical + ", plays; " +
                                    strict.error().hint,
                                path});
            return Resolved{first->id, first->name()};
        }
        warnings.push_back({"param.unresolved",
                            t.object.str() + " " + t.param + ": " + strict.error().message +
                                "; it is kept but not heard",
                            path});
        return std::nullopt;
    };
    std::map<std::pair<model::Id, std::uint32_t>, model::Id> automated;
    for (const auto& e : s.envelopes) {
        if (e.value->target.object.kind != model::Kind::Fx) continue;
        auto r = resolve(e.value->target, "/envelopes/" + e.id.str() + "/target/param", true);
        if (!r || !r->id || !e.value->active) continue;  // only active lanes play
        const auto key = std::make_pair(e.value->target.object, *r->id);
        if (const auto it = automated.find(key); it != automated.end())
            warnings.push_back({"env.duplicate",
                                it->second.str() + " and " + e.id.str() + " both automate " +
                                    e.value->target.object.str() + " " + r->name + "; " +
                                    e.id.str() + " plays. Remove one with env.remove",
                                "/envelopes/" + e.id.str() + "/target/param"});
        automated[key] = e.id;
    }
    for (const auto& e : s.modulations)
        if (e.value->target.object.kind == model::Kind::Fx)
            resolve(e.value->target, "/modulations/" + e.id.str() + "/target/param", false);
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
    warnStoreSuspects(opened->store, warnings);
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
    if (warnings) {
        // Scoped so that its probes are released before the engine creates
        // the real instances (no probe sits beside its instance during open).
        PluginModValidation validation{*s, {}};
        for (const auto& cable : s->cables) {
            const auto& target = cable.value->to;
            if (target.object.kind != model::Kind::Fx) continue;
            const auto* fx = s->fx.find(target.object);
            // Missing plug-ins remain reopenable, as with strip FX.
            if (!fx || !findPlugin(fx->plugin.id)) continue;
            auto checked = validatePluginMod({}, *fx, target.key,
                                             "/cables/" + cable.id.str() + "/to", {}, &validation);
            if (!checked)
                warnings->push_back({checked.error().code,
                                     checked.error().message + "; cable retained but not heard. " +
                                         checked.error().hint,
                                     checked.error().path});
        }
        warnStoredParamRefs(*s, *warnings);
    }
    const bool dropped = opened->branchesDropped.has_value();
    const auto through = opened->autosavedThrough;
    SUPPLE_TRY(replaceProject(std::move(opened->store), path, {}, warnings));
    autosavedThrough_ = through;
    if (openedFile_) openedFile_->through = through;
    if (dropped) branchesBackupFor_ = path;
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
        fs::path file = e.value->path;
        if (file.is_relative()) {  // as plans find it
            const fs::path inMedia = mediaDir() / file;
            file = fs::exists(inMedia) ? inMedia : projectDir() / file;
        }
        auto name = detail::copyIntoFolder(file, folder / "media");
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
    if (options_.scratchDir.empty()) {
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

Status EngineApp::replayableFromFile(const cmd::Registry& registry,
                                     const model::Invocation& invocation) {
    auto refuse = [&](std::string why) {
        return Error("history.command", invocation.command + ": " + why, "/command",
                     "a branch may replay only edits of the session");
    };
    const cmd::CommandInfo* info = registry.find(invocation.command);
    if (!info) return refuse("not a command of this program");
    if (info->kind != cmd::Kind::Edit || invocation.command == "batch")
        return refuse("not an edit of the session, so a saved step may not run it");
    if (Status fits = info->validate(invocation.args); !fits)
        return refuse("its arguments do not fit the command: " + fits.error().message);
    return okStatus();
}

Result<model::Replayed> EngineApp::replay(const cmd::Registry& registry, const model::Session& base,
                                          const std::vector<model::Invocation>& invocations,
                                          std::uint64_t version) {
    // Before any step runs, and before the live transaction is set aside: a
    // replay writes files only inside the project's own folder (a file's
    // media_dir may name any folder, or a link out).
    SUPPLE_TRY(replayMayWriteMedia());
    std::unique_ptr<model::EditTxn> saved = std::move(txn_);
    model::TxnRecord savedRecord = std::move(record_);
    txn_ = std::make_unique<model::EditTxn>(base, version);
    const bool wasReplaying = std::exchange(replaying_, true);
    auto restore = [&] {
        txn_ = std::move(saved);
        record_ = std::move(savedRecord);
        replaying_ = wasReplaying;
    };
    for (std::size_t i = 0; i < invocations.size(); ++i) {
        const model::Invocation& inv = invocations[i];
        const cmd::CommandInfo* info = registry.find(inv.command);
        if (!info) {
            restore();
            return Error("history.replay", "unknown command " + inv.command + " in history", {},
                         "use history undo or a branch predating the unsupported command, or open "
                         "this history with an engine that provides that command");
        }
        if (Status allowed = replayableFromFile(registry, inv); !allowed) {
            restore();
            return std::move(allowed).error();
        }
        cmd::Context ctx = makeContext({cmd::Origin::Type::Internal, "replay", ""});
        ctx.provide<const cmd::Registry>(registry);
        auto r = info->invoke(inv.args, ctx);
        if (!r) {
            Error e = std::move(r).error();
            restore();
            e.message = inv.command + ": " + e.message;
            return e;
        }
    }
    model::Replayed out;
    out.changes = txn_->changes();
    out.created = txn_->created();
    auto s = txn_->commit(model::EditTxn::Source::Command);
    restore();
    if (!s) return std::move(s).error();
    out.session = std::move(*s);
    return out;
}

void EngineApp::restartAutomationPass() {
    // Moving through history mid-pass (ADR-0061): the writes so far belong to
    // the version left behind, so nothing they wrote stays held or gets a
    // latch tail at stop; the pass starts again here.
    if (engine_ && engine_->transport().playing)
        beginAutomationPass(engine_->transport().seconds);
    else
        autoWrite_.clear();
}

Status EngineApp::undo() {
    SUPPLE_TRY(versions_->undo());
    if (engine_ && engine_->recording())
        if (auto valid = model::validateRecordingPlayrate(head()); !valid) {
            // Restore history before publishing any audio/model notification.
            SUPPLE_TRY(versions_->redo());
            return valid;
        }
    restartAutomationPass();
    headChanged();
    auto ev = json::Value::object({{"version", head().version}, {"branch", versions_->branch()}});
    emit("session.changed", std::move(ev));
    return {};
}

Status EngineApp::redo() {
    SUPPLE_TRY(versions_->redo());
    if (engine_ && engine_->recording())
        if (auto valid = model::validateRecordingPlayrate(head()); !valid) {
            SUPPLE_TRY(versions_->undo());
            return valid;
        }
    restartAutomationPass();
    headChanged();
    auto ev = json::Value::object({{"version", head().version}, {"branch", versions_->branch()}});
    emit("session.changed", std::move(ev));
    return {};
}

Status EngineApp::switchBranch(std::string_view name) {
    if (engine_ && engine_->recording())
        if (const auto target = versions_->head(name))
            SUPPLE_TRY(model::validateRecordingPlayrate(*target));
    SUPPLE_TRY(versions_->switchBranch(name));
    restartAutomationPass();
    headChanged();
    return okStatus();
}

namespace {
// An envelope, a learn binding or a modulation can be added on one branch
// while its destination changes instruments on another. Both definitions
// may still accept the key. Verify what it controls after replay, including
// the case where a display name now resolves to a different canonical key.
Status checkConnections(EngineApp& app, const model::Version& source,
                        const model::Session& replayed, const std::map<Id, Id>& remap) {
    const auto mapped = [&](Id id) {
        const auto it = remap.find(id);
        return it == remap.end() ? id : it->second;
    };
    const auto check = [&](const model::EnvTarget& target,
                           const model::EnvTarget& received) -> Status {
        if (target.object.kind != model::Kind::Fx) return {};
        const auto* before = source.session->fx.find(target.object);
        const auto* after = replayed.fx.find(mapped(target.object));
        if (!before || !after ||
            (before->plugin.id == after->plugin.id &&
             before->plugin.format == after->plugin.format))
            return {};
        const auto conflict = [&] {
            return Error(
                "branch.conflict",
                "the instrument changed under parameter '" + target.param + "' on " +
                    mapped(target.object).str(),
                "/fx", "check the new knob and reconnect it on a branch of the revised instrument");
        };
        if (received.object != mapped(target.object) || received.param != target.param)
            return conflict();
        const auto oldSchema = app.fxSchema(*before);
        const auto newSchema = app.fxSchema(*after);
        if (!oldSchema || !newSchema) return conflict();
        const auto control = [&](const json::Value& schema) -> const json::Value* {
            const auto* params = schema.find("params");
            return params ? params->find(target.param) : nullptr;
        };
        const auto* a = control(*oldSchema);
        const auto* b = control(*newSchema);
        if (!a || !b || !a->find("name") || !a->find("type")) return conflict();
        // A new default is fine. Reinterpreting a physical value isn't.
        for (const auto* key : {"name", "type", "min", "max", "curve", "keys", "choices", "unit"}) {
            // The generator reserves the keyboard keys. A user's knob can
            // displace their display labels, never the controls themselves.
            if (std::string_view(key) == "name" && isMusicInstrument(before->plugin) &&
                isMusicInstrument(after->plugin) &&
                (target.param == "output_gain" || target.param == "voice_limit" ||
                 target.param == "key_dynamics" || target.param == "articulation"))
                continue;
            const auto *x = a->find(key), *y = b->find(key);
            if (x ? !y || *x != *y : y != nullptr) return conflict();
        }
        return {};
    };
    for (const auto& change : source.changes) {
        if (change.op == model::Change::Op::Remove) continue;
        const auto id = change.id;
        if (id.kind == model::Kind::Envelope) {
            const auto* old = source.session->envelopes.find(id);
            const auto* now = replayed.envelopes.find(mapped(id));
            if (old && now) SUPPLE_TRY(check(old->target, now->target));
        } else if (id.kind == model::Kind::Modulation) {
            const auto* old = source.session->modulations.find(id);
            const auto* now = replayed.modulations.find(mapped(id));
            if (old && now) SUPPLE_TRY(check(old->target, now->target));
        } else if (id.kind == model::Kind::Fx) {
            const auto* old = source.session->fx.find(id);
            const auto* now = replayed.fx.find(mapped(id));
            if (!old || !now || old->learn.empty()) continue;
            const auto* parent =
                source.parents.empty() ? nullptr : app.versions().version(source.parents.front());
            const auto* prior = parent ? parent->session->fx.find(id) : nullptr;
            for (const auto& link : old->learn) {
                if (prior &&
                    std::find(prior->learn.begin(), prior->learn.end(), link) != prior->learn.end())
                    continue;
                SUPPLE_TRY(check({id, link.param}, {mapped(id), link.param}));
            }
        }
    }
    // In the reverse direction a piano-roll edit can arrive at a voice
    // revised since the fork. Dormant turns stay portable, but a turn
    // bound before replay must still address the same knob afterwards.
    if (std::any_of(source.changes.begin(), source.changes.end(), [](const auto& change) {
            using model::Kind;
            const auto kind = change.id.kind;
            return change.op != model::Change::Op::Remove &&
                   (kind == Kind::Midi || kind == Kind::Take || kind == Kind::Item ||
                    kind == Kind::Clip || kind == Kind::Track);
        })) {
        const auto& song = *source.session;
        for (const auto& track : song.tracks) {
            for (const auto id : track.value->chain) {
                const auto* before = song.fx.find(id);
                const auto* after = replayed.fx.find(mapped(id));
                if (!before || !after || !isMusicInstrument(before->plugin) ||
                    before->plugin.id == after->plugin.id)
                    continue;
                const auto used = detail::channelTurns(song, track.id);
                if (used.empty()) break;
                const auto conflict = [&] {
                    return Error("branch.conflict",
                                 "the instrument changed under note turns on " + mapped(id).str(),
                                 "/fx",
                                 "check the revised knobs and reapply the turns on that branch");
                };
                const auto oldSchema = app.fxSchema(*before);
                const auto oldList = app.fxParams(*before);
                if (!oldSchema || !oldList) return conflict();
                const auto oldKnobs = detail::turnParams(*oldSchema, *oldList);
                if (std::none_of(used.begin(), used.end(),
                                 [&](const auto& knob) { return oldKnobs.contains(knob); }))
                    continue;
                if (!isMusicInstrument(after->plugin)) return conflict();
                const auto newSchema = app.fxSchema(*after);
                const auto newList = app.fxParams(*after);
                if (!newSchema || !newList) return conflict();
                const auto newKnobs = detail::turnParams(*newSchema, *newList);
                for (const auto& knob : used)
                    if (oldKnobs.contains(knob) && !newKnobs.contains(knob)) return conflict();
            }
        }
    }
    return {};
}
}  // namespace

model::MergeOutcome EngineApp::mergeBranch(const cmd::Registry& registry, std::string_view from,
                                           std::string_view into) {
    const bool recordingTarget = engine_ && engine_->recording() && versions_->branch() == into;
    // Fast-forwards bypass the replayer. Only preflight those: an unsafe
    // source snapshot need not make a replay unsafe (its rate may be inherited
    // from the fork and already reset on the recording branch).
    if (recordingTarget)
        if (const auto source = versions_->head(from)) {
            bool fastForward = false;
            std::vector<std::uint64_t> pending{source->version};
            std::set<std::uint64_t> seen;
            const auto target = versions_->headVersion(into);
            while (!pending.empty() && !fastForward) {
                const auto id = pending.back();
                pending.pop_back();
                if (!seen.insert(id).second) continue;
                fastForward = id == target;
                if (const auto* version = versions_->version(id))
                    pending.insert(pending.end(), version->parents.begin(), version->parents.end());
            }
            if (auto valid = model::validateRecordingPlayrate(*source); fastForward && !valid) {
                model::MergeOutcome refused;
                refused.head = target;
                refused.conflicts.push_back(
                    {model::Conflict::Kind::Invalid, 0, 0, {}, valid.error().toString()});
                return refused;
            }
        }
    // Files and folders the replays create are removed if nothing is merged.
    std::vector<fs::path> created;
    std::error_code ec;
    mergeCreated_ = &created;
    auto outcome = versions_->merge(
        from, into,
        [&](const model::Session& base, const std::vector<model::Invocation>& inv,
            std::uint64_t version) -> Result<model::Replayed> {
            auto next = replay(registry, base, inv, version);
            if (!next) return std::move(next).error();
            if (recordingTarget) SUPPLE_TRY(model::validateRecordingPlayrate(next->session));
            return next;
        },
        [&](std::string_view command) -> const json::Value* {
            const cmd::CommandInfo* info = registry.find(command);
            return info ? &info->argsSchema : nullptr;
        },
        clockMs(),
        [&](const model::Version& source, const model::Session& replayed,
            const std::map<Id, Id>& remap) {
            return checkConnections(*this, source, replayed, remap);
        });
    mergeCreated_ = nullptr;
    if (!outcome.conflicts.empty())  // files first, then the folders deepest first
        for (auto it = created.rbegin(); it != created.rend(); ++it) fs::remove(*it, ec);
    if (outcome.conflicts.empty() && !outcome.upToDate && versions_->branch() == into)
        headChanged();
    return outcome;
}

}  // namespace supple::engine
