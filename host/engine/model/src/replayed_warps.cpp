// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_warps.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "supple/model/audio_warp.h"
#include "supple/model/freeze.h"
#include "supple/model/take_owner.h"
#include "version_objects.h"

namespace supple::model {

bool editedNothing(const Session& branchBefore, const Version& step) {
    return !step.changes.empty() && std::ranges::all_of(step.changes, [&](const Change& c) {
        return c.op == Change::Op::Update && c.id.kind == Kind::Take &&
               objectJson(branchBefore, c.id) == objectJson(*step.session, c.id);
    });
}

namespace {
// Whether the takes of the branch's file `there` are all that play it here.
bool sameTakes(const ReplayedStep& at, const Session& made, Id there) {
    std::set<Id> branch, here;
    for (const auto& e : at.branchAfter.takes)
        if (e.value->source == there) branch.insert(at.here(e.id));
    for (const auto& e : made.takes)
        if (e.value->source == at.here(there)) here.insert(e.id);
    return branch == here;
}
}  // namespace

Status keepWarps(const ReplayedStep& at, Replayed& step) {
    const std::vector<StretchMarker> none;
    const auto markersOf = [&](const Session& s, Id take) -> const std::vector<StretchMarker>& {
        const Take* found = s.takes.find(take);
        return found ? found->stretchMarkers : none;
    };
    std::vector<std::pair<Id, std::vector<StretchMarker>>> changed;
    for (const auto& e : at.branchAfter.takes) {
        const Id here = at.here(e.id);
        const Take* take = step.session.takes.find(here);
        if (!take || take->stretchMarkers.empty() == e.value->stretchMarkers.empty()) continue;
        const auto owner = takeOwner(step.session, here);
        const Item* item = owner ? step.session.items.find(*owner) : nullptr;
        const bool loops = item && item->loop && !warpsAsNow(at.minor);
        // Else it is without them for another reason.
        if (e.value->stretchMarkers.empty() ? !loops && keepsPitch(*take) : loops) continue;
        const bool had = !markersOf(at.branchBefore, e.id).empty();
        const auto& before =
            at.branchBefore.takes.contains(e.id) ? markersOf(at.before, here) : none;
        if (e.value->stretchMarkers.empty()) {
            if (had)
                changed.emplace_back(here, none);
            else if (take->stretchMarkers != before)  // given to what did not play them
                changed.emplace_back(here, before);
        } else if (!had && before.empty()) {
            Take there = *e.value;
            rateAudioTake(there, take->playrate);
            if (there.startOffset != take->startOffset)
                rebaseAudioTake(there, audioItemAt(there, take->startOffset));
            changed.emplace_back(here, std::move(there.stretchMarkers));
        }
    }
    // Files whose takes sound on the branch as that build stretched them, or do so no more.
    std::vector<Id> unknown, known;
    for (const auto& e : at.branchAfter.media) {
        const Id here = at.here(e.id);
        const MediaSource* md = step.session.media.find(here);
        if (warpsAsNow(at.minor) || !md || frozenOwner(step.session, here)) continue;
        if (e.value->recording == kRecordingUnknown) {
            if (md->recording.empty()) unknown.push_back(here);
        } else if (e.value->recording.empty() && md->recording == kRecordingUnknown) {
            const MediaSource* was = at.branchBefore.media.find(e.id);
            if (was && was->recording == kRecordingUnknown && sameTakes(at, step.session, e.id))
                known.push_back(here);
        }
    }
    EditTxn txn(step.session, step.session.version);
    for (const Id id : unknown)
        txn.modify<MediaSource>(id, [](MediaSource& md) { md.recording = kRecordingUnknown; });
    for (const Id id : known)
        txn.modify<MediaSource>(id, [](MediaSource& md) { md.recording.clear(); });
    for (auto& [id, markers] : changed)
        txn.modify<Take>(id, [&](Take& take) { take.stretchMarkers = std::move(markers); });
    return changeStep(step, txn);
}

Status changeStep(Replayed& step, EditTxn& txn) {
    if (txn.changes().empty()) return okStatus();
    auto changes = coalesce(step.changes, txn.changes());
    auto session = txn.commit();
    if (!session) return std::move(session).error();
    step.session = std::move(*session);
    step.changes = std::move(changes);
    return okStatus();
}

}  // namespace supple::model
