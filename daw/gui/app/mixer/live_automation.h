// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <vector>

#include "shell/ui_commands.h"
#include "supple/views/automated_controls.h"

namespace supple::gui {

// The curves that play the strips' controls, read at the playhead. A lane of one point is none: its
// control moves it. Nor is one that a write pass holds: its control is what plays.
class LiveAutomation {
  public:
    explicit LiveAutomation(UiCommands& commands) : commands_(commands) {}
    views::AutomatedControls read();

  private:
    UiCommands& commands_;
    std::uint64_t version_ = ~std::uint64_t{0}, generation_ = ~std::uint64_t{0};
    std::vector<model::EnvTarget> curves_;  // of that version
};

}  // namespace supple::gui
