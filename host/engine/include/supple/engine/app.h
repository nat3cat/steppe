// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The DAW application core without a GUI: the session history, plugins,
// rendering and (optionally) the real-time engine behind the command bus
// (ARCHITECTURE.md). Model thread only.
//
// Every bus transaction (one edit command, or one batch) builds one EditTxn
// on the current branch head and commits as one version: one undo step, with
// its resolved invocations recorded for replay merges. Queries inside a batch
// read the transaction's preview, so they see the earlier steps.
//
// Plugin state lives in the model (FxInstance.patch / state blob). Patch
// edits are merged and validated on a scratch instance of the plugin; the
// instances that make sound follow the model on the next plan (InstancePool).
#pragma once

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include "supple/base/job_threads.h"

#include "supple/cmd/bus.h"
#include "supple/engine/app_env.h"
#include "supple/engine/app_options.h"
#include "supple/engine/audition_player.h"
#include "supple/engine/automation_writer.h"
#include "supple/engine/commands.h"
#include "supple/engine/edit_history.h"
#include "supple/engine/engine_host.h"
#include "supple/engine/fx_queries.h"
#include "supple/engine/known_hashes.h"
#include "supple/engine/launch_captures.h"
#include "supple/engine/launch_refusals.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/midi_control.h"
#include "supple/engine/midi_ports.h"
#include "supple/engine/offline.h"
#include "supple/engine/plugin_edits.h"
#include "supple/engine/plugin_failures.h"
#include "supple/engine/plugin_library.h"
#include "supple/engine/project_plugins.h"
#include "supple/engine/realtime.h"
#include "supple/engine/render_registry.h"
#include "supple/engine/sync_follower.h"
#include "supple/engine/transport_control.h"
#include "supple/lua/runtime.h"
#include "supple/model/versions.h"

