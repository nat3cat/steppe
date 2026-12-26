// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The stretch markers and hits of a take that can be dragged, in an item and in a clip's editor.
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "supple/model/session.h"
#include "supple/views/item_gestures.h"

namespace supple::views {

// A stretch marker, or a hit, which becomes one.
struct WarpPlace {
    std::optional<std::size_t> marker;  // its number, as take.stretch.move counts them
    double source = 0, at = 0;          // seconds of the source, and of the take's content
    bool operator==(const WarpPlace&) const = default;
};

// Those of a take of which `seconds` are played, round and round `loop` seconds of its audio unless
// that is 0. The hits come first. The markers at the ends of what is played stay there.
std::vector<WarpPlace> warpPlaces(const model::Take& take, double seconds, double loop);

// The command that puts `place` at `at` of the content.
EditStep moveWarp(model::Id take, const WarpPlace& place, double at);

}  // namespace supple::views
