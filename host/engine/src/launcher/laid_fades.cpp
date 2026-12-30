// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/laid_fades.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "supple/model/env_shape.h"
#include "supple/model/fade_shape.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

using model::EnvPoint;
using model::Id;

constexpr double kNear = .5;  // samples: the same place

// So far the curve through the points may be from what they stand for, as a gain.
constexpr double kExact = 2e-4;

double gainOf(double db) { return db <= model::kSilenceDb ? 0 : std::pow(10, db / 20); }
double dbOf(double gain) {
    return gain <= 0 ? model::kSilenceDb : std::max(model::kSilenceDb, 20 * std::log10(gain));
}

// The samples of [from, to] a line in decibels has to be drawn through so that it follows `gain`.
template <class Gain>
std::vector<std::int64_t> placesOf(std::int64_t from, std::int64_t to, const Gain& gain) {
    const auto follows = [&](std::int64_t a, std::int64_t b) {
        const double start = dbOf(gain(a)), end = dbOf(gain(b));
        constexpr std::int64_t kTried = 16;
        for (std::int64_t k = 1; k < kTried; ++k) {
            const std::int64_t at = a + (b - a) * k / kTried;
            const double t = double(at - a) / double(b - a);
            if (std::abs(gainOf(start + (end - start) * t) - gain(at)) > kExact) return false;
        }
        return true;
    };
    std::vector<std::int64_t> out{from};
    for (std::int64_t at = from; at < to;) {
        std::int64_t good = 1, bad = to - at + 1;  // steps from there
        while (bad - good > 1) {
            const std::int64_t step = std::min(good * 2, (good + bad) / 2);
            (follows(at, at + step) ? good : bad) = step;
        }
        out.push_back(at += good);
    }
    return out;
}

// The envelope of the volume of `take`, if it has one.
const model::Envelope* volumeOf(const model::Session& s, Id take, Id& id) {
    for (const auto& e : s.envelopes)
        if (e.value->target.object == take && e.value->target.param == "volume") {
            id = e.id;
            return e.value.get();
        }
    return nullptr;
}

}  // namespace

double LaidFade::at(double sample) const {
    if (sample >= to) return out ? 0 : 1;
    if (sample < from) return out ? 1 : 0;
    const double length = to - from;
    return model::fadeGain(shape.shape, shape.curve, (out ? to - sample : sample - from) / length);
}

std::vector<LaidFade> fadesOf(const model::Session& s, const model::Item& item, double rate) {
    const model::ItemSpan span = model::itemSpan(s, item);
    const auto from = double(time::samplesAt(span.startSec, rate));
    const auto to = double(time::samplesAt(span.endSec, rate));
    std::vector<LaidFade> out;
    if (const auto in = double(time::samplesAt(item.fadeIn.length, rate)); in > 0)
        out.push_back({from, from + in, item.fadeIn, false});
    if (const auto off = double(time::samplesAt(item.fadeOut.length, rate)); off > 0)
        out.push_back({to - off, to, item.fadeOut, true});
    return out;
}

