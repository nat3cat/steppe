// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's real-time engine: start and stop, the main-thread service, status and transport.
#include "app/plan_media.h"
#include "app_internal.h"
#include "launch_commit.h"
#include "rack_runtime.h"
#include "supple/engine/app.h"
#include "supple/engine/dummy_backend.h"
#include "supple/model/numeric.h"

#if !defined(_WIN32)
#include <poll.h>
#endif
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include "meters.h"
#include "recording.h"
#include "supple/audio/audio_file.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// --- real-time engine -----------------------------------------------------------------------

namespace {
Result<RecordedPunch> punchFrames(const TransportRange& punch, double rate) {
    const long double start =
        static_cast<long double>(punch.start) * static_cast<long double>(rate);
    const long double end = static_cast<long double>(punch.end) * static_cast<long double>(rate);
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end < 0 ||
        start >= static_cast<long double>(detail::kRecordingClockLimit) + .5L ||
        end >= static_cast<long double>(detail::kRecordingClockLimit) + .5L)
        return Error("record.punch", "the punch is outside the recording clock range", "/punch",
                     "clear the punch or use a nonnegative range within 2^48 recording frames");
    RecordedPunch frames{punch.enabled, static_cast<std::int64_t>(std::llround(start)),
                         static_cast<std::int64_t>(std::llround(end))};
    SUPPLE_TRY(detail::validateRecordingPunch(frames));
    return frames;
}
}  // namespace
Status EngineApp::setPunch(const TransportRange& punch) {
    if (engine() && engine()->recording()) {
        auto frames = punchFrames(punch, engine()->config().sampleRate);
        if (!frames) return std::move(frames).error();
        SUPPLE_TRY(engine()->setRecordingPunch(*frames));
    }
    punch_ = punch;
    return okStatus();
}

// --- EngineHost::Client -----------------------------------------------------------------------

std::unique_ptr<Engine> EngineApp::makeEngine(const EngineOptions& options) {
    auto engine = std::make_unique<Engine>(*pool_, media_, options);
    engine->setMidiPreferences(midiInputsPreferences_, midiOutputsPreferences_);
    return engine;
}

Status EngineApp::engineStarted(Engine& engine) {
    // The project's times in the device's frames.
    model::Session atRate = head();
    auto project = *atRate.project;
    project.sampleRate = engine.config().sampleRate;
    atRate.project = std::make_shared<const model::Project>(std::move(project));
    SUPPLE_TRY(model::validateNumeric(atRate));
    for (const auto& range : {loop_, punch_})
        if (range.end > range.start)
            SUPPLE_TRY(model::checkedSeconds(atRate, range.end, "/end_seconds"));
    automation_.engineStarted(engine);
    captures_.engineStarted(engine);
    audition_.engineStarted(engine);
    playStart_ = 0.0;
    if (loop_.enabled || loop_.end > loop_.start)
        engine.setLoop(loop_.start, loop_.end, loop_.enabled);
    engine.setMetronome(metronome_.enabled, metronome_.volumeDb);
    applySync();  // before the first plan: a sync plan from the start (ADR-0071)
    SUPPLE_TRY(engine.load(head(), projectDir()));
    loadedHead_ = versions().head();
    return okStatus();
}

void EngineApp::engineStopping(CaptureEnd why) {
    captures_.engineStopping(why);
    automation_.engineStopping();
    audition_.engineStopping();
    planMedia_->reset();
}

void EngineApp::engineStopped(Result<std::vector<RecordedTake>> takes) {
    recordingFiles_.clear();
    recordingMasters_ = false;  // the engine that held them is gone
    if (takes) {
        if (auto committed = commitTakes(*takes); !committed) {
            const auto& error = committed.error();
            emit("record.error", json::Value::object({{"code", error.code},
                                                      {"message", error.message},
                                                      {"path", error.path},
                                                      {"hint", error.hint}}));
        }
    }
    pool_->prune(head());  // nothing processes now: replaced instances can go
    outputGestures_.clear();
    pendingOutputs_.clear();
    outputGeneration_ = outputPatches_ = outputEpoch_ = 0;
    outputDrops_ = voiceDrops_ = consumerDrops_ = 0;
    outputOverflow_ = overflowAll_ = false;
    overflowFx_.clear();
}

// --- main-thread service ------------------------------------------------------------

