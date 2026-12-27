// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's clipboard (docs/specs/gui-arrange.md#clip-launcher): copy, cut, paste
// and delete of whole clips.
#pragma once

#include <cstdint>
#include <vector>

#include "shell/ui_commands.h"
#include "supple/base/result.h"
#include "supple/views/arrange.h"

namespace supple::gui {

// The clips copied or cut (Ctrl+C, Ctrl+X with the launcher's keys). Clip ids
// restart in each project, so it holds only for the project it was filled in,
// as the timeline clipboard does.
struct ClipClipboard {
    std::vector<model::Id> clips;  // as they were called then
    views::Selection::Renamed now;
    bool cut = false;              // Ctrl+X: the paste moves them
    std::uint64_t generation = 0;  // EngineApp::projectGeneration() when filled
    void fill(std::vector<model::Id> ids, bool cutting, const engine::EngineApp& app);
    // The clips as they are called now, or none once another project has opened (it is then
    // emptied). An error when one of them isn't in this branch.
    Result<std::vector<model::Id>> in(const engine::EngineApp& app);
};

// Removes clips in one undo step (the launcher's Delete).
Status removeClips(UiCommands& commands, const std::vector<model::Id>& clips);

// Copies clips in one undo step, each into the next empty cell to its right on
// its track, or none of them. The copies, in the clips' order.
Result<std::vector<model::Id>> duplicateClips(UiCommands& commands,
                                              const std::vector<model::Id>& clips);

// Pastes clips from a cell on: each lands as far from `cell` as it was from
// the copied clips' top-left cell, in `channels` order (the view's) and the
// scenes' order, as copies (clip.duplicate) in one undo step. A clip that is
// gone, a cell past the last channel or scene, or an occupied one refuses the
// whole paste. With `move` (after a cut) the clips themselves move there
// (clip.move), front first, so new cells that overlap the old ones are free in
// time. The pasted clips, in the clipboard's order.
Result<std::vector<model::Id>> pasteClips(UiCommands& commands, const std::vector<model::Id>& clips,
                                          const views::ArrangeView::Cell& cell,
                                          const std::vector<model::Id>& channels,
                                          bool move = false);

}  // namespace supple::gui
