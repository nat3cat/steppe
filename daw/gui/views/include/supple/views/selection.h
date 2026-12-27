// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What is selected in the project: tracks, items and launcher clips, and which
// of them was selected last. All windows share one Selection, on the GUI
// thread; the app saves it with the project's layout.
#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "supple/model/session.h"

namespace supple::views {

class Selection {
  public:
    using Ids = std::vector<model::Id>;
    // What was selected last: Delete and the clipboard keys take it.
    enum class Focus {
        Items,  // also with nothing selected
        Tracks,
        Envelope,  // an automation lane was pressed: its selected points
        Clips,     // a launcher cell was pressed: its clip, or nothing
    };

    const Ids& tracks() const { return tracks_; }
    const Ids& items() const { return items_; }
    const Ids& clips() const { return clips_; }
    Focus focus() const { return focus_; }
    bool focusOn(Focus what) const { return focus_ == what; }
    bool hasTrack(model::Id track) const { return has(tracks_, track); }
    bool hasItem(model::Id item) const { return has(items_, item); }
    bool hasClip(model::Id clip) const { return has(clips_, clip); }
    // The selected tracks that `session` holds.
    Ids tracksIn(const model::Session& session) const;
    // Counts the changes: a window that shows the selection compares it with
    // the last one it drew.
    std::uint64_t revision() const { return revision_; }

    // These tracks alone; Shift+click then extends from the first.
    void selectTracks(Ids tracks);
    // A click on a track in a view that lists `order` (its rows or strips):
    // plain selects it alone, Ctrl toggles it, Shift extends from the last one
    // clicked. Tracks whose groups link their selection follow.
    void clickTrack(const model::Session& session, model::Id track, unsigned mods,
                    const Ids& order);
    // Selecting nothing here leaves the focus where it was, unless it was here.
    void selectItems(Ids items);
    // What was pressed in the launcher, so it has the keys now, also when that
    // leaves no clip: an empty cell, the last clip taken back, clips deleted.
    void selectClips(Ids clips);
    // A press elsewhere: no clip is selected and the launcher gives the keys up.
    void leaveClips();
    void focusEnvelope(bool on);
    // An item was pressed that may be selected already.
    void focusItems() { set(focus_, Focus::Items); }

    // The project's objects have other ids from here on, those that `now` gives; none: that one
    // isn't there.
    using Renamed = std::function<std::optional<model::Id>(model::Id)>;
    // Said where that is none, to somebody who asked for something with it.
    static constexpr const char* kNotHere = "What this was about isn't here any more.";
    void rename(const Renamed& now);
    // Drops what `session` no longer holds, and what is on a track that
    // `hidden` says cannot be seen.
    void keepShown(const model::Session& session, const std::function<bool(model::Id)>& hidden);
    // Ids restart in each project, so a selection is of one of them: naming
    // another (engine::EngineApp::projectGeneration) clears it.
    void follow(std::uint64_t project);
    // What was saved with `project`.
    void restore(std::uint64_t project, Ids tracks, Ids items);

  private:
    static bool has(const Ids& ids, model::Id id) {
        return std::ranges::find(ids, id) != ids.end();
    }
    template <class T>
    void set(T& member, T value) {
        if (member == value) return;
        member = std::move(value);
        ++revision_;
    }

    Ids tracks_, items_, clips_;
    std::optional<model::Id> anchor_;  // Shift+click extends from here
    Focus focus_ = Focus::Items;
    std::uint64_t revision_ = 0;
    std::optional<std::uint64_t> project_;  // none until the first is named
};

}  // namespace supple::views