namespace supple::engine {
struct RackClip;
class PlanMedia;
struct Placement;
class PluginSuspects;
struct FileOnDisk;
struct ProjectFile;
struct Autosaving;
class MediaStage;
struct MediaMove;
struct SaveJob;
class RecordingHashes;
class ScratchSession;

// A recording no version of the session uses (after a crash: a take that
// was never committed, or committed but never saved), and where its sidecar
// says it belongs.
struct RecoverableInfo {
    std::string file;   // relative to the project's media directory ("rec/Vocal-1.wav")
    std::string track;  // as the head calls it; empty if it hasn't got it
    double startSeconds = 0, seconds = 0;
    std::int64_t channels = 0;
    // A MIDI take's journal: how many events it holds (channels 0).
    std::optional<std::int64_t> midiEvents;
};

// An unsaved project a run left behind (it crashed or was killed): its
// folder beside the scratch folder, no longer locked, with something in
// it.
struct RecoverableSession {
    std::string session;                      // the folder's name
    std::optional<std::int64_t> startedMs;    // when that run started (Unix ms)
    std::optional<std::int64_t> autosavedMs;  // its newest readable autosave
    std::string name;                         // the project's name, from the autosave
    std::int64_t tracks = 0;                  // channels and busses (not masters)
    std::vector<std::string> branches;
    std::int64_t recordings = 0;  // takes in its rec/ no autosaved version uses
    std::int64_t bytes = 0;       // the folder's size on disk
};

// What recoverSession() brought back.
struct SessionRecovery {
    std::string autosave;                 // the autosave file it opened ("" if none)
    std::vector<RecordedInfo> recovered;  // leftover recordings put back
    std::vector<RecordingWarning> warnings;
};

// One strip's meter reading: the peak and RMS of the audio of that
// strip's post signal (post-fader, post-pan) that has been *heard* since the
// last call. The engine does no decay or peak hold — the GUI does. A strip
// with no heard audio reports zeros. `track` is the strip's track id.
struct MeterReading {
    model::Id track;
    float peak[2] = {0.0f, 0.0f};
    float rms[2] = {0.0f, 0.0f};
};

class MidiLearn;

class EngineApp : public cmd::Host,
                  private EditHistory::Client,
                  private EngineHost::Client,
                  private TransportControl::Client,
                  private SyncFollower::Client,
                  private FxQueries::Client,
                  private PluginEdits::Client,
                  private AutomationWriter::Client {
  public:
    static Result<std::unique_ptr<EngineApp>> create(AppOptions options,
                                                     model::Project project = {});
    ~EngineApp() override;
    EngineApp(const EngineApp&) = delete;
    EngineApp& operator=(const EngineApp&) = delete;

    // --- state ------------------------------------------------------------------
    // The versions, undo, branches, merges and the open transaction.
    EditHistory& history() { return history_; }
    const EditHistory& history() const { return history_; }
    const model::VersionStore& versions() const { return history_.versions(); }
    const model::Session& head() const override { return history_.head(); }
    // The open transaction's preview, else the head.
    model::Session view() const override { return history_.view(); }
    model::EditTxn& txn() { return history_.txn(); }  // edit commands only
    const AppOptions& options() const { return options_; }
    const std::filesystem::path& projectPath() const;  // empty while unsaved
    bool projectUnsaved() const;
    // Where relative media paths resolve: the saved project's folder, or the
    // scratch folder of an unsaved one (empty without either).
    std::filesystem::path projectDir() const;
    // Deletes the scratch folder (an unsaved project's recordings and
    // autosaves) and releases its lock: called when the unsaved project is
    // discarded (quit, new, open). Does nothing once the project is saved,
    // and never touches a folder holding the work directory.
    void clearScratch();
    // Kept for the app's life, so register every reader before the first save.
    void addScratchReader(ScratchReader reader);
    // Unsaved projects earlier runs left behind, oldest first: folders beside
    // the scratch folder whose lock no running app holds and that hold an
    // autosave or a file. Unreadable autosaves are skipped with a warning.
    // Empty without a scratch folder.
    std::vector<RecoverableSession> recoverableSessions(
        std::vector<RecordingWarning>* warnings = nullptr) const;
    // How many there are, without reading their autosaves.
    std::int64_t recoverableSessionCount() const;
    // Replaces the project (as open() does: the caller decides about unsaved
    // changes first) with `session`'s newest readable autosave, still
    // unsaved, takes its folder over as the scratch folder (with its lock),
    // and puts back its leftover recordings as one more version. The run's
    // own folder is discarded.
    Result<SessionRecovery> recoverSession(const std::string& session);
    // A saved project with an autosave newer than its file: replaces the
    // current project with the newest such autosave that reads, keeping the
    // project's path, so it is unsaved until saved over the file
    // ("recover.no_autosave" when there is none). Leftover recordings stay
    // for project.recover.
    // `name` (optional) opens that autosave of the project's folder, the one
    // that was offered, even if the file has been saved since.
    Result<SessionRecovery> recoverAutosave(const std::string& name = {});
    // Deletes a folder recoverableSessions() lists.
    Status deleteSession(const std::string& session);

    // --- plugins ----------------------------------------------------------------
    // Which there are and how this run loads them.
    PluginLibrary& plugins() { return plugins_; }
    const PluginLibrary& plugins() const { return plugins_; }
    // What the session's plug-ins say about themselves.
    FxQueries& fx() { return fx_; }
    // What running plug-ins change by themselves, and the parameter touched last.
    PluginEdits& pluginEdits() { return edits_; }
    const PluginEdits& pluginEdits() const { return edits_; }
    // Loads a plug-in in another way from now on (PluginLibrary::setOverride) and retires its
    // instances: the next plan plays fresh ones (a disabled one a pass-through placeholder, in a
    // rack silence). Returns whether anything changed.
    Result<bool> setLoadOverride(const host::PluginInfo& info, LoadMode mode);
    // --- crash safe-load -----------------------------------------------------
    // The same catalogue check for the open song, including unsaved edits.
    ProjectPlugins currentPlugins() const;
    // The plug-ins a project file names, without loading any: every branch's head, not the
    // history steps behind them, de-duplicated by (format, id) as the catalogue resolves it.
    // `asTemplate`: a template (folder or file) rather than a project file.
    Result<ProjectPlugins> projectPlugins(const std::filesystem::path& file, bool asTemplate,
                                          std::vector<schema::Warning>* warnings = nullptr);
    // The same for what project.recover would open, without opening it: a left-behind
    // `session` (empty: the open project's own autosave newer than its file, `autosaveFile`
    // naming one as recoverAutosave does). Reads the autosave recover would, so a crash's
    // likeliest next step is checked before anything is instantiated.
    Result<ProjectPlugins> recoverPlugins(const std::string& session,
                                          const std::string& autosaveFile,
                                          std::vector<schema::Warning>* warnings = nullptr);
    // At a clean end of the run: the plug-ins that ran in this process, activated, loaded
    // normally (this project's and earlier ones'), settle the reports that suspected exactly
    // that build. Bridged and disabled ones never do. Writes only `.settled` markers.
    void settleCleanSuspects();

    InstancePool& instances() override { return *pool_; }
    // Each bound modulation route's target's live offset
    // (Engine::modulationOffsets): empty without a running engine.
    std::map<model::Id, double> modulationOffsets() const {
        return engine() ? engine()->modulationOffsets() : std::map<model::Id, double>{};
    }
    // What each track with clips plays as heard and what it has queued
    // (Engine::launchState), for the launcher pane and the render dialog:
    // empty without a running engine. Model thread.
    std::vector<TrackLaunch> launchState() const {
        return engine() ? engine()->launchState() : std::vector<TrackLaunch>{};
    }
    // Why launching a clip or a scene would be refused now, in the open transaction.
    LaunchRefusals launchRefusals() const;
    // Moves whenever launchRefusals() can change: with a plan the engine publishes, an engine that
    // starts or stops, a version of the session and a project opened. Never repeats a value. The
    // launcher pane compares it each frame.
    std::uint64_t launchRefusalGeneration() const;
    // Whether launch.capture is on.
    bool launchCapturing() const { return engine() && engine()->launchCapturing(); }
    bool launchCaptureEnding() const { return engine() && engine()->launchCaptureEnding(); }
    MediaCache& media() { return media_; }
    // FxQueries::withPlainParams(), in the open transaction. The values as they were set.
    Result<json::Value> setPlainParams(model::Id id, const json::Value& values);

    // --- project files ------------------------------------------------------------
    // Atomic; becomes the project path. The file holds main's head and every
    // branch; `history` also keeps undo history. `warnings` names each running
    // plug-in whose state could not be read: the file keeps the state it had
    // before.
    Status save(const std::filesystem::path& path, std::vector<schema::Warning>* warnings = nullptr,
                bool history = false);
    // save() as a job of the bus: a worker copies the media that go to another folder, and then
    // the model thread writes the project, as it is by then, and gives the job `reply`'s value.
    // The project may be edited, played and autosaved meanwhile. A recording holds the save up
    // until it ends, and is in it. "project.saving" while another such save is under way.
    using SaveReply = std::function<json::Value(const std::vector<schema::Warning>& warnings)>;
    Result<std::string> startSave(const std::filesystem::path& path, bool history, SaveReply reply);
    // Whether a save there takes the media along: a first save, or one into another folder.
    bool saveMovesMedia(const std::filesystem::path& path) const;
    // That save, unless it was cancelled: the file it will write and its job.
    struct Saving {
        std::filesystem::path path;
        std::string job;
    };
    std::optional<Saving> saving() const;
    // Waits for the worker and ends the save here, and first a recording that holds it up. An
    // error is the save's. Whatever gives up or replaces the project does this first, so that no
    // save that was accepted is lost.
    Status finishSave();
    // Replaces the history with the file's: its branches and current branch.
    // A branches section that cannot be restored opens main alone with a
    // project.history warning; the first save over that file keeps a copy of
    // it (<file>.pre-branches.bak).
    // `expectHash` (project.plugins' `hash`): refuses a file whose bytes are not the ones that
    // were checked (project.changed), so the plug-in check and the load read the same file.
    Status open(const std::filesystem::path& path, std::vector<schema::Warning>* warnings = nullptr,
                std::string_view expectHash = {});
    Status newProject(model::Project project);
    // A project template (project.template.*): `folder` receives project.json
    // (the head, without history) and media/ with a copy of every audio file
    // the head uses, named relative to it. openTemplate starts a new, unsaved
    // project from such a folder, its media copied into the new project's own
    // (or from an older single-file template); the template never becomes the
    // project path.
    Status writeTemplate(const std::filesystem::path& folder,
                         std::vector<schema::Warning>* warnings = nullptr);
    Status openTemplate(const std::filesystem::path& path,
                        std::vector<schema::Warning>* warnings = nullptr);
    // On (the GUI's preference), item.add copies an imported audio file into
    // the project's media folder and names the copy; off, the project names
    // the file where it is. A project without a folder (a headless engine's
    // unsaved one) always names the original.
    void setCopyImportedMedia(bool on) { copyImports_ = on; }
    // On (the default, here and in the GUI), a recording pass over an item is a new take of it;
    // off, every pass is laid as new items. Read when a recording is committed and stored in
    // that commit's record.commit arguments, so a replay does not depend on it.
    void setStackRecordedTakes(bool on) { stackRecordedTakes_ = on; }
    bool stackRecordedTakes() const { return stackRecordedTakes_; }
    bool copyImportedMedia() const { return copyImports_; }
    // Where third-party plug-ins left on inherit run (the GUI's preference):
    // in_process, shared_bridge or dedicated, applied as their instances are
    // made (InstancePool::setDefaultIsolation); stock plug-ins stay in
    // process. engine.status warns of an instance kept in process because no
    // bridge was found. inherit is not a preference.
    Status setPluginIsolation(model::Isolation isolation);
    // Where `fx` runs, or would if its instance were made now.
    model::Isolation effectiveIsolation(model::Id fx) const;
    // Where `fx` would run if it left that to the preference.
    model::Isolation inheritedIsolation(model::Id fx) const;
    std::uint64_t projectGeneration() const {
        return projectGeneration_.load(std::memory_order_acquire);
    }

    // --- rendering ---------------------------------------------------------------
    Result<OfflineResult> renderMix(const OfflineSettings& settings);
    Result<OfflineResult> renderSession(const model::Session& session,
                                        const OfflineSettings& settings);
    // Where renders are written. Set on the command thread (the GUI's folder
    // choice); an empty path restores the default, <workdir>/renders.
    std::filesystem::path rendersDir() const {
        return options_.rendersDir.empty() ? options_.workdir / "renders" : options_.rendersDir;
    }
    void setRendersDir(std::filesystem::path dir) { options_.rendersDir = std::move(dir); }
    // The DSP script library (dsp.* commands): the only folder scripts are
    // written to, and the first the script player lists plugins from. The
    // open project's follow it (plugins().scriptFolders()).
    const std::filesystem::path& scriptDir() const { return options_.scriptDir; }
    // The module library (module.* commands) and the module types racks use:
    // the built-in ones and the library's, compiled when the app starts.
    const std::filesystem::path& moduleDir() const { return options_.moduleDir; }
    // Where a project saved at `project` keeps its copies of the user's
    // modules (<folder>/modules); empty when unsaved or when that folder is
    // the library.
    std::filesystem::path projectModuleDir(const std::filesystem::path& project) const;
    const std::filesystem::path& rackPresetDir() const { return options_.rackPresetDir; }
    const std::filesystem::path& diagnosticsDir() const { return options_.diagnosticsDir; }
    const std::shared_ptr<const rack::Catalog>& modules() const { return modules_; }
    // Makes `catalog` the one racks use: racks playing a type whose code
    // changed get new instances of it. Main thread.
    void setModules(std::shared_ptr<const rack::Catalog> catalog);
    // A module's running instance, for its telemetry (Instance::watch,
    // readTelemetry); null until a plan builds it (supple/engine/racks.h has
    // the rest a rack window needs). Main thread.
    rack::Instance* moduleInstance(model::Id module) const;
    // Latest rack-block peak |sample| over all channels, independent of watch().
    // Main thread; zero while stopped or for unknown modules/outputs.
    float moduleOutputLevel(model::Id module, std::string_view port) const;
    // Prepared latency snapshot for a rack (from the running engine when
    // current, else computed from module types and active plug-in instances
    // without probing cold plug-ins). Main thread.
    struct RackLatencySnapshot {
        RackLatencyInfo info;
        bool known = true;
    };
    RackLatencySnapshot rackLatencies(model::Id rack) const;
    // Main-thread clipboard: independent of the session and undo history.
    const std::shared_ptr<const RackClip>& rackClipboard() const { return rackClipboard_; }
    void setRackClipboard(std::shared_ptr<const RackClip> clip) {
        rackClipboard_ = std::move(clip);
    }
    // Render ids, the last mix's readouts and the render queue.
    RenderRegistry& renders() { return renders_; }
    const RenderRegistry& renders() const { return renders_; }
    // Files whose bytes need no reading again.
    KnownHashes& knownHashes() { return knownHashes_; }
    // A render id's file, else a path (resolve()).
    Result<std::filesystem::path> renderPath(std::string_view reference) const;
    // Runs `work` on a thread of its own; stopJobs() asks for its end and waits.
    void startJob(std::function<void(supple::StopToken)> work);
    void stopJobs() override;
    void dispatcherAttached(cmd::Dispatcher* dispatcher) override { commands_ = dispatcher; }
    cmd::Dispatcher* commands() { return commands_; }  // null until one is attached

    // --- real-time engine (optional) ------------------------------------------------
    // The engine and its device: what runs, how it starts, its settings.
    EngineHost& engineHost() { return host_; }
    const EngineHost& engineHost() const { return host_; }
    Status startEngine(Backend& backend, const BackendConfig& config,
                       const EngineOptions& options = {}) {
        return host_.start(backend, config, options);
    }
    Status startEngine(std::string_view backend, std::uint32_t block, bool anticipative = true,
                       const EngineDeviceOptions& device = {}) {
        return host_.start(backend, block, anticipative, device);
    }
    void stopEngine() { host_.stop(); }
    Engine* engine() const { return host_.engine(); }
    const Backend* backend() const { return host_.backend(); }  // null while stopped
    const MidiPortPreferences& midiInputsPreferences() const override {
        return midiInputsPreferences_;
    }
    const MidiPortPreferences& midiOutputsPreferences() const override {
        return midiOutputsPreferences_;
    }
    Status setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs,
                              bool save = true);
    Status setMidiPort(bool output, const std::string& name, const json::Value& edits);
    json::Value midiPortsState(bool output) const;
    std::uint64_t midiPreferencesRevision() const { return midiPreferencesRevision_; }
    // The clip launcher's capture that launch.commit writes.
    LaunchCaptures& captures() { return captures_; }
    EngineStatus engineStatus();
    bool preparingAudio() const override;  // an edit waits for its media before it plays
    const std::string& preparationError() const override;
    // The meters: one reading per strip of the newest plan, covering
    // the audio heard since the last call. Call it from this (the model)
    // thread, the way the GUI's tick does; empty when the engine is stopped.
    // Main-thread work only: it drains the engine's meter rings.
    std::vector<MeterReading> meters();
    // GUI activity subscription: observe before meters(), then arm only once
    // visible meters reach rest. Arm rechecks activity arriving during the read.
    std::uint64_t meterActivitySequence() const;
    void armMeterActivity(std::uint64_t observed, float minimumPeak = 0.001f);
    // fx.restart: the next plan gets a new instance of `fx` (the failed one is
    // freed once no plan uses it).
    void restartFx(model::Id fx);
    void restartPlayers(std::span<const model::Id> effects);
    // The failed FX, as of the last tick (or engineStatus()).
    const FxFailures& reportedFailures() const { return failures_.reported(); }
    // Commits recorded takes as items on their tracks (one version).
    // `mayStack` false (a recovery): every take is laid as items, whatever stackRecordedTakes()
    // says.
    Result<std::vector<RecordedInfo>> commitTakes(const std::vector<RecordedTake>& takes,
                                                  std::string_view label = "record",
                                                  bool mayStack = true);
    // record.commit on another branch: puts `takes` in the open transaction as the commit did, with
    // its `punch`, `stack` and `overdub_all`.
    Status replayRecording(const std::vector<RecordedTake>& takes, const TransportRange& punch,
                           bool stack, bool overdubAll);

