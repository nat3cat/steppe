// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Building a plan from a session, on the main thread.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "playback/plan.h"

namespace supple::engine::detail {

// The events `lane` can send within `frames`: its grid and the points there, one a frame at most.
std::size_t laneEventRoom(const Plan& p, const ParamLane& lane, std::size_t frames);

// A track's MIDI items as timed events from `startSeconds` (plan samples,
// unshifted), as its instrument hears them.
std::vector<TimedEvent> compileTrackEvents(const Session& s, Id track, double startSeconds,
                                           double rate, const Silenced& silenced = {});
// Structural invariant checker, also exposed to the randomized plan tests.
Status checkStrips(const Plan& p);
// Builds the plan's structure (nodes in topological order, edges, plugin
// instances from the pool, automation). `startSeconds` is the timeline
// origin of sample 0 (0 for the real-time engine). `rate`: the rate the plan
// runs at (0: the project's; the real-time engine runs at the device's —
// positions are in seconds and media is resampled, so any rate works).
// `keepLive`: tracks that stay in the live region even unmonitored (sorted).
// `recording`: masters recording their output (ADR-0056): each gets a record
// tap (as every armed master does) and its items are silent where it records.
// `replaced`: the items a recording is heard instead of, silent where it says.
// `sync`: compile the plan external sync runs (ADR-0070): with `allLive`,
// every node in the live region; with `rate` (a chase can change the rate),
// the master rate path on with pitch preserved and stretch converters even at
// 1.0, the rate times `rateScale`.
struct SyncOverrides {
    double rateScale = 1.0;
    bool allLive = true;
    bool rate = true;
};
Result<Plan> compile(const Session& s, InstancePool& pool, double startSeconds, std::uint32_t block,
                     double rate = 0, const std::vector<model::Id>* keepLive = nullptr,
                     std::span<const RecordingMaster> recording = {},
                     const SyncOverrides* sync = nullptr, const ReplacedItems& replaced = {});
// Main thread: activates new instances, measures latencies, sizes buffers
// and delays, compiles events and clips.
Status prepare(Plan& p, const Session& s);
// The curve a mixer envelope or a plug-in's lane plays, by samples from `origin` at `rate`.
Automation compileEnvelope(const Session& s, Id id, const model::Envelope& env, double rate,
                           std::int64_t origin);
// Whether a plug-in's parameter rescan can change what a plan holds of it:
// its parameter list (INFO or ALL, or a rescan without flags). A rescan of
// values or their text, which a plug-in reports after a patch or a preset,
// cannot: a plan holds no values (ADR-0060).
inline bool rescansParamList(const host::Instance::Notifications& n) {
    constexpr std::uint32_t kValues = CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT;
    return n.paramsRescan && (n.paramsRescanFlags == 0 || (n.paramsRescanFlags & ~kValues) != 0);
}

// Whether an active envelope automates the FX: a new plan resends its lanes'
// values at its first block, covering what the plug-in changed meanwhile.
inline bool automated(const model::Session& s, model::Id fx) {
    for (const auto& envelope : s.envelopes)
        if (envelope.value->target.object == fx && envelope.value->active) return true;
    return false;
}
// Whether a modulation route targets the FX: a patch edit to it compiles, as
// one to an automated FX does (ADR-0096).
inline bool modulated(const model::Session& s, model::Id fx) {
    for (const auto& route : s.modulations)
        if (route.value->target.object == fx) return true;
    return false;
}

}  // namespace supple::engine::detail
