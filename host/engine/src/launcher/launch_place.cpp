// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_place.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "rack/rack_process.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

namespace {

// The song position `d` stream frames after `from`, the loop folding.
std::int64_t songAfter(const LoopRange& loop, std::int64_t from, std::int64_t d) {
    const std::int64_t x = from + d;
    if (loop.active() && from < loop.end && x >= loop.end)
        return loop.start + (x - loop.end) % (loop.end - loop.start);
    return x;
}

// The first quantize boundary at or after `beat`, in beats (quarter notes).
double boundaryAt(const time::TimeMap& tm, double beat, model::LaunchQuantize q) {
    constexpr double kEps = 1e-9;
    double step = 0;
    switch (q) {
        case model::LaunchQuantize::None:
            return beat;
        case model::LaunchQuantize::Bar: {
            const time::BarBeat at = tm.barBeat(beat);
            const double start = tm.beatOfBar(at.bar);
            return beat - start <= kEps ? start : tm.beatOfBar(at.bar + 1);
        }
        case model::LaunchQuantize::Beat:
        case model::LaunchQuantize::Quarter:
            step = 1;
            break;
        case model::LaunchQuantize::Half:
            step = 2;
            break;
        case model::LaunchQuantize::Eighth:
            step = 0.5;
            break;
        case model::LaunchQuantize::Sixteenth:
            step = 0.25;
            break;
        case model::LaunchQuantize::ThirtySecond:
            step = 0.125;
            break;
    }
    return std::ceil((beat - kEps) / step) * step;
}

struct Boundary {
    std::int64_t sample = 0;
    double beat = 0;
    double distance = 0;  // how far the song moves to it, the loop folding
};

// The first boundary the song reaches from song position `from`; they lie `beside` beats behind
// its own.
Boundary nextBoundary(const time::TimeMap& tm, double rate, double from, model::LaunchQuantize q,
                      double beside, const LoopRange& loop) {
    const auto beatOf = [&](double sample) { return tm.beatAt(sample / rate); };
    const auto boundary = [&](double beat) { return boundaryAt(tm, beat - beside, q) + beside; };
    const auto sampleOf = [&](double beat) { return time::samplesAt(tm.secondsAt(beat), rate); };
    Boundary out;
    out.beat = boundary(beatOf(from));
    out.sample = sampleOf(out.beat);
    out.distance = double(out.sample) - from;
    if (loop.active() && from < double(loop.end) && out.sample >= loop.end) {
        // The loop wraps first: the first boundary inside it after its start.
        out.beat = boundary(beatOf(double(loop.start)));
        out.sample = sampleOf(out.beat);
        if (out.sample >= loop.end) {
            out.sample = loop.start;
            out.beat = beatOf(double(out.sample));
        }
        out.distance = (double(loop.end) - from) + double(out.sample - loop.start);
    }
    return out;
}

// The ring of a timeline copy: a search walks forward, reading recent frames
// only.
constexpr std::int64_t kRing = std::int64_t{1} << 16;

// The first device frame from `first` on whose unwrapped song position reaches
// `reach`, `distance` ahead; absent on a trajectory that does not advance.
std::optional<std::int64_t> firstReaching(PlayrateTimeline& timeline, std::int64_t first,
                                          double reach, double distance) {
    constexpr std::int64_t kChunk = kRing / 4;
    // At the slowest rate the song takes four frames a sample; a little more.
    const std::int64_t limit =
        first +
        static_cast<std::int64_t>(std::ceil(std::max(distance, 0.0) / model::kMinPlayrate)) +
        2 * kChunk;
    for (std::int64_t lo = first; lo <= limit;) {
        const std::int64_t hi = lo + kChunk;
        timeline.ensure(hi);
        if (timeline.phase(hi) < reach) {
            lo = hi + 1;
            continue;
        }
        std::int64_t a = lo, b = hi;
        while (a < b) {
            const std::int64_t mid = a + (b - a) / 2;
            if (timeline.phase(mid) < reach)
                a = mid + 1;
            else
                b = mid;
        }
        return a;
    }
    return std::nullopt;
}

// Whether a Notes feed of `n`'s rack plays `track`'s clips.
bool feedFollows(const Node& n, model::Id track) {
    return n.rack &&
           std::any_of(n.rack->notes.begin(), n.rack->notes.end(),
                       [&](const NotesFeed& f) { return f.follows && f.source == track; });
}

// The player of `n` that `r` launches: none on a rack feed's node, or without a
// clip.
int launchedPlayer(const Node& n, const LaunchRequest& r) {
    return n.id == r.track && r.action == LaunchLogEntry::Action::Clip ? playerOf(n, r.clip) : -1;
}

}  // namespace

