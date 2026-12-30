// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/app.h"
#include <chrono>
#include <functional>
#include <string_view>
#include "app/app_library.h"
#include "app/autosaves.h"
#include "app/left_sessions.h"
#include "app/midi_learn.h"
#include "app/plan_media.h"
#include "app/plugin_suspects.h"
#include "app/project_file.h"
#include "app/recording_hashes.h"
#include "app/save_job.h"
#include "app/scratch_session.h"
#include "rack/module_library.h"
#include "rack/rack_align.h"
#include "rack/rack_latency.h"
#include "rack/rack_modules.h"
#include "rack/rack_pool.h"
#include "supple/base/files.h"
#include "supple/model/freeze.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

EngineApp::EngineApp(AppOptions options) : options_(std::move(options)) {
    // The scripting runtime exists from the start (its commands are attached
    // later, when the dispatcher does); a script that only computes runs either
    // way, and the registry's examples exercise exactly that.
    scripts_ = std::make_unique<lua::Runtime>();
    planMedia_ = std::make_unique<PlanMedia>(env_, media_);
    suspects_ = std::make_unique<PluginSuspects>(
        plugins_, [this](const host::PluginInfo& info) { return pool_ && pool_->isStock(info); },
        diagnosticsDir(), options_.warnSuspectsOnStderr);
    file_ = std::make_unique<ProjectFile>();
    scratchSession_ = std::make_unique<ScratchSession>(options_.scratchDir, options_.workdir);
    hashes_ = std::make_unique<RecordingHashes>(
        env_, history_,
        RecordingHashes::App{[this](auto work) { startJob(std::move(work)); },
                             [this](std::string name, auto work) {
                                 commands_->post(std::move(name), std::move(work));
                             },
                             [this] { return projectGeneration(); }});
    // What reads an unsaved project's media lets go of it when a first save moves it.
    scratchSession_->addReader(
        [this](const fs::path& from, const fs::path& to) { return hashes_->letGo(from, to); });
    scratchSession_->addReader([this](const fs::path& from, const fs::path& to) {
        planMedia_->pause();
        audition_.releaseFile();
        return [=, this] {
            planMedia_->resume();
            audition_.moved(from, to);
        };
    });
    scratchSession_->addReader(
        [this](const fs::path& from, const fs::path& to) { return media_.letGo(from, to); });
    learn_ = std::make_unique<MidiLearn>(*this);
}

EngineApp::~EngineApp() {
    (void)finishSave();
    stopEngine();
    stopJobs();
    plugins_.dropProbes();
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
    MidiPortRecords ports = loadMidiPorts(app->options_.midiPortsFile);
    app->midiInputsPreferences_ = std::move(ports.inputs);
    app->midiOutputsPreferences_ = std::move(ports.outputs);
    app->midiPreferencesWarnings_ = std::move(ports.warnings);
    if (!app->serviceWaitable().valid())
        return Error("engine.service_wake", "cannot create the main-thread service descriptor", {},
                     "close unused files/descriptors and retry creating the engine app");
    app->pool_ = app->plugins_.makePool();
    app->modules_ = detail::loadModuleLibrary(detail::builtinModuleCatalog(), app->moduleDir());
    app->pool_->racks().setCatalog(app->modules_);
    SUPPLE_TRY(app->newProject(std::move(project)));
    pruneEmptySessions(app->scratchSession_->folder());
    return app;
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
    // Offline renders use their own plugin instances (render.md): playback
    // is never disturbed and state is deterministic.
    InstancePool offlinePool([this](const model::PluginRef& ref) { return plugins_.find(ref.id); },
                             options_.identity);
    offlinePool.setOverrides(plugins_.overrides());
    offlinePool.setRenderMode(s.renderMode);
    if (!s.modules) s.modules = modules_;
    return renderOffline(session, offlinePool, s);
}

Result<fs::path> EngineApp::renderPath(std::string_view reference) const {
    if (reference.starts_with("rd_")) return renders_.find(reference);
    return resolve(fs::path(reference));
}