    // --- recordings (crash recovery) ------------------------------------------------
    // Where media lives: next to the project file, or the work directory's
    // media/ before the project has one. Recordings go to its rec/.
    std::filesystem::path mediaDir() const;
    std::filesystem::path recordDir() const override { return mediaDir() / "rec"; }
    // Makes the media folder and checks that it resolves, links followed, inside the project's own
    // folder: a file's media_dir may name any folder. Error: "history.media_outside". What a
    // replayed edit or generated music writes goes only there.
    Status mediaInsideProject();
    // The monitoring mode track.add gives a new channel (a user preference the
    // GUI sets; on: it monitors once armed).
    model::Monitor defaultMonitor() const { return defaultMonitor_; }
    void setDefaultMonitor(model::Monitor m) { defaultMonitor_ = m; }
    // Recordings in recordDir() with a sidecar that no version uses and that
    // are not being recorded now, oldest name first.
    std::vector<RecoverableInfo> recoverable(
        std::vector<RecordingWarning>* warnings = nullptr) const;
    // Repairs their headers (the frames written after the last rewrite count)
    // and commits them as one version ("recover"), each on its sidecar's track
    // (or `track`) at its recorded position. `files` as recoverable() lists
    // them; empty: all.
    Result<std::vector<RecordedInfo>> recover(const std::vector<std::string>& files,
                                              std::optional<model::Id> track,
                                              std::vector<RecordingWarning>* warnings = nullptr);
    // The real-time engine's instance of `fx` (tests and tools), or null.
    host::Instance* instanceOf(model::Id fx) const { return pool_->find(fx); }
    // The same for its editor, which opens without an audio device: while no engine runs, it is
    // made now, or given what the project has for it.
    Result<host::Instance*> instanceFor(model::Id fx);
    // Playing, stopping, recording, the loop and punch ranges and the metronome.
    TransportControl& transport() { return transport_; }
    const TransportControl& transport() const { return transport_; }
    // Automation recorded from moves of the controls while the transport plays.
    AutomationWriter& automation() { return automation_; }
    // Where a target's parameter moves evenly: what a curve between its points follows.
    model::EvenScale evenScale(const model::Session& s, const model::EnvTarget& target) override;
    // The value the control has itself, which plays where nothing is drawn, in its envelope's unit.
    // None for a plug-in or a module that is not there.
    std::optional<double> controlValue(const model::Session& s, const model::EnvTarget& target);
    // audition.*: a file, or audio made in memory, played outside the project.
    AuditionPlayer& audition() { return audition_; }
    const AuditionPlayer& audition() const { return audition_; }
    // External sync.
    SyncFollower& sync() { return sync_; }
    const SyncFollower& sync() const { return sync_; }

