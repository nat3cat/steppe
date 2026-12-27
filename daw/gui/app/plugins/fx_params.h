// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The semantic parameter panel (docs/specs/gui-editors.md#fx-window): a tab in the FX
// window, generated from the plugin's semantic schema through `fx.describe`
// (the same names, units, ranges and groups an agent reads). Edits go through
// `fx.param.set`; a slider drag is one undo step (Origin::gesture). A
// right-click on a parameter's row opens its parameter menu: MIDI learn…,
// Modulate… (greyed unless fx.describe marks it modulatable, ADR-0096) and
// Show or Hide lane. A plug-in without semantic parameters lists its plain
// CLAP parameters: read-only, except a modulatable one, which gets a slider
// over its declared range and the menu without a lane.
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "mixer/live_automation.h"
#include "plugins/learn_dialog.h"
#include "rack/modulation_status.h"
#include "shell/ui_commands.h"
#include "supple/engine/app.h"
#include "supple/ui/controls.h"
#include "supple/ui/node.h"

namespace supple::ui {
class Root;
}

namespace supple::gui {

class ParamPanel {
  public:
    ParamPanel(UiCommands& commands, ui::Root& root);

    // Builds the rows for `fx` under `parent` (a column). Returns how many
    // parameters are shown; an error is returned to display in the panel.
    Result<std::size_t> build(ui::Node& parent, model::Id fx);
    // The menu of what the host does around `fx`, its wet level or its bypass (`param` is
    // model::kWetParam or kBypassParam): MIDI learn, and its lane.
    void openHostMenu(model::Id fx, const std::string& param, ui::Point at);
    void clear();  // the rows are gone
    model::Id fx() const { return fx_; }
    // The effect the rows are of is called otherwise now.
    void follow(const NotedIds& ids) { ids.follow(fx_); }
    // Call each pass: the controls show what a drawn curve plays, and the
    // modulatable sliders their live values (telemetry). Redraws only what moves.
    void tickLive();
    // Opens the MIDI learn dialog (each row's "MIDI" button; unset: no button).
    std::function<void(LearnRequest)> openLearn;
    // "Show modulation source" and "Remove modulation" rows for a
    // parameter (FxWindow::Hooks).
    std::function<std::vector<ui::MenuItem>(const model::EnvTarget&)> sourceItems;

  private:
    struct Param;   // what a row shows
    struct Travel;  // a slider's
    std::size_t plainRows(ui::Node& parent, const json::Array& params);
    std::size_t semanticRows(ui::Node& parent, const json::Value& params);
    void semanticRow(ui::Node& parent, const Param& param);
    void followCurves();
    void slider(ui::Node& row, const std::string& key, Travel travel);
    // The parameter's modulation routes on its slider, and a depth drag on
    // their bar (modulation.set).
    std::optional<ui::ModulationView> modulationView(const std::string& key);
    void setDepth(const std::string& key, double depth);
    // Whether `g` is an edit of `control`; a drag's edits are one undo step.
    bool edits(ui::Gesture g, const std::string& control);
    void run(const char* command, json::Value args);
    void setValue(const std::string& key, json::Value value);
    // Shows or hides the parameter's automation lane; a new one is flat at `value`.
    void showLane(const model::EnvTarget& target, bool shown, double value);
    // Shows its envelope, adding one flat at `value` when there is none, also
    // where a modulation route has the lane already.
    void automate(const std::string& key, double value);
    // A row's right-click menu at `at` (window coordinates).
    void openMenu(const Param& param, ui::Point at);
    // A row's MIDI learn button: the bound control, or "MIDI".
    void learnButton(ui::Node& row, const std::string& id, const Param& param);
    void learn(const std::string& key, const std::string& name);
    void readLearned();

    engine::EngineApp& app_;
    UiCommands& commands_;
    ui::Root& root_;
    model::Id fx_;
    std::map<std::string, LearnChoice> learned_;  // by parameter, for the effect in fx_
    std::string gesture_;                         // the undo step of the drag in hand
    std::uint64_t gestureSerial_ = 0;
    // The rows by parameter: what each shows now, its own value or the one a curve plays.
    struct Shown {
        double own = 0, now = 0;
        std::function<void(double)> show;
    };
    std::map<std::string, Shown> rows_;
    LiveCurves liveCurves_;
    bool played_ = false;                   // some row shows a curve's value
    model::PluginRef plugin_;               // what they were built for
    std::vector<std::string> modulatable_;  // the shown modulatable parameters
    LiveModulation liveModulation_;         // the live offsets, inert routes left out
    std::map<model::Id, double> live_;      // the telemetry they show
};

}  // namespace supple::gui
