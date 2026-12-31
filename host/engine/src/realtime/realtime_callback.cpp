// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The device callback: a cycle of the in-callback executor, or of the live
// region with what the renderer rendered ahead (ADR-0012, ADR-0014).
#include "playback/engine_impl.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "launcher/clip_launch.h"
#include "midi/hardware_midi.h"
#include "playback/meters.h"
#include "playback/plan.h"
#include "playback/plan_carry.h"
#include "playback/plan_process.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"
#include "realtime/deadline_stats.h"
#include "realtime/device_smoothing.h"
#include "realtime/live_workers.h"
#include "realtime/realtime_internal.h"
#include "recording/recorder.h"
#include "supple/diagctx/table.h"
#include "supple/engine/bench_probe.h"
#include "supple/host/bridge_live.h"
#include "supple/host/instance.h"
#include "sync/sync_runtime.h"

namespace supple::engine {

void pushMeters(MeterBank& bank, const detail::Plan& plan, const std::vector<std::size_t>& nodes,
                std::uint64_t epoch, std::int64_t stream, std::uint32_t frames,
                bool renderer) SUPPLE_RT {
    for (std::size_t i : nodes) {
        const detail::Node& node = plan.nodes[i];
        if (node.meterSlot == MeterBank::kNoSlot) continue;
        MeterEntry entry;
        entry.epoch = epoch;
        entry.stream = stream;
        entry.frames = frames;
        entry.slot = node.meterSlot;
        entry.generation = node.meterGeneration;
        for (int c = 0; c < 2; ++c) {
            entry.peak[c] = node.meterPeak[c];
            entry.sumSq[c] = node.meterSumSq[c];
        }
        if (renderer)
            bank.pushRenderer(entry);
        else
            bank.pushCallback(entry);
    }
}

namespace {

// Where the song is over a part of a cycle, and `between` if a playrate may turn in it.
using SongPoints = std::array<detail::SongSpan::Point, 64>;
detail::SongSpan songSpan(const detail::Plan& plan, std::int64_t pos, std::uint32_t frames,
                          bool live, SongPoints& between) SUPPLE_RT {
    const double from = plan.rateSample(pos, live);
    const double to = from + plan.songFrames(pos, frames, live);
    if (!plan.rateEnabled || plan.syncRate) return {from, to, plan.syncRate, {}};
    const auto step = std::max<std::uint32_t>(64, frames / 64 + 1);
    std::size_t n = 0;
    for (std::uint32_t at = step; at < frames && n < between.size(); at += step)
        between[n++] = {at, from + plan.songFrames(pos, at, live)};
    return {from, to, false, std::span(between).first(n)};
}

// Recorded masters the renderer runs: the frames [stream, stream + frames) of
// epoch `e` the callback is playing, from their record rings. Called whenever
// the callback plays, recording or not, so the rings drain.
void pullRecordTaps(detail::Plan& p, std::uint64_t e, std::int64_t stream,
                    std::uint32_t frames) SUPPLE_RT {
    for (detail::RecordTap& tap : p.recordTaps)
        if (tap.ring >= 0)
            p.recordRings[static_cast<std::size_t>(tap.ring)]->pullAt(
                e, stream, tap.pulled.l.data(), tap.pulled.r.data(), frames);
}

void captureRoutedMidi(detail::Recorder& recorder, const detail::Plan& plan,
                       std::uint32_t frames) SUPPLE_RT {
    for (const auto& node : plan.nodes)
        if ((!plan.split || node.live) && node.recordedAs && !node.routedMidi.empty())
            recorder.captureRoutedMidi(*node.recordedAs, node.routedMidi, frames);
}

}  // namespace

namespace {

// What a cycle changed, told to the main thread as it ends; and the cycle's end
// for the hardware MIDI and the recorder.
struct InCycle {
    Engine::Impl& engine;
    std::uint64_t errors, misses, generation, stopped, epoch;
    bool playing;
    float* const* out;
    std::uint32_t frames;
    InCycle(Engine::Impl& e, float* const* output, std::uint32_t count)
        : engine(e),
          errors(e.shared_.counters.processErrors_.load()),
          misses(e.shared_.counters.misses_.load()),
          generation(e.shared_.handoff.callbackGen_.load()),
          stopped(e.shared_.handoff.stoppedGen_.load()),
          epoch(e.shared_.played.rtPosEpoch_.load()),
          playing(e.shared_.played.reportedPlaying_.load()),
          out(output),
          frames(count) {
        e.shared_.recording.cycleSeq_.fetch_add(1);
    }
    ~InCycle() {
        auto& e = engine;
        if (e.start_.hardwareMidi_)
            e.start_.hardwareMidi_->finish(
                out, e.start_.deviceOutputs_, frames,
                frames == 0 ||
                    e.shared_.shutdown.shutdownRequested_.load(std::memory_order_relaxed));
        e.shared_.recording.cycleSeq_.fetch_add(1, std::memory_order_release);
        if (e.outputAlarm_.reached(e.callback().rtEpoch_, e.shared_.played.rtStream_.load()))
            e.notifyMain();
        if (errors != e.shared_.counters.processErrors_.load() ||
            misses != e.shared_.counters.misses_.load() ||
            generation != e.shared_.handoff.callbackGen_.load() ||
            stopped != e.shared_.handoff.stoppedGen_.load() ||
            epoch != e.shared_.played.rtPosEpoch_.load() ||
            playing != e.shared_.played.reportedPlaying_.load())
            e.notifyMain();
    }
};

// Bridged calls on this thread, and on the live helpers serving this
// cycle, wait no later than the cycle's start plus its period or 2 ms,
// whichever is larger. A cycle with a late call ran past its period. The
// period is fixed here, before any bridged call (the final callback below
// stops plug-ins), so before the cycle acquires its plan: in the one cycle
// that first adopts a plan, a callback preempted between here and that
// acquire for longer than the rest of start() and a whole load() may still
// read the requested rate, and that cycle's deadline is off by the
// requested-to-granted ratio. Later cycles read the granted rate.
struct BridgeCycle {
    Engine::Impl& engine;
    std::uint64_t late = host::bridgeLateCalls();
    host::BridgeWaits waits = host::bridgeLiveWaits();
    std::int64_t start = host::steadyNanoseconds();
    std::int64_t period;
    host::LiveBridgeDeadline deadline;
    BridgeCycle(Engine::Impl& e, std::uint32_t count)
        : engine(e),
          period(static_cast<std::int64_t>(count * 1e9 /
                                           e.start_.deviceRate_.load(std::memory_order_relaxed))),
          deadline(start + std::max<std::int64_t>(static_cast<std::int64_t>(
                                                      e.start_.options_.liveBridgeDeadlineMs * 1e6),
                                                  period)) {}
    ~BridgeCycle() {
        const bool lateCall = host::bridgeLateCalls() != late;
        if (lateCall) {
            engine.shared_.counters.bridgeLate_.fetch_add(1, std::memory_order_relaxed);
            engine.notifyMain();
        }
        // Why a cycle with bridged calls ran past its period (ADR-0081
        // diagnostics). The waits are summed over this cycle's threads.
        const host::BridgeWaits now = host::bridgeLiveWaits();
        const bool bridged = now.calls != waits.calls;
        if (!bridged && period == 0) return;  // the final callback is no quantum
        const std::int64_t took = host::steadyNanoseconds() - start;
        // Every quantum against its budget, its frames over the rate.
        if (period > 0) {
            engine.shared_.counters.deadlines_->record(took, period);
            // Auto's evidence (LiveDemand), from the pool this cycle's jobs
            // acquired: published before any callback could use it, and
            // cleared only after the backend stopped every callback.
            if (detail::LiveWorkers* live =
                    engine.shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire))
                live->endCallback(took, period);
        }
        if (!bridged) return;
        std::int64_t longest =
            engine.shared_.counters.longestBridgedCycle_.load(std::memory_order_relaxed);
        while (took > longest &&
               !engine.shared_.counters.longestBridgedCycle_.compare_exchange_weak(
                   longest, took, std::memory_order_relaxed)) {
        }
        if (took <= period) return;
        // The bridge is to blame only when its waits cover the overrun:
        // a call posted after the deadline had passed is late, but the
        // time went before it.
        if (now.waitNs - waits.waitNs < took - period)
            engine.shared_.counters.overrunNotWaiting_.fetch_add(1, std::memory_order_relaxed);
        else if (lateCall)
            engine.shared_.counters.overrunLateWait_.fetch_add(1, std::memory_order_relaxed);
        else
            engine.shared_.counters.overrunSlowBridge_.fetch_add(1, std::memory_order_relaxed);
    }
};

}  // namespace

