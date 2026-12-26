// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording/song_map.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>

namespace supple::engine::detail {

namespace {
// How far the kept anchors may lead from the dropped ones, in seconds: of a machine whose clock
// sways, and of the project's own playrate.
constexpr double kAnchorTolerance = 0.00025, kPlayrateTolerance = 0.00001;
// A clock sways, so its speed shows only over some distance.
constexpr double kSpeedSeconds = 0.02;
// No transport moves faster or slower than this, but a damaged file may say so.
constexpr double kMostSpeed = 16;

double speedBetween(const RecordedAnchor& a, const RecordedAnchor& b) {
    return (b.timeline - a.timeline) / static_cast<double>(b.fileFrame - a.fileFrame);
}

// The first anchor at `frame` of the file or later.
auto anchorFrom(std::span<const RecordedAnchor> anchors, std::int64_t frame) {
    return std::lower_bound(
        anchors.begin(), anchors.end(), frame,
        [](const RecordedAnchor& a, std::int64_t f) { return a.fileFrame < f; });
}

// The anchors [first, last) that belong to run `k`: from its first frame to the next run's.
std::span<const RecordedAnchor> anchorsOf(std::span<const RecordedSegment> segments,
                                          std::span<const RecordedAnchor> anchors, std::size_t k) {
    const auto first = k ? anchorFrom(anchors, segments[k].fileFrame) : anchors.begin();
    const auto last =
        k + 1 < segments.size() ? anchorFrom(anchors, segments[k + 1].fileFrame) : anchors.end();
    return {first, std::max(first, last)};
}

// Where a run begins, by its own anchor if there is one: a segment names a whole frame.
RecordedAnchor beginOf(const RecordedSegment& run, std::span<const RecordedAnchor> anchors) {
    const auto own = anchorFrom(anchors, run.fileFrame);
    if (own != anchors.end() && own->fileFrame == run.fileFrame) return *own;
    return {run.fileFrame, static_cast<double>(run.timeline)};
}

// Up to a wrap the song went to the loop's end, and as far beyond it as the next run starts late.
RecordedAnchor wrapAt(const RecordedAnchor& next, const RecordedLoop& loop) {
    return {next.fileFrame, static_cast<double>(loop.end) + next.timeline - double(loop.start)};
}
}  // namespace

std::vector<RecordedAnchor> thinned(std::span<const RecordedAnchor> points, double tolerance) {
    if (points.size() < 3) return {points.begin(), points.end()};
    std::vector<RecordedAnchor> kept{points.front()};
    // The speeds at which a line from the last kept point passes close enough
    // to every point since.
    constexpr double kAny = std::numeric_limits<double>::infinity();
    double slowest = -kAny, fastest = kAny;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const double speed = speedBetween(kept.back(), points[i]);
        if (speed < slowest || speed > fastest) {
            kept.push_back(points[i - 1]);
            slowest = -kAny;
            fastest = kAny;
        }
        const RecordedAnchor& from = kept.back();
        const double around = tolerance / static_cast<double>(points[i].fileFrame - from.fileFrame);
        slowest = std::max(slowest, speedBetween(from, points[i]) - around);
        fastest = std::min(fastest, speedBetween(from, points[i]) + around);
    }
    kept.push_back(points.back());
    return kept;
}

