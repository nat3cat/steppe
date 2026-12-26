// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: where in the song the frames of a recording were heard, also when it
// didn't move one frame per frame: at a master playrate, or while the transport
// followed another machine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "supple/engine/recording_types.h"

namespace supple::engine::detail {

// The runs and anchors of a file.
struct FileRuns {
    std::vector<RecordedSegment> segments;
    std::vector<RecordedAnchor> anchors;
};
// From what was captured, a file's frame F being captured at F - shift: the
// first run from `start` on, then those of `runs` (after the first) and the
// `anchors` that lie within the file's `frames`. Only the anchors that say something
// the lines between the others don't are kept. Those of the project's own playrate say
// it to the frame, and one after the file's end says how the last run went on.
FileRuns fileRuns(std::int64_t start, std::int64_t shift, std::int64_t frames, double rate,
                  std::span<const RecordedSegment> runs, std::span<const RecordedAnchor> anchors,
                  bool atPlayrate);

// Of points on a line in straight pieces, those that keep it within `tolerance`
// frames of the song; the first and the last are among them.
std::vector<RecordedAnchor> thinned(std::span<const RecordedAnchor> points, double tolerance);

// One run: file frames to song frames and back.
class SongMap {
  public:
    // One frame per frame from `start` on.
    explicit SongMap(RecordedAnchor start = {}) : points_{start} {}
    // Through `points`, and before the first and after the last at the speed
    // around there. A point the song can't have moved to is passed over.
    SongMap(std::span<const RecordedAnchor> points, double rate);

    double songAt(double fileFrame) const;
    std::span<const RecordedAnchor> points() const { return points_; }

  private:
    std::vector<RecordedAnchor> points_;  // never empty; both rise
    double before_ = 1, after_ = 1;       // song frames per file frame
};
// Run `k` of a file, or a file's only one if `segments` is empty.
SongMap songMap(std::span<const RecordedSegment> segments, std::span<const RecordedAnchor> anchors,
                std::size_t k, double rate);

}  // namespace supple::engine::detail
