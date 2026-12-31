// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What moves a plan's values as it plays: compiled envelopes, VCA curves,
// plug-in parameter lanes and modulation routes.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "playback/level_mark.h"
#include "playback/loop_fold.h"
#include "playback/plan_signal.h"
#include "playrate/playrate_timeline.h"
#include "supple/base/rt.h"
#include "supple/model/env_shape.h"
#include "supple/model/session.h"
#include "supple/params/params.h"

namespace supple::engine::detail {

using model::Id;

using model::shapeCurve;  // supple/model/env_shape.h: shared with the GUI

// What an envelope compiles to: points at samples from the render start, values in the target's
// unit. Every strip, send and lane it moves reads this one.
struct Curve {
    struct Pt {
        std::int64_t sample;
        double value;
        model::PointShape shape;
        std::uint32_t original = 0;
        double tension;
        Pt(std::int64_t at, double v, model::PointShape curve, double amount)
            : sample(at), value(v), shape(curve), tension(amount) {}
    };
    // Only the segments that are a part of a longer one (model::EnvelopeCut) need an original
    // pair. One-based indices fit in the point's padding.
    struct Anchors {
        Pt from, to;
        double at(double t) const SUPPLE_RT {
            return from.value + (to.value - from.value) * shapeCurve(from.shape, from.tension, t);
        }
    };
    std::vector<Pt> points;
    std::vector<Anchors> originals;
    std::uint64_t mark = 0;  // tells it from a curve that is drawn otherwise (LevelMark)

    // Whether the segment from point `i` runs as the one of `other` from its point `k`.
    bool drawnAlike(std::size_t i, const Curve& other, std::size_t k) const SUPPLE_RT {
        const auto same = [](const Pt& a, const Pt& b) SUPPLE_RT {
            return a.sample == b.sample && a.value == b.value && a.shape == b.shape &&
                   a.tension == b.tension;
        };
        const Pt &a = points[i], &b = other.points[k];
        if (!same(a, b) || !a.original != !b.original) return false;
        if (!a.original) return true;
        const Anchors &x = originals[a.original - 1], &y = other.originals[b.original - 1];
        return same(x.from, y.from) && same(x.to, y.to);
    }

