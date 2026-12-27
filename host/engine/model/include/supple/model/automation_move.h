// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation that goes along the song with what lies over it: the curves over a stretch are read,
// taken away and laid somewhere else, and the curve around either place stays as it was.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "supple/model/env_curve.h"
#include "supple/model/session.h"

namespace supple::model {

// Where each parameter moves evenly (EvenScale). A function without a target gives none.
using ScaleOf = std::function<EvenScale(const EnvTarget&)>;
// The value a control has itself, which plays where nothing is drawn. None where nobody knows it.
using OwnValueOf = std::function<std::optional<double>(const EnvTarget&)>;

// The track whose items `target`'s automation belongs to: a strip's own, its sends', and that of
// the plug-ins in its chains and of its racks. None for a take's and its plug-ins', which go with
// the take, a group's, which many tracks share, and the playrate, which is the song's.
std::optional<Id> automationTrack(const Session& s, const EnvTarget& target);
// Whether the track has any that is more than a level (levelEnvelope).
bool hasAutomation(const Session& s, Id track);

// Beats of the song on one track.
struct AutomationStretch {
    Id track;
    double from = 0.0, to = 0.0;
    // What the places in it keep where the tempo is another: their beats or their seconds.
    Timebase keeps = Timebase::Beats;
};

// What one control plays over a stretch, in beats or, where `keeps` is Time, seconds from its
// start. (An automation item's length and points are always beats.)
struct AutomationPiece {
    EnvTarget target;
    Timebase keeps = Timebase::Beats;
    double length = 0.0;
    std::vector<EnvPoint> points;  // from 0 to `length`; none where automation items alone play
    std::vector<AutomationItem> items;  // those that lie wholly within the stretch
    std::vector<Id> itemIds;            // which they are in the session, if they are from it
    bool copies = false;                // they stay there, and copies of them are laid
};
std::vector<AutomationPiece> automationOver(const Session& s, const AutomationStretch& stretch,
                                            const ScaleOf& scaleOf);

// Several places of a session's automation edited as one.
class AutomationMove {
  public:
    AutomationMove(const Session& s, ScaleOf scaleOf, OwnValueOf ownOf)
        : s_(s), scaleOf_(std::move(scaleOf)), ownOf_(std::move(ownOf)) {}
    // Takes the points and the automation items of `target` over the stretch away. The value at the
    // stretch's start goes straight to the one at its end.
    void clear(const EnvTarget& target, double from, double to);
    // Lays the piece down from beat `at` on, in place of the curve and the automation items there.
    // What those play outside it stays. A control without an envelope gets one that is at the
    // control's own value outside, and nothing is laid (false) where that is not known. The items
    // that `piece.itemIds` names were cleared before, if they are not copied.
    [[nodiscard]] bool lay(const AutomationPiece& piece, double at);
    void commit(EditTxn& txn);

  private:
    struct PlacedItem {
        std::optional<Id> id;  // none: a new one
        AutomationItem item;
        bool changed = false;
        std::optional<Id> of = {};  // what a new one is a copy or a part of
    };
    struct Lane {
        std::optional<Id> id;
        Envelope envelope;
        bool changed = false;
        std::vector<PlacedItem> items;
        bool held = false;  // in the session automation items alone play it
    };
    Lane& lane(const EnvTarget& target);
    double position(const Lane& lane, double beat) const;  // in its envelope's own domain
    void smoothEdges(const Lane& lane, std::vector<EnvPoint>& points, double from, double to) const;
    bool makeRoom(Lane& lane, double from, double to);
    std::vector<EnvPoint> aroundItems(const Lane& lane) const;

    const Session& s_;
    ScaleOf scaleOf_;
    OwnValueOf ownOf_;
    std::vector<std::unique_ptr<Lane>> lanes_;
    std::set<Id> gone_;  // automation items that were taken away and laid nowhere
};

// The envelopes on the effects of an item's takes lie in the song: carries those of `takes` along,
// from beat `from` of the song they were in, whose tempo is `was`, to beat `to`. `keeps` is what
// the item's length is kept in.
void moveTakeLanes(EditTxn& txn, const Session& s, const std::vector<Id>& takes, double from,
                   double to, Timebase keeps, const time::TimeMap& was, const ScaleOf& scaleOf);

}  // namespace supple::model
