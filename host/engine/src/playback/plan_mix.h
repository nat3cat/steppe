// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Mix values that change without a compile (ADR-0060): published by the main
// thread, copied by each executor at the start of a block.
#pragma once

#include <initializer_list>
#include <span>

#include "playback/executors.h"
#include "playback/mix_slots.h"
#include "playback/plan.h"

namespace supple::engine::detail {

// A strip's static fader gain (masters: plain gain; channels and busses: the
// Console 9 fader law) and a send's (route plus, post fader, source level).
double stripGain(bool master, double db) SUPPLE_RT;
double sendGain(double routeDb, model::Tap tap, double sourceDb) SUPPLE_RT;
// Mix-value publication (ADR-0060). `holds`: the volume/pan targets a write
// pass holds (ADR-0061); `released`, targets released since the last
// publication even if held again (a lane the published bank holds counts one
// release). Main thread, before or after the plan is published.
void publishMix(Plan& p, const model::Session& s, std::span<const model::EnvTarget> holds,
                std::span<const model::EnvTarget> released = {});
// Main thread (ADR-0093): whether publishing `s` into a split plan would
// change a mute, solo, route mute, wet or bypass that the callback reads, and
// one that the renderer reads. The callback takes values at its next block
// and the renderer at its own position, up to the render-ahead later in the
// stream, so an edit that changes both compiles (Engine::Impl::tryLiveEdit): in
// between the output would be neither session's. Compared with the values
// the slots hold, which only the main thread writes. Both false outside a
// split plan.
struct ExecutorChanges {
    bool live = false, rendered = false;
};
ExecutorChanges changedExecutors(const Plan& p, const model::Session& s);
bool sameInputsExcept(const model::Session& a, const model::Session& b,
                      std::initializer_list<model::Kind> allowed);
// An executor's copy of one validated mix bank into the nodes and edges its
// class reads (`cls` as for wrapTo).
void applyMixBank(Plan& p, NodeClass cls, const MixSlots::Bank& bank) SUPPLE_RT;
// An executor's copy of the published values into the nodes and edges its
// class reads (`cls` as for wrapTo), at the start of a block.
void syncMix(Plan& p, NodeClass cls) SUPPLE_RT;

}  // namespace supple::engine::detail
