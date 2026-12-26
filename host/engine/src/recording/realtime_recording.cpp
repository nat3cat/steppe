// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's recording control (ADR-0014, supple/engine/realtime.h).
#include "playback/engine_impl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

#include "playback/plan.h"
#include "recording/recorder.h"
#include "supple/base/sleep.h"

namespace supple::engine {

// --- recording -------------------------------------------------------------------------------

namespace {

// Gives each target that records something the plan renders its distance from the device's clock.
// What comes from the device itself is a round trip late, which the recorder corrects.
Status alignRendered(const detail::Plan* plan, std::vector<RecordTarget>& targets) {
    const auto nodeOf = [plan](model::Id track) -> const detail::Node* {
        if (!plan) return nullptr;
        const auto at = std::find_if(plan->nodes.begin(), plan->nodes.end(),
                                     [&](const detail::Node& n) { return n.id == track; });
        return at == plan->nodes.end() ? nullptr : &*at;
    };
    for (RecordTarget& t : targets) {
        if (!t.rackInput) continue;
        const detail::Node* node = nodeOf(t.track);
        if (!node || !node->recordRack)
            return Error("record.rack_input",
                         "the loaded plan has no armed rack input for " + t.track.str(), "/track",
                         "assign a rack Out with track.set {record_rack, armed: true} and load it "
                         "before recording");
        t.outputShift = node->timelineShift + node->inputLatency;
    }
    for (RecordTarget& t : targets) {
        if (!t.midi || !t.midi->routed) continue;
        const detail::Node* node = nodeOf(t.track);
        if (!node || !node->live)
            return Error("record.midi_route",
                         "the Note Out destination is not armed in the loaded plan", "/track",
                         "arm the destination in a MIDI record mode, load it, and record again");
        t.midi->shift = node->timelineShift;
    }
    for (RecordTarget& t : targets) {
        if (!t.output) continue;
        const detail::Node* node = nodeOf(t.track);
        if (!node || !node->master)
            return Error("record.output", t.track.str() + " is not a master of the loaded plan",
                         "/track", "arm a master (track.list, type master) and record again");
        t.outputShift = node->itemShift;
    }
    return okStatus();
}

}  // namespace

Status Engine::Impl::setRecordingPunch(RecordedPunch punch) {
    SUPPLE_TRY(detail::validateRecordingPunch(punch));
    return control().recorderOwned_ ? control().recorderOwned_->setPunch(punch) : okStatus();
}

Engine::Impl::RecordingSetup Engine::Impl::recordingSetup(std::vector<RecordTarget> targets,
                                                          RecordedPunch punch) {
    // The device's latencies now (takeDevice: sync and the horizon take them
    // too), fixed for the take.
    takeDevice(control().backend_->status());
    for (RecordTarget& target : targets) target.file.clear();
    return {std::move(targets),
            static_cast<std::int64_t>(outputLatency()) + control().device_.outputLatency +
                control().device_.inputLatency,
            readLoop(), punch};
}

bool Engine::Impl::recordsAs(std::vector<RecordTarget> targets, RecordedPunch punch) {
    if (!control().recorderOwned_ || !control().backend_) return false;
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!alignRendered(plan, targets)) return true;
    return recordingSetup(std::move(targets), punch) == control().recordingSetup_;
}

Status Engine::Impl::startRecording(std::vector<RecordTarget> targets, RecordedPunch punch) {
    if (!control().backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    if (control().recorderOwned_) return detail::alreadyRecording();
    if (control().latest_) SUPPLE_TRY(model::validateRecordingPlayrate(*control().latest_));
    SUPPLE_TRY(detail::validateRecordingPunch(punch));
    // While slaved the chase rate stays close to 1 and is not part of the
    // project: recording goes ahead. Only the saved rate counts.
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
            const auto& state = heard.clock;
            bool unsafe = heard.generation == 0 || state.scalar != 1 || state.target != 1 ||
                          effectivePlayrate() != 1;
            const auto heardStream = heard.stream;
            for (const auto& pending : control().plans_) {
                if (pending->generation < heard.generation) continue;
                unsafe |= pending->masterPlayrate.rate != 1 ||
                          std::ranges::any_of(pending->rateEnvelope.points(),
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
                return Error("record.playrate", "audio at another playrate is still to be heard",
                             "/project/playrate/rate",
                             "stop playback, set the playrate to 1, then record");
        }
    }
    if (targets.empty())
        return Error("record.nothing_armed", "no track is armed with an input", {},
                     "use track.list for a channel id, then track.set {track, armed: true, "
                     "record_input: [1, 2]}, or arm a master to record its output");
    SUPPLE_TRY(alignRendered(shared_.handoff.latestPlan_.load(std::memory_order_acquire), targets));
    auto setup = recordingSetup(targets, punch);
    auto rec = std::make_unique<detail::Recorder>(std::move(targets), start_.config_.sampleRate,
                                                  setup.latency, setup.loop, punch,
                                                  !shared_.xport.wantPlaying_.load());
    rec->setMainThreadWake(start_.mainWake_);
    SUPPLE_TRY(rec->open());
    control().recordingSetup_ = std::move(setup);
    control().recorderOwned_ = std::move(rec);
    shared_.recording.recorder_.store(control().recorderOwned_.get(), std::memory_order_release);
    return okStatus();
}

Result<std::vector<RecordedTake>> Engine::Impl::stopRecording() {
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
    auto takes = control().recorderOwned_->finish();
    control().recorderOwned_.reset();
    for (auto& take : takes) control().stoppedTakes_.push_back(std::move(take));
    return std::exchange(control().stoppedTakes_, {});
}

std::vector<RecordingError> Engine::Impl::takeRecordingErrors() {
    return control().recorderOwned_ ? control().recorderOwned_->takeErrors()
                                    : std::vector<RecordingError>{};
}

RecordedMidiProgress Engine::Impl::recordedMidi() const {
    return control().recorderOwned_ ? control().recorderOwned_->midiProgress()
                                    : RecordedMidiProgress{};
}

std::vector<RecordedSegment> Engine::Impl::recordedRuns() {
    return control().recorderOwned_ ? control().recorderOwned_->runsSoFar()
                                    : std::vector<RecordedSegment>{};
}

std::vector<RecordedTake> Engine::Impl::midiSoFar() {
    return control().recorderOwned_ ? control().recorderOwned_->midiSoFar()
                                    : std::vector<RecordedTake>{};
}

}  // namespace supple::engine
