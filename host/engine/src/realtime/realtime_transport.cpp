// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The transport on the main thread (ADR-0014): play, seek, loop, where it is,
// and waiting for the audio side to follow.
#include "playback/engine_impl.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <thread>

#include "playback/plan.h"
#include "supple/base/environment.h"
#include "supple/base/sleep.h"

namespace supple::engine {

template <class F>
void Engine::Impl::publishTransport(F&& change) {
    const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_relaxed);
    shared_.xport.xportSeq_.store(seq + 1, std::memory_order_relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    change();
    shared_.xport.xportSeq_.store(seq + 2, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

template <class F>
void Engine::Impl::writeTransport(F&& change) {
    launcher().capture().relocating();
    publishTransport([&] {
        change();
        shared_.xport.epoch_.fetch_add(
            1, std::memory_order_release);  // anticipative: drop what is rendered
    });
}

Status Engine::Impl::preparePlay() {
    const auto* prepared = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    const bool preparedSeek =
        !control().preparedSeekStale_ && prepared && prepared->rateSeekSequence != 0 &&
        (!prepared->rateStretch || control().preparedSeekLaunches_ == launcher().made()) &&
        prepared->preparedRateBoundary.epoch ==
            shared_.xport.epoch_.load(std::memory_order_acquire) &&
        prepared->rateSeekSequence == shared_.xport.seekSeq_.load(std::memory_order_acquire);
    if (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
        !shared_.rate.rateScheduling_.load(std::memory_order_acquire) || preparedSeek)
        return {};
    SUPPLE_TRY(prepareSeek(transport().seconds));
    // The seek begins a new epoch at the play position: the launches placed
    // while stopped, for the play start, are placed there again before the
    // transport runs (else service would place them once it runs, on the
    // next boundary).
    launcher().placeForPlay(shared_.xport.seekEpoch_.load(std::memory_order_acquire),
                            shared_.xport.seekSample_.load(std::memory_order_acquire));
    return {};
}

void Engine::Impl::play() { startPlay(nullptr); }

void Engine::Impl::playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar) {
    const CountRequest count{.frames = std::max<std::int64_t>(0, frames),
                             .beat = std::max<std::int64_t>(1, beatFrames),
                             .bar = std::max(1, beatsPerBar)};
    startPlay(&count);
}

void Engine::Impl::startPlay(const CountRequest* count) {
    if (const auto ready = preparePlay(); !ready) {
        control().warnings_.push_back(ready.error().toString());
        notifyMain();
        return;
    }
    launcher().capture().place();  // one armed while stopped begins at the play position
    // The play request, with its count, as one transport write in the epoch
    // it plays: the executors take neither without the other.
    publishTransport([&] {
        if (count) {
            shared_.count.countFrames_.store(count->frames, std::memory_order_relaxed);
            shared_.count.countBeat_.store(count->beat, std::memory_order_relaxed);
            shared_.count.countBar_.store(count->bar, std::memory_order_relaxed);
            shared_.count.countSeq_.fetch_add(1, std::memory_order_relaxed);
        }
        shared_.xport.wantPlaying_.store(true, std::memory_order_release);
    });
}

void Engine::Impl::pause() {
    writeTransport([&] {
        // Cancel a count even if play() follows before the next device cycle.
        shared_.count.countFrames_.store(0, std::memory_order_relaxed);
        shared_.count.countSeq_.fetch_add(1, std::memory_order_relaxed);
        shared_.xport.wantPlaying_.store(false, std::memory_order_release);
    });
}

void Engine::Impl::seek(double seconds) {
    auto ready = prepareSeek(seconds);
    if (!ready) {
        control().warnings_.push_back(ready.error().toString());
        notifyMain();
    }
}

Status Engine::Impl::prepareSeek(double seconds) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control().latest_) {
        // The sample the transport lands on (seekSample_ below), as an
        // offline render from these seconds starts on: a fractional frame
        // seeded the rate timeline off its replay.
        control().rateSeekTarget_ =
            double(time::samplesAt(std::max(0., seconds), start_.config_.sampleRate));
        const auto dir = control().plans_.empty() ? std::filesystem::path{}
                                                  : control().plans_.back()->projectDir;
        const auto status = load(*control().latest_, dir);
        control().rateSeekTarget_.reset();
        if (!status) return status;
        control().preparedSeekStale_ = false;
    }
    relocateTo(seconds);
    return {};
}

