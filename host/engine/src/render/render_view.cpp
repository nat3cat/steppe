// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_view.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <utility>

#include "supple/base/sha256.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/model/versions.h"

namespace supple::engine {

using model::Id;
using model::Kind;
using model::Session;

namespace {

// The node a route leaves and the one it reaches: a track's, or for a
// module end its rack's (ADR-0062).
std::pair<std::optional<Id>, std::optional<Id>> routeNodes(const Session& s,
                                                           const model::Route& r) {
    auto rackOf = [&](Id module) -> std::optional<Id> {
        const model::RackModule* m = s.modules.find(module);
        return m ? std::optional<Id>(m->rack) : std::nullopt;
    };
    std::optional<Id> from = r.from.module ? rackOf(*r.from.module) : r.from.track;
    std::optional<Id> to = r.to.module ? rackOf(*r.to.module)
                           : r.to.fx   ? model::trackOfFx(s, *r.to.fx)
                                       : r.to.track;
    return {from, to};
}

}  // namespace

Session upstreamSession(const Session& source, Id target, bool auditionNotes) {
    if (target == model::kMaster) return source;
    Session s = source;
    const auto excluded = [&](const model::Route& r) {
        return auditionNotes && r.midi && r.to.track == target;
    };
    std::set<Id> keep{target};
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& entry : source.tracks) {
            const auto& track = *entry.value;
            if (track.parentSend.enabled && track.parent && keep.count(*track.parent))
                changed |= keep.insert(entry.id).second;
        }
        for (const auto& entry : source.routes) {
            if (excluded(*entry.value)) continue;
            const auto [from, to] = routeNodes(source, *entry.value);
            if (from && to && keep.count(*to)) changed |= keep.insert(*from).second;
            // A rack send follows its home channel's mute.
            if (const auto home = model::rackSendHome(source, *entry.value);
                home && to && keep.count(*to))
                changed |= keep.insert(*home).second;
        }
        // A modulation's source rack runs before its target (ADR-0096).
        for (const auto& entry : source.modulations) {
            const auto node = model::modulationTargetNode(source, entry.value->target);
            const model::RackModule* module = source.modules.find(entry.value->source.module);
            if (!node || !module || !keep.count(*node)) continue;
            changed |= keep.insert(module->rack).second;
            if (const model::Rack* rack = source.racks.find(module->rack))
                changed |= keep.insert(rack->track).second;
        }
        // A Notes source includes incoming sends, whose channel node must
        // remain available so its implicit reader edges can be compiled.
        for (const auto& entry : source.modules) {
            const auto& module = *entry.value;
            if (module.type != model::kNotesModule || module.sourceOff || !module.sourceSends ||
                !keep.count(module.rack))
                continue;
            const auto* rack = source.racks.find(module.rack);
            const auto track = module.source.value_or(rack ? rack->track : model::kMaster);
            changed |= keep.insert(track).second;
        }
    }
    // A kept rack's Notes modules still play their tracks' MIDI items.
    std::set<Id> midiSources;
    for (const auto& entry : source.modules) {
        const model::RackModule& m = *entry.value;
        if (m.type != model::kNotesModule || m.sourceOff || !keep.count(m.rack)) continue;
        if (m.source)
            midiSources.insert(*m.source);
        else if (const model::Rack* rack = source.racks.find(m.rack))
            midiSources.insert(rack->track);
    }
    const bool masterFeedsTarget = keep.count(model::kMaster) != 0;
    keep.insert(model::kMaster);
    // A target's sends toward the master are irrelevant to its tap. Retain a
    // harmless root connection so the compiler still orders the master last.
    model::IdMap<model::Track>::Builder tracks(source.tracks);
    for (const auto& entry : source.tracks) {
        if (!keep.count(entry.id)) {
            tracks.erase(entry.id);
            continue;
        }
        if (entry.id == model::kMaster && !masterFeedsTarget) {
            auto master = std::make_shared<model::Track>(*entry.value);
            master->chain.clear();
            master->mute = false;
            tracks.put(entry.id, entry.rev, std::move(master));
        } else if (entry.value->parent && !keep.count(*entry.value->parent)) {
            auto track = std::make_shared<model::Track>(*entry.value);
            track->parent = model::kMaster;
            track->parentSend.enabled = true;
            tracks.put(entry.id, entry.rev, std::move(track));
        }
    }
    s.tracks = tracks.build();
    model::IdMap<model::Item>::Builder items(source.items);
    for (const auto& entry : source.items)
        if ((!keep.count(entry.value->track) && !midiSources.count(entry.value->track)) ||
            entry.value->track == model::kMaster)
            items.erase(entry.id);
    s.items = items.build();
    model::IdMap<model::Route>::Builder routes(source.routes);
    for (const auto& entry : source.routes) {
        const auto [from, to] = routeNodes(source, *entry.value);
        if (excluded(*entry.value) || !from || !to || !keep.count(*from) || !keep.count(*to))
            routes.erase(entry.id);
    }
    s.routes = routes.build();
    model::IdMap<model::Rack>::Builder racks(source.racks);
    for (const auto& entry : source.racks)
        if (!keep.count(entry.id)) racks.erase(entry.id);
    s.racks = racks.build();
    // Modulation routes whose source rack or target went with the rest.
    model::IdMap<model::Modulation>::Builder modulations(source.modulations);
    for (const auto& entry : source.modulations) {
        const auto node = model::modulationTargetNode(source, entry.value->target);
        const model::RackModule* module = source.modules.find(entry.value->source.module);
        if (!node || !module || !keep.count(*node) || !keep.count(module->rack))
            modulations.erase(entry.id);
    }
    s.modulations = modulations.build();
    return s;
}

