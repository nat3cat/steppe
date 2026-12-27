// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A capture of launches in another tempo than it was heard in, or in several (launcher.md).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "supple/engine/launch.h"
#include "supple/model/session.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {

// The sample at which a render or an executor plays `beat`.
std::int64_t sampleOfBeat(const time::TimeMap& map, double beat, double rate);
// The count nearest to `count` at which a song that counts from `start` under `loop` is at
// `sample`.
std::int64_t countAt(std::int64_t count, std::int64_t start, const LoopRange& loop,
                     std::int64_t sample);

// `c` in the tempo of `now`, which left the song at its seconds: each launch begins where it was
// heard, as far into its clip.
LaunchCapture atSeconds(const LaunchCapture& c, double rate, const model::Session& now);
// `c` as if the same launches had been made on the same beats in `now`; `loop`: what its own is
// there, if that is known.
LaunchCapture onBeats(const LaunchCapture& c, double rate, const model::Session& now,
                      const std::optional<LoopRange>& loop = {});
// What was heard in one tempo, and whether the one that ended it left the song at its seconds.
struct HeardInTempo {
    LaunchCapture capture;
    bool leftAtSeconds = false;
};
// `parts` as one capture in the tempo of the last. Where a clip went on at another place than its
// launch leads to in that one (audio that was not stretched with a tempo that came, and all that
// was launched before one that left the song at its seconds), it is listed as a launch there.
LaunchCapture joined(std::vector<HeardInTempo> parts, double rate);

}  // namespace supple::engine::detail