std::optional<LaunchPlacer::Clock> LaunchPlacer::clock() const {
    const auto now = playback_.epochAndLoop();
    Clock c;
    c.epoch = now.epoch;
    c.rendered = playback_.renderedStream(c.epoch);
    c.loop = now.loop;
    c.playing = playback_.playRequested();
    if (beginning_) {
        c.epoch = beginning_->epoch;
        c.pos = beginning_->pos;
        c.playing = beginning_->playing;
        return c;
    }
    if (!c.playing) {
        // The stream holds still at the play position.
        c.stream = playback_.playedStream(c.epoch);
        c.pos = playback_.transport().sample;
        return c;
    }
    // Asked before what was heard: a callback entering the epoch in between
    // makes the start unknown and the position heard.
    const auto start = playback_.epochStart(c.epoch);
    if (const auto heard = playback_.heard(c.epoch)) {
        c.stream = heard->stream;
        c.pos = heard->pos;
    } else if (start) {
        c.pos = *start;  // none of it heard yet: from its first frame
    } else {
        return std::nullopt;
    }
    return c;
}

template <class F>
void LaunchPlacer::forEachPlan(const Plan& newest, std::uint64_t epoch, std::int64_t stream,
                               F&& each) const {
    std::int64_t until = INT64_MAX;
    for (const Plan* p = &newest; p; p = playback_.planOf(p->rateFromGeneration)) {
        each(*p, until);
        if (!p->rateEnabled || p->hand.epoch != epoch || p->rateSeekSequence != 0 ||
            p->hand.at <= stream)
            return;
        until = p->hand.at;
    }
}

std::int64_t LaunchPlacer::floorOf(const Plan& plan, const Node& n, const LaunchRequest& r,
                                   const Clock& clock) const {
    // Its executor's position plus that executor's block. (Relocating: nothing
    // of the epoch is rendered yet, and the renderer holds before what is
    // placed again.)
    const bool rendered = playback_.anticipative() && !n.live && !relocating();
    std::int64_t at = rendered ? std::max(clock.rendered, clock.stream) +
                                     std::max(playback_.renderBlock(), playback_.blockSize())
                               : clock.stream + playback_.blockSize();
    // Never before where that executor's block may already reach.
    const auto h = queue_.horizon(rendered ? Side::Renderer : Side::Callback);
    if (h.epoch == clock.epoch) at = std::max(at, h.end);
    // Its clip chains' input takes the launch its lead earlier, and an audio
    // clip on a pitch-keeping plan its warm-up.
    const auto kind = launchKind(r.action);
    const int player = launchedPlayer(n, r);
    std::int64_t floor = at + launchEarly(n, kind, player);
    if (n.id != r.track) return floor;
    // A warmed launch of the track already under way (applied from its
    // warm-up's first frame, so not replaced) switches first: a later launch
    // lands after it, whatever its kind, and a warming one only once that
    // warm-up is done, since one reader warms one launch at a time.
    const bool warms = launchWarms(n, kind, player);
    if (n.launchWarm > 0)
        for (const LaunchSlot& s : queue_.slots()) {
            if (LaunchSlot::status(s.state.load()) != LaunchSlot::kApplied ||
                s.track.load() != r.track.n || s.epoch.load() != clock.epoch ||
                s.target.load() < clock.stream)
                continue;
            const auto was = launchKind(static_cast<LaunchLogEntry::Action>(s.action.load()));
            const int wasPlayer =
                was == LaunchState::Kind::Clip
                    ? playerOf(n, {model::Kind::Clip, static_cast<std::uint32_t>(s.clip.load())})
                    : -1;
            if (launchWarms(n, was, wasPlayer))
                floor = std::max(floor,
                                 s.target.load() + (warms ? launchWarmLead(n, kind, player) : 1));
        }
    // While a trajectory change is pending: until the callback, the slowest
    // executor, has played its switch and the crossfade, a warming launch
    // switches at least the crossfade plus its warm-up after the switch, so its
    // warm-up runs on the new trajectory alone.
    if (warms && plan.rateEnabled && plan.rateSwitchDevice != INT64_MIN) {
        const std::int64_t change = plan.rateSwitchDevice - plan.rateOrigin;
        if (clock.stream < change + plan.smoothFrames)
            floor = std::max(floor, change + plan.smoothFrames + launchWarmLead(n, kind, player));
    }
    return floor;
}

