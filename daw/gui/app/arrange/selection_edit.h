// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A strip control used on a selected track acts on the whole track selection
// (docs/specs/gui-arrange.md#track-panel), in the TCP and the mixer alike: the same mute, solo,
// arm, monitoring or input on each (arm, monitoring and input on channels only), and a fader or pan
// drag that moves each one by the same amount. One click or one drag is one undo step.
#pragma once

#include <map>
#include <string>
#include <utility>

#include "mixer/live_automation.h"
#include "shell/ui_commands.h"
#include "supple/views/selection.h"

namespace supple::gui {

class SelectionEdit {
  public:
    SelectionEdit(UiCommands& commands, const views::Selection& selection)
        : commands_(commands), selection_(selection) {}
    // A track.set from a strip ({track, field: value}); `gesture` names a drag
    // (empty: a single edit). A drag's level and pan are relative to where each
    // track was when it began; a single edit sets the same value everywhere.
    // An input chosen for several tracks that took the place of rack Outs is
    // said in the status line.
    Result<json::Value> set(json::Value args, const std::string& gesture);
    // The same, with a refusal said there too.
    void run(json::Value args, const std::string& gesture = {});

  private:
    UiCommands& commands_;
    const views::Selection& selection_;
    LiveAutomation automation_{commands_};
    std::string gesture_;                        // the drag start_ belongs to
    std::map<std::string, model::Track> start_;  // what the controls showed at its start
};

}  // namespace supple::gui
