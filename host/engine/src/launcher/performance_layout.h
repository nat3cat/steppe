// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One track of a captured performance as items (launch_commit.h).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "launcher/launch_commit.h"
#include "supple/model/session.h"
#include "supple/time/timeline.h"

namespace supple::engine {

// Where a running frame of the capture is in the song, which its transport loop
// folds, and on the timeline, which it does not.
class PerformanceClock {
  public:
    PerformanceClock(const CapturedPerformance& perf, std::shared_ptr<const time::TimeMap> map);

    // The song position heard at running frame `f`, a sample.
    std::int64_t song(std::int64_t f) const;
    // The first loop wrap after `f`; INT64_MAX when none comes.
    std::int64_t nextWrap(std::int64_t f) const;
    // The timeline beat of a sample, and of a running frame.
    double beatAt(double sample) const { return map_->beatAt(sample / rate_); }
    double beatOfFrame(std::int64_t f) const { return beatAt(double(start_ + f)); }
    // How long the song takes from one beat to another.
    std::int64_t samplesBetween(double from, double to) const {
        return time::samplesAt(map_->secondsAt(to) - map_->secondsAt(from), rate_);
    }
    // Whether what is written at `beat` plays in an item that ends at beat `end`. At its end an
    // item plays nothing, and what lies less than a sample before it may round to that. (The
    // project may play at another rate than the capture's.)
    bool playsBefore(double beat, double end) const {
        constexpr double kSample = 1.0 / 22050;
        return map_->secondsAt(end) - map_->secondsAt(beat) > kSample;
    }
    // Where a launch lands: its own beat where that is exact, else its frame's.
    double beatOfLaunch(const CapturedLaunch& launch) const;
    // Where content heard at song beat `songBeat`, frame `f`, lands: the song's
    // own beat until the first wrap, then the timeline's.
    double timelineBeat(std::int64_t f, double songBeat) const {
        return f < firstWrap_ ? songBeat : beatOfFrame(f);
    }

    double rate() const { return rate_; }
    std::int64_t start() const { return start_; }
    bool looping() const { return looping_; }
    // The switch crossfade, in samples.
    std::int64_t switchFade() const { return switchFade_; }
    const std::shared_ptr<const time::TimeMap>& map() const { return map_; }

  private:
    std::shared_ptr<const time::TimeMap> map_;
    double rate_;
    std::int64_t start_, switchFade_;
    bool looping_;
    std::int64_t loopStart_ = 0, loopLength_ = 0, firstWrap_ = INT64_MAX;
};

struct PerformanceTrack {
    const CapturedPerformance& perf;
    const PerformanceClock& clock;
    model::Id track;
    std::vector<const CapturedLaunch*> launches;  // in frame order, one a frame
    bool pooled = false;
    // How far from a cut a stretch converter live still read, in samples.
    std::int64_t converterReach = 0;
};
// Lays the track's clip, stopped and held stretches over its arrangement.
// Adds to `done` its items and mismatches, and moves its end past a fade-out
// that plays out. Whether launched audio was laid or an audio item was cut.
Result<bool> layPerformanceTrack(cmd::Context& ctx, const PerformanceTrack& in, CommitDone& done);

// Where a launch is in the performance, for an error's path.
std::string launchPath(const CapturedPerformance& perf, const CapturedLaunch& launch);

}  // namespace supple::engine
