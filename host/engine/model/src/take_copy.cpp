// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/take_copy.h"

#include <algorithm>

#include "supple/model/audio_warp.h"
#include "supple/model/env_shape.h"
#include "supple/model/stretched_together.h"
#include "supple/model/take_owner.h"

namespace supple::model {
namespace {
// The takes that are copied with `take` if the copies are to be stretched as one again: its warp
// peers, or what a clip's take is stretched with. Files of one recording find each other.
std::vector<Id> bundleOf(const Session& s, Id id, const Take& take) {
    if (!take.warpPeers.empty() || !activeWarp(take) || s.clips.size() < 2) return take.warpPeers;
    const auto owner = takeOwner(s, id);
    if (!owner || owner->kind != Kind::Clip) return {};
    std::vector<Id> together = StretchedTogether(s).with(id);
    const auto recording = [&](Id each) {
        return s.media.find(*s.takes.find(each)->source)->recording;
    };
    const bool one = !recording(id).empty() && std::ranges::all_of(together, [&](Id each) {
        return recording(each) == recording(id);
    });
    return together.size() > 1 && !one ? together : std::vector<Id>{};
}
}  // namespace

void unpoolCopiedSource(Take& take, const Session& s, EditTxn& txn) {
    if (!take.source || take.source->kind != Kind::Midi) return;
    const MidiSource* source = s.midi.find(*take.source);
    if (source && !source->pooled) take.source = txn.create(*source);
}

Result<Id> copyTake(const Session& source, EditTxn& txn, Id original, Take copy, double shift) {
    std::map<Id, Id> ids;
    copy.chain.clear();
    copy.warpPeers.clear();
    const auto* old = source.takes.find(original);
    if (!old)
        return Error(
            "item.take", "the copied take is missing", "/take",
            "use a current take id from take.list; recopy the item after undoing its deletion");
    for (Id id : old->chain) {
        const auto* fx = source.fx.find(id);
        if (!fx)
            return Error("item.fx", "the copied take FX is missing", "/take",
                         "recopy the item from a version that still contains its take FX, or undo "
                         "their removal");
        // The source may be a retained clipboard version whose opaque state
        // does not exist in the destination after undo or a branch switch.
        if (fx->state)
            if (const auto blob = source.blobs.find(*fx->state); blob != source.blobs.end())
                txn.putBlob(blob->first, blob->second);
        const auto fresh = txn.create(*fx);
        ids[id] = fresh;
        copy.chain.push_back(fresh);
    }
    const auto fresh = txn.create(std::move(copy));
    txn.copiedPeer(fresh, original, bundleOf(source, original, *old));
    ids[original] = fresh;
    for (const auto& e : source.envelopes) {
        const auto to = ids.find(e.value->target.object);
        if (to == ids.end()) continue;
        Envelope env = *e.value;
        env.target.object = to->second;
        const bool relative = to->first == original;
        if (relative && shift != 0 && !env.points.empty()) {
            const auto& points = e.value->points;
            auto boundary = points.front();
            for (std::size_t i = 0; i + 1 < points.size(); ++i)
                if (points[i].pos <= shift && shift < points[i + 1].pos) {
                    boundary = points[i];
                    const double t = (shift - points[i].pos) / (points[i + 1].pos - points[i].pos);
                    boundary.value += (points[i + 1].value - points[i].value) *
                                      shapeCurve(boundary.shape, boundary.tension, t);
                }
            if (shift >= points.back().pos) boundary = points.back();
            boundary.pos = 0;
            env.points = {boundary};
            for (const auto& point : points)
                if (point.pos > shift) {
                    auto right = point;
                    right.pos -= shift;
                    env.points.push_back(right);
                }
            auto left = points;
            boundary.pos = shift;
            std::erase_if(left, [&](const auto& point) { return point.pos >= shift; });
            left.push_back(boundary);
            txn.modify<Envelope>(e.id, [&](auto& lane) { lane.points = left; });
        }
        const auto lane = txn.create(std::move(env));
        for (const auto& ai : source.autoItems)
            if (ai.value->envelope == e.id) {
                auto item = *ai.value;
                item.envelope = lane;
                if (relative) item.position -= shift;
                txn.create(std::move(item));
            }
    }
    // A copy keeps its routes (ADR-0096). Whether the destination can
    // keep them is known only once the command has placed the copy
    // (settleCopiedRoutes).
    copyRoutesInto(source, txn, ids);
    return fresh;
}

void copyEnvelopesInto(const Session& source, EditTxn& txn, const std::map<Id, Id>& copies) {
    for (const auto& e : source.envelopes) {
        const auto to = copies.find(e.value->target.object);
        if (to == copies.end()) continue;
        Envelope envelope = *e.value;
        envelope.target.object = to->second;
        const Id lane = txn.create(std::move(envelope));
        for (const auto& ai : source.autoItems) {
            if (ai.value->envelope != e.id) continue;
            AutomationItem item = *ai.value;
            item.envelope = lane;
            txn.create(std::move(item));
        }
    }
}

void copyRoutesInto(const Session& source, EditTxn& txn, const std::map<Id, Id>& copies) {
    for (const auto& e : source.modulations) {
        const auto to = copies.find(e.value->target.object);
        if (to == copies.end()) continue;
        Modulation route = *e.value;
        route.target.object = to->second;
        txn.copiedRoute(txn.create(std::move(route)), e.id);
    }
}

std::vector<RouteNotCopied> settleCopiedRoutes(EditTxn& txn, bool trimToLimit,
                                               std::vector<Id>* kept) {
    std::vector<RouteNotCopied> out;
    const auto copied = txn.takeCopiedRoutes();
    if (copied.empty()) return out;
    const auto drop = [&](Id made, Id original, RouteWarningReason reason, const std::string& why,
                          const std::string& remedy) {
        const Modulation* m = txn.get<Modulation>(made);
        if (!m) return;
        const Id copy = m->target.object;
        const std::string what = original.str() + " (" + m->source.module.str() + "." +
                                 m->source.input + " to " + m->target.param + ")";
        txn.remove<Modulation>(made);
        out.push_back({original, copy, reason,
                       what + " was not copied to " + copy.str() + ": " + why + "; " + remedy});
    };
    // Its source: a paste from a retained version may name a Mod Out the
    // destination no longer has.
    std::vector<std::pair<Id, Id>> sourced;
    for (const auto& [made, original] : copied) {
        const Modulation* m = txn.get<Modulation>(made);
        if (!m) continue;  // the command removed it again
        const RackModule* module = txn.get<RackModule>(m->source.module);
        if (!module || module->type != kModOutModule)
            drop(made, original, RouteWarningReason::Source,
                 "its source " + m->source.module.str() + " is not here",
                 "route again with modulation.add once a Mod Out exists");
        else
            sourced.emplace_back(made, original);
    }
    // Cycles: the copy may sit on a track the source rack hears.
    std::vector<Id> ordered;
    for (const auto& [made, original] : sourced) ordered.push_back(made);
    const auto closing = modulationsClosingCycles(txn.preview(), ordered);
    std::vector<std::pair<Id, Id>> placed;
    for (const auto& [made, original] : sourced)
        if (std::find(closing.begin(), closing.end(), made) != closing.end())
            drop(made, original, RouteWarningReason::Cycle,
                 "it would close a cycle, the copy's track feeding "
                 "the source's rack",
                 "modulate from a rack that the copy's track does not feed");
        else
            placed.emplace_back(made, original);
    // A recording is never refused for the limit: the last copies go.
    if (trimToLimit) {
        std::size_t count = txn.preview().modulations.size();
        while (!placed.empty() && count > kMaxModulations) {
            drop(placed.back().first, placed.back().second, RouteWarningReason::Limit,
                 "the project holds at most " + std::to_string(kMaxModulations) + " routes",
                 "remove routes, then add it again with modulation.add");
            placed.pop_back();
            --count;
        }
    }
    if (kept)
        for (const auto& [made, original] : placed) kept->push_back(original);
    return out;
}

}  // namespace supple::model
