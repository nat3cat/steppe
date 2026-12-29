// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A warped audio clip as it plays round and round.
#pragma once

#include <functional>
#include <vector>

#include "playrate/stretch.h"
#include "supple/base/result.h"
#include "supple/model/clip_window.h"

namespace supple::engine {

// What one period of a clip plays of its source, laid end to end, and when. Where a loop inside the
// clip goes back in the source this only goes on, and so it does into the next period.
struct ClipPass {
    struct Run {
        double source;  // where in the audio it begins
        double at;      // and where among the runs, both in seconds of the source
    };
    std::vector<Run> runs;
    double seconds = 0;  // of all runs
    model::Take map;     // the take, its markers from a place among the runs to one in the period

    // The runs in frames: where in the audio each begins, and how long it is.
    struct Frames {
        std::int64_t source, count;
    };
    std::vector<Frames> frames(double rate) const;
};

// `take` in a clip that repeats `window`. `loop` is how long its audio is if the window is all of
// it (model::loopSeconds): a run then goes on past its end, to be read round.
Result<ClipPass> clipPass(const model::Take& take, const model::ClipWindow& window, double loop);

// Gets `count` frames of run `run` from its frame `first` on, as they were read, to give what is
// heard otherwise where one run goes on in the next.
using RunSeams = std::function<void(std::size_t run, std::int64_t first, std::size_t count,
                                    float* const* channels)>;

// `frames` of a period, from `audio` that is read from any frame of the source. It is stretched as
// one with what comes before and after it, and its end fades into what leads up to its start:
// played again and again it has no seam that the source doesn't have there.
Status playRound(ClipPass pass, const FrameInput& audio, std::int64_t frames,
                 const FrameOutput& out, const RunSeams& seams = {},
                 const std::function<bool()>& cancelled = {});

}  // namespace supple::engine
