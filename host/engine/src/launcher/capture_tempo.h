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

// `c` with the beats its launches have in `now`, where the tempo that came left the song at its
// seconds.
LaunchCapture atSeconds(LaunchCapture c, double rate,
                        const std::shared_ptr<const time::TimeMap>& was,
                        const std::shared_ptr<const time::TimeMap>& now);
// `c` as if the same launches had been made on the same beats in `now`; `loop`: what its own is
// there, if that is known.
LaunchCapture onBeats(const LaunchCapture& c, double rate, const model::Session& now,
                      const std::optional<LoopRange>& loop = {});
// `parts` as one capture in the tempo of the last: a new one came between each two, with the song
// on its beat. Where the audio of a clip was not stretched with it, and so went on at another place
// than its launch leads to, that is listed as a launch there.
LaunchCapture joined(const std::vector<LaunchCapture>& parts, double rate);

}  // namespace supple::engine::detail
