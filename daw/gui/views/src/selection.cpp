// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/selection.h"

#include <algorithm>
#include <utility>

#include "supple/model/groups.h"
#include "supple/ui/node.h"
#include "supple/views/lanes.h"

namespace supple::views {

template <class T>
void Selection::set(T& member, T value) {
    if (member == value) return;
    member = std::move(value);
    ++revision_;
}

bool Selection::hasTrack(model::Id track) const {
    return std::find(tracks_.begin(), tracks_.end(), track) != tracks_.end();
}

Selection::Ids Selection::tracksIn(const model::Session& session) const {
    Ids out = tracks_;
    std::erase_if(out, [&](model::Id id) { return !session.tracks.find(id); });
    return out;
}

void Selection::selectTracks(Ids tracks) {
    anchor_ = tracks.empty() ? std::nullopt : std::optional(tracks.front());
    if (!tracks.empty()) set(focus_, Focus::Tracks);
    set(tracks_, std::move(tracks));
}

void Selection::clickTrack(const model::Session& session, model::Id track, unsigned mods,
                           const Ids& order) {
    Ids tracks = tracks_;
    if ((mods & kSelectKeep) && hasTrack(track)) {
        anchor_ = track;             // a press that may drag the selection: it stays
    } else if (mods & ui::kShift) {  // extend from the anchor, in the view's order
        const model::Id from = anchor_.value_or(track);
        auto a = std::find(order.begin(), order.end(), from);
        auto b = std::find(order.begin(), order.end(), track);
        if (a != order.end() && b != order.end()) {
            if (a > b) std::swap(a, b);
            tracks.assign(a, b + 1);
        } else {
            tracks = {track};
        }
        anchor_ = from;
    } else if (mods & ui::kCtrl) {
        if (std::erase(tracks, track) == 0) tracks.push_back(track);
        anchor_ = track;
    } else {
        tracks = {track};
        anchor_ = track;
    }
    auto has = [&](model::Id id) {
        return std::find(tracks.begin(), tracks.end(), id) != tracks.end();
    };
    if (!has(track))  // toggled off, and the tracks linked to it with it
        for (model::Id peer : model::linkedTracks(session, track, "selection"))
            std::erase(tracks, peer);
    for (std::size_t i = 0, n = tracks.size(); i < n; ++i)
        for (model::Id peer : model::linkedTracks(session, tracks[i], "selection"))
            if (!has(peer)) tracks.push_back(peer);
    set(focus_, Focus::Tracks);
    set(tracks_, std::move(tracks));
}

void Selection::selectItems(Ids items) {
    if (!items.empty()) set(focus_, Focus::Items);
    set(items_, std::move(items));
}

void Selection::selectClips(Ids clips, bool cell) {
    if (cell || !clips.empty())
        set(focus_, Focus::Clips);
    else if (focus_ == Focus::Clips)
        set(focus_, Focus::Items);
    set(clips_, std::move(clips));
}

void Selection::focusEnvelope(bool on) {
    if (on)
        set(focus_, Focus::Envelope);
    else if (focus_ == Focus::Envelope)
        set(focus_, Focus::Items);
}

void Selection::drop(const std::function<bool(model::Id)>& goneTrack,
                     const std::function<bool(model::Id)>& goneItem) {
    if (std::erase_if(tracks_, goneTrack) + std::erase_if(items_, goneItem) > 0) ++revision_;
    if (anchor_ && goneTrack(*anchor_)) anchor_.reset();
}

void Selection::follow(std::uint64_t project) {
    if (project_ && project != *project_) restore(project, {}, {});
    project_ = project;
}

void Selection::restore(std::uint64_t project, Ids tracks, Ids items) {
    project_ = project;
    anchor_.reset();
    set(focus_, Focus::Items);
    set(tracks_, std::move(tracks));
    set(items_, std::move(items));
    set(clips_, Ids{});
}

}  // namespace supple::views