void EngineApp::startJob(std::function<void(supple::StopToken)> work) {
    jobs_.start([started = options_.jobStartedHook, finished = options_.jobFinishedHook,
                 work = std::move(work)](supple::StopToken stop) {
        if (started) started();
        work(stop);
        if (finished) finished();
    });
}

void EngineApp::stopJobs() { jobs_.stop(); }

rack::Instance* EngineApp::moduleInstance(model::Id module) const {
    return pool_->racks().find(module);
}

float EngineApp::moduleOutputLevel(model::Id module, std::string_view port) const {
    if (!engine() || !engine()->running() || !engine()->transport().playing ||
        !head().modules.contains(module))
        return 0.0f;
    const auto* instance = moduleInstance(module);
    if (!instance) return 0.0f;
    return instance->outputLevel(instance->type().output(port));
}

EngineApp::RackLatencySnapshot EngineApp::rackLatencies(model::Id rack) const {
    const model::Session& s = head();
    const double rate = playingRate();
    if (!s.racks.contains(rack)) {
        RackLatencySnapshot empty;
        empty.info.sampleRate = rate;
        return empty;
    }
    if (const Engine* eng = engine())
        if (auto prepared = eng->rackLatencies(rack, s.version))
            return {std::move(*prepared), true};
    detail::RackModuleLatencies costs;
    costs.absent = absentPlugins(*this, s, rack);
    bool known = true;
    for (const auto& module : s.modules) {
        if (module.value->rack != rack) continue;
        if (!module.value->fx) {
            if (modules_)
                if (const auto* entry = modules_->find(module.value->type); entry && entry->type) {
                    const auto perOut = entry->type->outputLatencies(rate);
                    std::int64_t maxOut = 0;
                    for (std::int64_t v : perOut) maxOut = std::max(maxOut, v);
                    if (maxOut > 0) {
                        costs.raw[module.id] = maxOut;
                        if (!module.value->bypass) costs.outputs[module.id] = perOut;
                    }
                }
            continue;
        }
        const auto* fx = s.fx.find(*module.value->fx);
        if (!fx || fx->offline) continue;
        if (auto* instance = instanceOf(*module.value->fx); instance && instance->active()) {
            const auto remembered = pool_->rememberedLatency(*module.value->fx);
            if (remembered > 0) costs.raw[module.id] = remembered;
            if (!module.value->bypass)
                costs.uniform[module.id] = fx->pdc == model::PdcMode::Ignore ? 0 : remembered;
        } else if (!module.value->bypass && fx->pdc != model::PdcMode::Ignore) {
            known = false;
        }
    }
    return {detail::rackLatencies(s, rack, costs, modules_.get(), nullptr, rate), known};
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
                next->plugin.format == e.value->plugin.format) {
                // No plan brings an undo or a preset to the plug-in whose editor is open. One
                // that cannot take it is refused, with the reason, when the engine starts.
                const auto* shown = next == e.value.get() || engine() ? nullptr : instanceOf(e.id);
                if (shown && shown->editorOpen()) {
                    (void)pool_->get(e.id, *next, head());
                    replaced = true;
                }
                continue;
            }
            // A stopped pool never collects old plans. Also retire removals
            // there, before a branch can introduce another plug-in at this ID.
            if (!next && engine()) continue;
            pool_->renew(e.id);
            learn_->forget(e.id);
            edits_.forget(e.id);
            failures_.forget(e.id);
            replaced = true;
        }
        observedFx_ = head().fx;
        if (replaced && !engine()) pool_->prune(head());
    }
    if (const model::FrozenObjects frozen(head()); !frozen.empty())
        for (const auto& e : head().fx)
            if (frozen.owner(e.id)) plugins_.dropProbe(e.value->plugin.id);
    transport_.headChanged();
    mainWake_.notify();
    if (!engine()) {
        pool_->pruneInactiveTakes(head());
        return;
    }
    if (!planMedia_->ready(head(), projectDir(), engine()->config().sampleRate)) return;
    // Returning to a version before the first patch/state edit means defaults,
    // rather than retaining the previous version's live plugin state.
    if (loadedHead_)
        for (const auto& e : head().fx)
            if (!e.value->patch && !e.value->state)
                if (const auto* before = loadedHead_->fx.find(e.id);
                    before && (before->patch || before->state))
                    if (const auto* in = pool_->find(e.id);
                        !in || in->processFault() == host::Instance::ProcessFault::None)
                        pool_->renew(e.id);
    (void)automation_.updateHolds(false);  // the load takes them
    // An edit that a reload since the last tick found would never play (a
    // seek's, say) is reported first: a failure of this load would take it.
    noteUnplayedEdit();
    const auto heard = transport_.heardSession();
    auto st = transport_.load(heard ? *heard : head(), projectDir());
    if (!st && heard) st = transport_.load(head(), projectDir());
    if (st) loadedHead_ = history_.versions().head();
    if (!st) {
        // This failure also ends an edit deferred before it: neither played.
        if (engine()->takeUnplayedEdit()) loadedHead_ = engine()->latestSession();
        emit("engine.error", json::Value(st.error().toString()));
    }
    engine()->service();
    noteUnplayedEdit();
}