void Engine::Impl::cycle(const float* const* in, float* const* out,
                         std::uint32_t frames) SUPPLE_RT {
#if SUPPLE_ENGINE_OWNER_CHECKS
    const CycleOwner owner(owners_);  // first, so that it ends last
#endif
#if defined(__linux__)
    // Record the device thread for CPU placement and page fault accounting
    // (deadlineThreads()). pthread_self() only reads thread-local storage.
    if (const auto self = currentThreadHandle();
        shared_.played.callbackThread_.load(std::memory_order_relaxed) != self)
        shared_.played.callbackThread_.store(self, std::memory_order_relaxed);
#endif
    BridgeCycle bridgeCycle(*this, frames);
    // After bridgeCycle, so that the quantum's time includes the hardware
    // MIDI lead's delay and the wakes (~InCycle).
    InCycle inCycle(*this, out, frames);
    callback().catchesUp_ = detail::Plan::kCallbackCatchesUp;
    start_.hardwareMidi_->begin(start_.midiSource_->midi(), frames);
    if (frames == 0) {
        finalCallback();
        return;
    }
    callback().deviceMidi_ = start_.hardwareMidi_->input(
        start_.midiSource_->midi().input(),
        shared_.handoff.latestPlan_.load(std::memory_order_acquire), callback().held_);
    callback().deviceMidiHeld_ = 0;
    if (detail::Recorder* recorder = shared_.recording.recorder_.load())
        recorder->await(callback().syncDevice_);
    pushControlMidi();
    // External sync: the runtime the main thread published, and the transport
    // as the previous cycle left it.
    if (auto* next = shared_.sync.syncNext_.load(std::memory_order_acquire);
        next != callback().syncRt_) {
        sayFarewell();  // the old runtime stops its slaves before it is dropped
        callback().syncRt_ = next;
        shared_.sync.syncAdopted_.store(next, std::memory_order_release);
    }
    if (shared_.sync.syncFarewell_.load(std::memory_order_acquire)) {  // the engine stops
        sayFarewell();
        shared_.sync.syncFarewell_.store(false, std::memory_order_relaxed);
        shared_.sync.syncFarewells_.fetch_add(1, std::memory_order_release);
    }
    const double timelineBefore = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
    const std::int64_t streamBefore = shared_.played.rtStream_.load(std::memory_order_relaxed);
    const auto epochBefore = shared_.played.timelineEpoch_.load(std::memory_order_acquire);
    cycleTransport(in, out, frames);
    // After the project's output, before LTC (runSync) and the hardware
    // MIDI lead's delay (~InCycle), which apply to every channel.
    const bool audible = start_.deviceOutputs_ >= 2 &&
                         !shared_.shutdown.shutdownRequested_.load(std::memory_order_acquire);
    if (audition_.mix(beside(out), frames, start_.deviceRate_.load(std::memory_order_relaxed),
                      audible))
        notifyMain();
    runSync(in, out, frames, timelineBefore, streamBefore, epochBefore, callback().syncPlayed_);
    hearPlayer(frames);
    callback().syncDevice_ += frames;
    // The last line, after the audition and LTC and before the hardware MIDI
    // lead's delay (~InCycle): a NaN or infinity reaches neither the device
    // nor that delay's history.
    if (const auto n = detail::scrubNonFinite(out, start_.deviceOutputs_, frames))
        shared_.counters.deadlines_->scrubbed(n);
}

void Engine::Impl::letGo(ExecutorState& x, const std::vector<rack::Instance*>* modules) SUPPLE_RT {
    detail::adoptRackModules(modules, nullptr, &x.processing_);
    for (host::Instance* inst : x.processing_) {
        inst->stopProcessing();
        inst->setOwner(nullptr);
    }
    x.processing_.clear();
}

void Engine::Impl::finalCallback() SUPPLE_RT {
    // Stops every plug-in still held. Anticipative, the renderer stopped its
    // share as it ended; the live share is this thread's.
    ExecutorState& lx = exec(Executor::Live);
    letGo(lx, lx.plan_ ? &lx.plan_->liveModules : nullptr);
    sayFarewell();  // if no running cycle sent it
    shared_.sync.syncFarewell_.store(false, std::memory_order_relaxed);
    // The executor of every node or the rendered ones: in-callback, the
    // callback's, whatever it still holds, shut down or not. Anticipative, the
    // renderer's, which stopped it as it ended (shutDown_), so only a renderer
    // that never ran leaves any; it has joined by now (stop()).
    const bool shutDown = shared_.shutdown.shutDown_.load();
    ExecutorState& whole =
        exec(start_.options_.anticipative ? Executor::Renderer : Executor::Callback);
    if (!start_.options_.anticipative)
        letGo(whole, whole.plan_ ? &whole.plan_->modules : nullptr);
    else if (!shutDown)
        letGo(whole, nullptr);
    if (shutDown) return;
    whole.playing_ = false;
    shared_.shutdown.shutDown_.store(true);
}

void Engine::Impl::cycleTransport(const float* const* in, float* const* out,
                                  std::uint32_t frames) SUPPLE_RT {
    // A concurrent write leaves this cycle on the last complete request.
    auto& xport = callback().xport_;
    if (shared_.xport.xportSeq_.load(std::memory_order_acquire) != xport.sequence)
        readTransport(xport, kAudioTransportTries);
    if (xport.countSeq != callback().countSeen_) {
        callback().countSeen_ = xport.countSeq;
        callback().countLeft_ = xport.countFrames;
        callback().countPos_ = 0;
    }
    shared_.count.counting_.store(callback().countLeft_ > 0, std::memory_order_relaxed);
    shared_.count.countTaken_.store(callback().countSeen_, std::memory_order_release);
    if (callback().countLeft_ > 0) {
        // The count holds the transport for its part of this cycle (heard as
        // stopped, plus the clicks); the rest of the cycle plays.
        const auto k =
            static_cast<std::uint32_t>(std::min<std::int64_t>(callback().countLeft_, frames));
        callback().countHold_ = true;
        cycleBody(in, out, k, 0);
        callback().countHold_ = false;
        const detail::Plan* plan =
            exec(start_.options_.anticipative ? Executor::Live : Executor::Callback).plan_;
        metronome_.count(beside(out), k, callback().countPos_, xport.countBeat, xport.countBar,
                         start_.deviceRate_.load(std::memory_order_relaxed),
                         plan ? plan->outputLatency : 0);
        callback().countPos_ += k;
        callback().countLeft_ -= k;
        if (k < frames) {
            std::array<const float*, model::kMaxDeviceInputs> inAt{};
            for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
                inAt[c] = in && in[c] ? in[c] + k : nullptr;
            const auto outAt = advanced(out, k);
            cycleBody(in ? inAt.data() : nullptr, outAt.data(), frames - k, k);
        }
        shared_.count.counting_.store(callback().countLeft_ > 0, std::memory_order_relaxed);
        return;
    }
    cycleBody(in, out, frames, 0);
}

