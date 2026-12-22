// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/section_context.h"

#include <algorithm>
#include <cmath>

#include "supple/model/context.h"

namespace supple::engine {
namespace {

using model::ContextPoint;
using model::ContextType;

constexpr double kEps = 1e-6;    // beats
constexpr double kGrid = 960.0;  // context points a beat
constexpr int kMaxPasses = 100000;

// A clip's point on the timeline.
struct Event {
    std::int64_t tick;
    ContextPoint point;
    model::Id clip;
};

// Points are canonical, so their texts tell the same key or chord.
bool samePoint(const ContextPoint& a, const ContextPoint& b) {
    return a.type == b.type &&
           (a.type == ContextType::Key ? a.tonic == b.tonic && a.scale == b.scale
                                       : a.symbol == b.symbol);
}
// "No chord from here": another clip's chord at the same beat wins over it.
bool noChord(const ContextPoint& p) { return p.type == ContextType::Chord && p.symbol.empty(); }

// The clips' points in [start, end) in time order, a clip's own pass after pass.
std::vector<Event> eventsOf(const model::Session& s, const std::vector<model::Id>& clips,
                            double start, double end) {
    std::vector<Event> events;
    for (const model::Id id : clips) {
        const model::Clip& clip = *s.clips.find(id);
        if (clip.context.empty()) continue;
        // An audio clip has a key at its start only, and a once clip plays one pass.
        const bool repeats = clip.kind == model::ClipKind::Midi && clip.length > 0 &&
                             clip.mode != model::ClipMode::Once;
        for (int pass = 0; pass < (repeats ? kMaxPasses : 1); ++pass) {
            const double origin = start + pass * clip.length;
            if (origin >= end - kEps) break;
            for (const ContextPoint& p : clip.context) {
                const std::int64_t tick = std::llround((origin + p.beat) * kGrid);
                ContextPoint placed = p;
                placed.beat = static_cast<double>(tick) / kGrid;
                if (placed.beat < end - kEps) events.push_back({tick, std::move(placed), id});
            }
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
        if (a.tick != b.tick) return a.tick < b.tick;
        if (a.point.type != b.point.type) return a.point.type < b.point.type;
        return !noChord(a.point) && noChord(b.point);
    });
    return events;
}

// Two clips that say different things of one type at one beat.
std::optional<std::pair<Event, Event>> disagreement(const std::vector<Event>& events) {
    for (std::size_t i = 0; i < events.size(); ++i)
        for (std::size_t k = i + 1; k < events.size() && events[k].tick == events[i].tick; ++k)
            if (const Event &a = events[i], &b = events[k];
                a.clip != b.clip && a.point.type == b.point.type && !noChord(a.point) &&
                !noChord(b.point) && !samePoint(a.point, b.point))
                return std::pair{a, b};
    return std::nullopt;
}

// What holds at `start`: the context track's point, or a later one of `written`.
std::optional<ContextPoint> heldAt(const model::Session& s, ContextType type, double start,
                                   const std::vector<ContextPoint>& written) {
    std::optional<ContextPoint> held;
    if (const auto id =
            type == ContextType::Key ? model::keyPointAt(s, start) : model::chordPointAt(s, start))
        held = *s.context.find(*id);
    for (const auto& w : written)
        if (w.type == type && w.beat <= start + kEps && (!held || w.beat >= held->beat)) held = w;
    return held;
}

SectionContext notWritten(const char* reason, std::string message) {
    SectionContext out;
    out.note.reason = reason;
    out.note.message = std::move(message);
    return out;
}

}  // namespace

schema::Schema<ContextWritten> contextWrittenSchema() {
    return schema::object<ContextWritten>("context_written")
        .field("written", &ContextWritten::written)
        .field("keys", &ContextWritten::keys,
               schema::integer().doc("Key points written under the section."))
        .field("chords", &ContextWritten::chords,
               schema::integer().doc("Chord points written under the section."))
        .field("reason", &ContextWritten::reason,
               schema::enumeration<std::string>({{"present", "present"},
                                                 {"disagree", "disagree"},
                                                 {"holds", "holds"},
                                                 {"no_context", "no_context"}})
                   .doc("Why nothing was written: the context track already has points under "
                        "the section, the clips disagree, it already says the same, or no clip "
                        "has a context."))
        .field("clips", &ContextWritten::clips)
        .field("bar", &ContextWritten::bar)
        .field("message", &ContextWritten::message)
        .build();
}

Result<SectionContext> sectionContext(const model::Session& s, const std::vector<model::Id>& clips,
                                      double start, double end,
                                      const std::vector<ContextPoint>& written) {
    const auto present = std::count_if(s.context.begin(), s.context.end(), [&](const auto& e) {
        return e.value->beat > start - kEps && e.value->beat < end - kEps;
    });
    if (present)
        return notWritten("present", "the context track already has " + std::to_string(present) +
                                         (present == 1 ? " point" : " points") +
                                         " under this section: left alone");
    const auto events = eventsOf(s, clips, start, end);
    if (events.empty()) return notWritten("no_context", "no clip of the scene has a key or chords");
    if (const auto pair = disagreement(events)) {
        const auto& [a, b] = *pair;
        const int bar = s.timeMap->barBeat(a.point.beat).bar;
        auto out = notWritten(
            "disagree", a.clip.str() + " and " + b.clip.str() + " were written over different " +
                            (a.point.type == ContextType::Key ? "keys" : "chords") + " at bar " +
                            std::to_string(bar) + ": nothing written for this section");
        out.note.clips = {a.clip.str(), b.clip.str()};
        out.note.bar = bar;
        return out;
    }
    SectionContext out;
    auto heldKey = heldAt(s, ContextType::Key, start, written);
    auto heldChord = heldAt(s, ContextType::Chord, start, written);
    for (const Event& e : events) {
        auto& held = e.point.type == ContextType::Key ? heldKey : heldChord;
        if (held ? samePoint(*held, e.point) : noChord(e.point)) continue;
        if (!out.points.empty() && out.points.back().beat == e.point.beat &&
            out.points.back().type == e.point.type)
            continue;  // another clip's "no chord" there
        out.points.push_back(e.point);
        held = e.point;
        ++(e.point.type == ContextType::Key ? out.note.keys : out.note.chords);
    }
    const auto total = [&](ContextType type) {
        const auto of = [&](const ContextPoint& p) { return p.type == type; };
        return std::count_if(out.points.begin(), out.points.end(), of) +
               std::count_if(written.begin(), written.end(), of) +
               std::count_if(s.context.begin(), s.context.end(),
                             [&](const auto& e) { return of(*e.value); });
    };
    const auto limit = static_cast<std::ptrdiff_t>(model::kMaxContextPoints);
    if (total(ContextType::Key) > limit || total(ContextType::Chord) > limit)
        return Error("context.limit",
                     "a project holds at most " + std::to_string(limit) +
                         " key points and as many chord points",
                     "/write_context", "write_context less, or remove points you no longer need");
    if (out.points.empty())
        return notWritten("holds", "the context track already says what the clips say");
    out.note.written = true;
    return out;
}

}  // namespace supple::engine
