// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/audio_args.h"

#include <algorithm>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/audio_warp.h"
#include "supple/model/take_owner.h"

namespace supple::engine {

Result<Id> audioTake(const model::Session& s, const std::string& text) {
    auto id = existing<model::Take>(s, text, "/take");
    if (!id) return id;
    const auto& take = *s.takes.find(*id);
    if (!take.source || !s.media.contains(*take.source))
        return Error("audio.source", "take has no audio source", "/take", "choose an audio take");
    SUPPLE_TRY(checkUnlockedTake(s, *id, "/take"));
    return id;
}

Result<std::vector<Id>> audioItems(const model::Session& s, const std::vector<std::string>& names) {
    std::vector<Id> ids;
    for (std::size_t k = 0; k < names.size(); ++k)
        SUPPLE_TRY(refuseClip(names[k], "/items/" + std::to_string(k),
                              "lay the clip on the timeline first (item.add {clip}); clips do "
                              "not warp"));
    for (const auto& name : names) {
        auto id = existing<model::Item>(s, name, "/items");
        if (!id) return std::move(id).error();
        SUPPLE_TRY(checkUnlocked(s, *id, "/items"));
        const auto& item = *s.items.find(*id);
        if (!item.activeTake)
            return Error("audio.source", "item has no active take", "/items",
                         "activate an audio take");
        SUPPLE_TRY(audioTake(s, item.activeTake->str()));
        if (std::find(ids.begin(), ids.end(), *id) != ids.end())
            return Error("audio.items", "duplicate item", "/items", "include each item once");
        ids.push_back(*id);
    }
    if (ids.empty())
        return Error("audio.items", "no items supplied", "/items",
                     "supply at least one audio item");
    return ids;
}

const model::Item* itemOfTake(const model::Session& s, Id take) {
    const auto owner = model::takeOwner(s, take);
    return owner ? s.items.find(*owner) : nullptr;
}

Status checkWarpable(const model::Session& s, Id id) {
    if (clipKindOfTake(s, id))
        return Error("clip.unsupported", id.str() + " belongs to a clip, and clips do not warp",
                     "/take",
                     "lay the clip on the timeline first (item.add {clip}), then warp "
                     "the item's take");
    const auto* take = s.takes.find(id);
    const auto* item = itemOfTake(s, id);
    if (!take || !item || item->loop || !take->preservePitch || take->pitchMode != "signalsmith")
        return Error("warp.mode", "warping needs nonlooped pitch-preserving audio", "/take",
                     "disable item looping and set preserve_pitch true and pitch_mode signalsmith");
    return model::validateWarpMap(*take, "/take");
}

void leaveWarpBundle(model::EditTxn& t, const model::Session& s, Id take) {
    for (Id peer : s.takes.find(take)->warpPeers)
        if (s.takes.contains(peer))
            t.modify<model::Take>(peer, [&](model::Take& p) {
                std::erase(p.warpPeers, take);
                if (p.warpPeers.size() < 2 || peer == take) p.warpPeers.clear();
            });
}

}  // namespace supple::engine
