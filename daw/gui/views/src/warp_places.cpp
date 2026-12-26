// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/warp_places.h"

#include <utility>

#include "supple/model/audio_warp.h"

namespace supple::views {

std::vector<WarpPlace> warpPlaces(const model::Take& take, double seconds, double loop) {
    // What the command makes of the map before it edits it: which markers are inner ones, and
    // their numbers.
    model::Take anchored = take;
    if (!anchored.stretchMarkers.empty()) model::anchorWarp(anchored, seconds, loop);
    const model::AudioWarpMap map(anchored, loop);
    std::vector<WarpPlace> out;
    if (take.transients)
        for (double source : take.transients->positions)
            out.push_back({{}, source, map.itemAt(source)});
    const auto& markers = anchored.stretchMarkers;
    for (std::size_t i = 1; i + 1 < markers.size(); ++i)
        out.push_back({i, markers[i].sourcePos, markers[i].itemPos});
    return out;
}

EditStep moveWarp(model::Id take, const WarpPlace& place, double at) {
    auto args = json::Value::object({{"take", take.str()}, {"item_pos", at}});
    if (place.marker)
        args["index"] = static_cast<std::uint64_t>(*place.marker);
    else
        args["source_pos"] = place.source;
    return {place.marker ? "take.stretch.move" : "take.stretch.add", std::move(args)};
}

}  // namespace supple::views
