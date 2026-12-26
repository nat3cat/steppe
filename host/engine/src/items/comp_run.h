// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Comping one run of pieces: cut where the take changes,
// with a crossfade centred on every seam between takes.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "supple/cmd/bus.h"
#include "supple/model/comp.h"

namespace supple::engine {

// Samples [lo, hi) of the timeline play the take at `index` in their item.
struct CompSpan {
    std::int64_t lo = 0, hi = 0;
    std::size_t index = 0;
};
struct CompEdit {
    std::vector<CompSpan> spans;  // in time order, inside the run, not overlapping
    // Without both, the seams the spans leave alone stay as they are, and the ones
    // they make or move take the run's own crossfade; else every seam is rebuilt.
    std::optional<double> crossfade;  // seconds
    std::optional<model::FadeShape> shape;
};

// Edits the run in the open transaction; the pieces it is afterwards. `before` is
// the session the runs of a whole group were found in: a member's pieces still have
// the warp peers there that another's lost as it was edited. `who` begins the
// warnings: "on tr_2 (Drums): ".
Result<std::vector<model::CompPiece>> comp(cmd::Context& ctx, const model::Session& before,
                                           const std::vector<model::CompPiece>& run,
                                           const CompEdit& edit, const std::string& who);

}  // namespace supple::engine
