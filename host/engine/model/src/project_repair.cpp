// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project_repair.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>

#include "project_warnings.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"

namespace supple::model {
namespace {
template <class T>
void raiseCounter(Session& s, const IdMap<T>& map, const ProjectWarnings& warn) {
    constexpr Kind kind = Traits<T>::kind;
    const auto saved = s.next[kind];
    for (const auto& e : map) s.next[kind] = std::max(s.next[kind], e.id.n + 1);
    if (s.next[kind] == saved) return;
    const std::string name(prefix(kind));
    warn("project.counter_derived",
         "next_ids." + name + " was " + std::to_string(saved) + "; raised to " +
             std::to_string(s.next[kind]) + ", past the highest " + name + " id",
         "/project/next_ids/" + name);
}

// Of two context points of a type at one beat the lowest id stays (ADR-0095).
// An unknown scale or chord symbol is data and stays.
void dropDoubledContext(Session& s, const ProjectWarnings& warn) {
    std::map<std::pair<ContextType, double>, Id> kept;  // entries come in id order
    IdMap<ContextPoint>::Builder points(s.context);
    for (const auto& e : s.context) {
        const auto [it, added] = kept.emplace(std::pair{e.value->type, e.value->beat}, e.id);
        if (added) continue;
        warn("project.context_duplicate",
             "dropped " + e.id.str() + ": " + it->second.str() + " is already the " +
                 (e.value->type == ContextType::Key ? "key" : "chord") + " at beat " +
                 std::to_string(e.value->beat),
             json::pointerJoin("/context/points", e.id.str()));
        points.erase(e.id);
    }
    s.context = points.build();
}

// A clip's points against the rules are dropped, and a follow without a
// readable key reads as none (ADR-0098).
void fitClips(Session& s, const ProjectWarnings& warn) {
    IdMap<Clip>::Builder fitted(s.clips);
    bool changed = false;
    for (const auto& e : s.clips) {
        Clip c = *e.value;
        const auto notes = fitClipContext(c);
        if (c == *e.value) continue;
        changed = true;
        for (const auto& n : notes)
            warn(n.code, "clip " + e.id.str() + ": " + n.message,
                 "/clips/" + e.id.str() + (n.code == "clip.follow_reset" ? "/follow" : "/context"));
        fitted.put(e.id, 0, std::make_shared<const Clip>(std::move(c)));
    }
    if (changed) s.clips = fitted.build();
}

// The same for the takes. A take a clip holds, or that is not MIDI, holds none
// of it.
void fitTakes(Session& s, const ProjectWarnings& warn) {
    std::set<Id> clipTakes;
    for (const auto& e : s.clips)
        for (Id t : e.value->takes) clipTakes.insert(t);
    IdMap<Take>::Builder fitted(s.takes);
    bool changed = false;
    for (const auto& e : s.takes) {
        Take t = *e.value;
        const auto notes =
            fitTakeContext(t, clipTakes.contains(e.id) ? TakeHome::Clip : TakeHome::Item);
        // Anything the fit changed is kept, a silent rounding of the period included (the
        // open never fails: a period off the 1/960 grid is rounded onto it).
        if (notes.empty() && t.context == e.value->context &&
            t.contextPeriod == e.value->contextPeriod && t.contextPhase == e.value->contextPhase &&
            t.follow == e.value->follow)
            continue;
        changed = true;
        for (const auto& n : notes)
            warn(n.code, "take " + e.id.str() + ": " + n.message,
                 "/takes/" + e.id.str() + (n.code == "take.follow_reset" ? "/follow" : "/context"));
        fitted.put(e.id, 0, std::make_shared<const Take>(std::move(t)));
    }
    if (changed) s.takes = fitted.build();
}

void warnStretchMaps(const Session& s, const ProjectWarnings& warn) {
    for (const auto& entry : s.takes) {
        if (auto map = validateWarpMap(*entry.value); !map)
            warn("warp.inactive", "preserved malformed stretch map; warping is inactive",
                 "/takes/" + entry.id.str() + "/stretch_markers");
        for (const auto& marker : entry.value->stretchMarkers)
            if (marker.slope != 0) {
                warn("warp.slope", "preserved slope; only linear interpolation is supported",
                     "/takes/" + entry.id.str() + "/stretch_markers");
                break;
            }
    }
}
}  // namespace

Status repairSession(Session& s, std::vector<schema::Warning>* warnings) {
    const ProjectWarnings warn(warnings);
    raiseCounter(s, s.modulations, warn);
    for (const auto& [id, why] : dropUnplayableModulations(s))
        warn("project.modulation_dropped", "dropped modulation " + id.str() + ": " + why,
             "/modulations/" + id.str());
    dropDoubledContext(s, warn);
    raiseCounter(s, s.context, warn);
    raiseCounter(s, s.scenes, warn);
    raiseCounter(s, s.clips, warn);
    for (const auto& [id, why] : dropStrayClips(s))
        warn("project.clip_dropped", "dropped clip " + id.str() + ": " + why, "/clips/" + id.str());
    fitClips(s, warn);
    fitTakes(s, warn);
    warnStretchMaps(s, warn);
    // An item's group is an id without an object.
    for (const auto& e : s.items)
        if (e.value->group && e.value->group->kind == Kind::Group) {
            if (e.value->group->n == UINT32_MAX)
                return Error("project.id", "legacy group id exhausted",
                             "/items/" + e.id.str() + "/group", "use a smaller group token");
            s.next[Kind::Group] = std::max(s.next[Kind::Group], e.value->group->n + 1);
        }
    return okStatus();
}
}  // namespace supple::model
