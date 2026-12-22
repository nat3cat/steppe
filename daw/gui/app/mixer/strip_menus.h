// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A strip's menus, the same from the track panel and the mixer: its record
// input, a master's hardware outputs and its automation lanes
// (docs/specs/gui-arrange.md#track-panel), and what its input and output buttons say.
#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "arrange/selection_edit.h"
#include "shell/app_actions.h"
#include "supple/json/value.h"
#include "supple/ui/geometry.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

class StripMenus {
  public:
    // The device's record inputs (the shape of `engine.inputs`: running, audio
    // [{channel, port}], midi [names]). A test passes a stub; without one the
    // bus is asked.
    using InputsSource = std::function<json::Value()>;

    StripMenus(ui::Root& root, AppActions& actions, InputsSource inputs = {});

    // The device's inputs, asked for at most twice a second (`force`: now; a
    // menu does, so it lists what the device has).
    const json::Value& inputs(bool force = false);

    // The port names when the device's list is at hand, else the channel
    // numbers; a rack's Out ("Bells » Out 1"); "midi *"; or "in —".
    std::string inputLabel(const model::Id& track) const;
    std::string outputLabel(const model::Id& track) const;  // "out 1/2", "out —"

    // One record input: audio, MIDI or a rack's Out (ADR-0074).
    void openInputs(const model::Id& track, const ui::Rect& anchor);
    // A master's hardware outputs (ADR-0056): None, the device's pairs, then
    // each output alone (mono).
    void openOutputs(const model::Id& track, const ui::Rect& anchor);
    // The automation lanes of a track, its effects and its sends, or of a VCA:
    // each shown or hidden (made on first show, flat at the control's value),
    // then the envelopes to remove.
    void openEnvelopes(const model::Id& track, const ui::Rect& anchor);

  private:
    // A row's action, for the project its menu was opened in.
    std::function<void()> here(std::function<void()> run) const;

    ui::Root& root_;
    AppActions& actions_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    SelectionEdit edit_;  // a pick on a selected track: all of them
    InputsSource source_;
    json::Value inputs_ = json::Value::object();
    std::chrono::steady_clock::time_point askedAt_{};
};

}  // namespace supple::gui