Result<LaunchPlaced> LaunchPlacer::place(std::span<const LaunchRequest> requests,
                                         model::LaunchQuantize quantize, double beside,
                                         const Clock* from) const {
    const Plan* plan = playback_.plan();
    const model::Session* session = playback_.session();
    if (!plan || !session)
        return Error("launch.engine", "no project is loaded in the engine", "",
                     "start the engine with a project first");
    const std::optional<Clock> clock = from ? *from : this->clock();
    if (!clock)
        return Error("launch.later", "the transport is relocating", "", "launch again in a moment");
    std::int64_t floor = clock->stream;
    if (clock->playing)
        forEachPlan(*plan, clock->epoch, clock->stream, [&](const Plan& p, std::int64_t until) {
            for (const LaunchRequest& r : requests)
                for (const Node& n : p.nodes)
                    if ((n.id == r.track || feedFollows(n, r.track)) &&
                        until > (playback_.anticipative() && !n.live ? clock->rendered : 0))
                        floor = std::max(floor, floorOf(p, n, r, *clock));
        });
    if (clock->playing && plan->rateEnabled)
        return placeOnRate(*plan, clock->epoch, floor, quantize, beside);

    const time::TimeMap& tm = *session->timeMap;
    const double rate = playback_.sampleRate();
    const std::int64_t songFloor = songAfter(clock->loop, clock->pos, floor - clock->stream);
    LaunchPlaced out;
    out.epoch = clock->epoch;
    if (!clock->playing || quantize == model::LaunchQuantize::None) {
        out.stream = floor;
        out.anchorSample = songFloor;
        out.anchorBeat = tm.beatAt(double(songFloor) / rate);
    } else {
        const Boundary next =
            nextBoundary(tm, rate, double(songFloor), quantize, beside, clock->loop);
        out.stream = floor + static_cast<std::int64_t>(next.distance);
        out.anchorSample = next.sample;
        out.anchorBeat = next.beat;
    }
    out.songFrame = songBase(*clock) + out.stream;
    return out;
}

