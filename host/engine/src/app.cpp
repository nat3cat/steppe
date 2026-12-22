// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/app.h"
#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <string_view>
#include "app_internal.h"
#include "app_library.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/base/files.h"
#include "supple/commands/script_library.h"
#include "supple/model/freeze.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// Every project file the engine reads (opened, autosaves listed or
// recovered) checks its saved steps with the same rule (ADR-0076).
Status replayableStep(const model::Invocation& step) {
    return EngineApp::replayableFromFile(engineCommands(), step);
}

namespace {
std::string originText(const cmd::Origin& o) {
    static constexpr const char* kTypes[] = {"ui",   "lua",      "mcp",  "rpc",
                                             "test", "internal", "agent"};
    std::string s = kTypes[static_cast<int>(o.type)];
    if (!o.client.empty()) s += ":" + o.client;
    if (!o.agent.empty()) s += "/" + o.agent;
    return s;
}
}  // namespace

EngineApp::EngineApp(AppOptions options) : options_(std::move(options)) {
    // The scripting runtime exists from the start (its commands are attached
    // later, when the dispatcher does); a script that only computes runs either
    // way, and the registry's examples exercise exactly that.
    scripts_ = std::make_unique<lua::Runtime>();
    protections_ = std::make_unique<detail::RuntimeProtection>(options_.runtimeProtectionOps);
}

EngineApp::~EngineApp() {
    stopEngine();
    stopJobs();
    scratch_.clear();
}