// Each callback's device control messages, once, for MIDI learn.
void Engine::Impl::pushControlMidi() SUPPLE_RT {
    if (!start_.midiSource_) return;
    bool changed = false;
    for (const MidiInputEvent& e : callback().deviceMidi_) {
        if (e.size == 0 || e.letsGo || !isControlMidi(e.bytes[0])) continue;
        changed = true;
        ControlMidiEvent c;
        c.port = e.port;
        c.bytes[0] = e.bytes[0];
        c.bytes[1] = e.size > 1 ? e.bytes[1] : 0;
        c.bytes[2] = e.size > 2 ? e.bytes[2] : 0;
        if (!shared_.outputs.controlMidi_->push(c))
            shared_.outputs.controlDrops_.fetch_add(1, std::memory_order_relaxed);
    }
    if (changed) notifyMain();
}

void Engine::Impl::takeControlMidi(std::vector<ControlMidiEvent>& out) {
    ControlMidiEvent e;
    while (shared_.outputs.controlMidi_->pop(e)) out.push_back(e);
}

void Engine::Impl::cycleBody(const float* const* in, float* const* out, std::uint32_t frames,
                             std::uint32_t midiBase) SUPPLE_RT {
    if (start_.ring_) {  // anticipative: the renderer has done most of the work
        anticipativeCycle(in, out, frames, midiBase);
        wakeRendererConsumed();
    } else {
        callbackCycle(in, out, frames, midiBase);
    }
    shared_.played.cycles_.fetch_add(1, std::memory_order_release);
}

void Engine::Impl::callbackCycle(const float* const* in, float* const* out, std::uint32_t cycle,
                                 std::uint32_t midiBase) SUPPLE_RT {
    ExecutorState& cx = exec(Executor::Callback);  // every node
    if (shared_.shutdown.shutdownRequested_.load(std::memory_order_acquire)) {
        // Stopping: this executor starts no plug-in again, neither a refused
        // one's retry nor a newer plan's, which the final callback and stop()
        // would then leave processing with no owner, so that the pool's next
        // engine could never claim it.
        if (!shared_.shutdown.shutDown_.load()) {
            letGo(cx, cx.plan_ ? &cx.plan_->modules : nullptr);
            cx.playing_ = false;
            shared_.shutdown.shutDown_.store(true);
        }
        silence(out, 0, cycle);
        shared_.played.reportedPlaying_.store(false);
        return;
    }
    takeLoop(cx);
    std::uint32_t frames = cycle;
    detail::Plan* plan = nextPlan(frames);
    if (plan != cx.plan_)
        adopt(cx, plan,
              {.executor = Executor::Callback,
               .epoch = callback().rtEpoch_,
               .stream = shared_.played.rtStream_.load(std::memory_order_relaxed)});
    // Where the song jumps to is the next plan's to say: while that one waits, the song stands
    // where it is and what it played ends there, and the epoch with the jump waits as well.
    const bool stands = callback().fadesFirst_;
    if (stands)
        frames = std::min(frames, callback().smoother_->endsIn(
                                      start_.deviceRate_.load(std::memory_order_relaxed)));
    const bool newEpoch = !stands && callback().xport_.epoch != callback().rtEpoch_;
    if (newEpoch) {
        enterEpoch(cx);
        takeLoop(cx);  // one asked for since that epoch began
    }
    if (const bool want = wantNow() && !stands; want != cx.playing_) {
        // A pause always resets at the epoch boundary. Only starting a
        // count-in during playback can stop this executor without one, or a jump that waits.
        if (stands) {
            const Cut cut = cutFor(plan, false);
            if (cut == Cut::RingOn) detail::endSong(*plan, NodeClass::All);
            relocateOwn(cx, NodeClass::All, cut);
        } else if (!newEpoch && callback().countHold_) {
            const Cut cut = plan ? cutFor(plan, false) : Cut::Hard;
            if (cut == Cut::RingOn) detail::endSong(*plan, NodeClass::All);
            resetOwned(cx, NodeClass::All, cut);
            cx.rangOn_ = cut == Cut::RingOn;
        }
        transition(cx, want);
    }
    if (plan) {
        startFree(cx.processing_, &plan->instances, &cx.processing_);  // any refused, retried
        giveDeviceInput(*plan, in, midiBase);
    }
    // A callback longer than the plan's block does not fit its buffers: it
    // plays silent, counted apart from process errors.
    const bool fits = !plan || frames <= plan->block;
    if (!fits) shared_.counters.deadlines_->oversize();
    if (plan && fits && !cx.playing_)
        runStopped(cx, out, frames, midiBase);
    else if (!plan || !fits || !playBlocks(cx, in, out, frames, midiBase)) {
        silence(out, 0, frames);
        smoothDrop();
    }
    if (!stands) {
        shared_.played.reportedPos_.store(cx.pos_);
        shared_.played.reportedPlaying_.store(cx.playing_);
    }
    if (frames == cycle) return;
    // The next queued plan takes over inside this cycle.
    std::array<const float*, model::kMaxDeviceInputs> input{};
    for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < input.size(); ++c)
        input[c] = in && in[c] ? in[c] + frames : nullptr;
    const auto rest = advanced(out, frames);
    callbackCycle(in ? input.data() : nullptr, rest.data(), cycle - frames, midiBase + frames);
}

detail::Plan* Engine::Impl::nextPlan(std::uint32_t& frames) SUPPLE_RT {
    detail::Plan* plan = exec(Executor::Callback).plan_;
    const auto epoch = callback().xport_.epoch;
    const bool jumps = epoch != callback().rtEpoch_;
    const std::int64_t onTheWay = plan && !wantNow() ? plan->latest : 0;
    callback().fadesFirst_ = false;
    if (!shared_.rate.rateScheduling_.load(std::memory_order_acquire)) {
        detail::Plan* latest = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        if (!latest || callback().xport_.seekSeq < latest->seekSequence) return plan;
        if (!fadesFirst(plan, *latest, jumps, onTheWay)) return latest;
        // (In another tempo the song is elsewhere at the same second.)
        callback().fadesFirst_ = jumps && wantNow() && latest->seekSequence > plan->seekSequence &&
                                 latest->timeMap != plan->timeMap;
        return plan;
    }
    bool taken = false;
    for (detail::Plan* candidate = nullptr; shared_.handoff.planHandoffs_.peek(candidate);) {
        if (candidate->handEpoch < epoch) {
            missedEpoch(*candidate);
            shared_.handoff.planHandoffs_.consume();
            continue;
        }
        if (candidate->handEpoch > epoch) break;
        const auto stream = playedStream(epoch);
        const bool immediate = !wantNow() || candidate->rateSeekSequence != 0;
        if (!immediate && candidate->handAt > stream) {
            // Also the one after a plan that is taken here: edits made at once are prepared for
            // places closer to each other than a cycle is long.
            frames = static_cast<std::uint32_t>(
                std::min<std::int64_t>(frames, candidate->handAt - stream));
            break;
        }
        if (taken) break;
        // Its timelines wrap by the loop asked for before it was published: the
        // next cycle takes that one first.
        if (candidate->rateEnabled && shared_.xport.loop_.request.load(std::memory_order_relaxed) !=
                                          callback().xport_.loopSeq)
            break;
        if (immediate && fadesFirst(plan, *candidate, jumps, onTheWay)) {
            callback().fadesFirst_ = jumps && wantNow();
            break;
        }
        // Each trajectory is prepared against the preceding queued plan; never
        // skip a ready plan and its source transition.
        shared_.handoff.planHandoffs_.consume();
        plan = candidate;
        taken = true;
    }
    return plan;
}