    // --- main-thread service (event/deadline driven) --------------------------------
    // Frees retired plans, emits fx.failed (so subscribers see failures without
    // asking), restarts the engine after a device change, and autosaves the
    // project when its head changed and an autosave interval has passed.
    void tick();
    Waitable serviceWaitable() const { return mainWake_.waitable(); }
    // All persistent local instances, including probes and retired plans.
    struct ServiceFd {
        int fd;
        short events;
        host::Instance* owner;
    };
    std::vector<ServiceFd> serviceFds() const;
    void serviceFdReady(const ServiceFd& watch, short ready);
    std::optional<std::uint64_t> nextServiceDelayMs() const;
    std::optional<std::chrono::steady_clock::time_point> nextServiceDeadline() const;
    std::uint64_t serviceClockMs() const;
    void workQueued() override { mainWake_.notify(); }

    // --- MIDI learn -------------------------------------------------------------------
    // A device's control message and the name of its input port.
    struct ControlEvent {
        ControlMidiEvent midi;
        std::string device;
    };
    // Takes the control messages the devices sent since the last call, hands
    // them to onControl, then moves what is bound to them (`learn`): through
    // the control's own command (one undo step per movement, recorded by
    // touch/latch envelopes), except a plain plug-in parameter, which moves on
    // the running instance at once and enters the project when the control
    // rests. While learning() it moves nothing. tick() calls it; device batches
    // notify the shared relay, so event-driven callers need no control poll timer.
    void pollControl();
    std::function<void(const std::vector<ControlEvent>&)> onControl;
    // Whether a binding with `when_*` conditions may act now: the window app
    // knows the selection and its windows. Unset (headless), such bindings wait.
    std::function<bool(model::Id fx, const model::ParamLearn& learn)> learnGate;
    void setLearning(bool on) { learning_ = on; }
    bool learning() const { return learning_; }
    bool hasLearn() const;  // any effect, track, send, VCA or module has a learned control
    // Moves a control as one bound to it does. `object` holds it: an effect
    // (`param` a semantic key or a plain id), a rack module (a knob's key), a
    // track, a send, or a VCA by its group (`param` as track/route/vca `learn`
    // names it). `next` gets where it stands, 0..1 (a level along the fader's
    // travel, a pan from hard left, a switch 0 or 1), and one encoder step, and
    // returns the new position (none: leave it). Returns the position set
    // (rounded where the control takes steps), or none when it stayed or there
    // is no such control. One undo step per movement.
    std::optional<double> moveControl(
        model::Id object, const std::string& param,
        const std::function<std::optional<double>(double current, double step)>& next);