Result<std::unique_ptr<EngineApp>> EngineApp::create(AppOptions options, model::Project project) {
    if (options.workdir.empty())
        return Error("engine.workdir", "no work directory given", {}, "pass a writable directory");
    completeLibrary(options);
    std::error_code ec;
    fs::create_directories(options.workdir / "renders", ec);
    if (ec)
        return Error(
            "engine.workdir", "cannot create " + options.workdir.string(), {},
            "pass a writable workdir and ensure its parent directory exists and has space");
    auto app = std::unique_ptr<EngineApp>(new EngineApp(std::move(options)));
    if (const auto& fixed = app->options_.syncLocateSeconds)  // ADR-0071 §4
        app->syncSeekSeconds_ = std::clamp(*fixed, 0.0, 0.5);
    if (!app->options_.midiPreferencesFile.empty()) {
        std::error_code existsError;
        if (fs::exists(app->options_.midiPreferencesFile, existsError)) {
            auto bytes = readFile(app->options_.midiPreferencesFile);
            if (!bytes) return bytes.error();
            auto doc = json::parse(
                std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
            if (!doc) return doc.error();
            for (bool output : {false, true})
                if (const auto* value = doc->find(output ? "midi_outputs" : "midi_inputs")) {
                    (output ? app->midiOutputsPreferences_ : app->midiInputsPreferences_) =
                        loadMidiPortPreferences(*value, output,
                                                app->midiPreferencesWarnings_[output ? 1 : 0]);
                }
        }
    }
    dsp_commands::nameScriptLibrary(app->scriptDir());
    if (!app->serviceWaitable().valid())
        return Error("engine.service_wake", "cannot create the main-thread service descriptor", {},
                     "close unused files/descriptors and retry creating the engine app");
    EngineApp* self = app.get();
    app->pool_ = std::make_unique<InstancePool>(
        [self](const model::PluginRef& ref) { return self->findPlugin(ref.id); },
        app->options_.identity);
    app->pool_->setMainThreadWake(app->mainWake_);
    app->pool_->setDefaultIsolation(app->pluginIsolation_);
    app->pool_->setOverrides(app->overrides_);
    app->modules_ = detail::loadModuleLibrary(detail::builtinModuleCatalog(), app->moduleDir());
    app->pool_->racks().setCatalog(app->modules_);
    SUPPLE_TRY(app->newProject(std::move(project)));
    app->pruneEmptySessions();
    return app;
}

const model::Session& EngineApp::head() const { return *versions_->head(); }

model::Session EngineApp::view() const { return txn_ ? txn_->preview() : head(); }

model::EditTxn& EngineApp::txn() {
    assert(txn_ && "edit command outside a transaction");
    return *txn_;
}

// --- rendering ----------------------------------------------------------------------------

Result<OfflineResult> EngineApp::renderMix(const OfflineSettings& settings) {
    OfflineSettings s = settings;
    if (!s.media) s.media = &media_;
    return renderSession(view(), s);
}

Result<OfflineResult> EngineApp::renderSession(const model::Session& session,
                                               const OfflineSettings& settings) {
    OfflineSettings s = settings;
    if (s.projectDir.empty()) s.projectDir = projectDir();
    MediaCache localMedia;
    if (!s.media) s.media = &localMedia;
    // Offline renders use their own plugin instances (engine.md §3): playback
    // is never disturbed and state is deterministic.
    InstancePool offlinePool([this](const model::PluginRef& ref) { return findPlugin(ref.id); },
                             options_.identity);
    offlinePool.setOverrides(overrides_);
    if (!s.modules) s.modules = modules_;
    return renderOffline(session, offlinePool, s);
}

std::string EngineApp::rememberRender(const fs::path& path) {
    const std::string id = reserveRenderId();
    publishRender(id, path);
    return id;
}

std::string EngineApp::reserveRenderId() {
    std::lock_guard lock(rendersMutex_);
    return "rd_" + std::to_string(nextRender_++);
}

void EngineApp::publishRender(std::string id, const fs::path& path) {
    std::lock_guard lock(rendersMutex_);
    renders_[std::move(id)] = path;
}

Result<fs::path> EngineApp::renderPath(std::string_view reference) const {
    if (reference.starts_with("rd_")) {
        std::lock_guard lock(rendersMutex_);
        auto it = renders_.find(std::string(reference));
        if (it == renders_.end())
            return Error("engine.unknown_render", "no such render " + std::string(reference), {},
                         "render.mix returns a render id; use it or a WAV path");
        return it->second;
    }
    return resolve(fs::path(reference));
}

void EngineApp::startJob(std::function<void(supple::StopToken)> work) {
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->finished->load(std::memory_order_acquire))
            it = jobs_.erase(it);
        else
            ++it;
    }
    auto finished = std::make_shared<std::atomic<bool>>(false);
    jobs_.push_back(
        {supple::JoiningThread([hook = options_.jobStartedHook, done = options_.jobFinishedHook,
                                work = std::move(work), finished, this](supple::StopToken stop) {
             if (hook) hook();
             work(stop);
             if (done) done();
             finished->store(true, std::memory_order_release);
             mainWake_.notify();
         }),
         finished});
}

void EngineApp::stopJobs() {
    for (auto& job : jobs_) job.thread.request_stop();
    jobs_.clear();  // jthread joins before the command bus destroys JobManager
}

PlayrateState EngineApp::playrateState() const {
    PlayrateState state;
    state.requestedRate = head().project->playrate.rate;
    state.preservePitch = head().project->playrate.preservePitch;
    state.effectiveRate = engine_ ? engine_->effectivePlayrate() : 1.;
    state.envelope = playrateEnvelope_;
    if (state.envelope) {
        const double seconds = engine_ ? engine_->transport().seconds : playStart_;
        const double pos =
            playrateTimebase_ == model::Timebase::Time ? seconds : head().timeMap->beatAt(seconds);
        state.envelopeValue = model::pointsValueAt(playratePoints_, pos, state.requestedRate);
    }
    return state;
}

void EngineApp::endMasterRecording() {
    if (!recordingMasters_) return;
    recordingMasters_ = false;
    if (!engine_) return;
    engine_->setRecordingMasters({});
    headChanged();
}

rack::Instance* EngineApp::moduleInstance(model::Id module) const {
    return pool_->racks().find(module);
}

float EngineApp::moduleOutputLevel(model::Id module, std::string_view port) const {
    if (!engine_ || !engine_->running() || !engine_->transport().playing ||
        !head().modules.contains(module))
        return 0.0f;
    const auto* instance = moduleInstance(module);
    if (!instance) return 0.0f;
    return instance->outputLevel(instance->type().output(port));
}

