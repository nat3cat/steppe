// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "item_crossfades.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/note_gain.h"
#include "supple/views/comp_view.h"

namespace supple::views {
namespace {

bool hasFades(const model::Session& s, const model::Item& item) {
    return model::playsFades(model::activeTake(s, &item));
}

struct Span {
    double start = 0, end = 0;  // beats
};
Span spanOf(const model::Session& s, const model::Item& item) {
    const double start = startBeat(s, item);
    return {start, start + lengthBeats(s, item)};
}
// How long `earlier` and `later` overlap at their ends, in seconds. 0 for none, and for an item
// inside the other.
double overlap(const model::Session& s, const Span& earlier, const Span& later) {
    const bool ends =
        earlier.start < later.start && later.start < earlier.end && earlier.end < later.end;
    return ends ? s.timeMap->secondsAt(earlier.end) - s.timeMap->secondsAt(later.start) : 0;
}

// Two pieces that a slice at hits left, which overlap so that no click is heard where it cut. They
// keep that fade wherever they go.
bool sliced(const model::Session& s, const model::Item& earlier, const model::Item& later,
            double seconds) {
    const double frame = 1.0 / s.project->sampleRate;
    const model::Take *a = model::activeTake(s, &earlier), *b = model::activeTake(s, &later);
    if (seconds > .05 + frame || !a || !b || !a->source || a->source != b->source) return false;
    const double apart = model::itemSpan(s, later).startSec - model::itemSpan(s, earlier).startSec;
    const model::AudioWarpMap left(*a, model::loopSeconds(s, earlier, *a)),
        right(*b, model::loopSeconds(s, later, *b));
    return std::abs(left.sourceAt(apart) - right.sourceAt(0)) <= frame;
}

std::vector<Crossfade> crossfadesOf(const model::Session& s, model::Id id) {
    std::vector<Crossfade> out;
    const model::Item* item = itemOf(s, id);
    if (!item || !hasFades(s, *item)) return out;
    const Span at = spanOf(s, *item);
    const auto spans = [&](const model::Fade& fade, double seconds) {
        return std::abs(fade.length - seconds) <= 1.0 / s.project->sampleRate;
    };
    for (const auto& e : s.items) {
        const model::Item& other = *e.value;
        if (e.id == id || other.track != item->track) continue;
        const Span its = spanOf(s, other);
        const double after = overlap(s, at, its), before = overlap(s, its, at);
        const double seconds = std::max(after, before);
        if (!(seconds > 0) || !hasFades(s, other)) continue;
        const bool ends = after > 0;
        const bool own = spans(ends ? item->fadeOut : item->fadeIn, seconds);
        const bool others = spans(ends ? other.fadeIn : other.fadeOut, seconds);
        if (!(own || others) || sliced(s, ends ? *item : other, ends ? other : *item, seconds))
            continue;
        // The seams of a comp are take.comp's.
        if (const auto comp = compOf(s, id);
            comp &&
            std::ranges::find(comp->pieces, e.id, &model::CompPiece::item) != comp->pieces.end())
            continue;
        out.push_back({e.id, ends, seconds, own, others});
    }
    return out;
}

std::optional<double>& edge(Fades& fades, bool out) { return out ? fades.out : fades.in; }

Fades ownFades(const model::Session& s, model::Id id) {
    const model::Item& item = *itemOf(s, id);
    Fades own{item.fadeIn.length, item.fadeOut.length};
    for (const Crossfade& c : crossfadesOf(s, id))
        if (c.own) edge(own, c.out).reset();
    return own;
}

// How long an edge fades that overlaps another item for `now` seconds, and did for `before`.
double fadeOver(const std::optional<double>& own, double before, double now, double frame) {
    if (!own || std::abs(*own - before) <= frame) return now;
    if (before > 0 && *own < before) return std::min(*own, now);
    return std::max(*own, now);
}

// What an edge of an item fades over when the items in `gone` have left it: the longest of the
// crossfades it still has there. 0 for none.
double fadeLeft(const model::Session& s, model::Id item, bool out,
                const std::set<model::Id>& gone) {
    double longest = 0;
    for (const Crossfade& c : crossfadesOf(s, item))
        if (c.out == out && c.others && !gone.contains(c.other))
            longest = std::max(longest, c.seconds);
    return longest;
}

}  // namespace

ScoreEdges scoreEdges(const model::Session& s, const model::Item& item, double from, double to) {
    const auto* take = model::activeTake(s, &item);
    if (!take || !take->music || !take->source) return {};
    const auto* media = s.media.find(*take->source);
    if (!media || media->frames <= 0 || media->sampleRate <= 0 ||
        media->hash != take->music->outputHash)
        return {};
    const model::AudioWarpMap warp(*take, model::loopSeconds(s, item, *take));
    const double first = warp.sourceAt(from) * media->sampleRate;
    const double last = warp.sourceAt(to) * media->sampleRate;
    const double frames = static_cast<double>(media->frames);
    // A render rounds the requested duration up to a complete frame.
    if (item.loop)
        return {std::abs(std::remainder(first, frames)) < 1,
                std::abs(std::remainder(last, frames)) < 1};
    return {first<1, last> frames - 1};
}

Placed placedAt(const model::Session& from, const model::Session& to, model::Id id, std::string ref,
                bool copy, model::Id track, double beat) {
    const model::Item& item = *itemOf(from, id);
    const auto span = model::itemSpan(from, item);
    const double seconds = span.endSec - span.startSec;
    const double end = model::itemTimebase(from, item) == model::Timebase::Beats
                           ? beat + lengthBeats(from, item)
                           : to.timeMap->beatAt(to.timeMap->secondsAt(beat) + seconds);
    return {.ref = std::move(ref),
            .source = id,
            .copy = copy,
            .track = track,
            .start = beat,
            .end = end,
            .edges =
                scoreEdges(from, item, 0, to.timeMap->secondsAt(end) - to.timeMap->secondsAt(beat)),
            .fades = hasFades(from, item),
            .before = crossfadesOf(from, id),
            .own = ownFades(from, id)};
}

Placed trimmed(const model::Session& s, model::Id id, double start, double end, double first,
               double last) {
    const model::Item& item = *itemOf(s, id);
    return {.ref = id.str(),
            .source = id,
            .copy = false,
            .track = item.track,
            .start = start,
            .end = end,
            .edges = scoreEdges(s, item, first, last),
            .fades = hasFades(s, item),
            .before = crossfadesOf(s, id),
            .own = ownFades(s, id)};
}

std::map<std::string, Fades> crossfades(const model::Session& s,
                                        const std::vector<Placed>& placed) {
    std::map<std::string, Fades> made;
    std::map<model::Id, const Placed*> now;
    std::map<model::Id, std::vector<const Placed*>> byTrack;
    std::set<model::Id> moving;
    for (const auto& p : placed) {
        now[p.source] = &p;
        if (p.fades) byTrack[p.track].push_back(&p);
        if (!p.copy) moving.insert(p.source);  // a copy can crossfade with its original
    }
    const double frame = 1.0 / s.project->sampleRate;
    // How long `p` overlaps an item where it goes that it had a crossfade with.
    const auto overlaps = [&](const Placed& p, const Crossfade& c) {
        const auto with = now.find(c.other);
        const model::Item* stays = with == now.end() ? itemOf(s, c.other) : nullptr;
        if (with == now.end() && !stays) return 0.0;
        if (p.track != (stays ? stays->track : with->second->track)) return 0.0;
        const Span at{p.start, p.end},
            its = stays ? spanOf(s, *stays) : Span{with->second->start, with->second->end};
        return c.out ? overlap(s, at, its) : overlap(s, its, at);
    };
    const auto goesAlong = [&](const Placed& p, const Crossfade& c) {
        return now.contains(c.other) && std::abs(overlaps(p, c) - c.seconds) <= frame;
    };
    for (const auto& p : placed)
        for (const Crossfade& c : p.before) {
            const model::Item* stays = now.contains(c.other) ? nullptr : itemOf(s, c.other);
            const double left = overlaps(p, c);
            // As it was, or written below.
            if (left > 0 && (stays || goesAlong(p, c))) continue;
            if (c.own) {
                double fade = left;
                for (const Crossfade& kept : p.before)
                    if (kept.out == c.out && kept.others && goesAlong(p, kept))
                        fade = std::max(fade, kept.seconds);
                edge(made[p.ref], c.out) = fade;
            }
            if (c.others && stays && !p.copy && !stays->locked)
                edge(made[c.other.str()], !c.out) = fadeLeft(s, c.other, !c.out, moving);
        }
    // A stationary edge sees placements in gesture order. A placed edge
    // sees stationary items in id order. The last overlap on each edge wins.
    for (const auto& e : s.items) {
        const model::Item& item = *e.value;
        const auto track = byTrack.find(item.track);
        if (track == byTrack.end() || moving.contains(e.id) || item.locked || !hasFades(s, item))
            continue;
        const Span its = spanOf(s, item);
        const auto seconds = model::itemSpan(s, item);
        const auto edges = scoreEdges(s, item, 0, seconds.endSec - seconds.startSec);
        for (const Placed* p : track->second) {
            const Span at{p->start, p->end};
            // `out`: the placed item ends in the overlap, and the other begins there.
            const auto fade = [&](bool out) {
                const double seconds = out ? overlap(s, at, its) : overlap(s, its, at);
                if (!(seconds > 0)) return;
                double before = 0;
                if (!p->copy) {
                    const Span was = spanOf(s, *itemOf(s, p->source));
                    before = out ? overlap(s, was, its) : overlap(s, its, was);
                }
                const auto set = [&](const std::string& ref, Fades own, bool ending) {
                    const auto& kept = edge(own, ending);
                    const double length = fadeOver(kept, before, seconds, frame);
                    if (kept != length) edge(made[ref], ending) = length;
                };
                set(p->ref, p->own, out);
                set(e.id.str(), ownFades(s, e.id), !out);
            };
            if (!(edges.release && p->edges.attack)) fade(false);
            if (!(p->edges.release && edges.attack)) fade(true);
        }
    }
    return made;
}

std::map<std::string, Fades> takenBack(const model::Session& s,
                                       const std::set<model::Id>& removed) {
    std::map<std::string, Fades> gone;
    for (const model::Id id : removed)
        for (const Crossfade& c : crossfadesOf(s, id))
            if (c.others && !removed.contains(c.other) && !itemOf(s, c.other)->locked)
                edge(gone[c.other.str()], !c.out) = fadeLeft(s, c.other, !c.out, removed);
    return gone;
}

void setFades(const std::map<std::string, Fades>& fades, std::vector<EditStep>& steps) {
    for (const auto& [ref, fade] : fades) {
        auto args = json::Value::object({{"item", ref}});
        if (fade.in) args["fade_in"] = *fade.in;
        if (fade.out) args["fade_out"] = *fade.out;
        steps.push_back({"item.set", std::move(args)});
    }
}

}  // namespace supple::views
