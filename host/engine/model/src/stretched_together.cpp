// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/stretched_together.h"

#include <algorithm>
#include <cmath>

#include "supple/model/audio_warp.h"

namespace supple::model {

namespace {
const MediaSource* mediaOf(const Session& s, const Take& take) {
    return take.source && take.source->kind == Kind::Media ? s.media.find(*take.source) : nullptr;
}

// The same markers, wherever the first is in the source and in the item.
bool sameShape(const std::vector<StretchMarker>& a, const std::vector<StretchMarker>& b) {
    const auto same = [](double x, double y) { return std::abs(x - y) < 1e-9; };  // seconds
    return std::equal(
        a.begin(), a.end(), b.begin(), b.end(),
        [&](const StretchMarker& x, const StretchMarker& y) {
            return same(x.itemPos - a.front().itemPos, y.itemPos - b.front().itemPos) &&
                   same(x.sourcePos - a.front().sourcePos, y.sourcePos - b.front().sourcePos);
        });
}
}  // namespace

StretchedTogether::StretchedTogether(const Session& session) : session_(session) {
    for (const auto& e : session.takes)
        if (const auto* media = mediaOf(session, *e.value); media && !media->recording.empty())
            recordings_[media->recording].push_back(e.id);
    if (!recordings_.empty()) owners_.emplace(session);
}

bool StretchedTogether::alike(Id one, Id other) const {
    const Take &a = *session_.takes.find(one), &b = *session_.takes.find(other);
    if (!b.warpPeers.empty() || !stretched(b) || a.playrate != b.playrate || a.pitch != b.pitch ||
        activeWarp(a) != activeWarp(b))
        return false;
    if (!activeWarp(a)) return true;
    const auto itemOf = [&](Id take) {
        const auto owner = owners_->of(take);
        return owner ? session_.items.find(*owner) : nullptr;
    };
    const Item *x = itemOf(one), *y = itemOf(other);
    return x && y && x->loop == y->loop &&
           loopSeconds(session_, *x, a) == loopSeconds(session_, *y, b) &&
           sameShape(a.stretchMarkers, b.stretchMarkers);
}

std::vector<Id> StretchedTogether::with(Id id) const {
    const Take* take = session_.takes.find(id);
    if (!take || !take->warpPeers.empty()) return take ? take->warpPeers : std::vector<Id>{id};
    const auto* media = mediaOf(session_, *take);
    const auto found = media ? recordings_.find(media->recording) : recordings_.end();
    if (found == recordings_.end() || !stretched(*take)) return {id};
    std::vector<Id> out;
    for (const Id other : found->second)
        if (other == id || alike(id, other)) out.push_back(other);
    return out;
}

std::set<Id> StretchedTogether::with(const std::set<Id>& takes) const {
    std::set<Id> out = takes;
    for (const Id take : takes)
        for (const Id other : with(take)) out.insert(other);
    return out;
}

}  // namespace supple::model