std::string upstreamFingerprint(const Session& source, Id target, const Session* original) {
    const Session s = upstreamSession(source, target);
    std::set<Id> ids;
    for (const auto& e : s.tracks) {
        ids.insert(e.id);
        ids.insert(e.value->chain.begin(), e.value->chain.end());
        ids.insert(e.value->inputChain.begin(), e.value->inputChain.end());
    }
    for (const auto& e : s.items) {
        ids.insert(e.id);
        for (Id takeId : e.value->takes) {
            ids.insert(takeId);
            if (const model::Take* take = s.takes.find(takeId)) {
                if (take->source) ids.insert(*take->source);
                ids.insert(take->chain.begin(), take->chain.end());
            }
        }
    }
    for (const auto& e : s.routes) ids.insert(e.id);
    for (const auto& e : s.racks) ids.insert(e.id);
    for (const auto& e : s.modulations) ids.insert(e.id);
    for (const auto& e : s.modules)
        if (ids.count(e.value->rack)) {
            ids.insert(e.id);
            if (e.value->fx) ids.insert(*e.value->fx);
        }
    for (const auto& e : s.cables)
        if (const auto rack = model::rackOfEnd(s, e.value->from); rack && ids.count(*rack))
            ids.insert(e.id);
    for (const auto& e : s.groups)
        if (std::any_of(e.value->members.begin(), e.value->members.end(),
                        [&](Id member) { return ids.count(member) != 0; }))
            ids.insert(e.id);
    for (const auto& e : s.envelopes)
        if (ids.count(e.value->target.object)) ids.insert(e.id);
    for (const auto& e : s.autoItems)
        if (ids.count(e.value->envelope)) ids.insert(e.id);
    // What each kept take is stretched with, which the render reads from the whole
    // view: those takes, their items and media, so that an edit of one shows by
    // construction.
    std::set<Id> peers;
    for (const auto& e : s.takes)
        if (ids.count(e.id)) peers.insert(e.id);
    peers = model::StretchedTogether(source).with(peers);
    std::erase_if(peers,
                  [&](Id peer) { return ids.contains(peer) || !source.takes.contains(peer); });
    for (const auto& e : source.items)
        for (Id take : e.value->takes)
            if (peers.count(take)) peers.insert(e.id);
    for (const auto& e : source.takes)
        if (peers.count(e.id) && e.value->source) peers.insert(*e.value->source);
    // IDs keep their spelling, but those the private view made itself
    // (mixView's buss and its routes, absent from `original`), whose numbers
    // follow counters that unrelated creations move: they take a range no
    // project reaches, so nothing renumbered can share a spelling with an ID
    // left as written.
    std::map<Id, Id> remap;
    if (original) {
        model::Counters made;
        const auto exists = [&](Id id) {
            return original->tracks.contains(id) || original->routes.contains(id) ||
                   original->fx.contains(id) || original->envelopes.contains(id) ||
                   original->items.contains(id) || original->takes.contains(id) ||
                   original->media.contains(id) || original->midi.contains(id) ||
                   original->groups.contains(id) || original->autoItems.contains(id) ||
                   original->racks.contains(id) || original->modules.contains(id) ||
                   original->cables.contains(id) || original->modulations.contains(id);
        };
        for (Id id : ids)
            if (!exists(id)) remap[id] = Id{id.kind, 0x40000000u + ++made[id.kind]};
    }
    auto value = json::Value::object({{"project", model::toJson(*s.project)}});
    const auto every = [&](const char* key, const auto& objects) {
        json::Value list = json::Value::array();
        for (const auto& e : objects) list.push_back(model::toJson(*e.value));
        value[key] = std::move(list);
    };
    every("tempo", s.tempo);
    every("meters", s.meters);
    every("context", s.context);
    json::Value objects = json::Value::array();
    const auto append = [&](const auto& map) {
        using T = typename std::decay_t<decltype(*map.begin()->value)>;
        for (const auto& e : map)
            if (ids.count(e.id)) {
                json::Value one = model::toJson(*e.value);
                if constexpr (std::is_same_v<T, model::Track>) {
                    // Its children outside the closure are not read.
                    json::Value kept = json::Value::array();
                    for (Id child : e.value->children)
                        if (ids.count(child)) kept.push_back(child.str());
                    one["children"] = std::move(kept);
                }
                const auto to = remap.find(e.id);
                objects.push_back((to == remap.end() ? e.id : to->second).str());
                objects.push_back(model::remapIds(one, model::schemaOf<T>().jsonSchema(), remap));
            }
    };
    const auto appendPeers = [&](const auto& map) {
        for (const auto& e : map)
            if (peers.count(e.id)) {
                objects.push_back(e.id.str());
                objects.push_back(model::toJson(*e.value));
            }
    };
    append(s.tracks);
    append(s.groups);
    append(s.items);
    append(s.takes);
    append(s.media);
    append(s.midi);
    append(s.fx);
    append(s.routes);
    append(s.envelopes);
    append(s.autoItems);
    append(s.racks);
    append(s.modules);
    append(s.cables);
    append(s.modulations);
    appendPeers(source.items);
    appendPeers(source.takes);
    appendPeers(source.media);
    value["objects"] = std::move(objects);
    return "sha256:" + sha256Hex(json::writeCompact(value));
}