    // Waits for the autosave being written, if there is one, and notes what it holds. An error is
    // emitted as engine.error. tick() does it when one is done; whatever moves, reads or gives up
    // the project's autosaves does it first.
    void finishAutosave();
    // Where autosaves go: next to the project file (<file>-data), or an unsaved project's own
    // folder (empty without one).
    std::filesystem::path autosaveDir() const;
    // The newest autosave of the project file `project` that is newer than the
    // file itself, or empty. project.open reports it instead of loading it.
    std::filesystem::path newerAutosave(const std::filesystem::path& project) const;

    // --- scripting ------------------------------------------------------------------
    // The Lua runtime scripts run in. Attach the command dispatcher once it
    // exists: scripts then reach the bus and receive its events after the
    // command that emitted them. Null before that; script.run says so.
    void attachCommands(cmd::Dispatcher& dispatcher);
    lua::Runtime* scripting() { return scripts_.get(); }

    // --- cmd::Host ------------------------------------------------------------------
    cmd::Context makeContext(const cmd::Origin& origin) override;
    Result<std::uint64_t> beginTransaction(const cmd::Origin& origin,
                                           std::string_view label) override;
    Status commitTransaction(std::uint64_t id) override;
    Status rollbackTransaction(std::uint64_t id) override;
    Result<std::function<Status()>> invocationSavepoint() override;
    void log(cmd::LogRecord record) override;
    void emit(std::string_view topic, json::Value payload) override;
    void commandFinished() override;
    bool actionTransactional(std::string_view command) const override;
    std::uint64_t clockMs() const override;
    void invoked(std::string_view command, int version, const json::Value& args,
                 cmd::Kind kind) override;
    // Relative project paths resolve against the work directory.
    std::filesystem::path resolve(const std::filesystem::path& path) const;
    // Audio files of the project that were missing are there now (project.media.locate): what plays
    // is prepared again with them, and "media.located" tells whoever draws them.
    void mediaCameBack();

