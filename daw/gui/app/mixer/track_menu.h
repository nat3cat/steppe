// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A track's right-click menu, shared by the TCP and the mixer: Rename, Color…
// (the swatch menu), Timebase… (channels), Channels… (ADR-0020: the main pair
// and auxiliary channels 3-8), a channel's racks (ADR-0062: Show rack, Add
// rack), Duplicate and Delete. Each pick is one undo step.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "shell/ui_commands.h"
#include "supple/base/result.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"

namespace supple::gui {

// Removes the tracks (a selection) as one undo step: the main master stays,
// children go before their folders, and any refusal rolls the whole step back.
Status removeTracks(UiCommands& commands, const std::vector<model::Id>& tracks);

// Duplicates the tracks (a selection; masters are left out) as one undo step
// (track.duplicate); the copies' ids, each right after its original.
Result<std::vector<model::Id>> duplicateTracks(UiCommands& commands,
                                               const std::vector<model::Id>& tracks);

struct TrackMenu {
    ui::Root& root;
    UiCommands& commands;
    // Delete on a selected track removes the whole selection, Duplicate
    // duplicates it, and the copies become the selection.
    views::Selection& selection;
    // Runs a UI action with {"track": id} (a channel's Show rack, Add rack).
    std::function<void(const char* action, const model::Id& track)> action;

    // `rename` starts the view's own rename (the TCP edits in place); empty:
    // a small rename field opens at the anchor (the mixer).
    void open(const model::Id& track, const ui::Rect& anchor, std::function<void()> rename) const;
    // The colour swatches (model::kTrackColors and None); an empty anchor
    // centres the menu (the ui.track.color action). A pick colours the whole
    // selection when the track is part of it.
    Status openColors(const model::Id& track, const ui::Rect& anchor) const;
    void openGroups(std::vector<model::Id> tracks, const ui::Rect& anchor) const;
    void openGroup(model::Id group, std::vector<model::Id> tracks, const ui::Rect& anchor) const;
    void openRename(const model::Id& track, const ui::Rect& anchor) const;
    // What a channel's items follow when the tempo changes (track.set timebase).
    void openTimebase(const model::Id& track, const ui::Rect& anchor) const;
    // How many channels the strip has (track.set channels).
    void openChannels(const model::Id& track, const ui::Rect& anchor) const;

  private:
    // What a pick on `track` acts on: the selection when it is part of it,
    // else the track alone.
    std::vector<model::Id> chosen(model::Id track) const;
    void bussItems(std::vector<ui::MenuItem>& items, model::Id track, ui::Rect anchor) const;
    // One undo step; false when refused, which the status line then says.
    bool moveTracks(std::vector<model::Id> tracks, model::Id target,
                    std::optional<std::string> newName, std::optional<model::Id> after) const;
    // track.set and group.set of one member; false when refused, as above.
    bool set(model::Id track, const char* key, json::Value value) const;
    bool setGroup(model::Id group, const char* key, json::Value value) const;
    // Under the anchor, or centred without one.
    void show(std::string id, std::vector<ui::MenuItem> items, const ui::Rect& anchor) const;
    const model::Session& head() const { return commands.app().head(); }
};

}  // namespace supple::gui
