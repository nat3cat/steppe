// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a section of the arrangement plays, as one item for each channel.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine {

struct SectionItem {
    model::Id item;        // in SectionItems::pieces
    model::Id from;        // the session's item, or the first of those, that it stands for
    bool written = false;  // its MIDI is its own: written from what several items play
};

// A clip starts at its own start and holds one item, so the items of a section are worked on as a
// user would do it by hand, in a copy of the session: split at the section's edges, healed or
// merged where a channel has several, and begun with silence where they start later. The
// arrangement itself is left alone.
class SectionItems {
  public:
    SectionItems(const model::Session& s, double startBeat, double endBeat);

    // `pooled`: an item cut at an edge shares its MIDI with the original. The error names every
    // channel whose items one clip cannot play alike.
    Status read(bool pooled);

    const model::Session& pieces() const { return pieces_; }
    const model::Created& made() const { return work_.created(); }  // what of them is new
    const std::vector<SectionItem>& items() const { return items_; }
    double start() const { return start_; }
    double length() const { return end_ - start_; }
    // Left out: a master's items, since clips live on channels, and muted ones beside others.
    const std::vector<model::Id>& onMasters() const { return onMasters_; }
    const std::vector<model::Id>& muted() const { return muted_; }

  private:
    struct Refusal {
        std::string code, message, hint;
        std::vector<model::Id> consolidate;  // or: what a consolidation would make one of
    };
    std::vector<model::Id> overlapping(model::Id track) const;
    std::optional<Refusal> join(model::Id track, std::vector<model::Id> ids);
    std::optional<Refusal> healed(model::Id track, std::vector<model::Id>& ids);
    std::optional<Refusal> cut(model::Id& item);
    std::optional<Refusal> startEarlier(model::Id item);
    bool silentBefore(const model::Item& item, double beats) const;

    const model::Session& s_;
    model::EditTxn work_;
    model::Session pieces_;
    double start_, end_;
    std::vector<SectionItem> items_;
    std::vector<model::Id> onMasters_, muted_;
};

}  // namespace supple::engine