void EngineApp::setModules(std::shared_ptr<const rack::Catalog> catalog) {
    modules_ = std::move(catalog);
    pool_->racks().setCatalog(modules_);
    headChanged();  // the running engine compiles its racks against it
}

void EngineApp::headChanged() {
    // The engine can be stopped or waiting for media. An editor and pending
    // gestures still belong to the old plug-in until we explicitly retire it.
    // The pool keeps a processing instance alive through its last plan.
    if (!observedFx_.sameStorage(head().fx)) {
        bool replaced = false;
        for (const auto& e : observedFx_) {
            const auto* next = head().fx.find(e.id);
            if (next && next->plugin.id == e.value->plugin.id &&
                next->plugin.format == e.value->plugin.format)
                continue;
            // A stopped pool never collects old plans. Also retire removals
            // there, before a branch can introduce another plug-in at this ID.
            if (!next && engine_) continue;
            pool_->restart(e.id);
            const auto belongs = [&](const auto& entry) { return entry.first.first == e.id; };
            std::erase_if(outputGestures_, belongs);
            std::erase_if(learnState_, belongs);
            std::erase_if(learnCommits_, belongs);
            std::erase_if(pendingOutputs_, [&](const auto& o) { return o.fx == e.id; });
            std::erase(pendingDirtyStates_, e.id);
            if (touched_ && touched_->fx == e.id) touched_.reset();
            reportedFailures_.erase(e.id);
            replaced = true;
        }
        observedFx_ = head().fx;
        if (replaced && !engine_) pool_->prune(head());
    }
    if (const model::FrozenObjects frozen(head()); !frozen.empty())
        for (const auto& e : head().fx)
            if (frozen.owner(e.id)) scratch_.erase(e.value->plugin.id);
    playrateEnvelope_ = model::activePlayrateEnvelope(head());
    playratePoints_.clear();
    if (playrateEnvelope_) {
        playrateTimebase_ = head().envelopes.find(*playrateEnvelope_)->timebase;
        playratePoints_ = model::effectivePoints(head(), *playrateEnvelope_);
    }
    mainWake_.notify();
    if (!engine_) {
        pool_->pruneInactiveTakes(head());
        return;
    }
    const model::Session& s = head();
    const double rate = engine_->config().sampleRate;
    const auto& memo = sourceKeyMemo_;
    if (!memo || !memo->items.sameStorage(s.items) || !memo->takes.sameStorage(s.takes) ||
        !memo->media.sameStorage(s.media) || memo->project != s.project ||
        memo->timeMap != s.timeMap || memo->dir != projectDir() || memo->rate != rate) {
        auto key = sourcePreparationKey(s, projectDir(), rate);
        if (!key) {
            preparationError_ = key.error().toString();
            emit("engine.error", preparationError_);
            return;
        }
        sourceKeyMemo_ = SourceKeyMemo{s.items,   s.takes,      s.media, s.project,
                                       s.timeMap, projectDir(), rate,    *key};
    }
    const std::string* sourceKey = &sourceKeyMemo_->key;
    if (!media_.sources() || media_.sources()->key != *sourceKey || !pendingSourceKey_.empty()) {
        if (pendingSourceKey_ != *sourceKey) {
            if (!sourcePreparation_)
                sourcePreparation_ =
                    std::make_unique<SourcePreparation>([this] { mainWake_.notify(); });
            pendingSourceKey_ = *sourceKey;
            preparationError_.clear();
            sourcePreparation_->request(head(), projectDir(), engine_->config().sampleRate);
        }
        return;
    }
    // Returning to a version before the first patch/state edit means defaults,
    // rather than retaining the previous version's live plugin state.
    if (loadedHead_)
        for (const auto& e : head().fx)
            if (!e.value->patch && !e.value->state)
                if (const auto* before = loadedHead_->fx.find(e.id);
                    before && (before->patch || before->state))
                    if (const auto* in = pool_->find(e.id);
                        !in || in->processFault() == host::Instance::ProcessFault::None)
                        pool_->restart(e.id);
    (void)engine_->setWriteHolds(writeHolds(), false);  // the load takes them
    // An edit that a reload since the last tick found would never play (a
    // seek's, say) is reported first: a failure of this load would take it.
    noteUnplayedEdit();
    auto st = engine_->load(head(), projectDir());
    if (st) loadedHead_ = versions_->head();
    if (!st) {
        // This failure also ends an edit deferred before it: neither played.
        if (engine_->takeUnplayedEdit()) loadedHead_ = engine_->latestSession();
        emit("engine.error", json::Value(st.error().toString()));
    }
    engine_->service();
    noteUnplayedEdit();
}

