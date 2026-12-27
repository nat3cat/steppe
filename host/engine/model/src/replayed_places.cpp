// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_places.h"

#include <map>
#include <utility>

#include "version_objects.h"

namespace supple::model {
namespace {

using Places = std::map<Id, std::pair<double, double>>;

// Where the modules of each rack are, by what `called` calls them.
template <class Called>
std::map<Id, Places> placesOf(const Session& s, const Called& called) {
    std::map<Id, Places> out;
    for (const auto& m : s.modules)
        out[called(m.value->rack)][called(m.id)] = {m.value->x, m.value->y};
    return out;
}

void keepModules(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    const auto here = [&](Id id) { return at.here(id); };
    const auto same = [](Id id) { return id; };
    auto there = placesOf(at.branchBefore, here), before = placesOf(at.before, same);
    for (const auto& e : at.branchAfter.modules) {
        const Id id = at.here(e.id), rack = at.here(e.value->rack);
        const RackModule* now = made.modules.find(id);
        if (!now || now->rack != rack || there[rack] != before[rack]) continue;
        if (now->x != e.value->x || now->y != e.value->y)
            txn.modify<RackModule>(id, [&](RackModule& m) {
                m.x = e.value->x;
                m.y = e.value->y;
            });
    }
}

void keepAlignment(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    for (const auto& e : at.branchAfter.racks) {
        const Rack* now = made.racks.find(at.here(e.id));
        if (now && !at.branchBefore.racks.contains(e.id) && now->align != e.value->align)
            txn.modify<Rack>(at.here(e.id), [&](Rack& r) { r.align = e.value->align; });
    }
}

// Without an amount a cable gets half the range of its knob, which may be another in this build.
void keepAmounts(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    for (const auto& e : at.branchAfter.cables) {
        const Cable* now = made.cables.find(at.here(e.id));
        if (now && !at.branchBefore.cables.contains(e.id) && now->amount != e.value->amount)
            txn.modify<Cable>(at.here(e.id), [&](Cable& c) { c.amount = e.value->amount; });
    }
}

void keepPins(const ReplayedStep& at, const Session& made, EditTxn& txn) {
    for (const auto& e : at.branchAfter.fx) {
        const Id here = at.here(e.id);
        const FxInstance *was = at.branchBefore.fx.find(e.id), *now = made.fx.find(here);
        if (!now || !now->pins.empty()) continue;
        PinMap pins = e.value->pins;
        if (was) {  // it had them before, here as well
            const FxInstance* before = at.before.fx.find(here);
            if (!before || was->pins != pins) continue;
            pins = before->pins;
        }
        if (!pins.empty())
            txn.modify<FxInstance>(here, [&](FxInstance& fx) { fx.pins = std::move(pins); });
    }
}
}  // namespace

Status keepPlaces(const ReplayedStep& at, Replayed& step) {
    EditTxn txn(step.session, step.session.version);
    keepModules(at, step.session, txn);
    keepAlignment(at, step.session, txn);
    keepAmounts(at, step.session, txn);
    keepPins(at, step.session, txn);
    return changeStep(step, txn);
}

}  // namespace supple::model