void Engine::Impl::enterEpoch(ExecutorState& cx) SUPPLE_RT {
    // A seek goes to its sample; an epoch without one (a pause, relocateLoop)
    // starts afresh where it is, as the anticipative engine's executors start
    // every epoch (the renderer's relocate, liveRender) and as its replay does:
    // the racks restart their modules and the modulation its run, held voices
    // end, a live Notes feed's gate starts over.
    const TransportSnapshot& xport = callback().xport_;
    metronome_.restart(xport.seekSeq != cx.seekSeen_);
    smoothCut();  // what it plays next does not continue what it played
    // Where the epoch it leaves stopped being heard: everything it processed
    // there was handed to the device. It runs every node, so it leaves for both
    // classes.
    leaveEpoch(cx, xport,
               {.executor = Executor::Callback,
                .left = callback().rtEpoch_,
                .heard = playedStream(callback().rtEpoch_),
                .heardAt = cx.pos_});
}

void Engine::Impl::giveDeviceInput(detail::Plan& plan, const float* const* in,
                                   std::uint32_t midiBase) SUPPLE_RT {
    plan.deviceIn = in;
    plan.deviceInChannels = start_.deviceInputs_;
    plan.deviceRecording = shared_.recording.recorder_.load() != nullptr;
    plan.deviceMidi = callback().deviceMidi_;
    plan.deviceMidiOffset = midiBase;
}

void Engine::Impl::runStopped(ExecutorState& cx, float* const* out, std::uint32_t frames,
                              std::uint32_t midiBase) SUPPLE_RT {
    // Plug-ins keep running (monitored input is heard, editors answer, a
    // sampler loads what its editor picked: it does so only in process()),
    // nothing plays.
    detail::Plan& plan = *cx.plan_;
    // What plays from here is asked for, so that a start finds it.
    (void)detail::streamsReady(plan, cx.pos_, frames, NodeClass::All, &callback().loopC_);
    const detail::CutWindow* cut = prepareCut(plan, frames, 0, 0);  // no program plays
    const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
    if (detail::processCallbackBlock(
            shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), plan, cx.pos_,
            frames, false, false, &cx.processing_)) {
        const auto stream = shared_.played.rtStream_.load(std::memory_order_relaxed);
        start_.hardwareMidi_->collect(plan, cx.pos_, frames, midiBase, false, callback().rtEpoch_);
        publishPluginOutputs(plan, Side::Callback,
                             {callback().rtEpoch_, cx.pos_, stream, patchSequence, false});
        writeDevice(plan, out, 0, frames);
        smoothDevice(&plan, out, 0, frames, 0, cut);
        // Monitored input is heard as it is produced: there is no play position
        // ahead of it to wait for.
        if (shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, plan, plan.meterNodes, callback().rtEpoch_, stream,
                       frames, false);
    } else {
        shared_.counters.processErrors_.fetch_add(1);
        silence(out, 0, frames);
        smoothDrop();
    }
    releaseQuarantined(cx);
}

bool Engine::Impl::playBlocks(ExecutorState& cx, const float* const* in, float* const* out,
                              std::uint32_t frames, std::uint32_t midiBase) SUPPLE_RT {
    detail::Plan& plan = *cx.plan_;
    const LoopRange& loop = callback().loopC_;
    std::array<const float*, model::kMaxDeviceInputs> inAt{};
    // The frames it has played in rtEpoch_. It is the only writer here, so a
    // plain local then one store.
    const std::int64_t played = shared_.played.rtStream_.load(std::memory_order_relaxed);
    std::int64_t stream = played;
    bool ok = true;
    for (std::uint32_t done = 0; done < frames;) {
        std::uint32_t k = detail::rateUntil(plan, cx.pos_, frames - done, loop,
                                            NodeClass::All);  // split at a loop wrap
        k = shared_.launch.switchesAt(plan, NodeClass::All, callback().rtEpoch_, stream, k,
                                      Side::Callback);  // and at a launch
        if (!detail::streamsReady(plan, cx.pos_, k, NodeClass::All, &loop)) {
            // The disk has not brought what plays here: silence, and time holds.
            const std::uint32_t rest = frames - done;
            silence(out, done, rest);
            smoothDevice(&plan, out, done, rest, 0, prepareCut(plan, rest, 0, 0));
            if (stream > 0) countDiskHold(rest);
            break;
        }
        for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
            inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const float* const* ins = in ? inAt.data() : nullptr;
        plan.deviceIn = ins;  // monitored input for this part of the cycle
        plan.deviceMidiOffset = midiBase + done;
        const detail::CutWindow* cut = prepareCut(plan, k, k, k);
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        ok = detail::processCallbackBlock(
            shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), plan, cx.pos_, k,
            true, false, &cx.processing_, &loop, &callback().catchesUp_);
        if (!ok) break;
        start_.hardwareMidi_->collect(plan, cx.pos_, k, midiBase + done, true, callback().rtEpoch_);
        publishPluginOutputs(plan, Side::Callback,
                             {callback().rtEpoch_, cx.pos_, stream, patchSequence});
        writeDevice(plan, out, done, k);
        smoothDevice(&plan, out, done, k, k, cut);  // before the clicks
        metronome_.play(plan, callback().wrapLoop_, false, beside(out).from(done), cx.pos_, k);
        record(plan, ins, midiBase + done, k, cx.pos_, false);
        // No anticipation here, so the callback renders and plays in step; its
        // own stream is the position a reader aligns to.
        if (shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, plan, plan.meterNodes, callback().rtEpoch_, stream,
                       k, false);
        stream += k;
        const std::int64_t to = cx.pos_ + k;
        cx.pos_ = advance(plan, loop, cx.pos_, k, NodeClass::All);
        if (cx.pos_ != to || plan.rateEnabled) noteWrap(cx, stream);
        done += k;
    }
    if (!ok) shared_.counters.processErrors_.fetch_add(1);
    releaseQuarantined(cx);
    if (!ok) return false;
    // (Held at an epoch's start, there is nothing to say of it yet.)
    if (stream != played || frames == 0) publishPlayed(plan, cx.pos_, stream, false);
    return true;
}

