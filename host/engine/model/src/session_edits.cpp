// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/session_edits.h"

#include <algorithm>
#include <set>

#include "supple/model/audio_warp.h"
#include "supple/model/take_copy.h"

namespace supple::model {
namespace {
// The IDs first: an edit of a kind ends an iteration over it.
template <class T, class Pred>
std::vector<Id> idsWhere(const EditTxn& t, Pred&& pred) {
    std::vector<Id> ids;
    for (const auto& e : t.all<T>())
        if (pred(*e.value)) ids.push_back(e.id);
    return ids;
}
}  // namespace

void removeTakes(EditTxn& t, std::span<const Id> takes) {
    std::set<Id> midi;
    for (const Id id : takes) {
        const Take* found = t.get<Take>(id);
        if (!found) continue;
        const Take take = *found;
        for (const Id peer : take.warpPeers)
            if (peer != id)
                t.modify<Take>(peer, [&](Take& p) {
                    std::erase(p.warpPeers, id);
                    if (p.warpPeers.size() < 2) p.warpPeers.clear();
                });
        for (const Id fx : take.chain) t.remove<FxInstance>(fx);
        if (take.source && take.source->kind == Kind::Midi) midi.insert(*take.source);
        t.remove<Take>(id);
    }
    if (midi.empty()) return;
    for (const auto& e : t.all<Take>())
        if (e.value->source) midi.erase(*e.value->source);
    for (const Id id : midi)
        if (const MidiSource* source = t.get<MidiSource>(id); source && !source->pooled)
            t.remove<MidiSource>(id);
}

void removeItem(EditTxn& t, Id item) {
    const Item* found = t.get<Item>(item);
    if (!found) return;
    removeTakes(t, found->takes);
    t.remove<Item>(item);
}

void removeClip(EditTxn& t, Id clip) {
    const Clip* found = t.get<Clip>(clip);
    if (!found) return;
    removeTakes(t, found->takes);
    t.remove<Clip>(clip);
}

Result<std::pair<Id, Id>> splitItem(EditTxn& t, Id item, double at) {
    const Session s = t.preview();
    const Item& old = *s.items.find(item);
    const ItemSpan span = itemSpan(s, old);
    const double split = s.timeMap->secondsAt(at);
    if (!(split > span.startSec && split < span.endSec))
        return Error("item.split_range", "split must be inside the item", "/at",
                     "choose a beat strictly after the start and before the end");
    const Timebase timebase = itemTimebase(s, old);
    Item left = old, right = old;
    right.position = timebase == Timebase::Time ? split : at;
    if (timebase == Timebase::Beats) {
        left.length = at - old.position;
        right.length = old.position + old.length - at;
    } else {
        left.length = split - span.startSec;
        right.length = span.endSec - split;
    }
    left.fadeOut.length = 0;
    right.fadeIn.length = 0;
    right.takes.clear();
    for (const Id id : old.takes) {
        const Take* source = s.takes.find(id);
        if (!source)
            return Error("item.take", id.str() + " is missing from the model", "/item",
                         "the session refers to it; reload the project or fix the file");
        Take take = *source;
        if (take.source && take.source->kind == Kind::Media)
            rebaseAudioTake(take, split - span.startSec, loopSeconds(s, old, take));
        else
            take.startOffset +=
                (take.source ? at - span.startBeat : split - span.startSec) * take.playrate;
        unpoolCopiedSource(take, s, t);
        auto copy = copyTake(s, t, id, std::move(take), at - span.startBeat);
        if (!copy) return std::move(copy).error();
        right.takes.push_back(*copy);
        if (old.activeTake == id) right.activeTake = *copy;
    }
    t.put<Item>(item, std::move(left));
    return std::pair{item, t.create(std::move(right), item)};
}

Id addTrack(EditTxn& t, Track track, std::optional<std::int64_t> index, std::optional<Id> of) {
    if (track.name.empty()) track.name = nextTrackName(t.preview(), track.type);
    const std::optional<Id> parent = track.parent;
    const Id id = t.create(std::move(track), of);
    if (!parent) {
        Project project = t.project();
        project.masters.push_back(id);
        t.setProject(std::move(project));
    } else {
        t.modify<Track>(*parent, [&](Track& p) {
            const auto size = static_cast<std::int64_t>(p.children.size());
            p.children.insert(
                p.children.begin() + std::clamp<std::int64_t>(index.value_or(size), 0, size), id);
        });
    }
    return id;
}

namespace {
// Edits the plug-ins of a chain in place.
template <class F>
void editChain(EditTxn& t, const FxChain& chain, F&& f) {
    if (chain.owner.kind == Kind::Take)
        t.modify<Take>(chain.owner, [&](Take& take) { f(take.chain); });
    else
        t.modify<Track>(chain.owner,
                        [&](Track& track) { f(chain.input ? track.inputChain : track.chain); });
}
}  // namespace

namespace {
template <class Tracks, class Takes>
std::optional<FxChain> chainIn(const Tracks& tracks, const Takes& takes, Id fx) {
    const auto holds = [&](const std::vector<Id>& chain) {
        return std::find(chain.begin(), chain.end(), fx) != chain.end();
    };
    for (const auto& e : tracks) {
        if (holds(e.value->chain)) return FxChain{e.id, false};
        if (holds(e.value->inputChain)) return FxChain{e.id, true};
    }
    for (const auto& e : takes)
        if (holds(e.value->chain)) return FxChain{e.id, false};
    return {};
}
}  // namespace

std::optional<FxChain> chainOf(const EditTxn& t, Id fx) {
    return chainIn(t.all<Track>(), t.all<Take>(), fx);
}

std::optional<FxChain> chainOf(const Session& s, Id fx) { return chainIn(s.tracks, s.takes, fx); }

PinPlace pinPlace(const Session& s, const FxChain& chain) {
    PinPlace place;
    int channels = 0;
    if (chain.owner.kind == Kind::Take) {
        place.kind = PinPlace::Kind::Take;
        const Take* take = s.takes.find(chain.owner);
        const MediaSource* media = take && take->source ? s.media.find(*take->source) : nullptr;
        if (media) channels = media->channels;
    } else if (const Track* track = s.tracks.find(chain.owner); track && chain.input) {
        place.kind = PinPlace::Kind::Input;
        const Route* input = track->record.input ? s.routes.find(*track->record.input) : nullptr;
        if (input && input->from.hwChannels)
            channels = static_cast<int>(input->from.hwChannels->size());
    } else if (track) {
        channels = track->channels;
    }
    place.channels = std::clamp(channels, 2, kMaxTrackChannels);
    return place;
}

std::vector<Id> chainFx(const EditTxn& t, const FxChain& chain) {
    if (chain.owner.kind == Kind::Take) return t.get<Take>(chain.owner)->chain;
    const Track& track = *t.get<Track>(chain.owner);
    return chain.input ? track.inputChain : track.chain;
}

Status insertFx(EditTxn& t, const FxChain& chain, Id fx, std::optional<std::int64_t> index) {
    const auto size = static_cast<std::int64_t>(chainFx(t, chain).size());
    const std::int64_t at = index.value_or(size);
    if (at < 0 || at > size)
        return Error("fx.index", "index is past the end of the chain", "/index",
                     "use an index from 0 to " + std::to_string(size));
    editChain(t, chain, [&](std::vector<Id>& ids) { ids.insert(ids.begin() + at, fx); });
    return {};
}

void takeOutFx(EditTxn& t, Id fx) {
    if (const auto chain = chainOf(t, fx))
        editChain(t, *chain, [&](std::vector<Id>& ids) { std::erase(ids, fx); });
}

void removeFx(EditTxn& t, Id fx) {
    takeOutFx(t, fx);
    t.remove<FxInstance>(fx);
}

void removeRoute(EditTxn& t, Id route) {
    for (const Id id : idsWhere<Track>(t, [&](const Track& track) {
             return track.record.input == route || track.record.midiInput == route;
         }))
        t.modify<Track>(id, [&](Track& track) {
            if (track.record.input == route) track.record.input.reset();
            if (track.record.midiInput == route) track.record.midiInput.reset();
        });
    t.remove<Route>(route);
}

namespace {
template <class Pred>
void removeRoutesWhere(EditTxn& t, Pred&& pred) {
    for (const Id id : idsWhere<Route>(t, pred)) removeRoute(t, id);
}
}  // namespace

void setRecordInput(EditTxn& t, Id channel, RouteEnd from, std::optional<MidiRouting> midi) {
    const bool isMidi = from.midiDevice.has_value();
    const auto redirect = [&](Route& route) {
        route.from = std::move(from);
        route.midi = std::move(midi);
    };
    auto input = recordInput(*t.get<Track>(channel));
    if (input) {
        t.modify<Route>(*input, redirect);
    } else {
        Route route;
        route.to.track = channel;
        redirect(route);
        input = t.create(std::move(route));
    }
    t.modify<Track>(channel, [&](Track& track) {
        track.record.input = input;
        track.record.midiInput = isMidi ? input : std::nullopt;
    });
}
void removeModule(EditTxn& t, Id module) {
    const RackModule* found = t.get<RackModule>(module);
    if (!found) return;
    const std::optional<Id> fx = found->fx;
    t.removeWhere<Cable>([&](const Cable& cable) {
        return cable.from.object == module || cable.to.object == module ||
               (fx && cable.to.object == *fx);
    });
    removeRoutesWhere(
        t, [&](const Route& r) { return r.from.module == module || r.to.module == module; });
    t.remove<RackModule>(module);
    if (fx) t.remove<FxInstance>(*fx);
}

void removeRack(EditTxn& t, Id rack) {
    for (const Id module :
         idsWhere<RackModule>(t, [&](const RackModule& m) { return m.rack == rack; }))
        removeModule(t, module);
    t.remove<Rack>(rack);
}

void removeTrack(EditTxn& t, Id track) {
    const Track* found = t.get<Track>(track);
    if (!found) return;
    const Track old = *found;
    std::vector<Id> takes;
    for (const Id item : idsWhere<Item>(t, [&](const Item& i) { return i.track == track; })) {
        const auto& own = t.get<Item>(item)->takes;
        takes.insert(takes.end(), own.begin(), own.end());
        t.remove<Item>(item);
    }
    for (const Id clip : idsWhere<Clip>(t, [&](const Clip& c) { return c.track == track; })) {
        const auto& own = t.get<Clip>(clip)->takes;
        takes.insert(takes.end(), own.begin(), own.end());
        t.remove<Clip>(clip);
    }
    removeTakes(t, takes);
    for (const Id fx : old.chain) t.remove<FxInstance>(fx);
    for (const Id fx : old.inputChain) t.remove<FxInstance>(fx);
    removeRoutesWhere(t,
                      [&](const Route& r) { return r.from.track == track || r.to.track == track; });
    for (const Id module :
         idsWhere<RackModule>(t, [&](const RackModule& m) { return m.source == track; }))
        t.modify<RackModule>(module, [](RackModule& m) { m.source.reset(); });
    if (old.parent) {
        t.modify<Track>(*old.parent, [&](Track& p) { std::erase(p.children, track); });
    } else {
        Project project = t.project();
        std::erase(project.masters, track);
        t.setProject(std::move(project));
    }
    for (const Id group : idsWhere<TrackGroup>(t, [&](const TrackGroup& g) {
             return std::find(g.members.begin(), g.members.end(), track) != g.members.end();
         }))
        t.modify<TrackGroup>(group, [&](TrackGroup& g) { std::erase(g.members, track); });
    t.remove<Track>(track);
}

}  // namespace supple::model