    // `anchor` places a point of the envelope as it did those in `points`.
    template <class Anchor>
    void cut(const std::vector<model::EnvelopeCut>& cuts, const Anchor& anchor) {
        originals.reserve(cuts.size());
        for (const model::EnvelopeCut& c : cuts) {
            const Anchors whole{anchor(c.from), anchor(c.to)};
            if (whole.from.sample >= whole.to.sample) continue;
            originals.push_back(whole);
            points[c.segment].original = static_cast<std::uint32_t>(originals.size());
        }
    }
    // A cut's right edge has the value the curve comes to there: it holds where nothing follows.
    void settle() {
        for (std::size_t i = 0; i + 1 < points.size(); ++i) {
            if (!points[i].original) continue;
            const Anchors& whole = originals[points[i].original - 1];
            const auto length = double(whole.to.sample - whole.from.sample);
            if (points[i + 1].sample < whole.to.sample)
                points[i + 1].value =
                    whole.at(double(points[i + 1].sample - whole.from.sample) / length);
        }
    }
};

// Where the song is in a block: what a curve is read at. While the transport stands the blocks go
// on and the song does not, so every frame of theirs is at the playhead. `grid` is the first
// frame's place on the grid of what is sent at intervals: modulation goes on, so that does too, by
// the frames that were processed since the song stands (Plan::stood).
struct SongClock {
    std::int64_t pos = 0, playhead = 0, grid = 0;
    bool playing = true;
    // How far behind the start of its node's block this one starts: what modulation has worked out
    // for that (ModEdge::values) begins there.
    std::uint32_t skipped = 0;
    // Of a take's chain that hears frames from before the block (catchUp): what modulates it was
    // not kept, and stands as in the block's first.
    bool before = false;
    // Where the song starts amid that take: what is heard before this frame isn't, and has every
    // curve where it is then.
    std::int64_t starts = std::numeric_limits<std::int64_t>::min() / 2;
    // Of a take's chain, whose input comes to a loop's next pass ahead of the song (processTake).
    // In frames [over, again) of the device its item is over in this pass, so what it plays is for
    // the next: past the item's `end`, its curves have what they have at the loop's `start`, both
    // as they are drawn.
    struct Between {
        static constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max();
        std::int64_t over = kNever, again = kNever, end = 0, start = 0;
    } between;
    SongClock(std::int64_t at, bool plays = true, std::int64_t stood = 0)
        : pos(at), playhead(at), grid(plays ? at : at + stood), playing(plays) {}
    std::int64_t at(std::uint32_t frame) const SUPPLE_RT {
        return playing ? pos + static_cast<std::int64_t>(frame) : playhead;
    }
    // The place of a frame in what modulation has worked out for the block (ModEdge::values).
    std::uint32_t modulated(std::uint32_t frame) const SUPPLE_RT {
        return before ? 0 : skipped + frame;
    }
    // The part of the block from a frame on.
    SongClock after(std::uint32_t frames) const SUPPLE_RT {
        SongClock part = *this;
        part.pos += frames;
        part.grid += frames;
        part.skipped += frames;
        return part;
    }
};

// A curve where it is applied: heard `deviceShift` later than drawn, by the latency there.
struct Automation {
    std::shared_ptr<const Curve> curve;  // null without points
    std::size_t cursor = 0;              // playback is monotonic: most lookups stay beside it
    PlayrateTimeline* timeline = nullptr;
    const LoopFold* fold = nullptr;  // on a unity plan
    std::int64_t deviceShift = 0;
    // Where, as it is drawn, it is first heard: before, it has the value there.
    std::int64_t begins = std::numeric_limits<std::int64_t>::min();
    std::uint64_t carried = 0;  // the mark that it goes on with (carry)
    // Where it was read last, as it is drawn, by the plans before too: NaN where that is unknown,
    // and after a jump.
    double heard = std::numeric_limits<double>::quiet_NaN();
    Automation() = default;
    explicit Automation(Curve made) { draw(std::move(made)); }
    void draw(Curve made) {
        made.settle();
        LevelMark mark;
        const auto add = [&mark](const Curve::Pt& pt) {
            mark.add(static_cast<std::uint64_t>(pt.sample)).add(pt.value).add(pt.tension);
            mark.add((std::uint64_t{pt.original} << 8) | static_cast<std::uint64_t>(pt.shape));
        };
        for (const Curve::Pt& pt : made.points) add(pt);
        for (const Curve::Anchors& whole : made.originals) {
            add(whole.from);
            add(whole.to);
        }
        made.mark = mark.value();
        curve = made.points.empty() ? nullptr : std::make_shared<const Curve>(std::move(made));
        cursor = 0;
    }
    bool active() const { return curve.get() != nullptr; }
    std::span<const Curve::Pt> points() const {
        return active() ? std::span<const Curve::Pt>(curve.get()->points)
                        : std::span<const Curve::Pt>();
    }
    // For a LevelMark: 0 where it is not what is `played`.
    std::uint64_t mark(bool played = true) const SUPPLE_RT {
        if (!played || !active()) return 0;
        if (carried) return carried;
        LevelMark mark;
        mark.add(curve.get()->mark).add(static_cast<std::uint64_t>(deviceShift));
        return mark.add(static_cast<std::uint64_t>(begins)).value();
    }
    // It goes on from another plan's. Where the song is it is drawn the same: what an edit did
    // elsewhere on it is no other level here.
    void carry(const Automation& was) SUPPLE_RT {
        if (!active() || !was.active()) return;
        heard = was.heard;
        if (deviceShift != was.deviceShift || begins != was.begins) return;
        if (drawnAlikeHere(was))
            carried = was.mark();
        else if (mark() == was.mark())  // the one that `was` went on with was drawn as this
            carried = LevelMark().add(was.mark()).value();
    }
    // Before a block from another place, or from the same one in a plan that is taken over.
    void restart(bool jumps) SUPPLE_RT {
        cursor = 0;
        if (jumps) heard = std::numeric_limits<double>::quiet_NaN();
    }
    std::int64_t sampleOf(const Curve::Pt& pt) const { return pt.sample + deviceShift; }
    void shift(std::int64_t by) { deviceShift += by; }
    // Where it is read at device frame `device`, as it is drawn, on a unity plan.
    std::int64_t drawnAt(std::int64_t device) const SUPPLE_RT {
        return fold ? fold->song(device - deviceShift) : device - deviceShift;
    }
    double at(std::int64_t device) SUPPLE_RT { return read(placeAt(device)); }
    // At a frame of a block.
    double at(const SongClock& song, std::uint32_t frame) SUPPLE_RT {
        const std::int64_t device = song.at(frame);
        const SongClock::Between& between = song.between;
        double s = placeAt(std::max(device, song.starts + deviceShift));
        if (device >= between.over && device < between.again) {
            const double drawn = double(deviceShift) + (timeline ? timeline->origin() : 0);
            if (s >= double(between.end) + drawn) s = double(between.start) + drawn;
        }
        return read(s);
    }
    // The same without its cursor, for another reader than the one it plays for.
    double peek(std::int64_t device) const SUPPLE_RT {
        std::size_t anywhere = 0;
        return valueAt(anywhere, placeAt(device));
    }
    // And at a place in the song, as it is drawn.
    double atSong(double song) const SUPPLE_RT {
        std::size_t anywhere = 0;
        return valueAt(anywhere, song + double(deviceShift) + (timeline ? timeline->origin() : 0));
    }