void EngineApp::emitRecordingError(const RecordingError& failure) {
    if (!recordingErrorsReported_.insert(failure.file).second) return;
    const auto& error = failure.error;
    auto event = json::Value::object(
        {{"track", failure.track.str()},
         {"file", failure.file.string()},
         {"error", error.toString()},
         {"code", error.code},
         {"message", error.message},
         {"path", error.path.empty() ? "/recording/" + failure.track.str() : error.path}});
    event["hint"] =
        error.hint.empty()
            ? "save the retained audio; check free space and storage before recording again"
            : error.hint;
    emit("record.error", std::move(event));
}

void EngineApp::tick() {
    mainWake_.drain();  // re-arm before inspecting producer queues
    audition_.service();
    std::erase_if(jobs_,
                  [](const auto& job) { return job.finished->load(std::memory_order_acquire); });
    if (planMedia_->service()) headChanged();
    if (clearScripts_ && scripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    host_.service();
    const auto stateDirty = [this](Id fx) {
        if (std::find(pendingDirtyStates_.begin(), pendingDirtyStates_.end(), fx) ==
            pendingDirtyStates_.end())
            pendingDirtyStates_.push_back(fx);
    };
    if (engine()) {
        noteUnplayedEdit();
        for (const auto& error : engine()->takeRecordingErrors()) emitRecordingError(error);
        serviceSync();  // what the sync master did, to the transport (ADR-0071)
        if (!history_.open() && automation_.updateHolds()) headChanged();  // a touch hold ended
    } else {
        for (const auto& fx : head().fx)
            if (pool_->service(fx.id).stateDirty) stateDirty(fx.id);
    }
    consumePluginOutputs();
    pollControl();  // a control's action may stop or replace the engine
    if (engine())
        for (const Id fx : engine()->takeDirtyStates()) stateDirty(fx);
    // Probes too own callback, FD and timer subscriptions. Their idle outputs describe the probe
    // only and never edit an FX.
    for (const auto& [id, instance] : scratch_) {
        instance->serviceMainThread();
        instance->takeNotifications();
        instance->takeIdleOutputs();
    }
    checkFailures();  // reaches subscribers without a client asking
    host_.followDevice();
    if (!history_.open()) captureFxStates(std::exchange(pendingDirtyStates_, {}));
    maybeAutosave();
    if (commands_) commands_->flushJobEvents();
    // What the tick emitted (fx.failed, engine.restarting, …) reaches scripts
    // now, not after some later command.
    if (scripts_ && !clearScripts_) scripts_->deliver();
}

std::uint64_t EngineApp::serviceClockMs() const {
    if (fixedClock_) return fixedClock_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
std::vector<host::Instance*> EngineApp::serviceInstances() const {
    auto out = pool_->instances();
    for (const auto& [id, instance] : scratch_)
        if (instance) out.push_back(instance.get());
    return out;
}
std::vector<EngineApp::ServiceFd> EngineApp::serviceFds() const {
    std::vector<ServiceFd> out;
#if !defined(_WIN32)
    for (auto* instance : serviceInstances()) {
        if (instance->isolated()) continue;  // bridge owns its subscriptions
        for (const auto& [fd, flags] : instance->watchedFds()) {
            short events = 0;
            if (flags & CLAP_POSIX_FD_READ) events |= POLLIN;
            if (flags & CLAP_POSIX_FD_WRITE) events |= POLLOUT;
            if (flags & CLAP_POSIX_FD_ERROR) events |= POLLERR;
            out.push_back({fd, events, instance});
        }
    }
#endif
    return out;
}
void EngineApp::serviceFdReady(const ServiceFd& watch, short ready) {
#if defined(_WIN32)
    (void)watch;
    (void)ready;
#else
    // A preceding ready callback/command may replace an instance or unregister
    // an fd. Never dereference a stale owner from a poll snapshot.
    for (const auto& current : serviceFds()) {
        if (current.owner != watch.owner || current.fd != watch.fd) continue;
        std::uint32_t flags = 0;
        if (ready & POLLIN) flags |= CLAP_POSIX_FD_READ;
        if (ready & POLLOUT) flags |= CLAP_POSIX_FD_WRITE;
        if (ready & (POLLERR | POLLHUP | POLLNVAL)) flags |= CLAP_POSIX_FD_ERROR;
        current.owner->onFd(current.fd, flags);
        return;
    }
#endif
}
std::optional<std::uint64_t> EngineApp::nextServiceDelayMs() const {
    std::optional<std::uint64_t> delay;
    const auto now = serviceClockMs();
    auto at = [&](std::uint64_t deadline) {
        const auto ms = deadline <= now ? 0 : deadline - now;
        if (!delay || ms < *delay) delay = ms;
    };
    if (!autosaveDir().empty() && versions().heads() != autosaveHeads_)
        at(autosaveMs_ + kAutosaveIntervalMs);
    if (const auto retry = host_.nextRetry()) at(*retry);
    if (!history_.open())
        for (const auto& [key, commit] : learnCommits_) at(commit.lastMs + 300);
    if (!history_.open())
        if (const auto release = automation_.nextRelease()) at(*release);
    for (auto* instance : serviceInstances()) {
        if (instance->isolated()) continue;
        const int timer = instance->nextTimerMs();
        if (timer >= 0) at(now + static_cast<std::uint64_t>(timer));
    }
    return delay;
}
std::optional<std::chrono::steady_clock::time_point> EngineApp::nextServiceDeadline() const {
    const auto delay = nextServiceDelayMs();
    if (!delay) return {};
    return std::chrono::steady_clock::now() + std::chrono::milliseconds(*delay);
}

void EngineApp::maybeAutosave() {
    if (autosaveDir().empty()) return;
    const std::uint64_t now = serviceClockMs();
    if (!autosaveMarked_) {
        autosaveMarked_ = true;
        autosaveMs_ = now;
        autosaveHeads_ = versions().heads();
        return;
    }
    // Autosave when the project (any branch) changed and an interval passed
    // since the last one.
    if (versions().heads() == autosaveHeads_ || now < autosaveMs_ + kAutosaveIntervalMs) return;
    autosave();
}

Status EngineApp::setPluginIsolation(model::Isolation isolation) {
    if (isolation == model::Isolation::Inherit)
        return Error("preferences.plugin_isolation", "inherit is not a default isolation",
                     "/plugin_isolation", "use in_process, shared_bridge or dedicated");
    pluginIsolation_ = isolation;
    if (pool_) pool_->setDefaultIsolation(isolation);
    return okStatus();
}

model::Isolation EngineApp::effectiveIsolation(model::Id fx) const {
    const model::FxInstance* instance = head().fx.find(fx);
    if (!instance) return model::Isolation::InProcess;
    return pool_ ? pool_->effectiveIsolation(fx, *instance) : instance->isolation;
}

void EngineApp::restartFx(model::Id fx) { restartPlayers({&fx, 1}); }

void EngineApp::restartPlayers(std::span<const model::Id> effects) {
    if (effects.empty()) return;
    for (auto id : effects) {
        pool_->restart(id);
        reportedFailures_.erase(id);
    }
    headChanged();  // a running engine gets all the new instances in one plan
}

EngineStatus EngineApp::engineStatus() {
    EngineStatus st;
    checkFailures(&st);
    host_.report(st);
    st.midiInputs = midiPortsState(false);
    st.midiOutputs = midiPortsState(true);
    st.preparingAudio = planMedia_->preparing();
    st.preparationVersion = st.preparingAudio ? head().version : 0;
    st.preparedVersion = loadedHead_ ? loadedHead_->version : 0;
    st.preparationError = planMedia_->error();
    for (const auto& entry : head().fx)
        if (loadModeOf(entry.value->plugin) == LoadMode::Disable)
            st.disabledFx.push_back(entry.id.str());
    for (model::Id id : pool_->isolationFallbacks()) {
        const model::FxInstance* fx = head().fx.find(id);
        st.warnings.push_back((fx ? fx->plugin.name : id.str()) + " (" + id.str() +
                              ") runs in process: no plug-in bridge was found for the plug-in "
                              "isolation preference; reinstall, or choose In the app");
    }
    for (const model::Id& id : pool_->bridgeThreadsRefused())
        st.bridgeThreadsRefused.push_back(id.str());
    st.dropped = static_cast<std::int64_t>(outputDrops_ + consumerDrops_);
    st.voiceDropped = static_cast<std::int64_t>(voiceDrops_);
    st.sync = syncReport();
    return st;
}

std::vector<MeterReading> EngineApp::meters() {
    if (!engine()) return {};
    const std::shared_ptr<MeterBank> bank = engine()->meterBank();
    if (!bank) return {};
    const Engine::MeterClock clock = engine()->meterClock();
    return bank->read(clock.epoch, clock.heardStream);
}

std::uint64_t EngineApp::meterActivitySequence() const {
    const auto bank = engine() ? engine()->meterBank() : nullptr;
    return bank ? bank->activitySequence() : 0;
}

void EngineApp::armMeterActivity(std::uint64_t observed, float minimumPeak) {
    if (engine())
        if (const auto bank = engine()->meterBank()) bank->armActivity(observed, minimumPeak);
}

Result<TransportInfo> EngineApp::transport(std::string_view action, std::optional<double> seconds) {
    if (!engine())
        return Error("engine.stopped", "the real-time engine is not running", {},
                     "engine.start first");
    std::optional<std::vector<RecordedInfo>> recorded;
    if (action == "record") {
        const model::Session s = view();
        SUPPLE_TRY(model::validateRecordingPlayrate(s));  // before creating a record folder/file
        const fs::path dir = recordDir();
        std::vector<RecordTarget> targets;
        std::set<std::string> reservedStems;
        for (const auto& e : s.tracks) {
            const model::Track& tr = *e.value;
            if (tr.record.armed && tr.record.mode == model::RecordMode::Output)
                return Error("record.output_unsupported", "output recording is not supported yet",
                             "/tracks/" + e.id.str() + "/record/mode",
                             "output recording is not supported yet; use track.set {track: \"" +
                                 e.id.str() + "\", record_mode: \"input\"}");
            if (!tr.record.armed) continue;
            const bool output = tr.type == model::StripType::Master;  // ADR-0057
            const bool routed =
                !output &&
                (tr.record.mode == model::RecordMode::MidiOverdub ||
                 tr.record.mode == model::RecordMode::MidiReplace) &&
                std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& route) {
                    return route.value->to.track == e.id && route.value->midi &&
                           (route.value->from.module || route.value->from.track);
                });
            const model::Route* in =
                output || !tr.record.input ? nullptr : s.routes.find(*tr.record.input);
            const auto* midi = output ? nullptr : model::midiInputRoute(s, e.id);
            // Explicit MIDI record modes capture sends independently of the selected input.
            std::string base;
            for (char c : tr.name.empty() ? e.id.str() : tr.name)
                base += std::isalnum(static_cast<unsigned char>(c)) ? c : '-';
            // <base>-<n> free for a WAV, its sidecar and a MIDI journal alike
            // (the writer also creates each exclusively).
            // Any entry takes a name, a dangling link too (fs::exists
            // follows it and says no).
            auto occupied = [](const fs::path& p) {
                std::error_code ec;
                return fs::exists(fs::symlink_status(p, ec));
            };
            auto freeName = [&](const char* extension) {
                for (int n = 1;; ++n) {
                    const std::string stem = base + "-" + std::to_string(n);
                    auto folded = stem;
                    for (char& c : folded)
                        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
                    const fs::path file = dir / (stem + extension);
                    const bool taken = reservedStems.contains(folded) ||
                                       occupied(dir / (stem + ".wav")) ||
                                       occupied(dir / (stem + ".rec.json")) ||
                                       occupied(dir / (stem + ".midi.jsonl")) ||
                                       occupied(dir / (stem + ".audio.jsonl"));
                    if (!taken) {
                        reservedStems.insert(std::move(folded));
                        return file;
                    }
                }
            };
            if (routed || midi) {  // MIDI (ADR-0016): events; a journal for recovery (ADR-0080)
                RecordTarget t;
                t.track = e.id;
                t.midi = RecordTarget::Midi{
                    midi ? midiPortMask(engine()->midiPorts(), *midi->from.midiDevice) : 0,
                    midi && midi->midi ? midi->midi->fromChannel : 0,
                    midi && midi->midi ? midi->midi->toChannel : 0, routed};
                t.file = freeName(".midi.jsonl");
                targets.push_back(std::move(t));
                continue;
            }
            if (!output && (!in || (!in->from.hwChannels && !in->from.module))) continue;
            RecordTarget t;
            t.track = e.id;
            t.output = output;
            t.rackInput = in && in->from.module.has_value();
            if (in && in->from.hwChannels)
                for (int ch : *in->from.hwChannels) t.inputs.push_back(ch - 1);
            t.file = freeName(".wav");
            targets.push_back(std::move(t));
        }
        auto recordPunch = punchFrames(punch_, engine()->config().sampleRate);
        if (!recordPunch) return std::move(recordPunch).error();
        std::vector<fs::path> files;  // WAVs and MIDI journals: not leftovers while recording
        for (const RecordTarget& t : targets)
            if (!t.file.empty()) files.push_back(t.file);
        // A recording master's own items are silent where it records: in the
        // punch range, else everywhere (ADR-0057). The plan changes first.
        std::vector<RecordingMaster> masters;
        for (const RecordTarget& t : targets)
            if (t.output) masters.push_back({t.track, !punch_.enabled, punch_.start, punch_.end});
        if (!masters.empty()) {
            engine()->setRecordingMasters(std::move(masters));
            recordingMasters_ = true;
            headChanged();
        }
        if (auto started = engine()->startRecording(std::move(targets), *recordPunch); !started) {
            endMasterRecording();
            return std::move(started).error();
        }
        recordingFiles_ = std::move(files);
        recordingErrorsReported_.clear();
        playStart_ = engine()->transport().seconds;
        startPlaying(metronome_.countInBars);
    } else if (action == "play") {
        // Already playing: the write pass and the point stop returns to stay.
        if (!engine()->playRequested()) {
            SUPPLE_TRY(engine()->preparePlay());
            playStart_ = engine()->transport().seconds;
            automation_.beginPass(playStart_);
            startPlaying(metronome_.countInPlayback ? metronome_.countInBars : 0);
        }
    } else if (action == "pause" || action == "stop") {
        const double stopSeconds = engine()->transport().seconds;
        const bool wasPlaying = engine()->transport().playing;
        engine()->pause();
        // A position that cannot be restored is reported once the take and the
        // automation pass are safe.
        const Status moved = action == "stop" ? engine()->prepareSeek(playStart_) : okStatus();
        if (engine()->recording()) {
            auto takes = engine()->stopRecording();
            if (!takes) return std::move(takes).error();  // record.busy: still recording
            recordingFiles_.clear();
            const auto before = head().version;
            const bool masters = recordingMasters_;
            if (masters) {
                engine()->setRecordingMasters({});
                recordingMasters_ = false;
            }
            auto committed = commitTakes(*takes);
            // The masters' items play everywhere again (a commit reloads anyway).
            if (masters && head().version == before) headChanged();
            if (!committed) return std::move(committed).error();
            recorded = std::move(*committed);
        }
        if (wasPlaying) SUPPLE_TRY(automation_.finishPass(stopSeconds));
        if (automation_.updateHolds()) headChanged();  // the pass is over: its curves play again
        if (!moved) return moved.error();
    } else if (action == "seek") {
        SUPPLE_TRY(engine()->prepareSeek(seconds.value_or(0.0)));
        if (!engine()->transport().playing) playStart_ = seconds.value_or(0.0);
    }
    if (action != "get") SUPPLE_TRY(engine()->awaitTransport());
    engine()->service();
    checkFailures();
    const TransportState t = engine()->transport();
    TransportInfo info;
    info.playing = t.playing;
    info.recording = engine()->recording();
    info.countingIn = t.countingIn;
    info.seconds = t.seconds;
    info.beat = view().timeMap->beatAt(t.seconds);
    info.sample = t.sample;
    info.loop = loop_;
    info.punch = punch_;
    info.recorded = std::move(recorded);
    return info;
}

void EngineApp::startPlaying(int countInBars) {
    if (countInBars <= 0) {
        engine()->play();
        return;
    }
    // Whole bars of the meter at the start position, at its tempo.
    const time::TimeMap& tm = *view().timeMap;
    const double beat = tm.beatAt(engine()->transport().seconds);
    const time::MeterChange m = tm.meterAt(tm.barBeat(beat).bar);
    const auto state = playrateState();
    const double rate = state.envelopeValue.value_or(state.requestedRate);
    const double beatSeconds =
        4.0 / static_cast<double>(m.denominator) * 60.0 / (tm.bpmAt(beat) * rate);
    const auto beatFrames =
        static_cast<std::int64_t>(std::llround(beatSeconds * engine()->config().sampleRate));
    engine()->playCountIn(beatFrames * m.numerator * countInBars, beatFrames, m.numerator);
}

void EngineApp::setMetronome(const MetronomeSettings& m) {
    metronome_ = m;
    if (engine()) engine()->setMetronome(m.enabled, m.volumeDb);
}

void EngineApp::setLoop(const TransportRange& loop) {
    loop_ = loop;
    if (engine()) engine()->setLoop(loop.start, loop.end, loop.enabled);
}

}  // namespace supple::engine