bool EngineApp::preparingAudio() const { return planMedia_->preparing(); }
const std::string& EngineApp::preparationError() const { return planMedia_->error(); }

void EngineApp::noteUnplayedEdit() {
    // An edit that playrate scheduling deferred (load() returned success, so
    // loadedHead_ took it) and that then failed to compile never played: say
    // so as a failed load does, and report the version that plays.
    auto unplayed = engine() ? engine()->takeUnplayedEdit() : std::nullopt;
    if (!unplayed) return;
    loadedHead_ = engine()->latestSession();
    emit("engine.error", json::Value("an edit deferred by playrate scheduling never played: " +
                                     unplayed->toString() + "; the engine plays version " +
                                     std::to_string(loadedHead_ ? loadedHead_->version : 0) +
                                     " (undo or change the edit)"));
}

// --- cmd::Host ------------------------------------------------------------------------------

void EngineApp::attachCommands(cmd::Dispatcher& dispatcher) {
    scripts_->setCommands(dispatcher.registry(), dispatcher);
}

cmd::Context EngineApp::makeContext(const cmd::Origin& origin) {
    cmd::Context ctx(origin);
    ctx.provide<EngineApp>(*this);
    ctx.provide<lua::Runtime>(*scripts_);
    return ctx;
}

Result<std::uint64_t> EngineApp::beginTransaction(const cmd::Origin& origin,
                                                  std::string_view label) {
    return history_.begin(origin, label);
}

Status EngineApp::commitTransaction(std::uint64_t id) { return history_.commit(id); }

Status EngineApp::rollbackTransaction(std::uint64_t id) {
    history_.rollback(id);
    return okStatus();
}

Result<std::function<Status()>> EngineApp::invocationSavepoint() {
    auto restore = history_.savepoint();
    if (!restore) return std::function<Status()>{};
    auto scriptEvents = scripts_->eventSavepoint();
    return std::function<Status()>([this, restore = std::move(restore), events = events_.size(),
                                    scriptEvents = std::move(scriptEvents)] {
        restore();
        if (events_.size() > events) events_.resize(events);
        if (scriptEvents) scriptEvents();
        return okStatus();
    });
}

// --- EditHistory::Client ----------------------------------------------------------------------

void EngineApp::headMoved(HeadMove move) {
    if (move == HeadMove::Jump) {
        automation_.restartPass();
        edits_.headJumped();
    } else if (move != HeadMove::Project) {
        edits_.headEdited();
    }
    if (move != HeadMove::Project) captures_.headMoved();
    // What an edit gives an effect is what it gets, whatever a plug-in made of the same state once.
    if (move == HeadMove::Edit && !observedFx_.sameStorage(head().fx))
        for (const auto& e : head().fx) {
            const auto* was = observedFx_.find(e.id);
            if (!was || was->state != e.value->state || was->plugin.id != e.value->plugin.id ||
                was->plugin.format != e.value->plugin.format)
                pool_->forgetKept(e.id, *e.value);
        }
    emit("session.changed",
         json::Value::object({{"version", head().version}, {"branch", versions().branch()}}));
    headChanged();
}