void leaveOutItems(Session& view, const std::set<Id>& leaving) {
    std::set<Id> heard;
    for (const auto& e : view.items)
        if (e.value->activeTake && !leaving.contains(e.id)) heard.insert(*e.value->activeTake);
    heard = model::StretchedTogether(view).with(heard);
    model::IdMap<model::Item>::Builder items(view.items);
    for (const Id id : leaving) {
        const auto* entry = view.items.entry(id);
        if (!entry) continue;
        const auto& takes = entry->value->takes;
        if (std::none_of(takes.begin(), takes.end(), [&](Id t) { return heard.contains(t); })) {
            items.erase(id);
            continue;
        }
        auto silent = std::make_shared<model::Item>(*entry->value);
        silent->activeTake.reset();
        items.put(id, entry->rev, std::move(silent));
    }
    view.items = items.build();
}

std::string printFingerprint(Session session, Id target) {
    if (const auto* entry = session.tracks.entry(target)) {
        model::IdMap<model::Track>::Builder tracks(session.tracks);
        tracks.put(target, entry->rev,
                   std::make_shared<model::Track>(model::printedTrack(*entry->value)));
        session.tracks = tracks.build();
    }
    // No envelope or modulation of a strip acts before its fader.
    const auto leaveOut = [&]<class T>(model::IdMap<T>& map) {
        typename model::IdMap<T>::Builder kept(map);
        for (const auto& e : map)
            if (e.value->target.object == target) kept.erase(e.id);
        map = kept.build();
    };
    leaveOut(session.envelopes);
    leaveOut(session.modulations);
    return upstreamFingerprint(session, target);
}

}  // namespace supple::engine
