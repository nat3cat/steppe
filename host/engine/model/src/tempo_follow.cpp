// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/tempo_follow.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "supple/model/audio_warp.h"
#include "supple/model/launcher.h"

namespace supple::model {
namespace {

constexpr double kHeard = 0.0005;  // seconds: closer than this is in time
constexpr double kSame = 1e-6;     // seconds: a rounding

bool isAudio(const Session& s, Id take) {
    const Take* found = s.takes.find(take);
    return found && found->source && found->source->kind == Kind::Media &&
           s.media.contains(*found->source);
}

// The times of one item under two tempo maps, in seconds from its start.
class Span {
  public:
    Span(const Session& before, const Session& now, const Item& item)
        : old_(*before.timeMap),
          new_(*now.timeMap),
          from_(itemSpan(before, item)),
          to_(itemSpan(now, item)) {
        knots_ = {0, was()};
        for (const time::TimeMap* map : {&old_, &new_})
            for (const auto& point : map->tempo())
                if (point.beat > from_.startBeat && old_.secondsAt(point.beat) < from_.endSec)
                    knots_.push_back(old_.secondsAt(point.beat) - from_.startSec);
        std::sort(knots_.begin(), knots_.end());
        const auto corners = knots_;
        for (std::size_t i = 0; i + 1 < corners.size(); ++i) bend(corners[i], corners[i + 1], 0);
        std::sort(knots_.begin(), knots_.end());
    }
    double was() const { return from_.endSec - from_.startSec; }
    double is() const { return to_.endSec - to_.startSec; }
    // Where the beat is now that was at `at`.
    double now(double at) const {
        return new_.secondsAt(old_.beatAt(from_.startSec + at)) - to_.startSec;
    }
    bool even() const {
        return std::ranges::all_of(
            knots_, [&](double at) { return std::abs(now(at) - at * is() / was()) < kHeard; });
    }
    bool changed() const { return std::abs(is() - was()) > kSame || !even(); }
    // Between two of these the tempo has changed by one factor, near enough.
    const std::vector<double>& knots() const { return knots_; }

  private:
    void bend(double a, double b, int depth) {
        const double middle = (a + b) / 2;
        if (depth == 12 || std::abs(now(middle) - (now(a) + now(b)) / 2) < kHeard) return;
        knots_.push_back(middle);
        bend(a, middle, depth + 1);
        bend(middle, b, depth + 1);
    }