void EngineApp::lineChanged(const model::Session& before) {
    if (versions().sameIds(before.version)) return;
    const auto ids = versions().correspondence(before.version);
    returnRenamed(ids);
    const auto now = [&](Id id) { return ids.now(head(), id); };
    for (const auto& fx : before.fx)
        if (now(fx.id) != fx.id) failures_.forget(fx.id);
    edits_.renamed(before, now);
    pool_->renamed(head(), now);
    // headChanged() compares each effect with what it was, whatever it was called.
    const auto rename = [&](model::IdMap<model::FxInstance>& fx) {
        model::IdMap<model::FxInstance>::Builder renamed({});
        for (const auto& e : fx)
            if (const auto is = now(e.id)) renamed.put(*is, e.rev, e.value);
        fx = renamed.build();
    };
    rename(observedFx_);
    if (loadedHead_) {
        auto loaded = *loadedHead_;
        rename(loaded.fx);
        loadedHead_ = std::make_shared<const model::Session>(std::move(loaded));
    }
}

// What was launched is played by its ids. Where these name something else from now on, its track
// goes back to the arrangement, so that no other track goes on with a clip nobody launched there.
void EngineApp::returnRenamed(const model::VersionStore::Correspondence& ids) {
    if (!engine()) return;
    std::vector<LaunchRequest> back;
    for (const TrackLaunch& launch : engine()->launchState()) {
        const bool clip =
            launch.plays == TrackLaunch::Plays::Clip || launch.plays == TrackLaunch::Plays::Held;
        if (!clip && launch.plays != TrackLaunch::Plays::Stopped && !launch.queued) continue;
        const auto moved = [&](Id id) { return ids.now(head(), id) != id; };
        if (moved(launch.track) || (clip && moved(launch.clip)) ||
            (launch.queued && launch.queued->request.action == LaunchLogEntry::Action::Clip &&
             moved(launch.queued->request.clip)))
            back.push_back({launch.track, LaunchLogEntry::Action::Arrangement, {}, {}});
    }
    for (const LaunchRequest& request : back)
        (void)engine()->launch(std::span(&request, 1), model::LaunchQuantize::None);
}

void EngineApp::log(cmd::LogRecord record) {
    if (record.command == "log.list") return;  // reading the log is not news
    records_.push_back(std::move(record));
    while (records_.size() > kMaxRecords) records_.pop_front();
}

void EngineApp::emit(std::string_view topic, json::Value payload) {
    // Scripts see the event once the emitting command has finished
    // (commandFinished), like the clients on the control socket.
    scripts_->event(topic, payload);
    events_.emplace_back(std::string(topic), std::move(payload));
}

void EngineApp::commandFinished() {
    mainWake_.notify();  // deadlines/FD subscriptions may have changed
    if (clearScripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    if (!clearScripts_) scripts_->deliver();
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
    // These commands record the steps they resolved to themselves.
    if (command == "context.write" ||
        (command == "item.paste" && args.find("version") && args.find("version")->isNumber()))
        return;
    if (kind == cmd::Kind::Edit) history_.record(std::string(command), args);
}

// Without the copy view() makes, while no transaction is open: a window asks often.
LaunchRefusals EngineApp::launchRefusals() const {
    return history_.open() ? engine::launchRefusals(view(), engine())
                           : engine::launchRefusals(head(), engine());
}

std::uint64_t EngineApp::launchRefusalGeneration() const {
    const RefusalInputs now{host_.plansPublished(), head().version, projectGeneration(),
                            engine() != nullptr};
    if (!(now == refusalInputs_)) {
        refusalInputs_ = now;
        ++refusalGeneration_;
    }
    return refusalGeneration_;
}

}  // namespace supple::engine