  private:
    // Whether the segment that was read last is drawn as in `was`.
    bool drawnAlikeHere(const Automation& was) const SUPPLE_RT {
        const Curve &mine = *curve.get(), &theirs = *was.curve.get();
        if (std::isnan(heard)) return mine.mark == theirs.mark;
        const double at = std::max(heard, double(begins));
        // How many points are behind the song.
        const auto passed = [at](std::span<const Curve::Pt> pts) SUPPLE_RT {
            return static_cast<std::size_t>(std::upper_bound(pts.begin(), pts.end(), at,
                                                             [](double x, const Curve::Pt& pt) {
                                                                 return x < double(pt.sample);
                                                             }) -
                                            pts.begin());
        };
        const std::size_t i = passed(points()), k = passed(was.points());
        if (!i != !k) return false;
        if (i && !mine.drawnAlike(i - 1, theirs, k - 1)) return false;
        const bool last = i == mine.points.size(), wasLast = k == theirs.points.size();
        return last || wasLast ? last && wasLast : mine.drawnAlike(i, theirs, k);
    }
    // Where the song is at a frame of the device, on the line that sampleOf gives places on.
    double placeAt(std::int64_t device) const SUPPLE_RT {
        return timeline ? timeline->absolutePosition(device - deviceShift) + double(deviceShift)
                        : double(drawnAt(device) + deviceShift);
    }
    double read(double s) SUPPLE_RT {
        heard = s - double(deviceShift) - (timeline ? timeline->origin() : 0);
        return valueAt(cursor, s);
    }
    double valueAt(std::size_t& last, double s) const SUPPLE_RT {
        const auto pts = points();
        const double origin = timeline ? timeline->origin() : 0;
        if (begins != std::numeric_limits<std::int64_t>::min())
            s = std::max(s, double(begins + deviceShift) + origin);
        const auto place = [&](const Curve::Pt& pt) { return double(sampleOf(pt)) + origin; };
        if (s < place(pts.front())) return pts.front().value;
        if (s < place(pts[last])) last = 0;
        if (last + 1 < pts.size() && place(pts[last + 1]) <= s) {
            ++last;
            // Further than the next point (a locate, a new plan) it is looked up: a walk
            // over a long curve would not fit in a block.
            if (last + 1 < pts.size() && place(pts[last + 1]) <= s)
                last = static_cast<std::size_t>(
                    std::upper_bound(pts.begin() + static_cast<std::ptrdiff_t>(last) + 1, pts.end(),
                                     s,
                                     [&](double x, const Curve::Pt& pt) { return x < place(pt); }) -
                    pts.begin() - 1);
        }
        if (last + 1 >= pts.size()) return pts.back().value;
        const auto index = pts[last].original;
        const auto& originals = curve.get()->originals;
        const Curve::Pt& a = index ? originals[index - 1].from : pts[last];
        const Curve::Pt& b = index ? originals[index - 1].to : pts[last + 1];
        const double t = (s - place(a)) / static_cast<double>(b.sample - a.sample);
        return a.value + (b.value - a.value) * shapeCurve(a.shape, a.tension, t);
    }
};

// Per-consumer VCA curves: each cursor belongs to exactly one executor/node.
struct VcaControl {
    double volumeDb = 0;
    bool mute = false;
    Automation volume, gate;
    std::uint32_t slot = 0;  // into MixSlots::vcas
    bool hold = false;       // a write pass holds the level
    bool curve() const SUPPLE_RT { return volume.active() && !hold; }
};
struct VcaControls {
    std::vector<VcaControl> values;
    bool empty() const SUPPLE_RT { return values.empty(); }
    bool automated() const SUPPLE_RT {
        for (const auto& v : values)
            if (v.curve()) return true;
        return false;
    }
    void evaluate(const SongClock& song, std::uint32_t frame, double& db, bool& muted) SUPPLE_RT {
        bool silence = db <= model::kSilenceDb;
        for (auto& v : values) {
            const double value = v.curve() ? v.volume.at(song, frame) : v.volumeDb;
            silence |= value <= model::kSilenceDb;
            db += value;
            muted |= v.gate.active() ? v.gate.at(song, frame) >= .5 : v.mute;
        }
        if (silence) db = model::kSilenceDb;
    }
    // (The curve of the same place may be another group's: then it is drawn otherwise.)
    void carry(const VcaControls& was) SUPPLE_RT {
        for (std::size_t i = 0; i < std::min(values.size(), was.values.size()); ++i)
            values[i].volume.carry(was.values[i].volume);
    }
    // (A mute has a fade of its own.)
    void addTo(LevelMark& mark) const SUPPLE_RT {
        for (const auto& v : values) mark.add(v.volumeDb).add(v.volume.mark(v.curve()));
    }
    void shift(std::int64_t at) {
        for (auto& v : values) {
            v.volume.shift(at);
            v.gate.shift(at);
        }
    }
    // What follows a strip's mute but not its level.
    void dropLevels() {
        for (auto& v : values) {
            v.volume = {};
            v.volumeDb = 0;
        }
    }
    template <class F>
    void eachCurve(F&& f) SUPPLE_RT {
        for (auto& v : values) {
            f(v.volume);
            f(v.gate);
        }
    }
    void restart(bool jumps) SUPPLE_RT {
        for (auto& v : values) {
            v.volume.restart(jumps);
            v.gate.restart(jumps);
        }
    }
};

// A modulation route (ADR-0096): from a rack's Mod Out input to the node
// that applies its target. Every route is an edge, enabled or not: it
// orders its source first, runs both in one executor (liveness goes both
// ways) and is compensated as a sidechain into its target stage. It
// carries no audio.
struct ModEdge {
    Id route;                      // mr_*
    ModEdge* was = nullptr;        // in an adoption: the same route's before (matchPlans)
    std::size_t from = 0, to = 0;  // node indices: the source rack, the target's node
    Id fromId{}, toId{};
    int modOut = -1;  // the source rack's Mod Out (RackNode::modOuts); -1: not installed
    int input = 0;    // 0 .. kModOutInputs - 1
    model::EnvTarget target;
    // Where the target is: a stage of the node's chain, of its input chain,
    // of one of its take chains (`takeChain`, an index into Node::takeChains,
    // and `takeStage` in it), or none of them (a mixer target).
    int stage = -1, inputStage = -1, takeChain = -1, takeStage = -1;
    // A take FX target whose take the plan does not play (an inactive take,
    // an item left out, a clip chain a render without launches dropped): an
    // edge for order and liveness, `before` 0, with no delay and nothing sent.
    bool unplayed = false;
    std::uint32_t clapId = 0;  // a plug-in target's parameter, bound by prepare
    // Applied by the parameter's envelope lane, which sends the summed value,
    // rather than as PARAM_MOD.
    bool viaLane = false;
    double depth = 0.0;
    bool enabled = true;
    // Compiled but not applied, with a plan warning: a Mod Out whose type is
    // not installed.
    bool inert = false;
    std::int64_t tap = 0;  // the Mod Out's latency in its rack
    ModDelay delay;        // sized by the latency solve
    // This block's source values, delayed: what the target reads at each
    // frame. Sized to the block for a route that is not inert.
    std::vector<double> values;
};

// An automated plugin parameter (automation.md, ADR-0010): semantic
// parameters interpolate in the normalized (curve) domain from physical
// points; plain CLAP parameters in their CLAP value. Values reach the plugin
// as param events at every point and every kAutomationStep samples.
inline constexpr std::uint32_t kAutomationStep = 32;
// The top of a strip's or send's volume_db (the model's range): a modulated
// level is clamped to it.
inline constexpr double kMixMaxDb = 12.0;
struct ParamLane {
    std::uint32_t clapId = 0;
    Automation curve;
    std::shared_ptr<const params::DescribedParam> spec;  // null: plain CLAP values
    double lastSent = std::numeric_limits<double>::quiet_NaN();
    // What the plan before sent the same plug-in last. A new plan sends it again in its first
    // block, since the plug-in may have been changed with the edit: the value of where the song is
    // by then would come between two points of the grid, and a plan that changes nothing be heard.
    double resend = std::numeric_limits<double>::quiet_NaN();
    // The stage block (Stage::blocks) in which it last sent the plug-in a
    // value; 0, never. What the plug-in reports for this parameter outside
    // its own gesture, in that block or the next, is the host's value
    // repeated (dropEchoes), whatever the value.
    std::uint64_t sentBlock = 0;
    // Modulation through the envelope: the sum of its routes,
    // Stage::laneModRoutes[modFirst.. modFirst + modCount), each depth x
    // signal x modRange, or on a rack's stage of the cables into the
    // parameter. It is added to the curve's value and the result clamped to
    // [lo, hi], the parameter's range in the lane's domain. `modRange` is 0
    // where nothing modulates.
    std::uint32_t modFirst = 0, modCount = 0;
    double modRange = 0, lo = 0, hi = 0;
    double modSum = 0;   // the last sum: on a rack's stage until the next grid
                         // point, else while a source rack's modules are elsewhere
    int telemetry = -1;  // its Plan::modOffsets slot
    // Write holds (ADR-0061). `writes`: its envelope is in a writing mode on
    // a real-time plan (`latches`: not touch). From the plug-in's own gesture
    // begin while playing, `gesture`, to its end, or for a latching mode to
    // the pass's end, `latched`; `held`, the main thread's hold
    // (MixSlots::lanes). While any is set the lane sends nothing, so the
    // plug-in keeps the hand's value.
    Id envelope;
    bool writes = false, latches = false;
    bool gesture = false, latched = false, held = false;
    std::uint32_t holdReleaseGen = 0;  // last MixSlots::LaneValue::releaseGen seen
    bool holding() const { return gesture || latched || held; }
    // It sends its value in the next block whatever it sent last: with `continues` what a plan
    // before this one did, else where the song is by then.
    void forget(bool continues) SUPPLE_RT {
        lastSent = std::numeric_limits<double>::quiet_NaN();
        if (!continues) resend = lastSent;
    }
    // On a clip's take FX (ADR-0097): the curve is in clip time, from the
    // clip's start (clipChainTicks' domain), and follows where the clip is on
    // its stage's input side; `clipLast`, the position it last read (runtime:
    // a new pass or anchor resends).
    bool clipTime = false;
    std::int64_t clipLast = INT64_MIN;
    double clapAt(std::int64_t sample) SUPPLE_RT { return clapOf(curve.at(sample)); }
    double clapAt(const SongClock& song, std::uint32_t frame) SUPPLE_RT {
        return clapOf(curve.at(song, frame));
    }
    double clapOf(double v) const SUPPLE_RT {
        return spec ? params::toClap(spec->spec, params::fromNormalized(spec->spec, v)) : v;
    }
};

// One parameter of a stage's plug-in that modulation reaches, or reached,
// and the memo of what was last sent to it.
struct ModParam {
    std::uint32_t clapId = 0;
    double range = 0.0;  // its CLAP max - min: a route's depth is a fraction of it
    // Its routes in Stage::modRoutes from `first`; none: no route in this
    // plan, so it is sent a 0 if the memo still lists it.
    std::uint32_t first = 0, count = 0;
    double sent = 0.0;    // the memo: the last amount the plug-in was sent
    bool listed = false;  // the memo lists it: the plug-in may hold `sent`
    bool stale = true;    // send at the next grid point whatever `sent` is
    int telemetry = -1;   // its Plan::modOffsets slot; -1: no route this plan
};

}  // namespace supple::engine::detail
