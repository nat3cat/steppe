// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/audio_args.h"

#include <algorithm>
#include <cmath>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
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
    for (const auto& name : names) {
        auto id = existingOwner(s, name, "/items");
        if (!id) return std::move(id).error();
        if (id->kind == model::Kind::Item) SUPPLE_TRY(checkUnlocked(s, *id, "/items"));
        const auto active = ownerActiveTake(s, *id);
        if (!active)
            return Error("audio.source", name + " has no active take", "/items",
                         "activate an audio take");
        SUPPLE_TRY(audioTake(s, active->str()));
        if (std::find(ids.begin(), ids.end(), *id) != ids.end())
            return Error("audio.items", "duplicate item", "/items", "include each item once");
        ids.push_back(*id);
    }
    if (ids.empty())
        return Error("audio.items", "no items supplied", "/items",
                     "supply at least one audio item");
    return ids;
}

AudioSpan audioSpan(const model::Session& s, Id owner, const model::Take& take) {
    if (const model::Clip* clip = s.clips.find(owner))
        return {0, model::contentPlayed(s, *clip, take), model::loopSeconds(s, *clip, take),
                model::clipWindow(s, *clip, take).from};
    const model::Item& item = *s.items.find(owner);
    const auto span = model::itemSpan(s, item);
    return {span.startSec, span.endSec - span.startSec, model::loopSeconds(s, item, take), 0};
}

void keepClipLoop(model::EditTxn& t, const model::Session& before, Id id) {
    const model::Clip& was = *before.clips.find(id);
    const model::Take* take = model::activeTake(before, &was);
    if (!take || model::loopSeconds(before, was, *take) == 0) return;
    const model::Session now = t.preview();
    const double pass = model::contentLength(now, *model::activeTake(now, now.clips.find(id)));
    if (pass == was.loop.length) return;
    const double times = was.length / was.loop.length;
    t.modify<model::Clip>(id, [&](model::Clip& clip) {
        clip.loop.length = pass;
        if (std::abs(times - std::round(times)) < 1e-6) clip.length = std::round(times) * pass;
    });
}

Status checkWarpable(const model::Session& s, Id id) {
    const auto* take = s.takes.find(id);
    if (!take || !model::takeOwner(s, id) || !model::warpable(*take))
        return Error("warp.mode",
                     "stretch markers can't move audio whose pitch is shifted by its speed",
                     "/take", "set pitch 0 or preserve_pitch true with take.set");
    return model::validateWarpMap(*take, "/take");
}

void leaveWarpBundle(model::EditTxn& t, const model::Session& s, Id take) {
    t.standsAlone(take);
    if (!s.takes.find(take)->warpedWith.empty())
        t.modify<model::Take>(take, [](model::Take& own) { own.warpedWith.clear(); });
    for (Id peer : s.takes.find(take)->warpPeers)
        if (s.takes.contains(peer))
            t.modify<model::Take>(peer, [&](model::Take& p) {
                std::erase(p.warpPeers, take);
                if (p.warpPeers.size() < 2 || peer == take) p.warpPeers.clear();
            });
}

}  // namespace supple::engine
