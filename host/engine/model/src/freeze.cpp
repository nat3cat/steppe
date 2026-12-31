// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/freeze.h"
#include <algorithm>
#include <set>
#include <span>
#include <vector>
#include "sound_json.h"
#include "supple/base/sha256.h"
#include "supple/model/active_take.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"
#include "supple/model/versions.h"

namespace supple::model {
namespace {
using Holding = std::pair<Id, Id>;  // object, the track that needs it

void sortUnique(std::vector<Holding>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}
auto held(const std::vector<Holding>& v, Id object) {
    return std::equal_range(v.begin(), v.end(), Holding{object, {}},
                            [](const Holding& a, const Holding& b) { return a.first < b.first; });
}
// Appends to `out`, for every object of `map` whose `target` is held, that it
// is held by the same tracks.
template <class T, class Target>
void follow(const IdMap<T>& map, const std::vector<Holding>& holders, Target&& target,
            std::vector<Holding>& out) {
    for (const auto& e : map) {
        const auto [first, last] = held(holders, target(*e.value));
        for (auto it = first; it != last; ++it) out.push_back({e.id, it->second});
    }
}

std::vector<Id> frozenTracks(const Session& s) {
    std::vector<Id> out;
    for (const auto& e : s.tracks)
        if (e.value->freeze) out.push_back(e.id);
    return out;
}

// Whether a route into the track or its plug-ins is heard in its print: what other tracks and
// racks send it, notes or a key. A device plays live, and an unarmed track's record input
// only says what it would record.
bool sentByProject(const Session& s, Id track, Id id, const Route& r) {
    const Track* t = s.tracks.find(track);
    return r.from.track || (r.from.module && t && t->record.input != id);
}

// What each track's print is made from: its chains, items, takes, sources and
// take FX, the routes into it, and the envelopes, automation items and
// modulations on them. The track's own envelopes and modulations act after the
// print, and what a route comes from lies outside it. `tracks` is sorted.
std::vector<Holding> printObjects(const Session& s, std::span<const Id> tracks) {
    std::vector<Holding> out;
    for (Id track : tracks) {
        out.push_back({track, track});
        const auto* t = s.tracks.find(track);
        if (!t) continue;
        for (const auto* chain : {&t->chain, &t->inputChain})
            for (Id fx : *chain) out.push_back({fx, track});
    }
    for (const auto& item : s.items) {
        const Id track = item.value->track;
        if (!std::binary_search(tracks.begin(), tracks.end(), track)) continue;
        out.push_back({item.id, track});
        for (Id takeId : item.value->takes) {
            out.push_back({takeId, track});
            const auto* take = s.takes.find(takeId);
            if (!take) continue;
            if (take->source) out.push_back({*take->source, track});
            for (Id fx : take->chain) out.push_back({fx, track});
        }
    }
    sortUnique(out);
    std::vector<Holding> routes;
    for (const auto& e : s.routes) {
        const Route& r = *e.value;
        const auto into = r.to.fx ? r.to.fx : r.to.track;
        if (!into) continue;
        const auto [first, last] = held(out, *into);
        for (auto it = first; it != last; ++it)
            if (sentByProject(s, it->second, e.id, r)) routes.push_back({e.id, it->second});
    }
    out.insert(out.end(), routes.begin(), routes.end());
    sortUnique(out);
    std::vector<Holding> envelopes, rest;
    for (const auto& env : s.envelopes) {
        const auto& target = env.value->target;
        if (target.object == kMaster && target.param == "playrate")
            for (Id track : tracks) envelopes.push_back({env.id, track});
        else if (target.object.kind != Kind::Track) {
            const auto [first, last] = held(out, target.object);
            for (auto it = first; it != last; ++it) envelopes.push_back({env.id, it->second});
        }
    }
    sortUnique(envelopes);
    follow(s.autoItems, envelopes, [](const auto& item) { return item.envelope; }, rest);
    for (const auto& m : s.modulations) {
        const Id target = m.value->target.object;
        if (target.kind == Kind::Track) continue;
        const auto [first, last] = held(out, target);
        for (auto it = first; it != last; ++it) rest.push_back({m.id, it->second});
    }
    out.insert(out.end(), envelopes.begin(), envelopes.end());
    out.insert(out.end(), rest.begin(), rest.end());
    sortUnique(out);
    return out;
}

// What the racks homed on each track sound like (ADR-0062): their modules,
// cables, plugin modules' plug-ins, and the envelopes and automation items on
// them.
std::vector<Holding> rackObjects(const Session& s, std::span<const Id> tracks) {
    std::vector<Holding> racks, out;
    for (const auto& r : s.racks)
        if (std::binary_search(tracks.begin(), tracks.end(), r.value->track))
            racks.push_back({r.id, r.value->track});
    if (racks.empty()) return out;
    for (const auto& m : s.modules) {
        const auto [first, last] = held(racks, m.value->rack);
        if (first == last) continue;
        out.push_back({m.id, first->second});
        if (m.value->fx) out.push_back({*m.value->fx, first->second});
    }
    sortUnique(out);
    std::vector<Holding> cables, envelopes, items;
    for (const auto& c : s.cables)
        if (const auto rack = rackOfEnd(s, c.value->from))
            if (const auto [first, last] = held(racks, *rack); first != last)
                cables.push_back({c.id, first->second});
    follow(s.envelopes, out, [](const auto& env) { return env.target.object; }, envelopes);
    follow(s.autoItems, envelopes, [](const auto& item) { return item.envelope; }, items);
    for (const auto* more : {&cables, &envelopes, &items})
        out.insert(out.end(), more->begin(), more->end());
    sortUnique(out);
    return out;
}

std::set<Id> objectsOf(const std::vector<Holding>& holdings) {
    std::set<Id> ids;
    for (const auto& [object, track] : holdings) ids.insert(object);
    return ids;
}
json::Value timing(const Session& s) {
    auto value = json::Value::object({{"sample_rate", s.project->sampleRate},
                                      {"timebase", timebaseSchema().encode(s.project->timebase)},
                                      {"playrate", toJson(*s.project)["playrate"]},
                                      {"tempo", json::Value::array()}});
    for (const auto& e : s.tempo) value["tempo"].push_back(toJson(*e.value));
    value["meters"] = json::Value::array();
    for (const auto& e : s.meters) value["meters"].push_back(toJson(*e.value));
    return value;
}
std::string dependencyHash(const Session& s, Id track, const std::set<Id>& leaveOut) {
    auto ids = objectsOf(printObjects(s, {&track, 1}));
    for (Id id : leaveOut) ids.erase(id);
    // The racks homed here are locked too, though not owned.
    const auto rack = objectsOf(rackObjects(s, {&track, 1}));
    ids.insert(rack.begin(), rack.end());
    const auto numbers = renumbered(ids);
    json::Value value = timing(s);
    value["seed"] = toJson(*s.project)["seed"];
    const auto* t = s.tracks.find(track);
    if (t) {
        Track sound = printedTrack(*t);
        sound.children.clear();
        sound.freeze.reset();
        value["track"] = soundJson(sound, numbers);
    }
    auto objects = json::Value::array();
    const auto append = [&](const auto& map) {
        for (const auto& e : map)
            if (ids.count(e.id)) objects.push_back(soundJson(*e.value, numbers));
    };
    append(s.items);
    append(s.takes);
    append(s.fx);
    append(s.media);
    append(s.midi);
    append(s.routes);
    append(s.envelopes);
    append(s.autoItems);
    // With its learn bindings: a controller turns a module's knobs, which play through its sends.
    append(s.modules);
    append(s.cables);
    append(s.modulations);
    value["objects"] = std::move(objects);
    return "sha256:" + sha256Hex(json::writeCompact(value));
}
}  // namespace

Track soundingTrack(Track track) {
    track.name.clear();
    track.color.clear();
    track.notes.clear();
    track.locked = track.hiddenTcp = track.hiddenMixer = false;
    track.folderCompact = 0;
    track.learn.clear();  // controllers move the fader, never the print
    // Inactive record configuration never reaches the offline signal.
    track.record = {};
    return track;
}

Track printedTrack(Track track) {
    track = soundingTrack(std::move(track));
    track.parent.reset();
    track.parentSend = {};
    track.volumeDb = track.pan = 0;
    // Pan acts after the print, including its modes/law.
    const Track defaults;
    track.panMode = defaults.panMode;
    track.width = defaults.width;
    track.panLeft = defaults.panLeft;
    track.panRight = defaults.panRight;
    track.panLaw.reset();
    track.mute = false;
    track.solo = Solo::Off;
    return track;
}

std::string freezeDependencyHash(const Session& s, Id track) {
    return dependencyHash(s, track, {});
}

std::set<Id> freezeObjects(const Session& s, Id track) {
    return objectsOf(printObjects(s, {&track, 1}));
}

std::vector<Id> freezeFxIds(const Session& s, Id track) {
    std::vector<Id> out;
    for (Id id : freezeObjects(s, track))
        if (id.kind == Kind::Fx) out.push_back(id);
    return out;
}

FrozenObjects::FrozenObjects(const Session& s)
    : tracks_(frozenTracks(s)),
      owned_(tracks_.empty() ? std::vector<Holding>{} : printObjects(s, tracks_)),
      racks_(tracks_.empty() ? std::vector<Holding>{} : rackObjects(s, tracks_)) {}

namespace {
std::optional<Id> firstHolder(const std::vector<Holding>& holdings, Id object) {
    const auto [first, last] = held(holdings, object);
    return first == last ? std::nullopt : std::optional(first->second);
}
}  // namespace

std::optional<Id> FrozenObjects::owner(Id object) const { return firstHolder(owned_, object); }
std::optional<Id> FrozenObjects::rackHome(Id object) const { return firstHolder(racks_, object); }

bool FrozenObjects::prints(Id track, Id object) const {
    return std::binary_search(owned_.begin(), owned_.end(), Holding{object, track});
}
bool FrozenObjects::locks(Id track, Id object) const {
    return prints(track, object) ||
           std::binary_search(racks_.begin(), racks_.end(), Holding{object, track});
}

std::optional<Id> frozenOwner(const Session& s, Id object) {
    return FrozenObjects(s).owner(object);
}

std::optional<Id> frozenRackHome(const Session& s, Id object) {
    return FrozenObjects(s).rackHome(object);
}

Error frozenError(const Session& s, Id track, std::string path) {
    return Error("track.frozen", trackLabel(s, track) + " (" + track.str() + ") is frozen",
                 std::move(path), "unfreeze with track.unfreeze {track: \"" + track.str() + "\"}");
}

namespace {
// `plays(fx)`: whether the track's print goes through that plug-in.
template <class Plays>
Status checkFreezeInput(const Session& s, Id track, Plays&& plays) {
    const auto* t = s.tracks.find(track);
    if (!t) return Error("track.unknown", "track does not exist", "/track", "use track.list");
    auto unsupported = [&](std::string message) -> Status {
        return Error("freeze.unsupported", std::move(message), "/track",
                     "use an unarmed channel that no device plays into, at a master playrate of 1");
    };
    if (t->type != StripType::Channel) return unsupported("only channels can freeze");
    if (t->record.armed)
        return unsupported("disarm the track before freezing (monitoring requires the arm)");
    if (s.project->playrate.rate != 1 || activePlayrateEnvelope(s))
        return unsupported("freeze requires unity master playrate with no active rate envelope");
    for (const auto& e : s.routes) {
        const auto& r = *e.value;
        if (r.to.track != track && !(r.to.fx && plays(*r.to.fx))) continue;
        // An unarmed track's record input is configuration, not a signal source.
        if (sentByProject(s, track, e.id, r) || t->record.input == e.id ||
            t->record.midiInput == e.id)
            continue;
        return unsupported("a device's input feeds this track through " + e.id.str());
    }
    return {};
}

Status checkFrozenState(const Session& s, const FrozenObjects& frozen) {
    for (const auto& e : s.tracks) {
        if (!e.value->freeze) continue;
        SUPPLE_TRY(checkFreezeInput(s, e.id, [&](Id fx) { return frozen.prints(e.id, fx); }));
        const auto& f = *e.value->freeze;
        const auto* media = s.media.find(f.source);
        if (!media || f.contentFrames <= 0 || f.tailFrames < 0 || f.latencyFrames < 0 ||
            f.contentFrames > kMaxMediaFrames || f.tailFrames > kMaxMediaFrames - f.contentFrames ||
            f.latencyFrames > kMaxMediaFrames || media->frames != f.contentFrames + f.tailFrames ||
            (media->channels != std::max(2, e.value->channels) && !printsBeforeFx(s, *e.value)) ||
            media->sampleRate != s.project->sampleRate || media->format != "wav" ||
            media->hash.empty())
            return Error("freeze.media", "invalid frozen media descriptor",
                         "/tracks/" + e.id.str() + "/freeze",
                         "restore the frozen media or unfreeze");
    }
    return {};
}

// The tracks frozen before and after the edit whose print or racks a changed
// object belongs to, on either side.
std::vector<Id> touchedTracks(const Session& before, const Session& after, const FrozenObjects& was,
                              const FrozenObjects& is, std::span<const Id> changed,
                              const std::vector<Id>& frozen) {
    const bool reseeded = before.project->seed != after.project->seed;
    std::vector<Id> out;
    for (Id track : frozen)
        if (reseeded || std::any_of(changed.begin(), changed.end(), [&](Id id) {
                if (was.locks(track, id) || is.locks(track, id)) return true;
                if (id.kind != Kind::Rack) return false;
                // Moving a rack changes what its old and new homes hold.
                const auto homed = [&](const Session& s) {
                    const Rack* rack = s.racks.find(id);
                    return rack && rack->track == track;
                };
                return homed(before) || homed(after);
            }))
            out.push_back(track);
    return out;
}
}  // namespace

bool takesBeforeFx(const Route& r) { return r.from.track && !r.midi && r.tap == Tap::PreFx; }

bool heardBeforeFx(const Session& s, Id track) {
    return std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& e) {
        return takesBeforeFx(*e.value) && e.value->from.track == track;
    });
}