void Engine::Impl::relocateTo(double seconds) {
    const std::int64_t sample = time::samplesAt(std::max(0., seconds), start_.config_.sampleRate);
    // Launches waiting in the epoch this ends are placed in the one it begins
    // before any executor runs that.
    launcher().placeForRelocation(shared_.xport.epoch_.load(std::memory_order_acquire) + 1, sample);
    writeTransport([&] {
        shared_.xport.seekSample_.store(sample, std::memory_order_relaxed);
        shared_.xport.seekSeq_.fetch_add(1, std::memory_order_relaxed);
        shared_.xport.seekEpoch_.store(shared_.xport.epoch_.load(std::memory_order_relaxed) + 1,
                                       std::memory_order_relaxed);
        if (control().rateLoopTarget_) {
            shared_.xport.loopStart_.store(control().rateLoopTarget_->start,
                                           std::memory_order_relaxed);
            shared_.xport.loopEnd_.store(control().rateLoopTarget_->end, std::memory_order_relaxed);
            shared_.xport.loopOn_.store(control().rateLoopTarget_->on, std::memory_order_relaxed);
        }
    });
}

void Engine::Impl::setLoop(double startSeconds, double endSeconds, bool on) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control().latest_) {
        control().rateLoopTarget_ =
            LoopRange{time::samplesAt(std::max(0., startSeconds), start_.config_.sampleRate),
                      time::samplesAt(std::max(0., endSeconds), start_.config_.sampleRate), on};
        const auto ready = prepareSeek(transport().seconds);
        control().rateLoopTarget_.reset();
        if (!ready) {
            control().warnings_.push_back(ready.error().toString());
            notifyMain();
        }
        return;
    }
    launcher().relocateUnplaced();
    writeTransport([&] {
        shared_.xport.loopStart_.store(
            time::samplesAt(std::max(0.0, startSeconds), start_.config_.sampleRate),
            std::memory_order_relaxed);
        shared_.xport.loopEnd_.store(
            time::samplesAt(std::max(0.0, endSeconds), start_.config_.sampleRate),
            std::memory_order_relaxed);
        shared_.xport.loopOn_.store(on, std::memory_order_relaxed);
    });
}

bool Engine::Impl::readTransport(TransportSnapshot& out, int tries) const SUPPLE_RT {
    for (int i = 0; i < tries; ++i) {
        const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_acquire);
        if (seq & 1) continue;
        TransportSnapshot t;
        t.sequence = seq;
        t.epoch = shared_.xport.epoch_.load(std::memory_order_relaxed);
        t.seekSeq = shared_.xport.seekSeq_.load(std::memory_order_relaxed);
        t.seekSample = shared_.xport.seekSample_.load(std::memory_order_relaxed);
        t.loop.start = shared_.xport.loopStart_.load(std::memory_order_relaxed);
        t.loop.end = shared_.xport.loopEnd_.load(std::memory_order_relaxed);
        t.loop.on = shared_.xport.loopOn_.load(std::memory_order_relaxed);
        t.want = shared_.xport.wantPlaying_.load(std::memory_order_relaxed);
        t.countSeq = shared_.count.countSeq_.load(std::memory_order_relaxed);
        t.countFrames = shared_.count.countFrames_.load(std::memory_order_relaxed);
        t.countBeat = shared_.count.countBeat_.load(std::memory_order_relaxed);
        t.countBar = shared_.count.countBar_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared_.xport.xportSeq_.load(std::memory_order_relaxed) == seq) {
            out = t;
            return true;
        }
    }
    return false;
}

Engine::Impl::TransportSnapshot Engine::Impl::transportSnapshot() const {
    TransportSnapshot t;
    while (!readTransport(t, 64)) std::this_thread::yield();
    return t;
}

std::int64_t Engine::Impl::playedPosition(std::uint64_t epoch, std::int64_t epochStart) const {
    return shared_.played.rtPosEpoch_.load(std::memory_order_acquire) == epoch
               ? shared_.played.rtPos_.load()
               : epochStart;
}

std::optional<std::int64_t> Engine::Impl::seekSince(std::uint64_t taken) const {
    if (shared_.xport.seekEpoch_.load(std::memory_order_acquire) <= taken) return std::nullopt;
    return shared_.xport.seekSample_.load();
}

std::optional<std::int64_t> Engine::Impl::epochStart(std::uint64_t epoch) const {
    if (!start_.options_.anticipative)
        return seekSince(shared_.played.rtPosEpoch_.load(std::memory_order_acquire));
    const auto done = shared_.rendered.epochDone_.load(std::memory_order_acquire);
    return done < epoch ? seekSince(done) : shared_.rendered.epochStart_.load();
}