FileRuns fileRuns(std::int64_t start, std::int64_t shift, std::int64_t frames, double rate,
                  std::span<const RecordedSegment> runs, std::span<const RecordedAnchor> anchors,
                  bool atPlayrate) {
    FileRuns out;
    if (frames <= 0) return out;
    out.segments.reserve(runs.size() + 1);
    out.segments.push_back({0, start, RecordedLoop{}});
    std::vector<RecordedSegment> later;  // begun after the file's end
    for (RecordedSegment run : runs) {
        run.fileFrame += shift;
        (run.fileFrame < frames ? out.segments : later).push_back(run);
    }
    if (anchors.empty()) return out;
    std::vector<RecordedAnchor> all;
    all.reserve(anchors.size() + 1);
    const auto add = [&](RecordedAnchor a) {
        a.fileFrame += shift;
        if (a.fileFrame >= 0 && (all.empty() || a.fileFrame > all.back().fileFrame))
            all.push_back(a);
    };
    if (anchors.front().fileFrame > 0)  // capture began a round trip into the file
        add({0, static_cast<double>(start + shift)});
    for (const RecordedAnchor& a : anchors) add(a);
    const auto beyond = std::find_if(
        all.begin(), all.end(), [&](const RecordedAnchor& a) { return a.fileFrame >= frames; });
    std::optional<RecordedAnchor> next;
    if (!atPlayrate) {
        // The speed of a clock that sways says no less than where it is next.
    } else if (later.empty() ||
               (beyond != all.end() && beyond->fileFrame < later.front().fileFrame)) {
        if (beyond != all.end()) next = *beyond;
    } else if (const auto& loop = later.front().loop; loop && loop->active()) {
        next = wrapAt(beginOf(later.front(), all), *loop);
    }
    all.erase(beyond, all.end());
    if (next) all.push_back(*next);
    const double tolerance = rate * (atPlayrate ? kPlayrateTolerance : kAnchorTolerance);
    for (std::size_t k = 0; k < out.segments.size(); ++k) {
        const RecordedSegment& run = out.segments[k];
        const auto own = anchorsOf(out.segments, all, k);
        std::vector<RecordedAnchor> line(own.begin(), own.end());
        // A later run's start is a point of its own line, which its segment says well enough.
        const RecordedAnchor begins = beginOf(run, all);
        if (k && (line.empty() || line.front().fileFrame > begins.fileFrame))
            line.insert(line.begin(), begins);
        const double off = begins.timeline - static_cast<double>(run.timeline);
        const bool known = k && (!atPlayrate || std::abs(off) < .001);
        const auto kept = thinned(line, tolerance);
        out.anchors.insert(out.anchors.end(), kept.begin() + (known ? 1 : 0), kept.end());
    }
    return out;
}

SongMap::SongMap(std::span<const RecordedAnchor> points, double rate) {
    for (const RecordedAnchor& p : points) {
        if (!points_.empty()) {
            const RecordedAnchor& last = points_.back();
            if (p.fileFrame <= last.fileFrame || p.timeline <= last.timeline) continue;
            const double speed = speedBetween(last, p);
            if (speed > kMostSpeed || speed < 1 / kMostSpeed) continue;
        }
        points_.push_back(p);
    }
    if (points_.empty()) points_.emplace_back();
    if (points_.size() < 2) return;
    const auto enough = static_cast<std::int64_t>(rate * kSpeedSeconds);
    const RecordedAnchor *first = &points_.back(), *last = &points_.front();
    for (const RecordedAnchor& p : points_)
        if (p.fileFrame - points_.front().fileFrame > enough) {
            first = &p;
            break;
        }
    for (const RecordedAnchor& p : points_)
        if (points_.back().fileFrame - p.fileFrame > enough) last = &p;
    before_ = speedBetween(points_.front(), *first);
    after_ = speedBetween(*last, points_.back());
}

double SongMap::songAt(double fileFrame) const {
    const auto next = std::upper_bound(
        points_.begin(), points_.end(), fileFrame,
        [](double f, const RecordedAnchor& p) { return f < static_cast<double>(p.fileFrame); });
    const RecordedAnchor& from = next == points_.begin() ? *next : *std::prev(next);
    const double speed = next == points_.begin() ? before_
                         : next == points_.end() ? after_
                                                 : speedBetween(from, *next);
    return from.timeline + (fileFrame - static_cast<double>(from.fileFrame)) * speed;
}

SongMap songMap(std::span<const RecordedSegment> segments, std::span<const RecordedAnchor> anchors,
                std::size_t k, double rate) {
    if (segments.empty()) return anchors.empty() ? SongMap() : SongMap(anchors, rate);
    const RecordedAnchor start = beginOf(segments[k], anchors);
    if (anchors.empty()) return SongMap(start);
    const auto own = anchorsOf(segments, anchors, k);
    std::vector<RecordedAnchor> points;
    points.reserve(own.size() + 2);
    // The first run's start is only assumed: what comes in then was heard a round trip earlier,
    // and how far the song got since depends on its speed.
    if (own.empty() || (k && own.front().fileFrame > start.fileFrame)) points.push_back(start);
    points.insert(points.end(), own.begin(), own.end());
    if (k + 1 < segments.size())
        if (const auto& loop = segments[k + 1].loop; loop && loop->active())
            points.push_back(wrapAt(beginOf(segments[k + 1], anchors), *loop));
    return {points, rate};
}

}  // namespace supple::engine::detail
