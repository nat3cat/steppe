// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/plugin_output_queue.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "playback/plan.h"

namespace supple::engine::detail {

PluginOutputQueue::PluginOutputQueue()
    : rings_{{std::make_unique<Ring>(), std::make_unique<Ring>()}} {
    idle_.reserve(kEvents);
}

void PluginOutputQueue::nameDropped(model::Id fx) SUPPLE_RT {
    const std::uint64_t v = (static_cast<std::uint64_t>(fx.kind) + 1) << 32 | fx.n;
    const auto known = std::min<std::uint32_t>(droppedFxCount_.load(std::memory_order_acquire),
                                               static_cast<std::uint32_t>(kFx));
    for (std::uint32_t i = 0; i < known; ++i)
        if (droppedFx_[i].load(std::memory_order_relaxed) == v) return;
    const auto slot = droppedFxCount_.fetch_add(1, std::memory_order_acq_rel);
    if (slot < kFx)
        droppedFx_[slot].store(v, std::memory_order_release);
    else
        allFx_.store(true, std::memory_order_release);
}

bool PluginOutputQueue::publish(Plan& p, Side side, bool split, const Block& at) SUPPLE_RT {
    const bool renderer = side == Side::Renderer;
    Ring& ring = *rings_[side];
    bool changed = false;
    for (Node& node : p.nodes) {
        if (split && node.live == renderer) continue;
        // A MIDI send's notes or events past its prepared capacity (ADR-0068)
        // count with the voices an instrument could not track.
        changed |= node.midiDropped != 0;
        voicesDropped_.fetch_add(node.midiDropped, std::memory_order_relaxed);
        node.midiDropped = 0;
        forEachStage(node, [&](Stage& st) {
            changed |= st.voiceDropped != 0 || st.outEvents.dropped != 0;
            voicesDropped_.fetch_add(st.voiceDropped, std::memory_order_relaxed);
            st.voiceDropped = 0;
            modDeferred_.fetch_add(st.modDeferred, std::memory_order_relaxed);
            st.modDeferred = 0;
            // The FX before its count, so a drain that sees the count can name it.
            if (st.outEvents.dropped != 0) nameDropped(st.fx);
            dropped_.fetch_add(st.outEvents.dropped, std::memory_order_release);
            for (std::size_t i = 0; i < st.outEvents.count; ++i) {
                const auto& event = st.outEvents.storage[i];
                // Voice ends and note/MIDI output stay on the audio path;
                // the main thread takes parameter outputs only.
                if (event.kind == host::OutputEvent::Kind::NoteEnd || event.midiOutput()) continue;
                changed = true;
                PluginOutput output;
                output.fx = st.fx;
                output.planGeneration = p.generation;
                output.epoch = at.epoch;
                output.patchSequence = at.patchSequence;
                std::int64_t place = at.playing ? event.time - st.inputLatency : 0;
                // What its latency still holds back from before a loop's turn is the loop's end.
                if (const std::int64_t before = at.turnedAt - (at.stream + place);
                    at.playing && at.turnedBack > 0 && before > 0)
                    place += (before + at.turnedBack - 1) / at.turnedBack * at.turnedBack;
                output.timelineSample = time::samplesAt(p.startSeconds, p.rate) +
                                        static_cast<std::int64_t>(
                                            std::llround(p.rateSample(at.pos + place, node.live)));
                output.streamSample = at.stream + event.time;
                output.event = event;
                output.anticipative = renderer;
                if (!ring.push(output)) {
                    nameDropped(st.fx);
                    dropped_.fetch_add(1, std::memory_order_release);
                }
            }
        });
    }
    return changed;
}

PluginOutputs PluginOutputQueue::take() {
    PluginOutputs out;
    out.events = std::exchange(idle_, {});
    idle_.reserve(kEvents);
    for (const Side side : {Side::Renderer, Side::Callback}) {
        Ring& ring = *rings_[side];
        const auto count = ring.size();
        PluginOutput event;
        for (std::size_t i = 0; i < count && ring.pop(event); ++i) out.events.push_back(event);
    }
    out.dropped = dropped();
    out.voiceDropped = voicesDropped_.load();
    // A slot not yet written (a drop racing this take) or a full table: all.
    const auto count = droppedFxCount_.exchange(0, std::memory_order_acq_rel);
    out.droppedAll = allFx_.exchange(false, std::memory_order_acq_rel) || count > kFx;
    for (std::uint32_t i = 0; i < std::min<std::uint32_t>(count, kFx); ++i) {
        const auto v = droppedFx_[i].exchange(0, std::memory_order_acq_rel);
        if (v == 0) {
            out.droppedAll = true;
            continue;
        }
        const model::Id id{static_cast<model::Kind>((v >> 32) - 1),
                           static_cast<std::uint32_t>(v & 0xffffffffu)};
        if (std::find(out.droppedFx.begin(), out.droppedFx.end(), id) == out.droppedFx.end())
            out.droppedFx.push_back(id);
    }
    return out;
}

void PluginOutputQueue::addIdle(const PluginOutput& output) {
    if (idle_.size() < kEvents)
        idle_.push_back(output);
    else
        dropIdle(output.fx, 1);
}

void PluginOutputQueue::dropIdle(model::Id fx, std::uint64_t count) {
    if (count == 0) return;
    idleDropped_ += count;
    nameDropped(fx);
}

std::uint64_t PluginOutputQueue::takeModulationDeferred() {
    const auto deferred = modDeferred_.load();
    return deferred - std::exchange(deferredSeen_, deferred);
}

void PlayedAlarm::set(std::uint64_t epoch, std::int64_t stream) {
    epoch_.store(epoch, std::memory_order_relaxed);
    stream_.store(stream, std::memory_order_relaxed);
    // Sequentially consistent, against the callback's store of what it played
    // and its load of this.
    serial_.fetch_add(1);
}

bool PlayedAlarm::reached(std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    const auto serial = serial_.load();
    if (serial == seen_) return false;
    const auto target = stream_.load(std::memory_order_relaxed);
    const auto targetEpoch = epoch_.load(std::memory_order_relaxed);
    if (serial_.load() != serial) return false;  // being replaced: the next cycle looks again
    if (target != INT64_MAX && (targetEpoch != epoch || stream < target)) return false;
    seen_ = serial;
    return target != INT64_MAX;
}

}  // namespace supple::engine::detail