    // Tests and tools.
    // The command log (log.list): the most recent kMaxRecords invocations.
    const std::deque<cmd::LogRecord>& records() const { return records_; }
    static constexpr std::size_t kMaxRecords = 2000;
    std::vector<std::pair<std::string, json::Value>> takeEvents();
    void setFixedClock(std::uint64_t ms) { fixedClock_ = ms; }

  private:
    std::shared_ptr<const RackClip> rackClipboard_;
    model::Monitor defaultMonitor_ = model::Monitor::On;
    explicit EngineApp(AppOptions options);
    std::vector<std::filesystem::path> leftRecordings() const;  // recoverable()'s, unread
    void readLeftNotes();                                       // EditHistory::notesFound
    bool inRecordDir(const std::filesystem::path& file) const;
    void headChanged();  // reload the real-time engine
    void returnRenamed(const model::VersionStore::Correspondence& ids);
    void noteUnplayedEdit();  // a deferred edit failed to compile: engine.error
    // EngineHost::Client
    std::unique_ptr<Engine> makeEngine(const EngineOptions& options) override;
    Status engineStarted(Engine& engine) override;
    void engineStopping(CaptureEnd why) override;
    void engineStopped(Result<std::vector<RecordedTake>> takes) override;
    double projectRate() const override { return view().project->sampleRate; }
    std::optional<std::string> keptCaptureWarning() override { return captures_.keptWarning(); }
    void serviceAutosave();  // finishes the one that is done, and starts the next that is due
    void startAutosave();    // of the project as it is now, on a worker

