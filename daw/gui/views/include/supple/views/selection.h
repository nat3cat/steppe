// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What is selected in the project (docs/specs/gui.md §1.2): tracks, items and
// launcher clips, and which of them was selected last. All windows share one
// Selection, on the GUI thread; the app saves it with the project's layout.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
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
    bool hasTrack(model::Id track) const;
    // The selected tracks that `session` holds.
    Ids tracksIn(const model::Session& session) const;
    // Counts the changes: a window that shows the selection compares it with
    // the last one it drew.
    std::uint64_t revision() const { return revision_; }

    // These tracks alone; Shift+click then extends from the first.
    void selectTracks(Ids tracks);
    // A click on a track in a view that lists `order` (its rows or strips):
    // plain selects it alone, Ctrl toggles it, Shift extends from the last one
    // clicked (gui.md §4.2). Tracks whose groups link their selection follow.
    void clickTrack(const model::Session& session, model::Id track, unsigned mods,
                    const Ids& order);
    // Selecting nothing here leaves the focus where it was, unless it was here.
    void selectItems(Ids items);
    // `cell`: a launcher cell was pressed, so the launcher has the keys even
    // when the cell is empty.
    void selectClips(Ids clips, bool cell = false);
    void focusEnvelope(bool on);

    // Drops the tracks and items for which `gone` is true.
    void drop(const std::function<bool(model::Id)>& goneTrack,
              const std::function<bool(model::Id)>& goneItem);
    // Ids restart in each project, so a selection is of one of them: naming
    // another (engine::EngineApp::projectGeneration) clears it.
    void follow(std::uint64_t project);
    // What was saved with `project`.
    void restore(std::uint64_t project, Ids tracks, Ids items);

  private:
    template <class T>
    void set(T& member, T value);

    Ids tracks_, items_, clips_;
    std::optional<model::Id> anchor_;  // Shift+click extends from here
    Focus focus_ = Focus::Items;
    std::uint64_t revision_ = 0;
    std::optional<std::uint64_t> project_;  // none until the first is named
};

}  // namespace supple::views
