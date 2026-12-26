// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_warps.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "supple/model/audio_warp.h"
#include "supple/model/freeze.h"
#include "supple/model/take_owner.h"
#include "version_objects.h"

namespace supple::model {

namespace {
Id nameHere(const ReplayedStep& at, Id there) {
    const auto found = at.remap.find(there);
    return found == at.remap.end() ? there : found->second;
}
}  // namespace

bool editedNothing(const Session& branchBefore, const Version& step) {
    return !step.changes.empty() && std::ranges::all_of(step.changes, [&](const Change& c) {
        return c.op == Change::Op::Update && c.id.kind == Kind::Take &&
               objectJson(branchBefore, c.id) == objectJson(*step.session, c.id);
    });
}

Status keepWarps(const ReplayedStep& at, Replayed& step) {
    const std::vector<StretchMarker> none;
    const auto markersOf = [&](const Session& s, Id take) -> const std::vector<StretchMarker>& {
        const Take* found = s.takes.find(take);
        return found ? found->stretchMarkers : none;
    };
    std::vector<std::pair<Id, std::vector<StretchMarker>>> changed;
    for (const auto& e : at.branchAfter.takes) {
        const Id here = nameHere(at, e.id);
        const Take* take = step.session.takes.find(here);
        if (!take || take->stretchMarkers.empty() == e.value->stretchMarkers.empty()) continue;
        const auto owner = takeOwner(step.session, here);
        const Item* item = owner ? step.session.items.find(*owner) : nullptr;
        if (!item || item->loop != e.value->stretchMarkers.empty()) continue;
        const bool had = !markersOf(at.branchBefore, e.id).empty();
        const auto& before =
            at.branchBefore.takes.contains(e.id) ? markersOf(at.before, here) : none;
        if (e.value->stretchMarkers.empty()) {
            if (had)
                changed.emplace_back(here, none);
            else if (take->stretchMarkers != before)  // given to what looped already
                changed.emplace_back(here, before);
        } else if (!had && before.empty()) {
            Take there = *e.value;
            rateAudioTake(there, take->playrate);
            if (there.startOffset != take->startOffset)
                rebaseAudioTake(there, audioItemAt(there, take->startOffset));
            changed.emplace_back(here, std::move(there.stretchMarkers));
        }
    }
    std::vector<Id> unknown;  // files whose takes sound on the branch as that build stretched them
    for (const auto& e : at.branchAfter.media) {
        if (e.value->recording != kRecordingUnknown) continue;
        const Id here = nameHere(at, e.id);
        const MediaSource* md = step.session.media.find(here);
        if (md && md->recording.empty() && !frozenOwner(step.session, here))
            unknown.push_back(here);
    }
    if (changed.empty() && unknown.empty()) return okStatus();
    EditTxn txn(step.session, step.session.version);
    for (const Id id : unknown)
        txn.modify<MediaSource>(id, [](MediaSource& md) { md.recording = kRecordingUnknown; });
    for (auto& [id, markers] : changed)
        txn.modify<Take>(id, [&](Take& take) { take.stretchMarkers = std::move(markers); });
    auto changes = coalesce(step.changes, txn.changes());
    auto session = txn.commit();
    if (!session) return std::move(session).error();
    step.session = std::move(*session);
    step.changes = std::move(changes);
    return okStatus();
}

}  // namespace supple::model