void Engine::Impl::countMiss() SUPPLE_RT {
    // A renderer that waited for the disk renders a pre-roll's worth again before
    // the gap ends: all of that gap is the disk's.
    if (shared_.rendered.rendererDiskHeld_.load(std::memory_order_acquire))
        callback().diskGap_ = true;
    auto& counters = shared_.counters;
    (callback().diskGap_ ? counters.diskMisses_ : counters.misses_)
        .fetch_add(1, std::memory_order_relaxed);
}

void Engine::Impl::countDiskHold(std::uint32_t frames) SUPPLE_RT {
    shared_.counters.diskMisses_.fetch_add(1, std::memory_order_relaxed);
    if (detail::Recorder* recorder = shared_.recording.recorder_.load()) recorder->lose(frames);
}

void Engine::Impl::record(const detail::Plan& plan, const float* const* in, std::uint32_t midiAt,
                          std::uint32_t k, std::int64_t pos, bool live) SUPPLE_RT {
    detail::Recorder* recorder = shared_.recording.recorder_.load();
    if (!recorder) return;
    recorder->setLoop(callback().loopC_);
    const bool first = !recorder->started();
    SongPoints between;
    recorder->capture(in, start_.deviceInputs_, k, songSpan(plan, pos, k, live, between),
                      plan.processedInputs);
    recordMidi(*recorder, first, midiAt, k);
    captureRoutedMidi(*recorder, plan, k);
}

void Engine::Impl::hearPlayer(std::uint32_t until) SUPPLE_RT {
    auto& c = callback();
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    for (; c.deviceMidiHeld_ < c.deviceMidi_.size(); ++c.deviceMidiHeld_) {
        const MidiInputEvent& e = c.deviceMidi_[c.deviceMidiHeld_];
        if (e.frame >= until) break;
        c.held_.hear(e, c.syncDevice_ + e.frame, rate);
    }
}

void Engine::Impl::recordMidi(detail::Recorder& recorder, bool first, std::uint32_t midiAt,
                              std::uint32_t frames) SUPPLE_RT {
    if (first) {
        hearPlayer(midiAt);
        recorder.takeOver(callback().held_, callback().syncDevice_ + midiAt);
    }
    recorder.captureMidi(callback().deviceMidi_, midiAt, frames);
}

std::int64_t Engine::Impl::advance(detail::Plan& plan, const LoopRange& loop, std::int64_t pos,
                                   std::uint32_t k, NodeClass cls) SUPPLE_RT {
    return detail::passOn(plan, loop, pos, k, cls);
}

double Engine::Impl::playedRate(const detail::Plan& plan, std::int64_t pos,
                                bool live) const SUPPLE_RT {
    if (!plan.rateEnabled) return 1.;
    return plan.timelines[live ? 1 : 0]->rate(pos - 1 - plan.outputLatency -
                                              plan.rateBackendLatency);
}

void Engine::Impl::publishPlayed(detail::Plan& plan, std::int64_t pos, std::int64_t stream,
                                 bool live) SUPPLE_RT {
    publishRateClock(plan, pos, stream, callback().rtEpoch_, live);
    publishPosition(pos, stream, plan.rateSample(pos, live), playedRate(plan, pos, live));
}

void Engine::Impl::publishPosition(std::int64_t pos, std::int64_t stream, double timeline,
                                   double rate) SUPPLE_RT {
    const std::uint64_t epoch = callback().rtEpoch_;
    shared_.played.rtTimeline_.store(timeline, std::memory_order_relaxed);
    shared_.played.effectivePlayrate_.store(rate, std::memory_order_relaxed);
    shared_.played.timelineEpoch_.store(epoch, std::memory_order_release);
    {
        const Shared::Played::PositionWrite write(shared_.played);
        shared_.played.rtPos_.store(pos, std::memory_order_relaxed);
        // Sequentially consistent, for the renderer's and the main thread's wakes
        // at a played frame.
        shared_.played.rtStream_.store(stream);
        shared_.played.rtPosEpoch_.store(epoch);
    }
    // Last: the main thread decides by the position stored above.
    wakeDeferredEdit(epoch, stream);
}

void Engine::Impl::actAsMain(const Shared::TestHooks::Hook& hook) SUPPLE_RT {
    if (!hook.call) return;
#if SUPPLE_ENGINE_OWNER_CHECKS
    // None is inside cycle() for the owner checks meanwhile.
    const std::thread::id self = owners_.cycle.exchange({}, std::memory_order_relaxed);
    hook.call(hook.context);
    owners_.cycle.store(self, std::memory_order_relaxed);
#else
    hook.call(hook.context);
#endif
}

// --- anticipation ----------------------------------------------------------------------------

void Engine::Impl::silence(float* const* out, std::uint32_t offset,
                           std::uint32_t k) const SUPPLE_RT {
    for (std::uint32_t c = 0; c < start_.deviceOutputs_; ++c) std::fill_n(out[c] + offset, k, 0.0f);
}

detail::SideOutput Engine::Impl::beside(float* const* out) const SUPPLE_RT {
    const detail::Plan* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    const auto width = start_.deviceOutputs_;
    return {(plan ? plan->side : detail::SideChannels{}).on(width), out, width};
}

void Engine::Impl::writeDevice(detail::Plan& p, float* const* out, std::uint32_t offset,
                               std::uint32_t k) const SUPPLE_RT {
    detail::writeOutputs(p, out, start_.deviceOutputs_, offset, k);
}

const detail::CutWindow* Engine::Impl::prepareCut(detail::Plan& p, std::uint32_t k,
                                                  std::uint32_t valid,
                                                  std::uint32_t own) SUPPLE_RT {
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    const detail::CutWindow* ahead = callback().smoother_->window(k, valid, p.latest, rate);
    const detail::CutWindow* mine =
        ahead ? &callback().ownFade_->window(k, own, p.latest, rate) : nullptr;
    // What is recorded of it equals the render.
    const bool hold = own > 0 && p.recordsPlayback && p.deviceRecording;
    p.cutAhead = ahead && ahead->fades && !hold ? ahead : nullptr;
    p.cut = mine && mine->fades && !hold ? mine : nullptr;
    return ahead;
}

void Engine::Impl::smoothDevice(const detail::Plan* p, float* const* out, std::uint32_t offset,
                                std::uint32_t k, std::uint32_t valid,
                                const detail::CutWindow* cut) SUPPLE_RT {
    const std::uint64_t monitored = p ? p->monitoredOutputs : 0;
    const std::int64_t late = p ? p->outputLatency : 0;
    if (cut)
        callback().smoother_->apply(out, start_.deviceOutputs_, offset, k, monitored, late, *cut);
    else  // (nothing of the plan runs here that could go on with a fade)
        callback().smoother_->apply(out, start_.deviceOutputs_, offset, k, valid, monitored, late,
                                    start_.deviceRate_.load(std::memory_order_relaxed));
}

void Engine::Impl::smoothOwn(const detail::Plan* p, std::uint32_t k,
                             std::uint32_t valid) SUPPLE_RT {
    callback().ownFade_->pass(k, valid, p ? p->latest : 0,
                              start_.deviceRate_.load(std::memory_order_relaxed));
}

void Engine::Impl::smoothCut() SUPPLE_RT {
    callback().smoother_->cut();
    callback().ownFade_->cut();
}

