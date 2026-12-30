// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {
// The track without what is only looked at or set up.
Track soundingTrack(Track track);
// `media` as a print of those files alone that are among `ids` (a set or a map of them): only to
// what plays one of these does it matter.
template <class Ids>
MediaSource soundingMedia(MediaSource media, const Ids& ids) {
    std::erase_if(media.prints, [&](const auto& part) { return !ids.contains(part.source); });
    return media;
}
// The track without what acts behind its pre-fader print (fader, pan, mute, where it goes) and what
// is only looked at or set up: a print stays good when any of that changes.
Track printedTrack(Track track);
// Main-thread dependency closure, independent of revisions and mixer controls.
std::string freezeDependencyHash(const Session&, Id track);
std::vector<Id> freezeFxIds(const Session&, Id track);
// What a print of the track is made from: its chains, items, takes, sources and
// take FX, what other tracks send it (the routes, not their sources), and the
// envelopes, automation items and modulations on them.
std::set<Id> freezeObjects(const Session&, Id track);
// Whether a send, a key or a rack takes the track's sound before its effects. Its print then holds
// that too, in as many more channels as the track has, each in time with the song.
bool heardBeforeFx(const Session&, Id track);
// Whether that is where a route takes a track's sound.
bool takesBeforeFx(const Route&);
// Whether the frozen track's print holds it.
bool printsBeforeFx(const Session&, const Track& frozen);
// What to say where something takes a frozen track's sound before its effects, and the print holds
// nothing of the track's own items there.
std::optional<std::string> frozenWithoutTap(const Session&, Id track);
// Includes input/take FX, pooled sources, envelopes and automation items.
std::optional<Id> frozenOwner(const Session&, Id object);
// The frozen channel whose racks hold `object` (a module, cable, plugin
// module's plug-in, or an envelope or automation item on them; ADR-0062).
// The freeze locks them (their edits fail with track.frozen) but does not
// own them: the rack keeps running for its rack sends.
std::optional<Id> frozenRackHome(const Session&, Id object);
// Every frozen track's objects, found in one pass, for code that asks about
// many. It answers as frozenOwner and frozenRackHome do: an object several
// frozen tracks share (a pooled source) belongs to the first of them.
class FrozenObjects {
  public:
    explicit FrozenObjects(const Session&);
    bool empty() const { return tracks_.empty(); }
    std::optional<Id> owner(Id object) const;
    std::optional<Id> rackHome(Id object) const;
    bool prints(Id track, Id object) const;
    // Whether freezing `track` locks `object`: it is in the track's print or racks.
    bool locks(Id track, Id object) const;

  private:
    std::vector<Id> tracks_;
    std::vector<std::pair<Id, Id>> owned_, racks_;  // sorted {object, track}
};
Error frozenError(const Session&, Id track, std::string path = {});
Status validateFreezeInput(const Session&, Id track);
Status validateFrozenState(const Session&);
// The frozen state of `after`, then the locks across the edit: only a track
// that a changed object belongs to is compared, so an edit elsewhere costs no
// hashing. A malformed saved project reports the bad state before a lock
// violation.
Status validateFrozenEdit(const Session& before, const Session& after);
}  // namespace supple::model