bool printsBeforeFx(const Session& s, const Track& frozen) {
    const auto* print = frozen.freeze ? s.media.find(frozen.freeze->source) : nullptr;
    return print && print->channels == 2 * std::max(2, frozen.channels);
}

// Whether a take is sound where it plays, before the effects of its track: audio, or MIDI with a
// plug-in of its own, which may be an instrument.
static bool soundsBeforeFx(const Session& s, const Take& take) {
    if (!takeIsMidi(take)) return take.source.has_value();
    return std::ranges::any_of(take.chain, [&](Id id) {
        const FxInstance* fx = s.fx.find(id);
        return fx && !fx->offline;
    });
}

std::optional<std::string> frozenWithoutTap(const Session& s, Id track) {
    const Track* t = s.tracks.find(track);
    if (!t || !t->freeze || printsBeforeFx(s, *t) || !heardBeforeFx(s, track)) return {};
    const bool sounds = std::any_of(s.items.begin(), s.items.end(), [&](const auto& e) {
        const Take* take = e.value->track == track ? activeTake(s, e.value.get()) : nullptr;
        return take && soundsBeforeFx(s, *take);
    });
    if (!sounds) return {};
    return trackLabel(s, track) + " (" + track.str() +
           ") was frozen without a send before its effects: one that it has now carries none of "
           "its items until it is unfrozen and frozen again";
}