bool Engine::Impl::fadesFirst(const detail::Plan* now, const detail::Plan& next, bool cut,
                              std::int64_t late) const SUPPLE_RT {
    return now && (now->monitoredOutputs & ~next.monitoredOutputs) != 0 &&
           callback().smoother_->ending(cut, late);
}

void Engine::Impl::smoothDrop() SUPPLE_RT {
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    callback().smoother_->drop(rate);
    callback().ownFade_->drop(rate);
}

std::array<float*, model::kMaxDeviceOutputs> Engine::Impl::advanced(
    float* const* out, std::uint32_t by) const SUPPLE_RT {
    std::array<float*, model::kMaxDeviceOutputs> at{};
    for (std::uint32_t c = 0; c < start_.deviceOutputs_; ++c) at[c] = out[c] + by;
    return at;
}

Engine::Impl::Pulled Engine::Impl::pullAhead(float* const* out, std::uint32_t frames) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    std::int64_t first = kNothingPlayed, firstStream = 0;
    const std::uint64_t e = callback().rtEpoch_;  // anticipativeCycle took it with its loop
    if (start_.options_.benchProbe && callback().rtPrimed_ && wantNow() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == e)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(e));
    detail::ChunkRing& ring =
        lx.plan_ && lx.plan_->rateOutput ? *lx.plan_->rateOutput : *start_.ring_;
    while (const detail::Chunk* c = ring.front()) {  // flushed by a seek or pause
        if (c->epoch >= e) break;
        ring.pop();
        callback().rtOffset_ = 0;
    }
    if (lx.plan_)  // a recorded master's ring flushes with it
        for (const auto& record : lx.plan_->recordRings) record->dropBefore(e);
    // Pre-roll: time holds still. After a miss it holds again until the
    // renderer is a pre-roll ahead (rtReprime_), so that playback does not
    // resume a few frames at a time, and each cycle it holds is a miss too.
    // That hold is bounded (a pre-roll's worth of device frames, then it
    // plays what there is): the renderer may be waiting for what it has
    // rendered to be played.
    const bool reprime = callback().rtPrimed_ && callback().rtReprime_ > 0;
    if ((!callback().rtPrimed_ || reprime) && !primeReady(e, frames)) {
        silence(out, 0, frames);
        if (reprime) {
            callback().rtReprime_ = std::max<std::int64_t>(0, callback().rtReprime_ - frames);
            if (callback().xport_.want) countMiss();  // the play request with this cycle's epoch
        }
        return {kNothingPlayed, 0, 0, false};
    }
    callback().rtReprime_ = 0;
    std::uint32_t done = 0;
    while (done < frames) {
        const detail::Chunk* c = ring.front();
        if (!c || c->epoch != e) break;
        takeLoopMoves();  // the one it may have been rendered under
        bool wrapped = c->start + callback().rtOffset_ != first + done;
        if (done > 0 && lx.plan_ && lx.plan_->rateEnabled) {
            const auto& clock = *lx.plan_->timelines[1];
            wrapped |= clock.cycle(clock.phase(c->start + callback().rtOffset_)) !=
                       clock.cycle(clock.phase(first));
        }
        if (done > 0 && wrapped) {
            // Primed: the cycle's rest after the wrap is not pre-roll again.
            callback().rtPrimed_ = true;
            return {first, done, firstStream, true};
        }
        const std::uint32_t take = std::min(frames - done, c->frames - callback().rtOffset_);
        if (first == kNothingPlayed) {
            first = c->start + callback().rtOffset_;
            firstStream = c->stream + callback().rtOffset_;
        }
        for (std::uint32_t ch = 0; ch < start_.deviceOutputs_; ++ch) {
            if (ch < c->width())
                std::copy_n(c->channel(ch) + callback().rtOffset_, take, out[ch] + done);
            else
                std::fill_n(out[ch] + done, take, 0.0f);
        }
        done += take;
        callback().rtOffset_ += take;
        const auto end = c->start + callback().rtOffset_;
        // Behind a loop's last frame comes its first: who pauses there resumes there. A rate
        // plan's positions run on through its loop.
        const auto pos =
            lx.plan_ && lx.plan_->rateEnabled ? end : callback().loopC_.next(end - take, end);
        const auto stream = c->stream + callback().rtOffset_;
        if (pos != end || (lx.plan_ && lx.plan_->rateEnabled)) noteWrap(lx, stream);
        const double timeline =
            c->timeline.empty() || pos != end ? double(pos) : c->timeline[callback().rtOffset_];
        double rate = c->rates.empty() ? 1. : c->rates[callback().rtOffset_ - 1];
        if (c->stream == 0) callback().rateEpochStart_ = double(c->start);
        if (lx.plan_ && lx.plan_->rateEnabled) {
            detail::prepareRateWindow(*lx.plan_, pos, 1, NodeClass::Live, &callback().loopC_);
            rate = playedRate(*lx.plan_, pos, true);
        }
        if (lx.plan_) publishRateClock(*lx.plan_, pos, stream, e, true);
        if (callback().rtOffset_ == c->frames) {
            ring.pop();
            callback().rtOffset_ = 0;
        }
        // Publish freed slots before consumption, for the renderer arm/recheck
        // handshake. The chunk may be reused as soon as pop returns.
        publishPosition(pos, stream, timeline, rate);
    }
    // Primed first: a cycle that played audio and then ran short is a gap,
    // also the cycle that started the epoch.
    if (done > 0) callback().rtPrimed_ = true;
    if (done < frames) {
        silence(out, done, frames - done);
        if (callback().rtPrimed_ && callback().xport_.want) {
            countMiss();
            callback().rtReprime_ = prerollFrames(frames);  // re-prime before playing on
        }
    } else {
        callback().diskGap_ = false;
    }
    return {first, done, firstStream, false};
}

bool Engine::Impl::primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT {
    const ExecutorState& lx = exec(Executor::Live);
    if (callback().placed_ != epoch) return false;
    if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(epoch) >=
        prerollFrames(frames))
        return true;
    // Or a ring the renderer writes is full: a loop shorter than the rings'
    // chunks fills them before a whole block is rendered (realtime.md),
    // and what they hold is all there is until this callback plays it. The
    // rings' state, not the renderer's wake flag, which each of its passes
    // clears before it looks again: read then, it held a start one more
    // cycle. This callback is their only consumer, so full stays full.
    const auto full = [](const detail::ChunkRing& ring) {
        return ring.write.load(std::memory_order_acquire) -
                   ring.read.load(std::memory_order_relaxed) >
               ring.mask;
    };
    const detail::Plan* p = lx.plan_;
    if (p)
        for (const auto& ring : p->recordRings)
            if (full(*ring)) return true;
    if (p && p->split) {
        for (const auto& ring : p->frontierRings)
            if (full(*ring)) return true;
        return false;
    }
    return full(p && p->rateOutput ? *p->rateOutput : *start_.ring_);
}

std::int64_t Engine::Impl::prerollFrames(std::uint32_t frames) const SUPPLE_RT {
    const std::int64_t want =
        std::max<std::int64_t>({start_.options_.renderBlock, frames,
                                shared_.rendered.primePeriod_.load(std::memory_order_relaxed)});
    return std::min(want, shared_.rendered.primeAhead_.load(std::memory_order_acquire));
}