std::vector<LaunchPlacer::Leg> LaunchPlacer::legsFrom(const Plan& newest, std::uint64_t epoch,
                                                      std::int64_t floor) const {
    const auto published = playback_.rateClock();
    const bool heard = published.epoch == epoch;
    const std::size_t side = playback_.anticipative() ? 1 : 0;
    const Leg running{nullptr, published.snapshot(), published.device - published.stream};
    std::vector<Leg> out;
    for (const Plan* p = &newest; p;) {
        const std::int64_t until = out.empty() ? INT64_MAX : out.back().plan->hand.at;
        if (heard && p->generation == published.generation) {
            out.push_back({p, running.seed, running.toDevice, until});
            break;
        }
        if (p->hand.epoch != epoch) return {};
        // Its timeline from its hand, which every executor seeds from it.
        out.push_back({p, p->rateControl[side], p->rateOrigin, until});
        if (p->rateSeekSequence != 0 || p->hand.at <= floor) break;
        if (p->rateFromUnity) {  // from whichever plan runs: they all play alike
            const Plan* unity = heard ? playback_.planOf(published.generation) : nullptr;
            if (!unity || unity->rateEnabled) return {};
            out.push_back({nullptr, running.seed, running.toDevice, p->hand.at});
            break;
        }
        p = playback_.planOf(p->rateFromGeneration);
        if (!p) return {};
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::optional<std::int64_t> LaunchPlacer::deviceOrigin(std::uint64_t epoch) const {
    // (Across a hand from unity the device count can jump by the loop.)
    const Plan* plan = playback_.plan();
    if (plan && plan->rateEnabled && plan->hand.epoch == epoch) return plan->rateOrigin;
    const auto published = playback_.rateClock();
    if (published.epoch == epoch) return published.device - published.stream;
    return std::nullopt;
}

Result<LaunchPlaced> LaunchPlacer::placeOnRate(const Plan& plan, std::uint64_t epoch,
                                               std::int64_t floor, model::LaunchQuantize quantize,
                                               double beside) const {
    const std::vector<Leg> legs = legsFrom(plan, epoch, floor);
    if (legs.empty())
        return Error("launch.later", "where playback goes is not known yet", "",
                     "launch again in a moment");
    const time::TimeMap& tm = *playback_.session()->timeMap;
    const double rate = playback_.sampleRate();
    Boundary next;
    // The boundary on the unwrapped count, which runs on from plan to plan.
    double reach = 0;
    std::int64_t from = floor;
    for (const Leg& leg : legs) {
        // The timeline's points are absolute already, and a live plan starts at 0.
        const PlayrateTimeline* const its =
            leg.plan ? leg.plan->timelines[playback_.anticipative() ? 1 : 0].get() : nullptr;
        PlayrateTimeline copy(std::size_t{kRing}, leg.seed.clock.target,
                              its ? its->points() : std::vector<RatePoint>{});
        copy.seed(leg.seed);
        if (its) {
            for (const auto& edit : leg.plan->scalarHistory)
                if (edit.device > leg.seed.device) (void)copy.scalarEdits.push(edit);
            copy.inheritControls(*its);
        }
        const std::int64_t first = from + leg.toDevice;
        copy.ensure(first);
        if (&leg == &legs.front()) {
            const double songFloor = copy.position(first);
            const LoopRange loop{static_cast<std::int64_t>(copy.loopStart()),
                                 static_cast<std::int64_t>(copy.loopEnd()), copy.looping()};
            if (quantize == model::LaunchQuantize::None) {
                // The next whole song sample, at or after the floor, so that the
                // render's first-frame rule (OfflineRender::switches) switches on
                // the same stream frame; at most 1/rate device frames after the
                // floor.
                next.sample = static_cast<std::int64_t>(std::ceil(songFloor));
                next.distance = double(next.sample) - songFloor;
                if (loop.on && songFloor < double(loop.end) && next.sample >= loop.end) {
                    next.sample = loop.start;  // wrapped first
                    next.distance = double(loop.end) - songFloor;
                }
                next.beat = tm.beatAt(double(next.sample) / rate);
            } else {
                next = nextBoundary(tm, rate, songFloor, quantize, beside, loop);
            }
            // Without a loop the position is the unwrapped count, so the whole
            // sample itself, as the render compares it.
            reach = copy.looping() ? copy.phase(first) + next.distance : double(next.sample);
        }
        const auto device = firstReaching(copy, first, reach, reach - copy.phase(first));
        // At the hand the next plan plays already.
        if (device && *device - leg.toDevice < leg.until) {
            LaunchPlaced out;
            out.epoch = epoch;
            out.stream = *device - leg.toDevice;
            out.anchorSample = next.sample;
            out.anchorBeat = next.beat;
            out.songFrame = std::llround(reach);
            return out;
        }
        from = leg.until;
    }
    return Error("launch.later", "the master playrate does not reach the launch boundary yet", "",
                 "launch again in a moment");
}

std::int64_t LaunchPlacer::songBase(const Clock& clock) const {
    if (const auto heard = playback_.heardSong(clock.epoch))
        return static_cast<std::int64_t>(std::floor(heard->song)) - heard->stream;
    return clock.pos - clock.stream;  // nothing published yet: no wrap either
}

std::optional<LaunchPlaced> LaunchPlacer::songAt(std::uint64_t epoch, std::int64_t stream) const {
    const model::Session* session = playback_.session();
    const auto clock = session ? this->clock() : std::nullopt;
    if (!clock || clock->epoch != epoch) return std::nullopt;
    LaunchPlaced out;
    out.epoch = epoch;
    out.stream = stream;
    out.songFrame = songBase(*clock) + stream;
    const LoopRange& loop = clock->loop;
    const std::int64_t d = stream - clock->stream;
    std::int64_t at = d >= 0 ? songAfter(loop, clock->pos, d) : clock->pos + d;
    if (d < 0 && loop.active() && clock->pos >= loop.start && clock->pos < loop.end &&
        at < loop.start)
        at += loop.end - loop.start;
    out.anchorSample = std::max<std::int64_t>(at, 0);
    out.anchorBeat = session->timeMap->beatAt(double(out.anchorSample) / playback_.sampleRate());
    return out;
}

bool LaunchPlacer::reachable(const Plan& plan, const LaunchRequest& r, std::uint64_t epoch,
                             std::int64_t target) const {
    const auto kind = launchKind(r.action);
    bool reached = true;
    forEachPlan(plan, epoch, playback_.playedStream(epoch), [&](const Plan& p, std::int64_t until) {
        for (const Node& n : p.nodes) {
            if (!(n.id == r.track && !n.players.empty()) && !feedFollows(n, r.track)) continue;
            const auto h = queue_.horizon(playback_.anticipative() && !n.live ? Side::Renderer
                                                                              : Side::Callback);
            if (h.epoch > epoch) reached = false;  // relocated already
            if (h.epoch == epoch && h.end < until &&
                h.end > earlyFrame(target, launchEarly(n, kind, launchedPlayer(n, r))))
                reached = false;  // its early half too
        }
    });
    return reached;
}

}  // namespace supple::engine::detail
