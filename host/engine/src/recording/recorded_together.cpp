// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording/recorded_together.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "recording/song_map.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"

namespace supple::engine::detail {

namespace {
// The runs that began within the first `frames` of a file.
std::vector<RecordedSegment> runsWithin(const RecordedTake& take, std::int64_t frames) {
    std::vector<RecordedSegment> runs = take.segments;
    if (runs.empty()) runs.push_back({0, take.startSample});
    std::erase_if(runs, [&](const RecordedSegment& run) { return run.fileFrame >= frames; });
    return runs;
}

// Whether `take` was where in the song the anchors of `other` say it was.
bool follows(const RecordedTake& take, const RecordedTake& other, std::int64_t frames) {
    const auto runs = runsWithin(take, take.frames);
    const double most = .002 * take.sampleRate;  // each file keeps the anchors that suffice
    return std::all_of(other.anchors.begin(), other.anchors.end(),
                       [&](const RecordedAnchor& anchor) {
                           if (anchor.fileFrame >= frames) return true;
                           std::size_t k = 0;
                           while (k + 1 < runs.size() && runs[k + 1].fileFrame <= anchor.fileFrame)
                               ++k;
                           const double at = songMap(runs, take.anchors, k, take.sampleRate)
                                                 .songAt(static_cast<double>(anchor.fileFrame));
                           return std::abs(at - static_cast<double>(anchor.timeline)) <= most;
                       });
}

bool madeTogether(const RecordedTake& a, const RecordedTake& b) {
    const std::int64_t frames = std::min(a.frames, b.frames);
    const auto same = [](const RecordedSegment& x, const RecordedSegment& y) {
        return x.fileFrame == y.fileFrame && x.timeline == y.timeline && x.loop == y.loop;
    };
    const auto x = runsWithin(a, frames), y = runsWithin(b, frames);
    return a.track != b.track && a.startSample == b.startSample && a.sampleRate == b.sampleRate &&
           a.loop == b.loop && std::equal(x.begin(), x.end(), y.begin(), y.end(), same) &&
           follows(a, b, frames) && follows(b, a, frames);
}
}  // namespace

void nameRecordings(std::vector<RecordedTake>& takes) {
    std::vector<std::vector<RecordedTake*>> recordings;
    for (RecordedTake& take : takes) {
        if (take.isMidi || take.frames <= 0 || take.file.empty()) continue;
        const auto found =
            std::find_if(recordings.begin(), recordings.end(), [&](const auto& recording) {
                return std::all_of(
                    recording.begin(), recording.end(),
                    [&](const RecordedTake* other) { return madeTogether(take, *other); });
            });
        if (found == recordings.end())
            recordings.push_back({&take});
        else
            found->push_back(&take);
    }
    for (const auto& recording : recordings) {
        if (recording.size() < 2) continue;
        // The files tell this recording from any other. Their names alone don't: they are
        // free again once a save has moved the files.
        std::vector<std::string> names;
        for (const RecordedTake* take : recording)
            names.push_back(take->file.filename().generic_string() + "|" +
                            fileIdentity(take->file).value_or(""));
        std::sort(names.begin(), names.end());
        std::string all = std::to_string(recording.front()->startSample);
        for (const std::string& name : names) all += "/" + name;
        const std::string made = sha256Hex(all).substr(0, 16);
        for (RecordedTake* take : recording) take->recording = made;
    }
}

const RecordedTake& longestOf(const std::vector<RecordedTake>& takes, const RecordedTake& take) {
    const RecordedTake* longest = &take;
    if (!take.recording.empty())
        for (const RecordedTake& other : takes)
            if (other.recording == take.recording && other.frames > longest->frames)
                longest = &other;
    return *longest;
}

}  // namespace supple::engine::detail
