// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/freeze.h"
#include <algorithm>
#include <set>
#include <span>
#include <vector>
#include "supple/base/sha256.h"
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

// What each track's print is made from: its chains, items, takes, sources and
// take FX, and the envelopes, automation items and modulations on them. The
// track's own envelopes and modulations act after the print. `tracks` is sorted.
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

// What the racks homed on each track sound like (ADR-0075): their modules,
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
template <class T>
void append(json::Value& values, const IdMap<T>& objects, const std::set<Id>& ids,
            const std::map<Id, Id>& remap) {
    for (const auto& e : objects)
        if (ids.count(e.id)) {
            auto value = toJson(*e.value);
            if constexpr (std::is_same_v<T, MediaSource>) {
                if (!e.value->hash.empty()) value.asObject().erase("path");
            }
            values.push_back(remapIds(value, schemaOf<T>().jsonSchema(), remap));
        }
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
}  // namespace

namespace {
std::string dependencyHash(const Session& s, Id track, const std::set<Id>& leaveOut) {
    auto ids = objectsOf(printObjects(s, {&track, 1}));
    for (Id id : leaveOut) ids.erase(id);
    // The racks homed here are locked too, though not owned (ADR-0075).
    const auto rack = objectsOf(rackObjects(s, {&track, 1}));
    ids.insert(rack.begin(), rack.end());
    std::map<Id, Id> remap;
    Counters counters;
    for (Id id : ids) remap[id] = Id{id.kind, ++counters[id.kind]};
    json::Value value = timing(s);
    value["seed"] = toJson(*s.project)["seed"];
    const auto* t = s.tracks.find(track);
    if (t) {
        Track sound = *t;
        sound.name.clear();
        sound.color.clear();
        sound.notes.clear();
        sound.parent.reset();
        sound.children.clear();
        sound.parentSend = {};
        sound.volumeDb = sound.pan = 0;
        // Pan acts after the frozen pre-fader print, including its modes/law.
        const Track defaults;
        sound.panMode = defaults.panMode;
        sound.width = defaults.width;
        sound.panLeft = defaults.panLeft;
        sound.panRight = defaults.panRight;
        sound.panLaw.reset();
        sound.mute = false;
        sound.solo = Solo::Off;
        sound.locked = sound.hiddenTcp = sound.hiddenMixer = false;
        sound.folderCompact = 0;
        sound.learn.clear();  // controllers move the fader, never the print
        sound.freeze.reset();
        // Inactive record configuration never reaches the offline signal.
        sound.record = {};
        value["track"] = remapIds(toJson(sound), schemaOf<Track>().jsonSchema(), remap);
    }
    auto objects = json::Value::array();
    append(objects, s.items, ids, remap);
    append(objects, s.takes, ids, remap);
    append(objects, s.fx, ids, remap);
    append(objects, s.media, ids, remap);
    append(objects, s.midi, ids, remap);
    append(objects, s.envelopes, ids, remap);
    append(objects, s.autoItems, ids, remap);
    // A rack's layout and labels are not its sound. Its learn bindings are:
    // a controller turns its knobs, which play through its sends.
    for (const auto& e : s.modules)
        if (ids.count(e.id)) {
            auto module = toJson(*e.value);
            for (const char* key : {"x", "y", "label"}) module.asObject().erase(key);
            objects.push_back(remapIds(module, schemaOf<RackModule>().jsonSchema(), remap));
        }
    for (const auto& e : s.cables)
        if (ids.count(e.id)) {
            auto cable = toJson(*e.value);
            cable.asObject().erase("color");
            objects.push_back(remapIds(cable, schemaOf<Cable>().jsonSchema(), remap));
        }
    // A route's lane is the GUI's, not its sound. Its source is not remapped:
    // like a sidechain's source, it lies outside the print.
    for (const auto& e : s.modulations)
        if (ids.count(e.id)) {
            auto modulation = toJson(*e.value);
            modulation.asObject().erase("lane");
            objects.push_back(remapIds(modulation, schemaOf<Modulation>().jsonSchema(), remap));
        }
    value["objects"] = std::move(objects);
    return "sha256:" + sha256Hex(json::writeCompact(value));
}
}  // namespace

std::string freezeDependencyHash(const Session& s, Id track) {
    return dependencyHash(s, track, {});
}

std::vector<Id> freezeFxIds(const Session& s, Id track) {
    std::vector<Id> out;
    for (Id id : objectsOf(printObjects(s, {&track, 1})))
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
                     "use an unarmed channel with no external inputs and unity master playrate");
    };
    if (t->type != StripType::Channel) return unsupported("only channels can freeze");
    if (t->record.armed)
        return unsupported("disarm the track before freezing (monitoring requires the arm)");
    if (s.project->playrate.rate != 1 || activePlayrateEnvelope(s))
        return unsupported("freeze requires unity master playrate with no active rate envelope");
    for (const auto& e : s.routes) {
        const auto& r = *e.value;
        if (r.to.track != track && !(r.to.fx && plays(*r.to.fx))) continue;
        // An unarmed hardware record route is configuration, not a signal source.
        if ((t->record.input == e.id || t->record.midiInput == e.id) && !r.from.track) continue;
        return unsupported("external audio, MIDI or key input " + e.id.str() + " feeds this track");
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
            f.contentFrames > (1LL << 28) || f.tailFrames > (1LL << 28) - f.contentFrames ||
            f.latencyFrames > (1LL << 28) || media->frames != f.contentFrames + f.tailFrames ||
            media->channels != std::max(2, e.value->channels) ||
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
    // A modulation source lies outside the print. Removing it may take
    // its routes with it, but a direct edit to a route stays locked.
    std::set<Id> sourceGone;
    for (const auto& m : before.modulations)
        if (!after.modulations.find(m.id) && !after.modules.find(m.value->source.module))
            sourceGone.insert(m.id);
    const FrozenObjects was(before);
    for (Id id : touchedTracks(before, after, was, is, changed, frozen))
        if (dependencyHash(before, id, sourceGone) != freezeDependencyHash(after, id))
            return frozenError(before, id, "/tracks/" + id.str());
    return {};
}
}  // namespace supple::model
