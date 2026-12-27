// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/capture_tempo.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <utility>

#include "launcher/performance_layout.h"

namespace supple::engine::detail {
namespace {

PerformanceClock clockOf(const LaunchCapture& c, double rate,
                         std::shared_ptr<const time::TimeMap> map) {
    CapturedPerformance p;
    p.sampleRate = rate;
    p.start = c.startSample;
    if (c.loop.active()) p.loop = CapturedLoop{c.loop.start, c.loop.end};
    return PerformanceClock(p, std::move(map));
}

class OnBeats {
  public:
    OnBeats(const LaunchCapture& c, double rate, const model::Session& now,
            const std::optional<LoopRange>& loop)
        : c_(c),
          rate_(rate),
          was_(*c.heardIn),
          now_(now),
          clock_(clockOf(c, rate, c.heardIn->timeMap)) {
        for (const LaunchLogEntry& e : c.launches)
            if (sampleOfBeat(*was_.timeMap, e.anchorBeat, rate) == e.anchorSample)
                exact_[e.anchorSample] = e.anchorBeat;
        loop_ = c.loop;
        if (loop)
            loop_ = *loop;
        else if (c.loop.active())
            loop_ = {sample(c.loop.start), sample(c.loop.end), true};
    }

    LaunchCapture moved() const {
        LaunchCapture out = c_;
        out.startSample = sample(c_.startSample);
        out.loop = loop_;
        out.frames = std::max<std::int64_t>(1, frame(c_.frames));
        if (c_.endsFrame) out.endsFrame = frame(*c_.endsFrame);
        for (LaunchLogEntry& e : out.launches) {
            const std::int64_t song = clock_.song(e.runningFrame);
            const std::int64_t into = song - e.anchorSample;
            e.runningFrame = std::min(frame(e.runningFrame), out.frames - 1);
            if (into != 0 && playsOn(e)) {
                // Audio at its own speed is as far into the clip as it was where it is first heard.
                e.anchorSample = sample(song) - into;
                e.anchorBeat = now_.timeMap->beatAt(double(e.anchorSample) / rate_);
            } else {
                e.anchorSample = sampleOfBeat(*now_.timeMap, e.anchorBeat, rate_);
            }
        }
        return out;
    }

  private:
    // Where a song sample goes. One that a launch is anchored at has that launch's beat, which its
    // rounding to a sample would lose.
    std::int64_t sample(std::int64_t song) const {
        const auto it = exact_.find(song);
        return sampleOfBeat(*now_.timeMap,
                            it != exact_.end() ? it->second : clock_.beatAt(double(song)), rate_);
    }
    std::int64_t frame(std::int64_t f) const {
        const std::int64_t wrap = clock_.nextWrap(0), start = sample(c_.startSample);
        if (f < wrap) return sample(c_.startSample + f) - start;
        const std::int64_t length = loop_.end - loop_.start;
        const std::int64_t passes = (f - wrap) / (c_.loop.end - c_.loop.start);
        return loop_.end - start + passes * length + sample(clock_.song(f)) - loop_.start;
    }
    // Whether `e` plays audio that the new tempo did not stretch.
    bool playsOn(const LaunchLogEntry& e) const {
        const bool plays = e.action == LaunchLogEntry::Action::Clip;
        const model::Clip* then = plays ? was_.clips.find(e.clip) : nullptr;
        const model::Clip* clip = plays ? now_.clips.find(e.clip) : nullptr;
        return then && clip && clip->kind == model::ClipKind::Audio && then->length == clip->length;
    }

    const LaunchCapture& c_;
    double rate_;
    const model::Session &was_, &now_;
    PerformanceClock clock_;
    LoopRange loop_;
    std::map<std::int64_t, double> exact_;
};

}  // namespace

std::int64_t sampleOfBeat(const time::TimeMap& map, double beat, double rate) {
    return time::samplesAt(map.secondsAt(beat), rate);
}

std::int64_t countAt(std::int64_t count, std::int64_t start, const LoopRange& loop,
                     std::int64_t sample) {
    if (!loop.active() || start >= loop.end) return sample;
    const std::int64_t length = loop.end - loop.start;
    const bool wrapped = count >= loop.end;
    std::int64_t off = sample - (wrapped ? loop.start + (count - loop.start) % length : count);
    if (off < -(length / 2)) off += length;
    if (wrapped && off > length / 2) off -= length;
    return count + off;
}

LaunchCapture atSeconds(LaunchCapture c, double rate,
                        const std::shared_ptr<const time::TimeMap>& was,
                        const std::shared_ptr<const time::TimeMap>& now) {
    const PerformanceClock then = clockOf(c, rate, was), clock = clockOf(c, rate, now);
    for (LaunchLogEntry& e : c.launches) {
        const std::int64_t song = clock.song(e.runningFrame);
        if (song != e.anchorSample)
            e.anchorBeat += clock.beatAt(double(song)) - then.beatAt(double(song));
        else if (sampleOfBeat(*now, e.anchorBeat, rate) != e.anchorSample)
            e.anchorBeat = clock.beatAt(double(song));
    }
    return c;
}

LaunchCapture onBeats(const LaunchCapture& c, double rate, const model::Session& now,
                      const std::optional<LoopRange>& loop) {
    return OnBeats(c, rate, now, loop).moved();
}

LaunchCapture joined(std::vector<LaunchCapture> parts, double rate) {
    // Each on its beats through every tempo that came after it.
    for (std::size_t k = 0; k + 1 < parts.size(); ++k) {
        LaunchCapture& part = parts[k];
        const auto was = part.heardIn->timeMap;
        part = atSeconds(std::move(part), rate, was, was);
        for (std::size_t next = k + 1; next < parts.size(); ++next) {
            part = onBeats(part, rate, *parts[next].heardIn, parts[next].loop);
            part.heardIn = parts[next].heardIn;
        }
    }
    LaunchCapture out = parts.back();
    out.launches.clear();
    out.startSample = parts.front().startSample;
    std::map<model::Id, LaunchLogEntry> plays;
    std::int64_t from = 0;  // where the part begins, in running frames of them all
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const LaunchCapture& part = parts[k];
        out.facts.launchUnsettled |= part.facts.launchUnsettled;
        std::int64_t to = from + part.frames;
        if (k + 1 < parts.size())
            to = std::max(from + 1, countAt(out.startSample + to, out.startSample, out.loop,
                                            parts[k + 1].startSample) -
                                        out.startSample);
        for (LaunchLogEntry e : part.launches) {
            const auto played = plays.find(e.track);
            if (k > 0 && e.runningFrame == 0 && played != plays.end() &&
                played->second.action == e.action && played->second.clip == e.clip) {
                if (std::abs(played->second.anchorSample - e.anchorSample) <= 1)
                    continue;  // it plays on as it did
                e.scene = {};  // which was launched before
            }
            e.runningFrame = std::min(from + e.runningFrame, to - 1);
            plays[e.track] = e;
            out.launches.push_back(e);
        }
        out.frames = to;
        if (part.endsFrame) out.endsFrame = from + *part.endsFrame;
        from = to;
    }
    return out;
}

}  // namespace supple::engine::detail
