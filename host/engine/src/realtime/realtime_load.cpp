// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Compiling a session into a plan, publishing it, and freeing the plans no
// executor uses any more.
#include "playback/engine_impl.h"

#include <algorithm>

#include "launcher/clip_launch.h"
#include "midi/hardware_midi.h"
#include "playback/plan.h"
#include "playback/plan_carry.h"
#include "playback/plan_compile.h"
#include "rack/rack_latency.h"
#include "rack/rack_node.h"
#include "realtime/realtime_internal.h"
#include "recording/recorder.h"

namespace supple::engine {

std::uint64_t Engine::Impl::buffersReused() const {
    return control().bufferPool_ ? control().bufferPool_->reused() : 0;
}

std::uint64_t Engine::Impl::buffersMade() const {
    return control().bufferPool_ ? control().bufferPool_->made() : 0;
}

Status (*detail::planCheckForTests)(std::unique_ptr<Plan>&, const Recompile&,
                                    const InstancePool&) = nullptr;

Status Engine::Impl::load(const model::Session& session, const std::filesystem::path& projectDir) {
    const std::shared_ptr<const model::Session> before = control().latest_;
    auto loaded = loadNow(session, projectDir);
    if (loaded && before) launcher().capture().edited(*before, session);  // a render's as_heard
    // A deferred edit compiles in the first load() past its deferral, whoever
    // calls it. If that failed, the edit never played: latest_ goes back to
    // the session that did, so the prune, the mix and scalar shortcuts and
    // later reloads do not act on it, and the app learns it.
    // A failure before the deferral is decided leaves the edit deferred.
    if (!loaded && control().rateDeferredFrom_ && !control().rateDeferred_) {
        control().latest_ = *std::exchange(control().rateDeferredFrom_, std::nullopt);
        // A refused playrate move in that session is pending again: the
        // compile that cleared it never published it.
        control().scalarPending_ = control().rateDeferredScalarPending_;
        control().unplayedEdit_ = loaded.error();
    }
    return loaded;
}

namespace {
// What the tempo of `session` does to what is launched, over that of `heard`.
std::shared_ptr<detail::LaunchRetime> launchRetime(const model::Session& heard,
                                                   const model::Session& session, double rate) {
    auto retime = std::make_shared<detail::LaunchRetime>();
    retime->map = session.timeMap;
    retime->rate = rate;
    for (const auto& e : session.clips) {
        const auto* was = heard.clips.find(e.id);
        if (was && e.value->kind == model::ClipKind::Audio && e.value->length == was->length)
            retime->unstretched.push_back(e.id);
    }
    std::ranges::sort(retime->unstretched);
    return retime;
}
}  // namespace

Status Engine::Impl::loadOnBeats(const model::Session& session,
                                 const std::filesystem::path& projectDir, const LoopRange& loop) {
    // (While an edit is deferred, latest_ is not heard yet.)
    const std::shared_ptr<const model::Session> heard =
        control().rateDeferredFrom_ ? *control().rateDeferredFrom_ : control().latest_;
    const auto from = heard ? heard->timeMap : nullptr;
    const auto sampleOnBeat = [&](double seconds) {
        return time::samplesAt(session.timeMap->secondsAt(from->beatAt(seconds)),
                               start_.config_.sampleRate);
    };
    TransportState now = transport();
    std::optional<std::int64_t> to;
    if (from && from != session.timeMap) to = sampleOnBeat(now.seconds);
    const auto retime = launcher().made() > 0 && to
                            ? launchRetime(*heard, session, start_.config_.sampleRate)
                            : nullptr;
    // Where the song stays, what is launched may not: a clip launched further on, or before a stop.
    // And a capture has one loop, but for where a tempo comes.
    detail::LaunchCapturer& capture = launcher().capture();
    if (!to || (*to == now.sample && !(retime && launcher().movedBy(*retime)) &&
                !(capture.running() && loop != readLoop()))) {
        SUPPLE_TRY(load(session, projectDir));
        setLoop(loop);
        return {};
    }
    control().rateSeekTarget_ = double(*to);
    control().rateLoopTarget_ = loop;
    if (retime) {
        retime->moved = *to - now.sample;
        launcher().retiming(retime);
    }
    capture.beforeRetiming();
    const Status loaded = load(session, projectDir);
    control().rateSeekTarget_.reset();
    if (loaded) {
        control().preparedSeekStale_ = false;
        // The song has played on meanwhile. A plan with a playrate is prepared for one place.
        if (!shared_.rate.rateScheduling_.load(std::memory_order_acquire)) {
            now = transport();
            to = sampleOnBeat(now.seconds);
            if (retime) retime->moved = *to - now.sample;
        }
        capture.retiming(heard, *to, loop);
        relocateTo(*to);
    } else if (retime) {
        launcher().notRetimed();
    }
    control().rateLoopTarget_.reset();
    return loaded;
}

Status Engine::Impl::loadNow(const model::Session& session,
                             const std::filesystem::path& projectDir) {
    // A plan with audio that could not be read is made anew, whatever the edit.
    if (!control().midiSettingsDirty_ && !control().diskFailed_ && !releasesStaleCurve() &&
        tryLiveEdit(session, projectDir)) {
        applyPendingHolds();
        return {};
    }
    if (!control().rateSeekTarget_ && rateBusy() && !heldForMedia()) {
        if (!control().rateDeferredFrom_) {
            control().rateDeferredFrom_ = control().latest_;  // what keeps playing meanwhile
            control().rateDeferredScalarPending_ = control().scalarPending_;
        }
        control().latest_ = std::make_shared<const model::Session>(session);
        control().rateDeferredDir_ = projectDir;
        control().rateDeferred_ = true;
        shared_.rate.rateDeferredWake_.store(true);
        if (!rateBusy()) notifyMain();  // played past it meanwhile
        return {};
    }
    control().rateDeferred_ = false;
    control().scalarPending_ = false;
    shared_.rate.rateDeferredWake_.store(false);
    if (!control().notificationReload_)
        for (const auto& fx : session.fx) plugins_.resetAutomation(fx.id);
    if (!control().backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    // One reading of the device for the whole compile (every build below,
    // and the sync latencies it publishes).
    takeDevice(control().backend_->status());
    // Instances the compile replaces may still play in plans up to this one.
    plugins_.setGeneration(control().publishedGen_ + 1);
    expectPlugins();
    const auto build = [&, keepLive = stripsKeptLive(), keepStretch = keepsStretch()] {
        return buildPlan(session, projectDir, keepLive, keepStretch);
    };
    auto built = build();
    if (built && restartChanged(**built)) built = build();
    if (!built) return std::move(built).error();
    std::unique_ptr<detail::Plan> plan = std::move(*built);
    if (detail::planCheckForTests) SUPPLE_TRY(detail::planCheckForTests(plan, build, plugins_));
    if (plan->instances.size() > kMaxInstances)
        return Error(
            "engine.too_many_plugins",
            "more than " + std::to_string(kMaxInstances) + " plugin instances", {},
            "remove unused FX or render tracks and remove their FX to reduce the number of "
            "live plugin instances");
    connectMidiPorts(*plan, session);
    giveRings(*plan);
    SUPPLE_TRY(detail::prepareHardwareMidi(*plan, session, *control().backend_,
                                           control().midiInputsPreferences_,
                                           control().midiOutputsPreferences_));
    if (plan->hardwareLead) start_.hardwareMidi_->ensureHistory();
    plan->rateBackendLatency += plan->hardwareLead;
    plan->rateDeviceMargin += plan->hardwareLead;
    plan->processErrors = &shared_.counters.processErrors_;
    auto recovery = prepareRate(*plan);
    if (!recovery) return std::move(recovery).error();
    publishPlan(std::move(plan), session, *recovery);
    return okStatus();
}

std::vector<model::Id> Engine::Impl::stripsKeptLive() const {
    // ADR-0014: a strip that leaves the live region (monitoring off, or auto
    // and disarmed) while the transport plays stays live until it stops. The
    // renderer could take its instance only at the render horizon, while the
    // callback still plays it up to there: the track would pass through for
    // the render-ahead time, or need a fresh instance without the plugin's
    // state and editor. The callback keeps it, unmonitored, and service()
    // reloads once the transport stands still.
    std::vector<model::Id> out;
    if (start_.options_.anticipative && !control().plans_.empty() &&
        (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
         shared_.played.reportedPlaying_.load(std::memory_order_acquire)))
        for (const detail::Node& n : control().plans_.back()->nodes)
            if (n.live) out.push_back(n.id);
    std::sort(out.begin(), out.end());
    return out;
}

bool Engine::Impl::glides() const {
    // It isn't once the consumed clock proves that it rests: the latest plan's,
    // in this epoch, from its hand on, none of its scalar edits still ahead, and
    // no ramp, hold or glide under way.
    const detail::Plan* last = control().plans_.empty() ? nullptr : control().plans_.back().get();
    if (!last || !last->rateEnabled || !last->timelines[0]->points().empty() ||
        control().rateSeekTarget_ || !shared_.xport.wantPlaying_.load(std::memory_order_acquire))
        return false;
    const auto published = readRateClock();
    const auto& clock = published.clock;
    const auto consumed = published.device;
    const double rate = last->requestedScalar;
    const bool rests = published.generation == last->generation &&
                       published.epoch == shared_.xport.epoch_.load(std::memory_order_acquire) &&
                       consumed >= last->rateHandDevice && clock.scalar == rate &&
                       clock.target == rate && clock.rampAt >= clock.rampFrames &&
                       clock.waitFrames == 0 &&
                       std::none_of(last->scalarHistory.begin(), last->scalarHistory.end(),
                                    [&](const auto& edit) { return edit.device >= consumed; });
    return !rests;
}

bool Engine::Impl::settledAtRecorded() const {
    const detail::Plan* last = control().plans_.empty() ? nullptr : control().plans_.back().get();
    return last && last->rateEnabled && !last->readsRecorded && !last->syncRate &&
           last->timelines[0]->points().empty() && last->couldReadRecorded(last->requestedScalar) &&
           !glides();
}

bool Engine::Impl::keepsStretch() const {
    // A preserve-pitch plan compiled at exactly 1.0 reads tape (exact at
    // unity: plan_compile.cpp), right only where the rate rests at 1.0.
    // Playing on from a plan reading by stretch with 1.0 asked of it (a
    // knob's move: applyScalarRate), it keeps stretch until it rests there.
    // The converters then carry on (configureRateTransition)
    // and the glide, its launches and later knob moves play on them; a
    // compile at rest switches to tape.
    const detail::Plan* last = control().plans_.empty() ? nullptr : control().plans_.back().get();
    return last && last->rateStretch && last->requestedScalar == 1 && glides();
}

bool Engine::Impl::heldForMedia() const {
    return !control().plans_.empty() && control().plans_.back()->awaitsMedia &&
           shared_.xport.wantPlaying_.load(std::memory_order_acquire);
}

Result<std::unique_ptr<detail::Plan>> Engine::Impl::buildPlan(
    const model::Session& session, const std::filesystem::path& projectDir,
    const std::vector<model::Id>& keepLive, bool keepStretch) {
    // External sync input compiles the sync plan; anticipative engines
    // run it all live (a callback-only engine already does), and the rate
    // path is on when a chase can change the rate.
    const detail::SyncOverrides overrides{control().syncScale_, start_.options_.anticipative,
                                          control().syncConfig_.chases()};
    auto compiled = detail::compile(
        session, plugins_, 0.0,
        start_.options_.anticipative
            ? std::max(start_.options_.renderBlock, start_.config_.blockSize)
            : start_.config_.blockSize,
        start_.config_.sampleRate,  // the device's rate, whatever the project's
        &keepLive, control().recordingMasters_,
        control().syncConfig_.listens() ? &overrides : nullptr, control().replacedItems_);
    if (!compiled) return std::move(compiled).error();
    auto built = std::make_unique<detail::Plan>(std::move(*compiled));
    built->projectDir = projectDir;
    built->media = &media_;
    built->diskMiss = detail::Miss::Silence;  // its executors never wait
    built->rateBackendLatency = control().device_.outputLatency;
    built->rateEnabled |= shared_.rate.rateScheduling_.load(std::memory_order_acquire);
    if (keepStretch && built->rateEnabled && built->masterPlayrate.preservePitch &&
        built->masterPlayrate.rate == 1 && !built->rateEnvelope.active())
        built->rateStretch = true;  // a glide's converters (keepStretch)
    // Playing on from another rate it glides to its own (configureRateTransition).
    const detail::Plan* last = control().plans_.empty() ? nullptr : control().plans_.back().get();
    built->rateGlides =
        glides() ||
        (last && !control().rateSeekTarget_ &&
         shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
         (last->rateEnvelope.active() ||
          (last->rateEnabled ? last->requestedScalar : 1.) != built->masterPlayrate.rate));
    built->buffers = control().bufferPool_.get();
    built->gestureHolds = true;  // The hand holds its lanes
    auto sources = media_.planSources(session, projectDir, start_.config_.sampleRate);
    if (!sources) return sources.error();
    built->preparedSources = *sources;
    built->awaitsMedia = (*sources)->pending;
    nameRecorded(*built);
    // An edit's patch may have made one ask for a restart.
    for (const auto& e : session.fx)
        if (plugins_.restarting(e.id)) leaveLive(*plugins_.find(e.id));
    SUPPLE_TRY(detail::prepare(*built, session));
    return built;
}

void Engine::Impl::nameRecorded(detail::Plan& plan) const {
    const auto& tracks = control().recordedTracks_;
    for (detail::Node& n : plan.nodes) {
        // The others keep theirs too: the next recording may begin on this plan, while one made
        // for it still waits for its audio.
        n.recordedAs = n.id;
        if (!tracks) continue;
        for (const RecordedTrack& track : *tracks) {
            if (track.now == n.id) {
                n.recordedAs = track.then;
                break;
            }
            if (track.then == n.id) n.recordedAs.reset();
        }
    }
}

bool Engine::Impl::restartChanged(const detail::Plan& plan) {
    // What an instance is activated with it cannot change while it processes,
    // or is about to where it was left off: it gets a fresh one. That is the rate and the block,
    // which oversampling multiplies, and a key connected or disconnected, for a VST3 (its auxiliary
    // bus) and a CLAP plug-in with port activation (ADR-0020). Other CLAP plug-ins hear the key or
    // silence as is.
    bool changed = false;
    for (const detail::Node& n : plan.nodes)
        detail::forEachStage(n, [&](const detail::Stage& st) {
            if (!st.instance || !st.instance->busy()) return;
            const host::Instance& in = *st.instance;
            const auto os = static_cast<std::uint32_t>(st.os);
            if (in.sampleRate() != plan.rate * os || in.maxFrames() < plan.block * os ||
                (in.sidechainChannels() && in.followsKeyActivation() &&
                 in.sidechainActive() != st.keyed)) {
                plugins_.renew(st.fx);
                changed = true;
            }
        });
    return changed;
}

void Engine::Impl::connectMidiPorts(detail::Plan& plan, const model::Session& session) {
    if (std::any_of(plan.nodes.begin(), plan.nodes.end(),
                    [](const detail::Node& n) { return n.midiIn.has_value() || n.rack; })) {
        const std::vector<std::string> ports = control().backend_->midi().inputs().names;
        const std::vector<std::string> named = midiPortNames(session, false);
        for (detail::Node& n : plan.nodes) {
            if (n.midiIn) n.midiIn->ports = midiInputPorts(ports, n.midiIn->device, named);
            if (n.rack)  // Notes modules playing a device (ADR-0062)
                for (detail::NotesFeed& feed : n.rack->notes) {
                    if (feed.device) feed.ports = midiInputPorts(ports, *feed.device, named);
                    if (feed.sourceDevice)
                        feed.sourcePorts = midiInputPorts(ports, *feed.sourceDevice, named);
                }
        }
    }
}

void Engine::Impl::giveRings(detail::Plan& plan) {
    if (start_.options_.anticipative) {
        const auto quantum = plan.rateEnabled ? 64u : start_.options_.renderBlock;
        // Every ring keeps the room start() fixed (roomFrames_) in whole
        // chunks: the render-ahead time at up to 192 kHz, the slack for short
        // chunks at lower rates (no chunk crosses a loop wrap, so a loop
        // shorter than a chunk fills a ring with chunks that short, and a
        // ring sized to the lead at the device's rate would fill first), and
        // the horizon of a large device period. Frontier and record rings come
        // from retired plans when their shape fits, so their size costs only
        // when one is first built.
        const auto chunks = ringChunks(quantum);
        recycleRings(oldestInUse());
        if (plan.anyLive) {
            plan.split = true;
            for (std::size_t i = 0; i < plan.frontier.size(); ++i)
                plan.frontierRings.push_back(takeRing(chunks, quantum));
        } else if (plan.rateEnabled) {
            plan.rateOutput =
                std::make_unique<detail::ChunkRing>(chunks, quantum, true, start_.deviceOutputs_);
        }
        // A recorded master the renderer runs reaches the callback through a
        // record ring (ADR-0056).
        for (detail::RecordTap& tap : plan.recordTaps)
            if (!plan.split || !plan.nodes[tap.node].live) {
                tap.ring = static_cast<int>(plan.recordRings.size());
                plan.recordRings.push_back(takeRing(chunks, quantum));
            }
    }
    // What the recorder takes for each recorded master: the node the callback
    // runs, or what it pulled from the master's record ring.
    for (detail::RecordTap& tap : plan.recordTaps) {
        const detail::Node& master = plan.nodes[tap.node];
        if (!master.recordedAs) continue;
        const detail::Stereo& from = tap.ring >= 0 ? tap.pulled : detail::recordSignal(master);
        plan.processedInputs.push_back({*master.recordedAs, {from.l.data(), from.r.data()}, 0});
    }
}

Result<std::optional<double>> Engine::Impl::prepareRate(detail::Plan& plan) {
    const auto seeks = shared_.xport.seekSeq_.load(std::memory_order_relaxed);
    plan.seekSequence = seeks + (control().rateSeekTarget_ ? 1 : 0);
    if (!plan.rateEnabled) return std::optional<double>{};
    if ((start_.options_.anticipative ? shared_.handoff.ratePlanRequests_.free()
                                      : shared_.handoff.planHandoffs_.free()) == 0)
        return Error("playrate.busy", "too many changes are waiting for the audio device", {},
                     "let playback catch up and try again; if the device has stopped, "
                     "restart the engine");
    if (control().rateSeekTarget_ || !heldForMedia()) {
        auto prepared = prepareRatePlan(plan);
        if (prepared) return std::optional<double>{};
        if (control().rateSeekTarget_ || (prepared.error().code != "playrate.history" &&
                                          prepared.error().code != "playrate.prepare_late"))
            return std::move(prepared).error();
    }
    // The model edit is valid. Reuse locate's off-callback priming and publish
    // its epoch only once the new source state is ready. (Such a plan comes in at
    // a time, and none passes while playback waits for the media it has.)
    const double seconds = transport().seconds;
    control().rateSeekTarget_ =
        double(time::samplesAt(std::max(0., seconds), start_.config_.sampleRate));
    plan.seekSequence = seeks + 1;
    auto prepared = prepareRatePlan(plan);
    control().rateSeekTarget_.reset();
    if (!prepared) return std::move(prepared).error();
    return std::optional<double>{seconds};
}

std::shared_ptr<const detail::LaunchRetime> Engine::Impl::retimeInPlace(
    const detail::Plan& plan, const model::Session& session, std::optional<double> recoverySeek) {
    const auto& heard = control().compiled_;
    if (!heard || heard->timeMap == session.timeMap || launcher().made() == 0 ||
        control().rateSeekTarget_)  // (loadOnBeats has said it.)
        return nullptr;
    const auto retime = launchRetime(*heard, session, start_.config_.sampleRate);
    retime->before = heard->timeMap;
    retime->begins = recoverySeek.has_value();
    // Where the next block of the first executor to take it begins.
    if (recoverySeek)
        retime->expected = time::samplesAt(*recoverySeek, start_.config_.sampleRate);
    else if (plan.rateEnabled)
        retime->expected = std::llround(plan.timelines[0]->position(plan.rateHandDevice));
    else if (const auto next =
                 launcher().placer().songAt(shared_.xport.epoch_.load(std::memory_order_acquire),
                                            rateFrontier(shared_.xport.epoch_.load())))
        retime->expected = next->anchorSample;
    else
        retime->expected = transport().sample;
    launcher().retimingInPlace(retime);
    launcher().capture().retimingInPlace(heard, retime);
    return retime;
}

void Engine::Impl::publishPlan(std::unique_ptr<detail::Plan> plan, const model::Session& session,
                               std::optional<double> recoverySeek) {
    // Nothing here fails: the plan is the engine's newest, and what the engine
    // says of itself (generation, latencies, warnings) is the plan's.
    plan->generation = ++control().publishedGen_;
    const auto retime = retimeInPlace(*plan, session, recoverySeek);
    plan->retimes = launcher().retimes();
    control().midiSettingsDirty_ = false;
    control().outputLatency_ = static_cast<std::uint32_t>(plan->outputLatency);
    // Audio is heard after the plan's latency and the hardware MIDI lead,
    // which every sending port's clock and MTC follow too (ADR-0070).
    shared_.sync.syncOutputLatency_.store(
        plan->outputLatency + plan->hardwareLead + control().device_.outputLatency,
        std::memory_order_relaxed);
    shared_.sync.syncPlanLatency_.store(plan->outputLatency + plan->hardwareLead,
                                        std::memory_order_relaxed);
    shared_.sync.syncAudioLead_.store(plan->hardwareLead, std::memory_order_relaxed);
    control().warnings_ = plan->warnings;
    for (const detail::OutputTap& o : plan->outputs)
        if (std::max(o.left, o.right) >= static_cast<int>(start_.deviceOutputs_))
            control().warnings_.push_back(
                plan->nodes[o.node].id.str() + " plays to output " +
                std::to_string(std::max(o.left, o.right) + 1) + ", but the device has " +
                std::to_string(start_.deviceOutputs_) +
                " outputs: set its hw_output, or start the engine with more outputs");
    control().warnings_.insert(control().warnings_.end(), control().startWarnings_.begin(),
                               control().startWarnings_.end());
    giveMeterSlots(*plan);
    if (plan->rateEnabled) {
        if (plan->rateSafeDevice != INT64_MIN) {
            shared_.rate.rateSafeStream_.store(
                plan->hand.at + plan->rateSafeDevice - plan->rateHandDevice,
                std::memory_order_release);
            shared_.rate.rateSafeEpoch_.store(plan->hand.epoch, std::memory_order_release);
        }
        shared_.rate.rateScheduling_.store(true, std::memory_order_release);
    }
    // The playing clips this plan lacks fade out from copies (ADR-0097).
    if (!control().plans_.empty()) {
        detail::addRetiring(*plan, *control().plans_.back());
        launcher().giveFeeds(*plan);
    }
    prepareDisk(*plan);
    control().latest_ = std::make_shared<const model::Session>(session);
    control().compiled_ = control().latest_;
    control().rateDeferredFrom_.reset();  // the deferred edit compiled with this one
    control().reloadOwed_ = false;        // and any reload owed meanwhile
    control().prunePending_ = true;
    if (start_.options_.anticipative)
        for (auto* instance : plan->instances)
            instance->setAudioWake(&shared_.rendered.rendererEvent_);
    // Compiled from the session: no curve is stale; seed holds and lane
    // release history from the previous plan before any handoff (ADR-0061).
    const detail::Plan* previousPlan =
        control().plans_.empty() ? nullptr : control().plans_.back().get();
    detail::seedMix(*plan, previousPlan, *control().latest_, control().writeHolds_,
                    control().releasedHolds_);
    control().releasedHolds_.clear();
    control().holdsPending_ = false;
    control().staleCurves_.clear();
    control().levelHolds_.clear();
    if (plan->rateEnabled) {
        // The input can alias the session snapshot replaced above.
        plan->requestedScalar = plan->masterPlayrate.rate;
        plan->scalarHistory.reserve(1024);
        for (std::size_t c = 0; c < plan->timelines.size(); ++c)
            plan->timelines[c]->bindScalarPublication(plan->scalarPublication.get(), c);
        if (start_.options_.anticipative)
            shared_.handoff.ratePlanRequests_.push(plan.get());
        else
            shared_.handoff.planHandoffs_.push(plan.get());
        control().ratePreparedTail_ = plan.get();
    }
    shared_.handoff.latestPlan_.store(plan.get(), std::memory_order_release);
    launcher().voidOldTrajectory(*plan);
    if (retime) launcher().voidMoved(*retime, *plan);
    // The callback's instances: the live nodes', or all of them without the
    // renderer (ADR-0081).
    {
        const auto& callback = start_.options_.anticipative ? plan->liveInstances : plan->instances;
        control().bridgedLive_ =
            std::any_of(callback.begin(), callback.end(),
                        [](const host::Instance* in) { return in->isolated(); });
    }
    if (recoverySeek) relocateTo(*recoverySeek);
    wakeRenderer();
    notifyMain();
    control().plans_.push_back(std::move(plan));
    collectPlans();
    plugins_.setGeneration(control().publishedGen_ + 1);  // later replacements: after this plan
}

void Engine::Impl::prepareDisk(detail::Plan& plan) {
    detail::prepareStreams(plan);
    if (!plan.streams.reader) return;
    if (plan.streams.reader != control().diskReader_) {
        unfollowDisk();
        control().diskReader_ = plan.streams.reader;
        control().diskListener_ = control().diskReader_->onPage([this](bool read) {
            if (start_.options_.anticipative) wakeRenderer();
            if (!read) notifyMain();  // noteDiskFailure()
        });
    }
    // Longer than a disk takes to answer; one that takes longer holds playback
    // up after it.
    constexpr std::chrono::milliseconds kMost{500};
    const auto most =
        shared_.xport.wantPlaying_.load(std::memory_order_acquire) ? kMost : kMost * 0;
    if (plan.rateEnabled) {
        // From its hand on, whose clock and loop are prepared (prepareRate).
        detail::awaitStreams(plan, plan.rateHandDevice, plan.block, nullptr, most);
        return;
    }
    // From where it is heard to where the renderer may take it over.
    TransportState now = transport();
    if (control().rateSeekTarget_)  // it comes with a seek
        now.sample = static_cast<std::int64_t>(*control().rateSeekTarget_);
    if (control().rateLoopTarget_) now.loop = *control().rateLoopTarget_;
    const std::int64_t ahead = start_.options_.anticipative ? start_.aheadFrames_ : 0;
    detail::awaitStreams(plan, now.sample, static_cast<std::uint32_t>(ahead) + 2 * plan.block,
                         &now.loop, most);
}

void Engine::Impl::unfollowDisk() {
    if (control().diskReader_) control().diskReader_->removeOnPage(control().diskListener_);
    control().diskReader_.reset();
}

void Engine::Impl::noteDiskFailure() {
    const detail::DiskStream* failed =
        control().plans_.empty() ? nullptr : detail::failedStream(*control().plans_.back());
    if (failed && !control().diskFailed_) control().diskError_ = failed->failure();
    control().diskFailed_ = failed != nullptr;
}

void Engine::Impl::giveMeterSlots(detail::Plan& p) {
    // Every strip gets its bank slot here, on the main thread, never while an
    // audio side reads it; the lists the executors iterate are built from them.
    if (!shared_.outputs.meters_) return;
    shared_.outputs.meters_->beginPlan();
    for (detail::Node& node : p.nodes) {
        node.meterSlot = shared_.outputs.meters_->slotFor(node.id);
        node.meterGeneration = shared_.outputs.meters_->generationFor(node.meterSlot);
    }
    shared_.outputs.meters_->endPlan();
    p.meterNodes.clear();
    p.rendererMeterNodes.clear();
    p.liveMeterNodes.clear();
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.meterNodes.push_back(i);
    for (std::size_t i : p.rendererNodes)
        if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.rendererMeterNodes.push_back(i);
    for (std::size_t i : p.liveNodes)
        if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.liveMeterNodes.push_back(i);
}

void Engine::Impl::expectPlugins() {
    // Those that a plan on its way gives to the callback: the renderer has let go of them, or does
    // so soon, and what is rendered ahead plays first.
    std::vector<const host::Instance*> expected;
    if (start_.options_.anticipative &&
        shared_.played.reportedPlaying_.load(std::memory_order_acquire)) {
        const auto has = shared_.handoff.callbackGen_.load(std::memory_order_acquire);
        for (const auto& plan : control().plans_)
            if (plan->generation > has)
                expected.insert(expected.end(), plan->liveInstances.begin(),
                                plan->liveInstances.end());
        std::sort(expected.begin(), expected.end());
    }
    for (host::Instance* in : plugins_.instances())
        in->setExpected(std::binary_search(expected.begin(), expected.end(), in));
}

std::uint64_t Engine::Impl::oldestInUse() const {
    const std::uint64_t rendered = shared_.handoff.stoppedGen_.load(std::memory_order_acquire);
    return start_.options_.anticipative
               ? std::min(rendered, shared_.handoff.callbackGen_.load(std::memory_order_acquire))
               : rendered;
}

void Engine::Impl::recycleRings(std::uint64_t oldest) {
    if (control().plans_.empty()) return;
    for (const auto& p : control().plans_) {
        // As collectPlans retires plans: no executor reaches these rings again.
        if (p->generation >= oldest || p.get() == control().plans_.back().get()) continue;
        for (auto* rings : {&p->frontierRings, &p->recordRings})
            for (auto& ring : *rings)
                if (ring) control().ringPool_.push_back(std::move(ring));
    }
    // Keep as many as the plans still in use hold: what edits at this pace
    // have needed at once.
    std::size_t keep = 0;
    for (const auto& p : control().plans_)
        if (p->generation >= oldest || p.get() == control().plans_.back().get())
            keep += p->frontierRings.size() + p->recordRings.size();
    if (control().ringPool_.size() > keep)
        control().ringPool_.erase(
            control().ringPool_.begin(),
            control().ringPool_.begin() +
                static_cast<std::ptrdiff_t>(control().ringPool_.size() - keep));
}

std::unique_ptr<detail::ChunkRing> Engine::Impl::takeRing(std::size_t capacity,
                                                          std::uint32_t frames) {
    for (auto it = control().ringPool_.rbegin(); it != control().ringPool_.rend(); ++it)
        if ((*it)->fits(capacity, frames)) {
            auto ring = std::move(*it);
            control().ringPool_.erase(std::next(it).base());
            ring->restart();
            return ring;
        }
    return std::make_unique<detail::ChunkRing>(capacity, frames);
}

std::uint64_t Engine::Impl::collectPlans() {
    // One reading decides both the rings recycled and the plans freed.
    const std::uint64_t oldest = oldestInUse();
    recycleRings(oldest);
    // The newest plan always stays (an executor may be about to adopt it).
    const auto retired = [&](const auto& p) {
        return p->generation < oldest && p.get() != control().plans_.back().get();
    };
    for (const auto& p : control().plans_) {
        if (retired(p) && start_.options_.anticipative)
            for (auto* instance : p->instances) {
                const bool retained = std::any_of(
                    control().plans_.begin(), control().plans_.end(), [&](const auto& q) {
                        return (q->generation >= oldest ||
                                q.get() == control().plans_.back().get()) &&
                               std::binary_search(q->instances.begin(), q->instances.end(),
                                                  instance);
                    });
                if (!retained) instance->setAudioWake(nullptr);
            }
    }
    // Their buffers serve the next compiles (as their rings, above).
    if (control().bufferPool_) {
        for (const auto& p : control().plans_)
            if (retired(p)) control().bufferPool_->harvest(*p);
        control().bufferPool_->trim();
    }
    std::erase_if(control().plans_, retired);
    if (std::none_of(control().plans_.begin(), control().plans_.end(),
                     [](const auto& p) { return p->hardwareLead; }))
        (void)start_.hardwareMidi_->releaseHistory();
    return oldest;
}

std::optional<RackLatencyInfo> Engine::Impl::rackLatencies(model::Id id,
                                                           std::uint64_t version) const {
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!plan || plan->sessionVersion != version) return {};
    for (const auto& node : plan->nodes)
        if (node.rack && node.rack->rack == id) return node.rack->latencyInfo;
    return {};
}

}  // namespace supple::engine