void EngineApp::noteUnplayedEdit() {
    // An edit that playrate scheduling deferred (load() returned success, so
    // loadedHead_ took it) and that then failed to compile never played: say
    // so as a failed load does, and report the version that plays.
    auto unplayed = engine_ ? engine_->takeUnplayedEdit() : std::nullopt;
    if (!unplayed) return;
    loadedHead_ = engine_->latestSession();
    emit("engine.error", json::Value("an edit deferred by playrate scheduling never played: " +
                                     unplayed->toString() + "; the engine plays version " +
                                     std::to_string(loadedHead_ ? loadedHead_->version : 0) +
                                     " (undo or change the edit)"));
}

// --- cmd::Host ------------------------------------------------------------------------------

void EngineApp::attachCommands(cmd::Dispatcher& dispatcher) {
    if (!scripts_) scripts_ = std::make_unique<lua::Runtime>();
    scripts_->setCommands(dispatcher.registry(), dispatcher);
}

cmd::Context EngineApp::makeContext(const cmd::Origin& origin) {
    cmd::Context ctx(origin);
    ctx.provide<EngineApp>(*this);
    if (scripts_) ctx.provide<lua::Runtime>(*scripts_);
    return ctx;
}

Result<std::uint64_t> EngineApp::beginTransaction(const cmd::Origin& origin,
                                                  std::string_view label) {
    if (txn_)
        return Error(
            "history.nested", "a transaction is already open", {},
            "commit or roll back the open transaction before beginning another transaction");
    txn_ = std::make_unique<model::EditTxn>(head(), versions_->nextVersion());
    autoWriteRollback_ = autoWrite_;
    rollbackWork_.clear();
    record_ = model::TxnRecord{std::string(label), originText(origin), {}, {}};
    // Scoped by origin, so two clients' gestures never merge into one step.
    if (!origin.gesture.empty()) record_.coalesceKey = record_.origin + "|" + origin.gesture;
    return ++txnId_;
}

Status EngineApp::commitTransaction(std::uint64_t id) {
    if (!txn_ || id != txnId_)
        return Error(
            "history.transaction", "no such open transaction", {},
            "use the id returned by beginTransaction while that transaction is still open");
    // Automation has transient latch/write state as well as model points.
    // Restore both on failure, including internal callers without a dispatcher.
    struct WriterRollback {
        std::map<model::Id, AutoWrite>& writer;
        std::optional<std::map<model::Id, AutoWrite>> before;
        bool committed = false;
        ~WriterRollback() {
            if (!committed && before) writer = std::move(*before);
        }
    } writing{autoWrite_, std::exchange(autoWriteRollback_, std::nullopt)};
    // onRollback's work runs on any return before the commit, and is dropped after it.
    struct WorkRollback {
        std::vector<std::function<void()>> work;
        bool committed = false;
        ~WorkRollback() {
            if (!committed) runRollback(work, 0);
        }
    } undoing{std::exchange(rollbackWork_, {})};
    std::unique_ptr<model::EditTxn> t = std::move(txn_);
    // launch.commit's mark counts only if this commits (review round 168
    // re-check R3): any return before that drops it.
    const auto commitMark = std::exchange(pendingCommit_, std::nullopt);
    mainWake_.notify();  // resume work deferred by this transaction
    auto changes = t->changes();
    if (changes.empty() && !t->projectChanged() && t->created().empty()) {
        writing.committed = undoing.committed = true;
        return okStatus();  // nothing to record
    }
    auto created = t->created();
    auto s = t->commit(model::EditTxn::Source::Command);
    if (!s) return std::move(s).error();
    if (engine_ && engine_->recording()) SUPPLE_TRY(model::validateRecordingPlayrate(*s));
    auto v = versions_->commit(std::move(*s), std::move(record_), std::move(changes),
                               std::move(created), clockMs());
    if (!v) return std::move(v).error();
    writing.committed = undoing.committed = true;
    if (commitMark) applyCommitMark(*commitMark, *v);
    auto ev = json::Value::object({{"version", *v}, {"branch", versions_->branch()}});
    emit("session.changed", std::move(ev));
    headChanged();
    return okStatus();
}