std::int64_t Engine::Impl::anticipativePosition(std::uint64_t epoch) const {
    // Until the renderer has relocated for `epoch` (a pause and a launch or
    // capture in one main-thread turn), the position relocate() will take: a
    // seek's sample when a seek opened an epoch it has not relocated for,
    // else where the epoch it last relocated for was heard (a pause or a loop
    // change resumes there). Not that epoch's start.
    const auto done = shared_.rendered.epochDone_.load(std::memory_order_acquire);
    if (done < epoch)
        return seekSince(done).value_or(playedPosition(done, shared_.rendered.epochStart_.load()));
    return playedPosition(epoch, shared_.rendered.epochStart_.load());
}

std::int64_t Engine::Impl::callbackPosition(std::uint64_t epoch) const {
    // As anticipativePosition, for the callback's executor: until its next
    // cycle takes `epoch` (it publishes rtPosEpoch_ there, stopped or
    // playing), the seek's sample when a seek opened an epoch it has not
    // taken, else where it is (a pause or a loop change resumes there). A
    // launch or capture placed while stopped, right after a seek, then
    // begins where the transport goes, not where it was.
    const auto taken = shared_.played.rtPosEpoch_.load(std::memory_order_acquire);
    if (taken < epoch)
        if (const auto sought = seekSince(taken)) return *sought;
    return shared_.played.reportedPos_.load();
}

std::int64_t Engine::Impl::playedStream(std::uint64_t epoch) const {
    const auto stream = shared_.played.rtStream_.load();  // consumption/renderer-arm handshake
    return shared_.played.rtPosEpoch_.load(std::memory_order_acquire) == epoch ? stream : 0;
}

TransportState Engine::Impl::transport() const {
    TransportState t;
    t.playing = shared_.played.reportedPlaying_.load();
    t.countingIn = shared_.count.counting_.load(std::memory_order_relaxed);
    const auto epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) &&
        shared_.played.timelineEpoch_.load(std::memory_order_acquire) == epoch) {
        const double sample = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
        t.sample = static_cast<std::int64_t>(std::llround(sample));
        t.seconds = sample / start_.config_.sampleRate;
    } else {
        t.sample =
            start_.options_.anticipative ? anticipativePosition(epoch) : callbackPosition(epoch);
        const auto* prepared = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        if (prepared && prepared->rateSeekSequence != 0 &&
            prepared->preparedRateBoundary.epoch == epoch)
            t.sample =
                static_cast<std::int64_t>(std::llround(prepared->rateControl[0].clock.timeline));
        t.seconds = double(t.sample) / start_.config_.sampleRate;
    }
    t.loop = readLoop();
    return t;
}

Engine::MeterClock Engine::Impl::meterClock() const {
    MeterClock clock;
    clock.epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
        shared_.count.counting_.load(std::memory_order_relaxed)) {
        // Stopped (or counting in): the renderer renders nothing ahead, and what the callback
        // plays is monitored input, heard as it is produced.
        clock.heardStream = std::numeric_limits<std::int64_t>::max();
        return clock;
    }
    const std::int64_t played = playedStream(clock.epoch);
    // The device's output latency as the main thread last read it (service).
    const std::int64_t latency =
        control().backend_
            ? static_cast<std::int64_t>(control().device_.outputLatency + midiLeadFrames())
            : 0;
    clock.heardStream = std::max<std::int64_t>(0, played - latency);
    return clock;
}

namespace {
std::atomic<double> gTransportWaitSeconds{0};  // 0: the default or the environment's
}  // namespace

double transportWaitSeconds() {
    if (const double set = gTransportWaitSeconds.load(std::memory_order_relaxed); set > 0)
        return set;
    static const double fromEnvironment = environmentFlagEnabled("SUPPLE_TEST_TRANSPORT_PATIENT")
                                              ? kPatientTransportSeconds
                                              : kTransportWaitSeconds;
    return fromEnvironment;
}

void setTransportWaitSeconds(double seconds) {
    gTransportWaitSeconds.store(std::isfinite(seconds) && seconds > 0 ? seconds : 0,
                                std::memory_order_relaxed);
}

namespace {
std::atomic<double> gAwaitSeconds{0};  // 0: the default or the environment's
}  // namespace

double awaitSeconds() {
    if (const double set = gAwaitSeconds.load(std::memory_order_relaxed); set > 0) return set;
    static const double fromEnvironment = environmentFlagEnabled("SUPPLE_TEST_TRANSPORT_PATIENT")
                                              ? kPatientTransportSeconds
                                              : kAwaitSeconds;
    return fromEnvironment;
}

void setAwaitSeconds(double seconds) {
    gAwaitSeconds.store(std::isfinite(seconds) && seconds > 0 ? seconds : 0,
                        std::memory_order_relaxed);
}

