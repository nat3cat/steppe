// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an offline render of one track reads of the session.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "project/spliced_takes.h"
#include "supple/model/session.h"

namespace supple::engine {

// Keep the target and precisely the tracks (and racks) whose enabled sends
// feed it, and what modulates any of them: a modulation route into a kept
// node keeps its source rack and the rack's home channel (ADR-0096), so a
// stem carries the modulation as the mix does. They are dependencies, not
// heard: the render taps the target.
model::Session upstreamSession(const model::Session& source, model::Id target,
                               bool auditionNotes = false);
// The tracks whose sound or notes reach `target` through sends, folders, keys and racks, it
// included. What only modulates it is not among them.
std::set<model::Id> tracksInto(const model::Session& session, model::Id target);

// What a render of `track` (renderOffline with OfflineSettings::track)
// reads from `session`, hashed: the closure the renderer keeps (the tracks
// that feed it, the racks whose routes modulate any of them with their home
// tracks, the tracks a kept rack's Notes modules play, and the routes among
// them), with their chains, items, takes, sources, rack modules, cables and
// modulation routes, the envelopes and automation items on any of those, the
// groups of their tracks, the files its takes are stretched with, and the project, tempo, meters
// and harmonic context. A track outside the closure is not read. The closure's objects are
// numbered in their order and not named, since a private view's own, and those of a branch that
// is merged, are called otherwise at another time. A background bake compares it at its start
// and at its commit. Of the items `leftOut` (OfflineSettings) it holds only what is heard of them
// in others.
std::string upstreamFingerprint(const model::Session& session, model::Id track,
                                const std::set<model::Id>& leftOut = {});

// An item in a print of its track, and the take that is heard there.
struct PrintedItem {
    model::Id item, take;
};
// The same for prints of tracks that are made at once, before their faders: what acts behind these,
// or is only looked at, may change meanwhile (model::printedTrack). It is equal while all is that
// any of them reads. Of a track whose items are printed the others may change, but for how those
// that are printed meet them: `spliced` tells that of each. `setUp` puts a track as its print has
// it, where that is without its effects, say; a track that another print reads is read as it is.
using Spliced = std::function<const detail::SplicedTakes&(const PrintedItem&)>;
using SetUp = std::function<void(model::EditTxn&, model::Id track)>;
std::string printsFingerprint(const model::Session& session, const std::vector<PrintedItem>& prints,
                              const Spliced& spliced, const SetUp& setUp = {});

}  // namespace supple::engine