void Engine::Impl::anticipativeCycle(const float* const* in, float* const* out,
                                     std::uint32_t frames, std::uint32_t midiBase) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    // The epoch cycleTransport read with the play request (a write in
    // progress: the one before, until a later cycle reads it whole).
    if (const TransportSnapshot& xport = callback().xport_; xport.epoch != callback().rtEpoch_) {
        metronome_.restart(std::exchange(callback().clickSeekSeen_, xport.seekSeq) !=
                           xport.seekSeq);
        smoothCut();  // what it plays next does not continue what it played
        // Where the epoch it leaves stopped being heard: what it consumed of
        // it, before it plays anything newer. The live region has no start/stop
        // of its own: it plays on through a start, and a pause's new epoch
        // resets it once, where liveRender relocates it.
        leaveEpoch(lx, xport,
                   {.executor = Executor::Live,
                    .left = callback().rtEpoch_,
                    .heard = playedStream(callback().rtEpoch_)});
    } else if (xport.epoch == callback().rtEpoch_ && xport.startLoopSeq > lx.loopSeen_) {
        playLoop(lx, xport.startLoop, xport.startLoopSeq);  // changed before it played any of it
    }
    std::array<const float*, model::kMaxDeviceInputs> inAt{};
    for (std::uint32_t done = 0; done < frames;) {
        // Before the plans, since the renderer writes it after them (publishPlaced).
        callback().placed_ = shared_.rendered.epochDone_.load(std::memory_order_acquire);
        std::uint32_t k = takeHandoffs(frames - done);
        actAsMain(shared_.testHooks.plansTaken);
        for (std::uint32_t c = 0; c < start_.deviceInputs_; ++c)
            inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const auto outAt = advanced(out, done);
        const float* const* ins = in ? inAt.data() : nullptr;
        if (lx.plan_ && lx.plan_->split) {
            k = liveRender(ins, outAt.data(), k, midiBase + done);
        } else if (callback().countHold_) {  // counting in: the rendered audio waits
            silence(outAt.data(), 0, k);
            smoothDevice(lx.plan_, outAt.data(), 0, k, 0);
            smoothOwn(lx.plan_, k, 0);
        } else {
            k = playRendered(ins, outAt.data(), k, midiBase + done);
        }
        done += k;
    }
}

std::uint32_t Engine::Impl::takeHandoffs(std::uint32_t k) SUPPLE_RT {
    // Adopts every rendered trajectory at its stream boundary. Replacing this
    // queue with a latest pointer would skip an intermediate rate on live
    // sources while its frontier audio was already audible.
    ExecutorState& lx = exec(Executor::Live);
    const std::uint64_t e = callback().rtEpoch_;
    const bool playing = wantNow();
    callback().fadesFirst_ = false;
    takeLoopMoves();
    for (detail::Plan* hand = nullptr; shared_.handoff.planHandoffs_.peek(hand);) {
        takeLoopMoves();  // those the renderer passed on before it
        const bool oldEpoch = hand->handEpoch < e;
        // Unity plans have no epoch-specific prepared source state. A seek/loop
        // between renderer adoption and the first callback must not discard the
        // only graph for live monitoring. Rate plans keep the strict epoch
        // check: their converter state belongs to a seek.
        if (oldEpoch && hand->rateEnabled) {
            // Skipped, never adopted: a node it took into the live region is
            // lost there.
            shared_.launch.ackSkipped(lx.plan_, callback().classBase_, *hand);
            callback().classBase_ = hand;
            missedEpoch(*hand);
            shared_.handoff.planHandoffs_.consume();
            continue;
        }
        if (hand->handEpoch > e) break;
        // (A new epoch that is not placed yet waits with it, liveRender.) What a plug-in still has
        // on its way goes with the plan, where the renderer runs the strip from then on.
        const bool cuts = !playing || (!lx.ready_ && !lx.entered_);
        const std::int64_t onTheWay = lx.plan_ ? lx.plan_->latest : 0;
        callback().fadesFirst_ = cuts && fadesFirst(lx.plan_, *hand, false, playing ? 0 : onTheWay);
        if (callback().fadesFirst_) break;
        const auto here = lx.plan_ && lx.plan_->split && lx.ready_ ? lx.stream_ : playedStream(e);
        if (!oldEpoch && playing && here < hand->handAt)
            return static_cast<std::uint32_t>(std::min<std::int64_t>(k, hand->handAt - here));
        // A start doesn't wait for what is on the way, which ends there.
        if (playing && here == 0 && fadesFirst(lx.plan_, *hand, false, onTheWay))
            callback().smoother_->leave();
        // Exactly at the handoff, playing, in its epoch: the renderer's carried
        // state is the callback's here (adopt()).
        const AdoptArgs args{
            .executor = Executor::Live,
            .epoch = e,
            .stream = here,
            .skipped = callback().classBase_,
            .continuous = !oldEpoch && playing && hand->handContinuable && here == hand->handAt,
        };
        callback().classBase_ = nullptr;
        adopt(lx, hand, args);
        // One that goes on from the renderer is placed at once: another plan may begin at the same
        // frame, and carries on from here what this one has not played yet.
        if (lx.entered_) (void)placeLive(*hand);
        shared_.handoff.planHandoffs_.consume();
        wakeRenderer();
    }
    return k;
}

std::uint32_t Engine::Impl::playRendered(const float* const* in, float* const* out, std::uint32_t k,
                                         std::uint32_t midiAt) SUPPLE_RT {
    detail::Plan* plan = exec(Executor::Live).plan_;
    const std::uint64_t e = callback().rtEpoch_;
    const bool playing = wantNow();
    // Nothing runs here, but the launch queue still hears from the callback:
    // its horizon, and that it has nothing of an applied launch (else the slot
    // would never be free again).
    if (playing && plan)
        (void)shared_.launch.switchesAt(*plan, NodeClass::Live, e, playedStream(e), k,
                                        Side::Callback);
    const Pulled played = pullAhead(out, k);
    if (played.wrapped) k = played.frames;  // the rest continues at the loop start
    // What it played is program audio, the rest pre-roll or a gap.
    smoothDevice(plan, out, 0, k, played.frames);
    smoothOwn(plan, k, played.frames);
    const bool heard = played.first != kNothingPlayed;
    if (heard && plan) {
        metronome_.play(*plan, callback().wrapLoop_, true, beside(out), played.first,
                        played.frames);
        pullRecordTaps(*plan, e, played.stream, played.frames);
    }
    // Only input that went with played audio is recorded; what came during a
    // dropout had no timeline position and counts as lost.
    if (detail::Recorder* r = shared_.recording.recorder_.load(); r && heard) {
        r->setLoop(callback().loopC_);
        const bool first = !r->started();
        SongPoints between;
        if (plan)
            r->capture(in, start_.deviceInputs_, played.frames,
                       songSpan(*plan, played.first, played.frames, true, between),
                       plan->processedInputs);
        else
            r->capture(in, start_.deviceInputs_, played.frames, played.first);
        recordMidi(*r, first, midiAt, played.frames);
        r->lose(k - played.frames);
    } else if (r && playing) {
        r->lose(k);
    }
    return k;
}

