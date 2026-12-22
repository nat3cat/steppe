// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A gesture's edits on the command bus.
#pragma once

#include <string>
#include <vector>

#include "shell/ui_commands.h"
#include "supple/views/item_gestures.h"

namespace supple::gui {

// Runs `steps` as one undo step labelled `label` and returns the last one's
// result (views::ItemGestures::Runner). An argument "$step0.track" stands for
// that member of an earlier step's result. Where the steps name every item of
// a linked group themselves, a command is told not to carry its edit to the
// group again (`bypass_groups`).
Result<json::Value> runEditSteps(UiCommands& commands, const std::string& label,
                                 const std::vector<views::EditStep>& steps);

}  // namespace supple::gui
