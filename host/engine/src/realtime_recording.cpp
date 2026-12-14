// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's recording control (ADR-0014, supple/engine/realtime.h).
#include "supple/engine/realtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

#include "plan.h"
#include "recording.h"
#include "supple/base/sleep.h"

namespace supple::engine {

// --- recording (ADR-0014) --------------------------------------------------------------------

Status Engine::setRecordingPunch(RecordedPunch punch) {
    SUPPLE_TRY(detail::validateRecordingPunch(punch));
    return control().recorderOwned_ ? control().recorderOwned_->setPunch(punch) : okStatus();
}

Status Engine::startRecording(std::vector<RecordTarget> targets, RecordedPunch punch) {
    if (!control().backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    if (control().recorderOwned_)
        return Error("record.running", "already recording", {},
                     "stop the current recording with transport.stop before starting another");
    if (control().latest_) SUPPLE_TRY(model::validateRecordingPlayrate(*control().latest_));
    SUPPLE_TRY(detail::validateRecordingPunch(punch));
    // While slaved the chase rate stays close to 1 and is not part of the
    // project: recording goes ahead (ADR-0071). Only the saved rate counts.
    const auto* slaved = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) &&
        !(slaved && slaved->syncRate)) {
        if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire)) {
            SUPPLE_TRY(prepareSeek(transport().seconds));
            // Recording starts from where the renderer was placed: never from
            // a position it has not taken.
            if (control().backend_->ownsThread()) SUPPLE_TRY(awaitTransport());
        } else {
            const auto heard = readRateClock();
            const auto state =
                std::bit_cast<detail::PlayrateClock::State>(std::array<std::uint64_t, 6>{
                    heard[0], heard[1], heard[2], heard[3], heard[4], heard[5]});
            bool unsafe = state.scalar != 1 || state.target != 1 || effectivePlayrate() != 1;
            const auto heardStream = std::bit_cast<std::int64_t>(heard[7]);
            for (const auto& pending : control().plans_) {
                if (pending->generation < heard[9]) continue;
                unsafe |= pending->masterPlayrate.rate != 1 ||
                          std::any_of(pending->rateEnvelope.points.begin(),
                                      pending->rateEnvelope.points.end(),
                                      [](const auto& point) { return point.value != 1; });
                if (pending->rateEnabled && pending->rateSafeDevice != INT64_MIN) {
                    const auto drained = pending->preparedRateBoundary.stream +
                                         pending->rateSafeDevice - pending->rateHandDevice +
                                         pending->outputLatency + pending->rateBackendLatency;
                    if (heardStream < drained)
                        unsafe |= pending->rateControl[0].clock.from != 1 ||
                                  pending->timelines[0]->hasNonUnityCurveHistory();
                }
            }
            if (unsafe)
                return Error(
                    "record.playrate", "a non-unity source trajectory is still audible or queued",
                    "/project/playrate/rate", "stop playback and restore unity before recording");
        }
    }
    if (targets.empty())
        return Error("record.nothing_armed", "no track is armed with an input", {},
                     "use track.list for a channel id, then track.set {track, armed: true, "
                     "record_input: [1, 2]}, or arm a master to record its output");
    // Rendered inputs use their musical clock; device inputs use round trip.
    const detail::Plan* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    for (RecordTarget& target : targets) {
        if (!target.rackInput) continue;
        const auto node = plan ? std::find_if(plan->nodes.begin(), plan->nodes.end(),
                                              [&](const auto& n) { return n.id == target.track; })
                               : std::vector<detail::Node>::const_iterator{};
        if (!plan || node == plan->nodes.end() || !node->recordRack)
            return Error("record.rack_input",
                         "the loaded plan has no armed rack input for " + target.track.str(),
                         "/track",
                         "assign a rack Out with track.set {record_rack, armed: true} and load it "
                         "before recording");
        target.outputShift = node->timelineShift + node->inputLatency;
    }
    for (RecordTarget& target : targets) {
        if (!target.midi || !target.midi->routed) continue;
        const auto node = plan ? std::find_if(plan->nodes.begin(), plan->nodes.end(),
                                              [&](const auto& n) { return n.id == target.track; })
                               : std::vector<detail::Node>::const_iterator{};
        if (!plan || node == plan->nodes.end() || !node->live)
            return Error("record.midi_route",
                         "the Note Out destination is not armed in the loaded plan", "/track",
                         "arm the destination in a MIDI record mode, load it, and record again");
        target.midi->shift = node->timelineShift;
    }
    for (RecordTarget& t : targets) {
        if (!t.output) continue;
        const auto node = plan
                              ? std::find_if(plan->nodes.begin(), plan->nodes.end(),
                                             [&](const detail::Node& n) { return n.id == t.track; })
                              : std::vector<detail::Node>::const_iterator{};
        if (!plan || node == plan->nodes.end() || !node->master)
            return Error("record.output", t.track.str() + " is not a master of the loaded plan",
                         "/track", "arm a master (track.list, type master) and record again");
        t.outputShift = node->itemShift;
    }
    // The device's latencies now (takeDevice: sync and the horizon take them
    // too), fixed for this take.
    takeDevice(control().backend_->status());
    const std::int64_t latency = static_cast<std::int64_t>(outputLatency()) +
                                 control().device_.outputLatency + control().device_.inputLatency;
    auto rec = std::make_unique<detail::Recorder>(std::move(targets), start_.config_.sampleRate,
                                                  latency, punch);
    rec->setMainThreadWake(start_.mainWake_);
    rec->setDriftTolerant(slaved && slaved->syncRate);
    rec->setLoop(readLoop());  // for the MIDI journals (ADR-0080)
    SUPPLE_TRY(rec->open());
    control().recorderOwned_ = std::move(rec);
    shared_.recording.recorder_.store(control().recorderOwned_.get(), std::memory_order_release);
    return okStatus();
}

Result<std::vector<RecordedTake>> Engine::stopRecording() {
    if (!control().recorderOwned_) {
        if (!control().stoppedTakes_.empty()) return std::exchange(control().stoppedTakes_, {});
        return Error(
            "record.stopped", "not recording", {},
            "start recording with transport.record after arming a track and assigning its input");
    }
    shared_.recording.recorder_.store(nullptr);
    // A callback that entered before the store may still hold the recorder;
    // one that enters after it sees null. (seq_cst on both sides.)
    if (const std::uint64_t seq = shared_.recording.cycleSeq_.load(); seq & 1) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (shared_.recording.cycleSeq_.load(std::memory_order_acquire) == seq &&
               std::chrono::steady_clock::now() < deadline)
            supple::sleepFor(std::chrono::microseconds(200));
        if (shared_.recording.cycleSeq_.load(std::memory_order_acquire) ==
            seq)  // never free what it may use
            return Error("record.busy",
                         "the audio callback has not returned for 2 s; the recording is kept", {},
                         "stop again, or stop the engine (the files stay recoverable)");
    }
    auto takes = control().recorderOwned_->finish(readLoop());
    control().recorderOwned_.reset();
    for (auto& take : takes) control().stoppedTakes_.push_back(std::move(take));
    return std::exchange(control().stoppedTakes_, {});
}

std::vector<RecordingError> Engine::takeRecordingErrors() {
    return control().recorderOwned_ ? control().recorderOwned_->takeErrors()
                                    : std::vector<RecordingError>{};
}

}  // namespace supple::engine
