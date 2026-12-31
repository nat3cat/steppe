// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's audio sources under a master playrate: preparing, reading and
// handing them over.
#pragma once

#include <cstdint>

#include "playback/executors.h"
#include "playback/plan.h"

namespace supple::engine::detail {

// Source-only preparation; caller runs this off the callback before making a
// seek epoch or a changed plan audible. Renderer/live state is disjoint.
Status prepareRateSources(Plan& p, std::int64_t device, double timeline,
                          const LoopRange* loop = nullptr);
Status primeRateSources(Plan& p, std::int64_t device);
// Finds the items of a node that lie against each other and sound as one (Clip::before): those of
// the same audio, and those of others that don't fade there and that hear each other (hearsAt).
// Where the pitch is kept (`preserve`), these have to be the end of one file and the beginning of
// the next. A stretcher hears so far around it that a hit would be heard before its item, in one
// that was cut off there.
void joinItems(Node& node, bool preserve);
// How far past the end of a window starting at device frame `pos` its
// timelines are prepared: a guard for a quantum's reads and rounding, the
// device margin (latencies, a clip chain's launch lead) and the converters'
// horizon (Plan::rateHorizon).
inline std::int64_t rateReserve(const Plan& p, std::int64_t pos) SUPPLE_RT {
    return 128 + p.rateDeviceMargin + (pos < p.rateSafeDevice ? p.rateCrossHorizon : p.rateHorizon);
}
void prepareRateWindow(Plan& p, std::int64_t pos, std::uint32_t frames, NodeClass cls,
                       const LoopRange* loop = nullptr) SUPPLE_RT;

void playRateClip(Plan& p, Clip& clip, const ChainAudio& into, std::int64_t pos,
                  std::uint32_t frames, std::int64_t ahead, bool live) SUPPLE_RT;

std::uint32_t rateUntil(Plan& p, std::int64_t pos, std::uint32_t frames, const LoopRange& loop,
                        NodeClass cls) SUPPLE_RT;
// Whether a playrate plan's song goes back to the loop's start between those device frames.
bool rateWrapped(const Plan& p, std::int64_t from, std::int64_t to, bool live) SUPPLE_RT;
enum class RateAdoption { Wait, Ready, Reseek };
RateAdoption rateAdoption(const Plan& p, const Plan* previous, std::int64_t stream,
                          std::uint64_t epoch, bool playing) SUPPLE_RT;

Status configureRateTransition(Plan& p, Plan* previous, PlayrateTimeline& old, std::int64_t device);
// The converters that go on into `to`'s nodes of `toClass` from those of `fromClass` before them
// (Node::was): the items' as it was decided (Node::reads), the launched clips' with their clips.
// `loop`: the loop the adopting executor applies to its timeline from its first window
// (prepareRateWindow), or null when it cannot say; a launch spare is taken only against it
// (carryLaunchAcross).
void carryRateSources(Plan& to, NodeClass toClass, NodeClass fromClass,
                      const LoopRange* loop = nullptr) SUPPLE_RT;
// The 64-frame rate quantum (from Plan::rateOrigin) that device frame `pos`
// falls in (rate_sources.cpp).
std::int64_t quantumAt(const Plan& p, std::int64_t pos) SUPPLE_RT;

}  // namespace supple::engine::detail