Status EngineApp::rollbackTransaction(std::uint64_t id) {
    if (id == txnId_) {
        txn_.reset();
        pendingCommit_.reset();  // its launch.commit did not happen
        if (autoWriteRollback_) autoWrite_ = std::move(*autoWriteRollback_);
        autoWriteRollback_.reset();
        runRollback(rollbackWork_, 0);
        mainWake_.notify();
    }
    return okStatus();
}

void EngineApp::onRollback(std::function<void()> undo) {
    if (txn_ && undo) rollbackWork_.push_back(std::move(undo));
}

void EngineApp::runRollback(std::vector<std::function<void()>>& work, std::size_t keep) {
    while (work.size() > keep) {
        auto undo = std::move(work.back());
        work.pop_back();
        undo();
    }
}

Result<std::function<Status()>> EngineApp::invocationSavepoint() {
    if (!txn_) return std::function<Status()>{};
    auto scriptEvents = scripts_ ? scripts_->eventSavepoint() : std::function<void()>{};
    return std::function<Status()>([this, saved = *txn_, count = record_.invocations.size(),
                                    writing = autoWrite_, eventCount = events_.size(),
                                    mark = pendingCommit_, undoCount = rollbackWork_.size(),
                                    scriptEvents = std::move(scriptEvents)]() mutable {
        *txn_ = std::move(saved);
        // Invocations and events append. Keep all earlier JSON in place.
        record_.invocations.resize(count);
        pendingCommit_ = mark;                  // a launch.commit undone with its step
        runRollback(rollbackWork_, undoCount);  // and what the step did outside the model
        autoWrite_ = std::move(writing);
        if (events_.size() > eventCount) events_.resize(eventCount);
        if (scriptEvents) scriptEvents();
        return okStatus();
    });
}

void EngineApp::log(cmd::LogRecord record) {
    if (record.command == "log.list") return;  // reading the log is not news
    records_.push_back(std::move(record));
    while (records_.size() > kMaxRecords) records_.pop_front();
}

void EngineApp::emit(std::string_view topic, json::Value payload) {
    // Scripts see the event once the emitting command has finished
    // (commandFinished), like the clients on the control socket.
    if (scripts_) scripts_->event(topic, payload);
    events_.emplace_back(std::string(topic), std::move(payload));
}