Status Engine::Impl::awaitTransport(double timeoutSeconds) {
    if (!control().backend_) return okStatus();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    // Whether it was done by the deadline: checked once more after it, so a
    // wait that slept past it still counts what happened meanwhile.
    auto waitUntil = [&](auto done) {
        while (!done()) {
            if (std::chrono::steady_clock::now() >= deadline) return done();
            supple::sleepFor(std::chrono::microseconds(200));
        }
        return true;
    };
    bool done = true;
    if (start_.options_.anticipative) {
        const std::uint64_t e = shared_.xport.epoch_.load();
        const bool want = shared_.xport.wantPlaying_.load();
        done = waitUntil([&] {
            return shared_.rendered.epochDone_.load() >= e &&
                   shared_.played.reportedPlaying_.load() == want;
        });
    } else if (control().backend_->ownsThread()) {
        const std::uint64_t before =
            shared_.played.cycles_.load();  // the first may have begun before
        done = waitUntil([&] { return shared_.played.cycles_.load() >= before + 2; });
    }
    if (done) return okStatus();
    return Error("engine.transport",
                 "the audio engine did not act on the transport request within " +
                     std::to_string(timeoutSeconds) +
                     " s; it stays queued and takes effect when the device runs again",
                 {},
                 "the audio device may have stalled: check engine.status (callbacks, xruns); do "
                 "not repeat the request, which is still queued, and restart the engine if the "
                 "device does not recover");
}

bool Engine::Impl::awaitPlan(double timeoutSeconds) {
    if (!start_.ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (shared_.handoff.stoppedGen_.load(std::memory_order_acquire) < control().publishedGen_)
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        else
            supple::sleepFor(std::chrono::microseconds(200));
    return true;
}

bool Engine::Impl::awaitRendered(std::int64_t frames, double timeoutSeconds) {
    if (!start_.ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    const std::uint64_t e = shared_.xport.epoch_.load();
    const bool want = shared_.xport.wantPlaying_.load();
    for (;;) {
        if (shared_.rendered.epochDone_.load() >= e &&
            shared_.played.reportedPlaying_.load() == want) {
            if (!want) return true;
            const std::int64_t played = playedStream(e);
            // Before the epoch is heard the callback waits for a whole render
            // block and the device's period (pre-roll), unless a test holds the
            // renderer short.
            std::int64_t goal = std::min(frames, start_.aheadFrames_);
            if (played == 0) goal = std::max(goal, prerollFrames(0));
            goal =
                std::min(goal, shared_.rendered.holdFrom_.load(std::memory_order_acquire) - played);
            // A renderer waiting for room has rendered all it can hold. Held
            // for its leave, unless the callback has entered an epoch since
            // the renderer decided so: that entry records the end the hold
            // waits for, and wakes it to settle and render (a manual
            // backend's test, taking the old hold for full, played its
            // pre-roll through and found the launch not yet logged). Both a
            // launch placed again and a longer device period can free a
            // renderer that is still armed. Only count a wait decided since
            // the last wake. Read the arm before the launch flag, in reverse
            // publication order.
            const bool armed = shared_.rendered.rendererWakeAt_.load() != INT64_MAX;
            const bool againHeld = shared_.rendered.rendererAgainHeld_.load();
            if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - played >= goal ||
                ((armed || againHeld) && shared_.rendered.rendererHeldAtEvent_.load() ==
                                             shared_.rendered.rendererEvent_.load()) ||
                (shared_.rendered.rendererLaunchHeld_.load(std::memory_order_acquire) &&
                 shared_.rendered.rendererHeldEntered_.load(std::memory_order_acquire) ==
                     shared_.launch.entered()))
                return true;
        }
        if (std::chrono::steady_clock::now() > deadline) return false;
        // A renderer without work (every node live) waits for no consumption:
        // wake it, so it reports the stream position it keeps ahead. Not one
        // still relocating for `e` under the tests' patient switch: the transport write and the
        // callback's entry wake it there, and this poll would hide a missed one.
        if (!shared_.testHooks.patientRelocateForTests_.load(std::memory_order_relaxed) ||
            shared_.rendered.epochDone_.load() >= e)
            wakeRenderer();
        supple::sleepFor(std::chrono::microseconds(200));
    }
}

std::int64_t Engine::Impl::renderedAhead() const {
    if (!start_.ring_) return INT64_MAX;
    const std::uint64_t e = shared_.xport.epoch_.load();
    if (shared_.rendered.epochDone_.load() != e)
        return 0;  // relocate stores the stream before the epoch
    return std::max<std::int64_t>(
        0, shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(e));
}

bool Engine::Impl::awaitRendererHeld(double timeoutSeconds) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (!shared_.rendered.holdSeen_.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        supple::sleepFor(std::chrono::microseconds(200));
    }
    return true;
}

}  // namespace supple::engine