std::uint32_t Engine::Impl::liveRender(const float* const* in, float* const* out, std::uint32_t k,
                                       std::uint32_t offset) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    detail::Plan& p = *lx.plan_;
    if (k > p.block) {  // as in the in-callback executor: silent, time holds
        shared_.counters.deadlines_->oversize();
        silence(out, 0, k);
        smoothDrop();
        return k;
    }
    callback().rtReprime_ = 0;  // pullAhead's alone: the split clock never holds for it
    // While the renderer places a seek or pause, process monitored input
    // as on a stopped transport. Hold position and leave playback, capture
    // and clicks idle. An exact handoff must preserve the renderer's state.
    const bool placing = !lx.ready_ && (callback().fadesFirst_ || !placeLive(p));
    if (placing && lx.entered_) {
        silence(out, 0, k);
        smoothDevice(&p, out, 0, k, 0, prepareCut(p, k, 0, 0));
        return k;
    }
    const void* self = &lx.processing_;
    detail::claimRackModules(p.liveModules, self);
    startFree(lx.processing_, &p.liveInstances, self);  // let go by the renderer
    bool playing = wantNow() && !placing;
    p.placing = placing;
    // What is recorded of the live nodes equals the render from here: nothing of
    // what rang on since the last cut.
    if (playing && lx.stream_ == 0 && lx.rangOn_ && recordsPlayback(&p))
        relocateOwn(lx, NodeClass::Live, Cut::Hard);
    if (start_.options_.benchProbe && playing && callback().rtPrimed_ && p.feedsCallback() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == callback().rtEpoch_)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - lx.stream_);
    if (playing) {  // stop at a loop wrap, or a launch
        k = detail::rateUntil(p, lx.pos_, k, callback().loopC_, NodeClass::Live);
        k = shared_.launch.switchesAt(p, NodeClass::Live, callback().rtEpoch_, lx.stream_, k,
                                      Side::Callback);
        if (!detail::streamsReady(p, lx.pos_, k, NodeClass::Live, &callback().loopC_)) {
            // The disk has not brought what the live tracks play here: time holds,
            // as before a start, and the monitored input is heard.
            playing = false;
            if (lx.stream_ > 0) countDiskHold(k);
        }
    } else if (!wantNow()) {  // what plays from here is asked for: a start finds it
        (void)detail::streamsReady(p, lx.pos_, k, NodeClass::Live, &callback().loopC_);
    }
    const std::uint32_t heard = pullFrontier(p, k, playing);
    giveDeviceInput(p, in, offset);
    // Program audio where the transport plays: from the renderer, what the
    // frontier delivered; from the live nodes, always.
    const detail::CutWindow* cut = prepareCut(p, k, playing ? heard : 0, playing ? k : 0);
    const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
    const bool ok = detail::processCallbackBlock(
        shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), p, lx.pos_, k, playing,
        true, self, &callback().loopC_, &callback().catchesUp_);
    if (!ok) {
        shared_.counters.processErrors_.fetch_add(1);
        notifyMain();
    }
    releaseQuarantined(lx);
    releaseLeaving(lx, p, k);
    if (ok) start_.hardwareMidi_->collect(p, lx.pos_, k, offset, playing, callback().rtEpoch_);
    publishPluginOutputs(p, Side::Callback,
                         {callback().rtEpoch_, lx.pos_, lx.stream_, patchSequence, playing});
    // The callback measures the live nodes it just played, at the position it
    // played them from. While the transport is stopped nothing is rendered
    // ahead, so a monitored input is heard as it is produced.
    if (ok && shared_.outputs.meters_ && (playing || !wantNow()))
        pushMeters(*shared_.outputs.meters_, p, p.liveMeterNodes, callback().rtEpoch_, lx.stream_,
                   k, false);
    if (ok) {
        writeDevice(p, out, 0, k);
        smoothDevice(&p, out, 0, k, playing ? heard : 0, cut);
    } else {
        silence(out, 0, k);
        smoothDrop();
    }
    if (playing) {
        metronome_.play(p, callback().wrapLoop_, true, beside(out), lx.pos_, k);
        record(p, in, offset, k, lx.pos_, true);
        const std::int64_t to = lx.pos_ + k;
        lx.pos_ = advance(p, callback().loopC_, lx.pos_, k, NodeClass::Live);
        lx.stream_ += k;
        if (lx.pos_ != to || p.rateEnabled) noteWrap(lx, lx.stream_);
        publishPlayed(p, lx.pos_, lx.stream_, true);
    }
    return k;
}

bool Engine::Impl::placeLive(detail::Plan& p) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    if (callback().placed_ < callback().rtEpoch_) {
        if (!lx.entered_) lx.stream_ = playedStream(callback().rtEpoch_);  // none of it played yet
        return false;
    }
    lx.pos_ = playedPosition(callback().rtEpoch_, shared_.rendered.epochStart_.load());
    lx.stream_ = playedStream(callback().rtEpoch_);
    // The heard clock's count from the epoch's start (publishRateClock, without
    // a playrate): the consumed first chunk sets it too, but may come after
    // this cycle's publish.
    if (lx.stream_ == 0) callback().rateEpochStart_ = double(lx.pos_);
    // The first plan, or a new epoch, starts afresh, but for what rings on; a
    // plan taking over from the renderer mid-epoch continues (adopt()).
    if (lx.entered_) {
        detail::locateClass(p, lx.pos_, true, false);
    } else {
        Cut cut = cutFor(&p, wantNow());
        if (cut == Cut::RingOn && !lx.ringsOn_) cut = Cut::Afresh;
        // Once more, for a strip that somebody is heard through only since the transport moved.
        if (cut == Cut::RingOn) detail::endSong(p, NodeClass::Live);
        relocateOwn(lx, NodeClass::Live, cut);
    }
    lx.ready_ = true;
    lx.entered_ = lx.ringsOn_ = false;
    return true;
}

std::uint32_t Engine::Impl::pullFrontier(detail::Plan& p, std::uint32_t k,
                                         bool& playing) SUPPLE_RT {
    const ExecutorState& lx = exec(Executor::Live);
    const std::uint64_t epoch = callback().rtEpoch_;
    // Pre-roll until a whole render block of the epoch is rendered: time holds
    // still, the monitored input is heard. Its rings let go of older epochs'
    // chunks meanwhile: the renderer may be waiting for that room.
    if (playing && p.feedsCallback() && !callback().rtPrimed_) {
        for (const auto& ring : p.frontierRings) ring->dropBefore(epoch);
        for (const auto& ring : p.recordRings) ring->dropBefore(epoch);
        if (!primeReady(epoch, k)) playing = false;
    }
    const auto pull = [&](detail::ChunkRing& ring, detail::Stereo& into) SUPPLE_RT {
        if (playing) return ring.pullAt(epoch, lx.stream_, into.l.data(), into.r.data(), k);
        into.clear(k);
        return std::uint32_t{0};
    };
    std::uint32_t heard = k;  // the frontier's alone: a record ring's gap is never heard
    for (std::size_t j = 0; j < p.frontier.size(); ++j)
        heard = std::min(heard, pull(*p.frontierRings[j], p.edges[p.frontier[j]].frontierBuf));
    std::uint32_t found = heard;
    for (detail::RecordTap& tap : p.recordTaps)  // recorded masters
        if (tap.ring >= 0)
            found = std::min(found,
                             pull(*p.recordRings[static_cast<std::size_t>(tap.ring)], tap.pulled));
    if (playing && p.feedsCallback()) {
        if (found > 0)
            callback().rtPrimed_ = true;
        else if (!callback().rtPrimed_)
            playing = false;
        if (callback().rtPrimed_ && found < k)
            countMiss();
        else
            callback().diskGap_ = false;
    }
    return heard;
}

}  // namespace supple::engine