void EngineApp::commandFinished() {
    mainWake_.notify();  // deadlines/FD subscriptions may have changed
    if (clearScripts_ && scripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    if (scripts_ && !clearScripts_) scripts_->deliver();
}

std::vector<std::pair<std::string, json::Value>> EngineApp::takeEvents() {
    return std::exchange(events_, {});
}

bool EngineApp::actionTransactional(std::string_view command) const {
    return command == "render.mix" || command == "render.stems" || command == "render.regions" ||
           command == "branch.render-ab" || command == "rack.capture" ||
           command == "rack.capture.refresh";
}

std::uint64_t EngineApp::clockMs() const {
    if (fixedClock_) return fixedClock_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

void EngineApp::invoked(std::string_view command, int, const json::Value& args, cmd::Kind kind) {
    // These commands log the resolved steps themselves with recordInvocation().
    if (command == "context.write" ||
        (command == "item.paste" && args.find("version") && args.find("version")->isNumber()))
        return;
    if (txn_ && kind == cmd::Kind::Edit)
        record_.invocations.push_back({std::string(command), args});
}

void EngineApp::recordInvocation(std::string command, json::Value args) {
    if (txn_) record_.invocations.push_back({std::move(command), std::move(args)});
}

// The commands read view(); outside a transaction (the GUI's frames) that is
// the head, read here without a copy. Each request is built from that
// session, as the press builds it, and every refusal carries the path a
// caller of the press receives (the bus puts /args before a command
// error's path), so the answer is the press's error field for field
// (round 145 B1, B2).
std::optional<Error> EngineApp::clipRefusal(const model::Session& s, model::Id clip) const {
    const model::Clip* c = s.clips.find(clip);
    if (!c) return std::nullopt;  // the press: not a clip (an argument error)
    if (const auto* track = s.tracks.find(c->track); track && track->freeze)
        return trackFrozen(c->track, "/args/clip");
    if (!engine_) return std::nullopt;  // launch.clip: engine.stopped
    auto refused = engine_->launchRefusal({c->track, LaunchLogEntry::Action::Clip, clip, {}});
    if (refused) refused->path = "/args/clip";
    return refused;
}

std::optional<Error> EngineApp::launchRefusal(model::Id clip) const {
    return txn_ ? clipRefusal(view(), clip) : clipRefusal(head(), clip);
}

EngineApp::LaunchRefusals EngineApp::launchRefusals() const {
    LaunchRefusals out;
    const auto all = [&](const model::Session& s) {
        for (const auto& e : s.clips)
            if (auto refused = clipRefusal(s, e.id)) out.clips.emplace(e.id, std::move(*refused));
        if (!engine_) return;  // launch.scene: engine.stopped
        // launch.scene's selection for every scene at once, the one the
        // per-scene answer and the press take; each request's refusal is the
        // clip's above (Engine::launchRefused does not read the scene).
        const auto selections = sceneLaunches(s, engine_->clipsSkipped());
        for (const auto& e : s.scenes) {
            const auto selection = selections.find(e.id);
            if (selection == selections.end() || selection->second.requests.empty()) {
                Error none = sceneHasNoClip(e.id);
                none.path = "/args/scene";
                out.scenes.emplace(e.id, std::move(none));
                continue;
            }
            for (const LaunchRequest& r : selection->second.requests)
                if (const auto refused = out.clips.find(r.clip); refused != out.clips.end()) {
                    Error first = refused->second;
                    first.path = "/args/scene";
                    out.scenes.emplace(e.id, std::move(first));
                    break;
                }
        }
    };
    if (txn_)
        all(view());
    else
        all(head());
    return out;
}

std::uint64_t EngineApp::launchRefusalGeneration() const {
    const RefusalInputs now{planBase_ + (engine_ ? engine_->planGeneration() : 0), head().version,
                            projectGeneration(), engine_ != nullptr};
    if (!(now == refusalInputs_)) {
        refusalInputs_ = now;
        ++refusalGeneration_;
    }
    return refusalGeneration_;
}

std::optional<Error> EngineApp::sceneLaunchRefusal(model::Id scene) const {
    if (!engine_) return std::nullopt;
    const auto refusal = [&](const model::Session& s) -> std::optional<Error> {
        const SceneLaunch selection = sceneLaunchRequests(s, scene, engine_->clipsSkipped());
        if (selection.requests.empty()) {
            Error none = sceneHasNoClip(scene);
            none.path = "/args/scene";
            return none;
        }
        for (const LaunchRequest& r : selection.requests)
            if (auto refused = engine_->launchRefusal(r)) {
                refused->path = "/args/scene";
                return refused;
            }
        return std::nullopt;
    };
    return txn_ ? refusal(view()) : refusal(head());
}

}  // namespace supple::engine
