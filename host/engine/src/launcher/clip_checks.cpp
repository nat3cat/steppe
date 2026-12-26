// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/clip_checks.h"

#include "supple/model/launcher.h"
#include "supple/model/schemas.h"

namespace supple::engine {
using model::Id;

Status checkClipTrack(const model::Session& s, Id track, const std::string& path) {
    const model::Track* tr = s.tracks.find(track);
    if (tr && tr->type != model::StripType::Channel)
        return Error("clip.track",
                     track.str() + " is a " + std::string(model::stripTypeName(tr->type)) +
                         "; clips live on channels",
                     path, "choose a channel; busses and masters hold no clips");
    return {};
}

Status checkCellFree(const model::Session& s, Id track, Id scene, const std::string& path,
                     std::optional<Id> except) {
    if (const auto there = model::clipAt(s, track, scene); there && there != except)
        return Error("clip.occupied",
                     there->str() + " is already in " + track.str() + "'s " + scene.str(), path,
                     "choose an empty cell, or remove " + there->str() + " first (clip.remove)");
    return {};
}

void warnClipsRemoved(cmd::Context& ctx, const std::vector<Id>& clips, const std::string& path) {
    if (clips.empty()) return;
    std::string list;
    for (Id id : clips) list += (list.empty() ? "" : ", ") + id.str();
    ctx.warn("clip.removed",
             std::string(clips.size() == 1 ? "removed clip " : "removed clips ") + list +
                 " with their takes",
             path);
}

}  // namespace supple::engine
