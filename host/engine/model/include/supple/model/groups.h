// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <tuple>

#include "supple/model/session.h"

namespace supple::model {
// Model-thread helpers. Results are unique, sorted IDs; linked results include source.
std::vector<Id> linkedTracks(const Session&, Id track, std::string_view attribute);
std::vector<Id> linkedItems(const Session&, Id item);
// The same for code that asks about many items. Borrows the session.
class LinkedItems {
  public:
    explicit LinkedItems(const Session& s) : s_(s) {}
    std::vector<Id> of(Id item);

  private:
    // Its lane, start and end: what linked items have in common.
    using Place = std::tuple<std::optional<Id>, std::int64_t, std::int64_t>;
    Place placeOf(const Item& item) const;

    const Session& s_;
    std::map<Id, std::vector<Id>> tracks_;                // linked with one, as they are asked for
    std::optional<std::map<Place, std::vector<Id>>> at_;  // all items, once one is on such a track
};
std::vector<Id> trackGroups(const Session&, Id track);
// All unique controlling VCAs, excluding target itself for a group target.
std::vector<Id> vcaControllers(const Session&, Id target);
Status validateGroups(const Session&);
// Model curve value at project seconds, including automation items.
double groupParameterAt(const Session&, Id object, std::string_view param, double seconds,
                        double fallback);
struct EffectiveLevel {
    double requestedDb = 0, appliedDb = 0;
    bool mute = false, soloSilenced = false;
};
EffectiveLevel effectiveTrackLevel(const Session&, Id track, double seconds);
// The tracks a solo silences; none while nothing is soloed. A track stays
// audible if it is soloed (On, InPlace, or by a soloed VCA), solo-defeated, a
// master, or on a soloed track's signal path: what feeds it (a soloed bus or
// folder keeps its sources and children) and where it goes (a soloed source
// keeps its folders, buses and the master). A MIDI send floods downstream
// only (ADR-0068); a rack send is its home channel's send (ADR-0062). The
// engine's plans and the readouts both use this, so they cannot disagree.
std::set<Id> soloSilencedTracks(const Session&);
}  // namespace supple::model
