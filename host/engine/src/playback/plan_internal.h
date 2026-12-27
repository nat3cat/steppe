// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the plan's sources (plan*.cpp) share.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <vector>

#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// A session's items, clips and enveloped objects by what they sit on: built
// once for a pass over the plan's nodes.
class SessionIndex {
  public:
    explicit SessionIndex(const Session& s, const Silenced& silenced = {});
    // In id order, without those the plan leaves out.
    std::span<const Id> items(Id track) const { return on(items_, track); }
    std::span<const Id> clips(Id track) const { return on(clips_, track); }
    // Whether an active envelope with points moves `object`.
    bool enveloped(Id object) const { return enveloped_.contains(object); }

  private:
    static std::span<const Id> on(const std::map<Id, std::vector<Id>>& lists, Id track);
    std::map<Id, std::vector<Id>> items_, clips_;
    std::set<Id> enveloped_;
};

// Note and control events of the MIDI items `from`, one track's in id order,
// in samples from the render start (before PDC shifting). `ownInstrument`: for
// the instruments in their takes' chains, whose audio takes the items' gain.
std::vector<TimedEvent> itemEvents(const Session& s, std::span<const Id> from, double startSeconds,
                                   double rate, const Silenced& silenced,
                                   bool ownInstrument = false);

// Room in `chasing` for a start of the timeline's stream or of one of its
// launched clips', and in a block for two: a seek or a switch at its start and
// a wrap inside it. A clip's may send a pass's controllers before its own.
std::size_t reserveStarts(ChaseState& chasing, const ChaseIndex& timeline,
                          std::span<const ClipPlayer> players = {});

// The plan's events, and for each of them who plays it and where it comes from.
void prepareEvents(Plan& p, const Session& s, const SessionIndex& index);
void prepareNoteSources(Plan& p, const Session& s);

// Assign fresh ids, pair note-offs and deliver per-note changes to the
// assigned voices. The source ids stay parallel to the expanded block.
void prepareNoteIds(Stage& st) SUPPLE_RT;

// Binds each modulation route to its target's CLAP parameter on its stage's
// instance, to the envelope lane that plays it or to a mixer target
// (ADR-0096); one that has none is inert, with a plan warning
// (modulation.target). `schemas`: the semantic schemas already asked for.
void bindModulation(Plan& p, std::map<host::Instance*, json::Value>& schemas);

// Clears what a stage carries from block to block outside its plug-in.
void clearStageDelays(Stage& st) SUPPLE_RT;

// Take chains after a seek (`wrap` false: fresh at the next entry) or a loop
// wrap (held notes end; delay lines and tails kept; a chain running ahead
// ended them at its own, earlier wrap: unityTakeEvents).
void locateTake(const Plan& p, Node& n, TakeChain& tc, std::int64_t pos, bool wrap,
                bool keepPlaying) SUPPLE_RT;

}  // namespace supple::engine::detail
