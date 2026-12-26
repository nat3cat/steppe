// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/tempo_follow.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <string_view>
#include <utility>

#include "supple/model/audio_warp.h"
#include "supple/model/launcher.h"
#include "supple/model/take_owner.h"

namespace supple::model {
namespace {

constexpr double kHeard = 0.0005;  // seconds: closer than this is in time
constexpr double kSame = 1e-6;     // seconds: a rounding
constexpr double kFactor = 1e-12;  // of a factor of the tempo: a rounding

bool isAudio(const Session& s, Id take) {
    const Take* found = s.takes.find(take);
    return found && found->source && found->source->kind == Kind::Media &&
           s.media.contains(*found->source);
}

// Some beats of the song under two tempo maps. Times are in seconds from the first of them.
class Span {
  public:
    Span(const Session& before, const Session& now, double from, double to)
        : old_(*before.timeMap),
          new_(*now.timeMap),
          from_(from),
          to_(to),
          oldStart_(old_.secondsAt(from)),
          newStart_(new_.secondsAt(from)),
          was_(old_.secondsAt(to) - oldStart_),
          is_(new_.secondsAt(to) - newStart_),
          faster_(new_.bpmAt(from) / old_.bpmAt(from)) {
        std::vector<double> beats{std::nextafter(to, from)};
        knots_ = {0, was_};
        for (const time::TimeMap* map : {&old_, &new_})
            for (const auto& point : map->tempo())
                if (point.beat > from && point.beat < to) {
                    knots_.push_back(old_.secondsAt(point.beat) - oldStart_);
                    beats.insert(beats.end(), {std::nextafter(point.beat, from), point.beat});
                }
        if (std::ranges::any_of(beats, [&](double beat) {
                return std::abs(new_.bpmAt(beat) / old_.bpmAt(beat) - faster_) > kFactor * faster_;
            }))
            faster_ = was_ / is_;
        std::sort(knots_.begin(), knots_.end());
        const auto corners = knots_;
        for (std::size_t i = 0; i + 1 < corners.size(); ++i) bend(corners[i], corners[i + 1], 0);
        std::sort(knots_.begin(), knots_.end());
    }
    double from() const { return from_; }
    double to() const { return to_; }
    double oldStart() const { return oldStart_; }  // in the song
    double newStart() const { return newStart_; }
    double was() const { return was_; }
    double is() const { return is_; }
    // Where the beat is now that was at `at`.
    double now(double at) const { return new_.secondsAt(old_.beatAt(oldStart_ + at)) - newStart_; }
    bool even() const {
        return std::ranges::all_of(
            knots_, [&](double at) { return std::abs(now(at) - at * is_ / was_) < kHeard; });
    }
    bool changed() const { return std::abs(is_ - was_) > kSame || !even(); }
    // By how much audio has to play faster to be as long as these beats. If all of them changed by
    // one factor it is taken from the tempi: from the lengths, whose rounding depends on where
    // they are in the song, two pieces of one recording would get two speeds.
    double faster() const { return faster_; }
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
    double from_, to_, oldStart_, newStart_, was_, is_, faster_;
    std::vector<double> knots_;
};

bool speedFits(const Take& take, double rate) {
    return rate >= 0.01 && rate <= 100 && take.playrate > 0;
}
// Audio that is back at the speed it was recorded at plays its own samples.
double speedOf(const Take& take, double faster) {
    const double rate = take.playrate * faster;
    return std::abs(rate - 1) <= kFactor ? 1 : rate;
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
    made.playrate = speedOf(take, span.faster());
    made.stretchMarkers.clear();
    for (std::size_t i = 0; i < bends.size(); ++i)
        if (kept[i]) made.stretchMarkers.push_back({bends[i].source, bends[i].now, 0});
    // Two at its ends that say no more than a speed does were for an earlier tempo too.
    if (take.stretchMarkers.size() > 2 && made.stretchMarkers.size() == 2) {
        const StretchMarker &first = made.stretchMarkers.front(),
                            &last = made.stretchMarkers.back();
        const double source = last.sourcePos - first.sourcePos, item = last.itemPos - first.itemPos;
        if (std::abs(source / made.playrate - item) > kSame) made.playrate = source / item;
        made.stretchMarkers.clear();
    }
    SUPPLE_TRY(validateWarpMap(made));
    take = std::move(made);
    return {};
}

// An item placed and measured in beats, with audio.
struct Moved {
    Span span;
    bool changed = false, evenly = false, beyond = false;
    std::map<Id, Take> made;
};
std::map<Id, Moved> itemsInBeats(const Session& before, const Session& now) {
    std::map<Id, Moved> out;
    for (const auto& e : now.items) {
        const Item& item = *e.value;
        if (itemTimebase(now, item) != Timebase::Beats ||
            std::ranges::none_of(item.takes, [&](Id take) { return isAudio(now, take); }))
            continue;
        Moved moved{Span(before, now, item.position, item.position + item.length), {}, {}, {}, {}};
        moved.changed = moved.span.was() > 0 && moved.span.is() > 0 && moved.span.changed();
        out.emplace(e.id, std::move(moved));
    }
    return out;
}

// A take that can bend, and where its item is.
struct Part {
    Id item, id;
    const Take* take;
    const Span* span;
    bool warped;
    double start() const { return span->oldStart(); }
    double end() const { return span->oldStart() + span->was(); }
};

// Whether one stretcher can go on taking two files of a recording that sound at the same time:
// they are read at one place and are warped alike (StretchedTogether).
bool readTogether(const Part& a, const Part& b) {
    // Pieces of one take that a crossfade joins don't sound together.
    constexpr double kCrossfade = .05;
    const double overlap = std::min(a.end(), b.end()) - std::max(a.start(), b.start());
    if (overlap <= std::min({kCrossfade, a.span->was() / 2, b.span->was() / 2}) ||
        !sameSpeed(*a.take, *b.take) || a.warped != b.warped)
        return false;
    if (!a.warped) {
        const double at = std::max(a.start(), b.start());
        return std::abs(audioSourceAt(*a.take, at - a.start()) -
                        audioSourceAt(*b.take, at - b.start())) <= kMostSlip;
    }
    const auto &x = a.take->stretchMarkers, &y = b.take->stretchMarkers;
    return std::abs(a.start() + x.front().itemPos - b.start() - y.front().itemPos) < kSame &&
           std::abs(x.front().sourcePos - y.front().sourcePos) <= kMostSlip && sameShape(x, y);
}

// The takes that bend together: warp peers, and those files of a recording that sound at once,
// one after another if they reach from one to the next. Each with the first to begin in front.
std::vector<std::vector<Part>> bendTogether(const Session& s, std::vector<Part> parts) {
    std::ranges::sort(parts, [](const Part& a, const Part& b) {
        return a.start() != b.start() ? a.start() < b.start() : a.id < b.id;
    });
    std::vector<std::size_t> with(parts.size());  // an earlier one, or itself
    std::iota(with.begin(), with.end(), std::size_t{0});
    const auto first = [&](std::size_t i) {
        while (with[i] != i) i = with[i] = with[with[i]];
        return i;
    };
    const auto join = [&](std::size_t a, std::size_t b) {
        a = first(a), b = first(b);
        with[std::max(a, b)] = std::min(a, b);
    };
    std::map<Id, std::size_t> places;
    std::map<std::string_view, std::vector<std::size_t>> sounding;  // of each recording
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const Part& part = parts[i];
        places[part.id] = i;
        for (Id peer : part.take->warpPeers)
            if (const auto at = places.find(peer); at != places.end()) join(at->second, i);
        const std::string& recording = s.media.find(*part.take->source)->recording;
        if (recording.empty()) continue;
        auto& others = sounding[recording];
        std::erase_if(others, [&](std::size_t each) { return parts[each].end() <= part.start(); });
        for (std::size_t each : others)
            if (readTogether(parts[each], part)) join(each, i);
        others.push_back(i);
    }
    std::vector<std::vector<Part>> out(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) out[first(i)].push_back(parts[i]);
    std::erase_if(out, [](const auto& group) { return group.empty(); });
    return out;
}

// What the takes of a group become. The first of them is stretched over all the beats that the
// group plays, and the others as it is: the same places of the recording at the same times.
Result<std::vector<Take>> stretch(const Session& before, const Session& now,
                                  const std::vector<Part>& group) {
    const Part& lead = group.front();
    double to = 0;
    for (const Part& part : group) to = std::max(to, part.span->to());
    const Span span(before, now, lead.span->from(), to);
    Take made = *lead.take;
    const double rate = speedOf(made, span.faster());
    if (!speedFits(made, rate)) return Error("warp.map", "too fast or too slow", "");
    if (span.even())
        rateAudioTake(made, rate);
    else
        SUPPLE_TRY(bendTake(made, span));
    if (!made.stretchMarkers.empty()) SUPPLE_TRY(validateWarpMap(made));
    std::vector<Take> out;
    for (const Part& part : group) {
        Take take = *part.take;
        double slip =
            part.warped ? take.stretchMarkers.front().sourcePos -
                              lead.take->stretchMarkers.front().sourcePos
                        : take.startOffset - audioSourceAt(*lead.take, part.start() - lead.start());
        if (std::abs(slip) < 1e-9) slip = 0;
        Take like = made;
        slipAudioTake(like, slip);
        rebaseAudioTake(like, part.span->newStart() - lead.span->newStart());
        take.playrate = like.playrate;
        take.stretchMarkers = std::move(like.stretchMarkers);
        // Its item begins with what it did, unless the others say otherwise.
        if (std::abs(take.startOffset - like.startOffset) > kSame)
            take.startOffset = like.startOffset;
        out.push_back(std::move(take));
    }
    return out;
}

// How much shorter a clip of whole beats has to be; 1 if the first tempo is as it was.
double clipFactor(const Session& before, const Session& now) {
    return before.timeMap->bpmAt(0) / now.timeMap->bpmAt(0);
}
double clipFaster(const Session& before, const Session& now) {
    return now.timeMap->bpmAt(0) / before.timeMap->bpmAt(0);
}
std::vector<Id> changedClips(const Session& before, const Session& now) {
    std::vector<Id> out;
    if (clipFactor(before, now) == 1) return out;
    for (const auto& e : before.clips)
        if (clipWholeBeats(before, *e.value)) out.push_back(e.id);
    return out;
}

void scaleClip(EditTxn& t, const Session& before, const Session& now, const Clip& clip, Id id) {
    const double factor = clipFactor(before, now), faster = clipFaster(before, now);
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
        t.modify<Take>(take, [&](Take& each) { rateAudioTake(each, speedOf(each, faster)); });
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
    for (const auto& [id, item] : itemsInBeats(before, now))
        if (item.changed) out.push_back(id);
    const auto clips = changedClips(before, now);
    out.insert(out.end(), clips.begin(), clips.end());
    return out;
}

TempoFollowed followTempo(EditTxn& t, const Session& before) {
    TempoFollowed out;
    const Session now = t.preview();
    std::map<Id, Moved> items = itemsInBeats(before, now);
    std::vector<Part> parts;
    for (auto& [id, moved] : items) {
        const Item& item = *now.items.find(id);
        for (Id takeId : item.takes) {
            if (!isAudio(now, takeId)) continue;
            const Take& take = *now.takes.find(takeId);
            if (!item.loop && take.preservePitch && take.pitchMode == "signalsmith" &&
                validateWarpMap(take)) {
                parts.push_back({id, takeId, &take, &moved.span, activeWarp(take)});
            } else if (moved.changed) {
                const double rate = speedOf(take, moved.span.faster());
                moved.evenly |= !moved.span.even();
                moved.beyond |= !speedFits(take, rate);
                Take made = take;
                rateAudioTake(made, rate);
                moved.made.emplace(takeId, std::move(made));
            }
        }
    }
    auto groups = bendTogether(now, std::move(parts));
    std::erase_if(groups, [&](const auto& group) {
        return std::ranges::none_of(group,
                                    [&](const Part& part) { return items.at(part.item).changed; });
    });
    for (const auto& group : groups) {
        auto made = stretch(before, now, group);
        for (std::size_t i = 0; i < group.size(); ++i) {
            Moved& moved = items.at(group[i].item);
            if (made)
                moved.made.emplace(group[i].id, std::move((*made)[i]));
            else
                moved.beyond = true;
        }
    }
    // An item that is left alone leaves those alone that would have to bend with it.
    for (bool more = true; std::exchange(more, false);)
        for (const auto& group : groups) {
            const auto beyond = [&](const Part& part) { return items.at(part.item).beyond; };
            if (std::ranges::none_of(group, beyond) || std::ranges::all_of(group, beyond)) continue;
            for (const Part& part : group) items.at(part.item).beyond = true;
            more = true;
        }
    for (auto& [id, moved] : items) {
        if (moved.changed) out.changed.push_back(id);
        if (moved.beyond) {
            if (moved.changed) out.beyond.push_back(id);
            continue;
        }
        if (moved.evenly) out.evenly.push_back(id);
        for (auto& [takeId, take] : moved.made) t.put(takeId, std::move(take));
        if (!moved.changed) continue;
        const Span& span = moved.span;
        t.modify<Item>(id, [&](Item& it) {
            if (it.fadeIn.length > 0)
                it.fadeIn.length = span.now(std::min(it.fadeIn.length, span.was()));
            if (it.fadeOut.length > 0)
                it.fadeOut.length =
                    span.is() - span.now(std::max(span.was() - it.fadeOut.length, 0.0));
        });
    }
    for (Id id : changedClips(before, now)) {
        const Clip& clip = *now.clips.find(id);
        out.changed.push_back(id);
        if (std::ranges::all_of(clip.takes, [&](Id take) {
                const Take& each = *now.takes.find(take);
                return speedFits(each, speedOf(each, clipFaster(before, now)));
            }))
            scaleClip(t, before, now, clip, id);
        else
            out.beyond.push_back(id);
    }
    return out;
}

std::vector<Id> partPeers(EditTxn& t) {
    const Session now = t.preview();
    const TakeOwners owners(now);
    std::set<Id> parted;
    for (const auto& e : now.takes) {
        const auto& peers = e.value->warpPeers;
        if (peers.empty() || peers.front() != e.id) continue;
        std::vector<std::vector<Id>> groups;
        const auto alike = [&](Id a, Id b) {
            return warpAlike(now, *now.items.find(*owners.of(a)), *now.takes.find(a),
                             *now.items.find(*owners.of(b)), *now.takes.find(b));
        };
        for (Id peer : peers) {
            const auto with = std::ranges::find_if(
                groups, [&](const auto& group) { return alike(group.front(), peer); });
            if (with == groups.end())
                groups.push_back({peer});
            else
                with->push_back(peer);
        }
        if (groups.size() == 1) continue;
        for (auto& group : groups) {
            for (Id peer : group) parted.insert(*owners.of(peer));
            const std::vector<Id> left = group.size() > 1 ? group : std::vector<Id>{};
            for (Id peer : group) t.modify<Take>(peer, [&](Take& take) { take.warpPeers = left; });
        }
    }
    return {parted.begin(), parted.end()};
}

}  // namespace supple::model
