// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <vector>

#include "plugins/plugin_scales.h"
#include "shell/ui_commands.h"
#include "supple/views/automated_controls.h"
#include "supple/views/envelope_lane.h"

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

// The same for plug-ins' parameters and racks' knobs, in the parameter's own unit. Those of a
// launcher clip's FX are none: their curves lie in the clip, not in the song.
class LiveCurves {
  public:
    explicit LiveCurves(UiCommands& commands) : commands_(commands), scales_(commands) {}
    // The controls of `objects` (effects, modules).
    views::AutomatedControls read(const std::vector<model::Id>& objects);

  private:
    struct Curve {
        model::EnvTarget target;
        views::EnvelopeCurve curve;
    };
    UiCommands& commands_;
    PluginScales scales_;
    std::uint64_t version_ = ~std::uint64_t{0}, generation_ = ~std::uint64_t{0};
    std::uint64_t loads_ = 0;  // PluginLibrary::overridesVersion: a disabled plug-in has no curve
    std::vector<model::Id> objects_;
    std::vector<Curve> curves_;  // of those, in that version
};

}  // namespace supple::gui