Status validateFreezeInput(const Session& s, Id track) {
    const auto ids = objectsOf(printObjects(s, {&track, 1}));
    return checkFreezeInput(s, track, [&](Id fx) { return ids.contains(fx); });
}

Status validateFrozenState(const Session& s) { return checkFrozenState(s, FrozenObjects(s)); }

Status validateFrozenEdit(const Session& before, const Session& after) {
    const FrozenObjects is(after);
    SUPPLE_TRY(checkFrozenState(after, is));
    std::vector<Id> frozen;
    for (const auto& e : before.tracks) {
        if (!e.value->freeze) continue;
        const auto* next = after.tracks.find(e.id);
        if (next && next->freeze) frozen.push_back(e.id);
    }
    if (frozen.empty()) return {};
    const auto changed = changedObjects(before, after);
    const bool timed = std::any_of(changed.begin(), changed.end(), [](Id id) {
        return id.kind == Kind::Project || id.kind == Kind::TempoPoint || id.kind == Kind::Meter;
    });
    if (timed && timing(before) != timing(after)) {
        std::string labels;
        for (Id id : frozen) {
            if (!labels.empty()) labels += ", ";
            labels += trackLabel(before, id) + " (" + id.str() + ")";
        }
        return Error("track.frozen", "timing is locked by frozen tracks: " + labels, "/project",
                     "use track.unfreeze on " + labels + " before changing timing");
    }
    // What a route or a modulation comes from lies outside the print. Removing
    // it takes them along, with what moved them, but a direct edit to a route
    // stays locked.
    std::set<Id> sourceGone;
    for (const auto& e : before.routes) {
        const RouteEnd& from = e.value->from;
        if (!after.routes.find(e.id) && ((from.track && !after.tracks.find(*from.track)) ||
                                         (from.module && !after.modules.find(*from.module))))
            sourceGone.insert(e.id);
    }
    for (const auto& e : before.envelopes)
        if (!after.envelopes.find(e.id) && sourceGone.contains(e.value->target.object))
            sourceGone.insert(e.id);
    for (const auto& e : before.autoItems)
        if (!after.autoItems.find(e.id) && sourceGone.contains(e.value->envelope))
            sourceGone.insert(e.id);
    for (const auto& m : before.modulations)
        if (!after.modulations.find(m.id) && (!after.modules.find(m.value->source.module) ||
                                              sourceGone.contains(m.value->target.object)))
            sourceGone.insert(m.id);
    const FrozenObjects was(before);
    for (Id id : touchedTracks(before, after, was, is, changed, frozen))
        if (dependencyHash(before, id, sourceGone) != freezeDependencyHash(after, id))
            return frozenError(before, id, "/tracks/" + id.str());
    return {};
}
}  // namespace supple::model
