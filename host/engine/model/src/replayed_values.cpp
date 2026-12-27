// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_values.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "supple/model/env_curve.h"
#include "supple/model/follow.h"
#include "version_objects.h"

namespace supple::model {

namespace {
// Of an item, a clip or a take.
std::optional<double> gainOf(const Session& s, Id id) {
    if (const Item* item = s.items.find(id)) return item->gainDb;
    if (const Clip* clip = s.clips.find(id)) return clip->gainDb;
    if (const Take* take = s.takes.find(id)) return take->gainDb;
    return std::nullopt;
}

void setGain(EditTxn& txn, Id id, double gain) {
    const auto set = [&](auto& owner) { owner.gainDb = gain; };
    if (id.kind == Kind::Item)
        txn.modify<Item>(id, set);
    else if (id.kind == Kind::Clip)
        txn.modify<Clip>(id, set);
    else
        txn.modify<Take>(id, set);
}

// What holds MIDI in `s`, and all its takes: an item's gain is also that of the audio beside it.
void addMidi(const Session& s, std::set<Id>& out) {
    const auto add = [&](const auto& owners) {
        for (const auto& owner : owners) {
            const auto& takes = owner.value->takes;
            if (std::ranges::none_of(takes, [&](Id id) {
                    const Take* take = s.takes.find(id);
                    return take && takeIsMidi(*take);
                }))
                continue;
            out.insert(owner.id);
            out.insert(takes.begin(), takes.end());
        }
    };
    add(s.items);
    add(s.clips);
}

// Whether what a step made with a gain got it from something that has another gain here than on
// the branch, so from an edit of the target's.
bool copiedHere(const ReplayedStep& at, double here, double there) {
    const auto among = [&](const auto& objects) {
        return std::ranges::any_of(objects, [&](const auto& e) {
            return e.value->gainDb == there && gainOf(at.before, at.here(e.id)) == here;
        });
    };
    return among(at.branchBefore.items) || among(at.branchBefore.clips) ||
           among(at.branchBefore.takes);
}

void keepGains(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    std::set<Id> midi;
    addMidi(at.branchBefore, midi);
    addMidi(at.branchAfter, midi);
    for (const Id id : midi) {
        const Id here = at.here(id);
        const auto there = gainOf(at.branchAfter, id), now = gainOf(made, here);
        if (!there || !now) continue;
        const auto was = gainOf(at.branchBefore, id);
        double gain = *there;
        if (was == there)
            gain = gainOf(at.before, here).value_or(*now);
        else if (!was && gain != *now && copiedHere(at, *now, gain))
            gain = *now;
        if (gain != *now) setGain(txn, here, gain);
    }
}

void keepOwnValues(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    for (const auto& e : at.branchAfter.fx) {
        const FxInstance& there = *e.value;
        const FxInstance* now = made.fx.find(at.here(e.id));
        if (now && there.state && now->state == there.state && now->params == there.params &&
            now->displaced != there.displaced)
            txn.modify<FxInstance>(at.here(e.id),
                                   [&](FxInstance& fx) { fx.displaced = there.displaced; });
    }
}
// An automation item made without points got those that played there. That build read them in the
// parameter's own unit, and 0 where nothing was drawn. What main has drawn there since counts.
void keepCaptures(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    for (const auto& e : at.branchAfter.autoItems) {
        const AutomationItem& there = *e.value;
        if (at.branchBefore.autoItems.contains(e.id)) continue;
        const AutomationItem* now = made.autoItems.find(at.here(e.id));
        if (!now || now->points == there.points) continue;
        const bool copy = std::ranges::any_of(at.branchBefore.autoItems, [&](const auto& other) {
            return other.value->points == there.points;
        });
        const double end = there.position + there.sourceLength;
        const Id env = there.envelope;
        const bool drawn = at.branchBefore.envelopes.contains(env) &&
                           playedPiece(at.branchBefore, env, there.position, end, {}) !=
                               playedPiece(at.before, at.here(env), there.position, end, {});
        if (copy || drawn) continue;
        txn.modify<AutomationItem>(at.here(e.id),
                                   [&](AutomationItem& item) { item.points = there.points; });
    }
}

// Whether a field that a step left as `there`, and a migration may have written, is to be so here
// too: `was` before the step, `before` here. What main has made of it since stays.
template <class T>
const T& leftBy(const T* was, const T& there, const T& before, const T& now) {
    if (!was) return there;
    if (there == *was) return before;  // the step left it alone, or what it did was not heard
    return before == *was ? there : now;
}

// Whether main has another mute than the branch on what the step's new send is a copy of.
bool sendCopiedHere(const ReplayedStep& at, const Route& there, const Route& now) {
    return std::ranges::any_of(at.branchBefore.routes, [&](const auto& e) {
        Route other = *e.value;
        const Route* here = at.before.routes.find(at.here(e.id));
        other.from = there.from;
        return here && other == there && here->mute == now.mute;
    });
}

// Before 2.33 a send before the effects carried neither the channel's own items nor the channels
// past the pair from there. The migration wrote that down on the branch, for what a step did to
// the send itself and for what it did to the channel.
void keepSends(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    std::set<Id> early;  // there
    for (const auto& e : at.branchAfter.routes) {
        const Route& there = *e.value;
        const Id here = at.here(e.id);
        const Route* now = made.routes.find(here);
        if (!now || there.midi || !there.from.track) continue;
        const Route* was = at.branchBefore.routes.find(e.id);
        if (now->tap != Tap::PreFx && there.tap != Tap::PreFx && (!was || was->tap != Tap::PreFx))
            continue;
        early.insert(e.id);
        const Route* before = was ? at.before.routes.find(here) : nullptr;
        if (was ? !before : sendCopiedHere(at, there, *now)) continue;
        Route kept = *now;
        const auto keep = [&](auto Route::* field) {
            kept.*field = leftBy(was ? &(was->*field) : nullptr, there.*field,
                                 before ? before->*field : now->*field, now->*field);
        };
        keep(&Route::mute);
        keep(&Route::tap);
        keep(&Route::channels);
        if (kept != *now) txn.modify<Route>(here, [&](Route& route) { route = kept; });
    }
    for (const auto& e : at.branchAfter.envelopes) {
        const Envelope& there = *e.value;
        if (there.target.param != "mute" || !early.contains(there.target.object)) continue;
        const Id here = at.here(e.id);
        const Envelope *was = at.branchBefore.envelopes.find(e.id),
                       *before = at.before.envelopes.find(here), *now = made.envelopes.find(here);
        if (!now || (was && !before)) continue;
        const bool active = leftBy(was ? &was->active : nullptr, there.active,
                                   before ? before->active : now->active, now->active);
        if (active != now->active)
            txn.modify<Envelope>(here, [&](Envelope& env) { env.active = active; });
    }
}
}  // namespace

Status keepValues(const ReplayedStep& at, Replayed& step) {
    EditTxn txn(step.session, step.session.version);
    keepGains(at, step.session, txn);
    keepOwnValues(at, step.session, txn);
    keepCaptures(at, step.session, txn);
    keepSends(at, step.session, txn);
    return changeStep(step, txn);
}

}  // namespace supple::model