bool layFades(model::EditTxn& t, Id id, const std::vector<LaidFade>& fades, double rate) {
    std::optional<model::Session> s = t.preview();
    const auto map = s->timeMap;
    const model::ItemSpan span = model::itemSpan(*s, *s->items.find(id));
    const std::optional<Id> take = s->items.find(id)->activeTake;
    const std::int64_t from = time::samplesAt(span.startSec, rate),
                       to = time::samplesAt(span.endSec, rate);
    // Those that begin where the item does, or end where it does, are its own; of more than one the
    // last.
    const LaidFade *in = nullptr, *off = nullptr;
    std::vector<const LaidFade*> within;
    const auto edge = [&](const LaidFade*& at, const LaidFade& fade) {
        if (at) within.push_back(at);
        at = &fade;
    };
    for (const LaidFade& fade : fades) {
        if (fade.out ? fade.from >= double(to) : fade.to <= double(from)) continue;  // all is there
        if (!fade.out && std::abs(fade.from - double(from)) < kNear)
            edge(in, fade);
        else if (fade.out && std::abs(fade.to - double(to)) < kNear)
            edge(off, fade);
        else
            within.push_back(&fade);
    }
    const auto own = [&](const LaidFade* fade) {
        model::Fade out;
        if (!fade) return out;
        out = fade->shape;
        out.length = (fade->to - fade->from) / rate;
        return out;
    };
    const bool drawn = !within.empty() && take && to > from;
    Id envelope;
    std::optional<model::Envelope> was;
    if (drawn)
        if (const model::Envelope* volume = volumeOf(*s, *take, envelope)) was = *volume;
    const bool fixed =
        was && (!was->active || std::ranges::any_of(s->autoItems, [&](const auto& e) {
            return e.value->envelope == envelope;
        }));
    // While someone holds them, the first change copies all items of the project.
    s.reset();
    t.modify<model::Item>(id, [&](model::Item& x) {
        x.fadeIn = own(in);
        x.fadeOut = own(off);
    });
    if (!drawn) return true;
    if (fixed) return false;
    // Where the envelope is drawn anew: from the first sample that one of them changes to the last.
    std::int64_t first = to, last = from;
    for (const LaidFade* fade : within) {
        const auto begins = static_cast<std::int64_t>(std::floor(fade->from));
        const auto ends = static_cast<std::int64_t>(std::ceil(fade->to));
        first = std::min(first, fade->out ? begins : from);
        last = std::max(last, fade->out ? to : ends);
    }
    first = std::clamp(first, from, to);
    last = std::clamp(last, first, to);
    // The points that are there have places of their own, between samples as well.
    std::vector<EnvPoint> before, after;
    const auto placed = [&](const EnvPoint& p) {
        return double(time::samplesAt(map->secondsAt(span.startBeat + p.pos), rate));
    };
    std::vector<EnvPoint> there;  // by sample
    if (was)
        for (const EnvPoint& p : was->points) {
            there.push_back(p);
            there.back().pos = placed(p);
            if (there.back().pos < double(first)) before.push_back(p);
            if (there.back().pos > double(last)) after.push_back(p);
        }
    const auto gain = [&](std::int64_t sample) {
        double g = gainOf(model::pointsValueAt(there, double(sample), 0));
        for (const LaidFade* fade : within) g *= fade->at(double(sample));
        return g;
    };
    // Drawn in parts where the old one has points, for it may bend or jump there.
    std::vector<std::int64_t> ends{first};
    for (const EnvPoint& p : there)
        for (const double at : {p.pos - 1, p.pos})
            if (at > double(ends.back()) && at < double(last))
                ends.push_back(static_cast<std::int64_t>(at));
    if (last > ends.back()) ends.push_back(last);
    std::vector<EnvPoint> points = std::move(before);
    const auto draw = [&](std::int64_t sample) {
        const double pos = map->beatAt(double(sample) / rate) - span.startBeat;
        points.push_back({std::max(pos, 0.), dbOf(gain(sample)), model::PointShape::Linear, 0});
    };
    // (What bends into the first of them goes on to it by steps of its own.)
    if (!points.empty()) {
        const auto start = static_cast<std::int64_t>(placed(points.back()));
        points.pop_back();
        ends.insert(ends.begin(), start);
    }
    if (!after.empty()) ends.push_back(static_cast<std::int64_t>(placed(after.front())) - 1);
    draw(ends.front());
    for (std::size_t i = 1; i < ends.size(); ++i) {
        const auto places = placesOf(ends[i - 1], ends[i], gain);
        for (std::size_t k = 1; k < places.size(); ++k) draw(places[k]);
    }
    points.insert(points.end(), after.begin(), after.end());
    if (was) {
        t.modify<model::Envelope>(envelope,
                                  [&](model::Envelope& e) { e.points = std::move(points); });
    } else {
        model::Envelope e;
        e.target = {*take, "volume"};
        e.points = std::move(points);
        t.create(std::move(e));
    }
    return true;
}

}  // namespace supple::engine