    // `file` is the new project's, or none yet. `prepare` runs once the new
    // project is in place, before the engine starts on it (a template's media
    // copied into its folder).
    Status replaceProject(model::Session session, FileOnDisk file,
                          const std::function<Status()>& prepare = {},
                          std::vector<schema::Warning>* warnings = nullptr);
    Status replaceProject(model::VersionStore store, FileOnDisk file,
                          const std::function<Status()>& prepare = {},
                          std::vector<schema::Warning>* warnings = nullptr);
    bool copyImports_ = false;
    bool stackRecordedTakes_ = true;
    // Declared first: outlives instances, engine/backend, and worker joins.
    MainThreadWake mainWake_;
    MidiPortPreferences midiInputsPreferences_, midiOutputsPreferences_;
    std::array<std::vector<MidiPortPreferenceWarning>, 2> midiPreferencesWarnings_;
    // setMidiPreferences with the skipped records to keep: an explicit
    // correction leaves its own out, so it is not written back.
    Status applyMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs, bool save,
                                std::array<std::vector<MidiPortPreferenceWarning>, 2> warnings);
    std::uint64_t midiPreferencesRevision_ = 0;
    AppOptions options_;
    const AppEnv env_{
        options_, [this] { return clockMs(); }, [this] { return serviceClockMs(); },
        [this] { mainWake_.notify(); },
        [this](std::string_view topic, json::Value payload) { emit(topic, std::move(payload)); }};
    EditHistory history_{env_, *this};
    LaunchCaptures captures_{history_};
    AutomationWriter automation_{env_, history_, *this};
    // AutomationWriter::Client
    std::optional<double> ownValue(const model::Session& s,
                                   const model::EnvTarget& target) override;
    bool stepped(const model::Session& s, const model::EnvTarget& target) override;
    void takeBack(const model::Session& s, const model::EnvTarget& target) override;
    double shown(double engineSeconds) const override { return transport_.shown(engineSeconds); }
    bool keepsBeat() const override { return transport_.keepsBeat(); }
    TransportControl transport_{env_, automation_, *this};
    SyncFollower sync_{env_, transport_, *this};
    // TransportControl::Client
    Result<std::vector<RecordedInfo>> commitRecording(std::vector<RecordedTake> takes) override;
    const EditHistory& editHistory() const override { return history_; }
    void reloadPlan() override { headChanged(); }
    FollowedMaster followedMaster() const override { return sync_.master(); }
    bool stacksTakes() const override { return stackRecordedTakes_; }
    void writeHeldKnobs() override { edits_.writeHeld(); }
    // commitTakes without the "recording is kept" note on a refusal.
    Result<std::vector<RecordedInfo>> commitTakesNow(const std::vector<RecordedTake>& takes,
                                                     std::string_view label, bool mayStack);
    // The warnings and errors of recordings that were just made, as events.
    void reportRecorded(const std::vector<RecordedTake>& takes);
    Placement placement(const TransportRange& punch, bool stack);
    // EditHistory::Client
    Status replayAllowed() override { return mediaInsideProject(); }
    Status replayFits(const model::Version& source, const model::Session& replayed,
                      const std::map<model::Id, model::Id>& remap) override;
    std::pair<double, double> moduleSize(const model::RackModule& module) override;
    void lineChanged(const model::Session& before) override;
    void headMoved(HeadMove move) override;
    std::atomic<std::uint64_t> projectGeneration_{0};
    cmd::Dispatcher* commands_ = nullptr;
    bool clearScripts_ = false;
    PluginLibrary plugins_{env_, mainWake_};
    FxQueries fx_{plugins_, *this};
    double playingRate() const override {  // FxQueries::Client
        return engine() ? engine()->config().sampleRate : head().project->sampleRate;
    }
    std::unique_ptr<InstancePool> pool_;
    model::IdMap<model::FxInstance> observedFx_;  // also follows the head while stopped
    std::shared_ptr<const rack::Catalog> modules_;
    MediaCache media_;
    RenderRegistry renders_;
    KnownHashes knownHashes_;
    JobThreads jobs_{[this] { mainWake_.notify(); }};
    MediaMove mediaMove(const std::filesystem::path& project) const;
    Status mayMove(const MediaMove& move) const;  // "project.recording"
    Result<std::vector<std::filesystem::path>> filesToMove(const MediaMove& move) const;
    std::set<std::string> namedMedia() const;
    // Writes the project, with the media `made` has already where they are the right ones.
    Status writeProject(const std::filesystem::path& path, std::vector<schema::Warning>* warnings,
                        bool history, MediaStage* made);
    void stageSave(const MediaMove& move, std::vector<std::filesystem::path> files);
    void serviceSave();  // goes on with it when its worker is done
    Status moveScratchMedia(MediaStage& stage, const std::function<Status()>& publish,
                            std::vector<schema::Warning>* warnings);
    // The script player finds the project's own DSP scripts from here on.
    void nameProjectScripts(const std::filesystem::path& project, const std::string& mediaDir,
                            std::vector<schema::Warning>* warnings);
    void saveUsedModules(const std::filesystem::path& project,
                         std::vector<schema::Warning>* warnings);
    std::unique_ptr<PlanMedia> planMedia_;
    AuditionPlayer audition_{env_, media_};
    std::shared_ptr<const model::Session> loadedHead_;
    EngineHost host_{env_, mainWake_, *this};
    // launchRefusalGeneration(): what the refusals read when it last looked.
    struct RefusalInputs {
        std::uint64_t plans = 0, version = 0, project = 0;
        bool engine = false;
        bool operator==(const RefusalInputs&) const = default;
    };
    mutable RefusalInputs refusalInputs_;
    mutable std::uint64_t refusalGeneration_ = 0;
    PluginEdits edits_{env_, host_, history_, automation_, *this};
    PluginFailures failures_{env_};
    std::vector<host::Instance*> serviceInstances() const;
    std::unique_ptr<MidiLearn> learn_;
    std::vector<ControlMidiEvent> controlTaken_;
    bool learning_ = false;
    std::unique_ptr<ProjectFile> file_;  // never null
    std::unique_ptr<lua::Runtime> scripts_;
    std::deque<cmd::LogRecord> records_;
    std::vector<std::pair<std::string, json::Value>> events_;
    std::uint64_t fixedClock_ = 0;

    // What the newest file of the project holds, its own or an autosave, and when it was written.
    struct Written {
        model::VersionStore::Heads heads;
        std::uint64_t ms = 0;
    };
    Written written_;
    std::unique_ptr<Autosaving> autosaving_;  // null while none is being written
    std::unique_ptr<SaveJob> saving_;         // null while startSave()'s is over
    // When the next autosave is due: none while there is nothing new to keep, nowhere to, or one is
    // being written.
    std::optional<std::uint64_t> autosaveDueMs() const;
    // Where recovery may read and repair recordings: an unsaved project's
    // session folder; empty for a saved project (its file names its media).
    std::filesystem::path recoveryRoot() const;
    std::unique_ptr<PluginSuspects> suspects_;
    std::unique_ptr<ScratchSession> scratchSession_;
    std::unique_ptr<RecordingHashes> hashes_;
};

}  // namespace supple::engine
