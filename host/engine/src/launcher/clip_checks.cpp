// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/clip_checks.h"

#include "supple/model/audio_warp.h"

namespace supple::engine {
using model::Id;

Status checkClipTakeUnwarped(const model::Session& s, Id take, const std::string& path) {
    const model::Take* tk = s.takes.find(take);
    if (tk && (!tk->stretchMarkers.empty() || !tk->warpPeers.empty() || model::activeWarp(*tk)))
        return Error("clip.unsupported", take.str() + " is warped, and clips do not warp", path,
                     "reset its warp first (audio.warp.reset), or keep it on the timeline");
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