    const time::TimeMap &old_, &new_;
    ItemSpan from_, to_;
    std::vector<double> knots_;
};

bool speedFits(const Take& take, double rate) {
    return rate >= 0.01 && rate <= 100 && take.playrate > 0;
}

// A place in the take: what of the source is there, and when it was heard and is now.
struct Bend {
    double source, was, now;
    bool marker = false;  // the take has it already
};
// How late `x` is on a line from `a` to `b`.
double off(const Bend& a, const Bend& x, const Bend& b, double Bend::* at) {
    return std::abs(x.*at -
                    (a.*at + (b.*at - a.*at) * (x.source - a.source) / (b.source - a.source)));
}

// The places between two kept ones that the take needs, so that everything else is in time.
void keepNeeded(const std::vector<Bend>& bends, std::vector<bool>& kept, std::size_t from,
                std::size_t to) {
    std::size_t worst = from;
    double most = kHeard;
    for (std::size_t i = from + 1; i < to; ++i)
        if (const double late = off(bends[from], bends[i], bends[to], &Bend::now); late > most) {
            most = late;
            worst = i;
        }
    if (worst == from) return;
    kept[worst] = true;
    keepNeeded(bends, kept, from, worst);
    keepNeeded(bends, kept, worst, to);
}

// The take's markers, with one at each place where the tempo changes inside the item. A marker
// that bent the audio and need not any more goes: an earlier tempo asked for it.
Status bendTake(Take& take, const Span& span) {
    const AudioWarpMap map(take);
    std::map<double, Bend> places;
    for (double at : span.knots()) places[at] = {map.sourceAt(at), at, span.now(at)};
    for (const StretchMarker& m : take.stretchMarkers) {
        const auto near = places.lower_bound(m.itemPos - kSame);
        if (near != places.end() && near->first <= m.itemPos + kSame) places.erase(near);
        places[m.itemPos] = {m.sourcePos, m.itemPos, span.now(m.itemPos), true};
    }
    std::vector<Bend> bends;
    for (const auto& [at, place] : places) bends.push_back(place);
    std::vector<bool> kept(bends.size());
    kept.front() = kept.back() = true;
    for (std::size_t i = 1; i + 1 < bends.size(); ++i)
        kept[i] = bends[i].marker && off(bends[i - 1], bends[i], bends[i + 1], &Bend::was) < kSame;
    for (std::size_t from = 0; from + 1 < bends.size();) {
        std::size_t to = from + 1;
        while (!kept[to]) ++to;
        keepNeeded(bends, kept, from, to);
        from = to;
    }

    Take made = take;
    made.playrate = take.playrate * span.was() / span.is();
    made.stretchMarkers.clear();
    for (std::size_t i = 0; i < bends.size(); ++i)
        if (kept[i]) made.stretchMarkers.push_back({bends[i].source, bends[i].now, 0});
    // Two at its ends that say no more than its speed does were for an earlier tempo too.
    const StretchMarker &first = made.stretchMarkers.front(), &last = made.stretchMarkers.back();
    if (take.stretchMarkers.size() > 2 && made.stretchMarkers.size() == 2 &&
        std::abs((last.sourcePos - first.sourcePos) / audioSpeed(made) -
                 (last.itemPos - first.itemPos)) < kSame)
        made.stretchMarkers.clear();
    SUPPLE_TRY(validateWarpMap(made));
    take = std::move(made);
    return {};
}

std::vector<std::pair<Id, Span>> changedItems(const Session& before, const Session& now) {
    std::vector<std::pair<Id, Span>> out;
    for (const auto& e : now.items) {
        if (itemTimebase(now, *e.value) != Timebase::Beats ||
            std::ranges::none_of(e.value->takes, [&](Id take) { return isAudio(now, take); }))
            continue;
        Span span(before, now, *e.value);
        if (span.was() > 0 && span.is() > 0 && span.changed()) out.emplace_back(e.id, span);
    }
    return out;
}

// How much shorter a clip of whole beats has to be; 1 if the first tempo is as it was.
double clipFactor(const Session& before, const Session& now) {
    return before.timeMap->bpmAt(0) / now.timeMap->bpmAt(0);
}
std::vector<Id> changedClips(const Session& before, const Session& now) {
    std::vector<Id> out;
    if (clipFactor(before, now) == 1) return out;
    for (const auto& e : before.clips)
        if (clipWholeBeats(before, *e.value)) out.push_back(e.id);
    return out;
}

void scaleClip(EditTxn& t, const Session& now, const Clip& clip, Id id, double factor) {
    t.modify<Clip>(id, [&](Clip& c) {
        c.length *= factor;
        c.loop.start *= factor;
        c.loop.length *= factor;
        c.fadeIn.length *= factor;
        c.fadeOut.length *= factor;
    });
    // Its curves count seconds, as its length does.
    std::vector<Id> owners = clip.takes;
    for (Id take : clip.takes) {
        t.modify<Take>(take, [&](Take& each) { rateAudioTake(each, each.playrate / factor); });
        const auto& chain = now.takes.find(take)->chain;
        owners.insert(owners.end(), chain.begin(), chain.end());
    }
    for (const auto& e : now.envelopes)
        if (std::ranges::find(owners, e.value->target.object) != owners.end())
            t.modify<Envelope>(e.id, [&](Envelope& env) {
                for (EnvPoint& point : env.points) point.pos *= factor;
            });
}

}  // namespace

std::optional<double> clipWholeBeats(const Session& s, const Clip& clip) {
    if (clip.kind != ClipKind::Audio) return std::nullopt;
    const double beats = clip.length * s.timeMap->bpmAt(0) / 60;
    const double whole = std::round(beats);
    return whole >= 1 && std::abs(beats - whole) <= 0.01 ? std::optional(whole) : std::nullopt;
}

std::vector<Id> offTempo(const EditTxn& t, const Session& before) {
    const Session now = t.preview();
    std::vector<Id> out;
    for (const auto& [id, span] : changedItems(before, now)) out.push_back(id);
    const auto clips = changedClips(before, now);
    out.insert(out.end(), clips.begin(), clips.end());
    return out;
}

TempoFollowed followTempo(EditTxn& t, const Session& before) {
    TempoFollowed out;
    const Session now = t.preview();
    for (const auto& [id, span] : changedItems(before, now)) {
        const Item& item = *now.items.find(id);
        out.changed.push_back(id);
        const double factor = span.was() / span.is();
        std::map<Id, Take> made;
        bool evenly = false, fits = true;
        for (Id takeId : item.takes) {
            if (!isAudio(now, takeId)) continue;
            Take take = *now.takes.find(takeId);
            const bool warps = !item.loop && take.preservePitch &&
                               take.pitchMode == "signalsmith" && validateWarpMap(take);
            if (!speedFits(take, take.playrate * factor)) {
                fits = false;
            } else if (span.even() || !warps) {
                evenly |= !span.even();
                rateAudioTake(take, take.playrate * factor);
            } else if (!bendTake(take, span)) {
                fits = false;
            }
            made.emplace(takeId, std::move(take));
        }
        if (!fits) {
            out.beyond.push_back(id);
            continue;
        }
        if (evenly) out.evenly.push_back(id);
        for (auto& [takeId, take] : made) t.put(takeId, std::move(take));
        t.modify<Item>(id, [&](Item& it) {
            if (it.fadeIn.length > 0)
                it.fadeIn.length = span.now(std::min(it.fadeIn.length, span.was()));
            if (it.fadeOut.length > 0)
                it.fadeOut.length =
                    span.is() - span.now(std::max(span.was() - it.fadeOut.length, 0.0));
        });
    }
    const double factor = clipFactor(before, now);
    for (Id id : changedClips(before, now)) {
        const Clip& clip = *now.clips.find(id);
        out.changed.push_back(id);
        if (std::ranges::all_of(clip.takes, [&](Id take) {
                const Take& each = *now.takes.find(take);
                return speedFits(each, each.playrate / factor);
            }))
            scaleClip(t, now, clip, id, factor);
        else
            out.beyond.push_back(id);
    }
    return out;
}

}  // namespace supple::model
