// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The routing matrix (docs/specs/gui-arrange.md#routing-matrix): strips (in hierarchy) ×
// strips, plug-in keys and racks' In modules, from route.matrix. A strip with auxiliary channels
// (a multi-out instrument's outputs, ADR-0020) has a row per channel pair under its own, named
// by the outputs. A click selects a cell (Ctrl toggles, Shift extends; a row's or column's name
// takes all of it, the corner every cell); a double click sends from that pair. Every control
// below acts on the selection: Add and Remove, the tap, level and pan (a drag moves each send by
// the same amount), channels, polarity and mute. Cells the routing rules reject are drawn
// disabled and say why on hover.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "mixer/live_automation.h"
#include "mixer/routing_model.h"
#include "panels/floating_panel.h"
#include "shell/app_actions.h"
#include "shell/noted_ids.h"
#include "shell/ui_commands.h"
#include "supple/ui/controls.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"

namespace supple::ui {
class Label;
class Button;
}  // namespace supple::ui

namespace supple::gui {

class RoutingGrid;

class RoutingMatrix {
  public:
    RoutingMatrix(FloatingPanel& panel, AppActions& actions);
    ~RoutingMatrix();
    void close() { panel_.close(); }
    void open(std::optional<ui::Rect> anchor = std::nullopt);
    bool isOpen() const { return grid_ != nullptr; }
    void setMode(RoutingMode mode);
    RoutingMode mode() const { return mode_; }
    // View state only: project UI sidecar, never the engine/project model.
    json::Value saveAudioSplits() const;
    void loadAudioSplits(const json::Value& value);
    std::vector<ui::MenuItem> audioSignalMenu(bool row, std::size_t index);
    void splitAllAudio(bool split);
    // A hardware port header's right-click menu: Enabled; for outputs the
    // clock members and Reset notes on stop; Timing offset….
    std::vector<ui::MenuItem> midiPortMenu(bool output, const std::string& port);
    void sync();  // reload when the session changed while open

    // A cell, by what it joins (row and column numbers move as strips do).
    struct Cell {
        std::string source;
        int pair = 1;
        std::string destination;
        auto operator<=>(const Cell&) const = default;
    };
    // Selection, as the grid's clicks make it (mods: ui::kCtrl, ui::kShift).
    Status clickCell(std::size_t row, std::size_t col, unsigned mods = 0);
    void clickRow(std::size_t row, unsigned mods = 0);
    void clickColumn(std::size_t col, unsigned mods = 0);
    void selectAll();
    // A send there (the parent's cell: the parent send on or off).
    Status doubleClickCell(std::size_t row, std::size_t col);
    // The buttons: a send at each selected cell that has none (the parent's
    // cell: the parent send on), or none (off); one undo step each.
    Status addSelected();
    Status removeSelected();
    bool isSelected(std::size_t row, std::size_t col) const;
    std::size_t selectedCells() const { return selection_.size(); }
    // The sends at the selected cells, and the one the controls show (the
    // anchor's, else the first).
    std::vector<std::string> selectedSends() const;
    std::optional<std::string> selectedSend() const;

    // Tests.
    const MatrixModel& model() const { return model_; }
    ui::Node* grid() const;
    // Window coordinates after scrolling, using the current cell size.
    ui::Point cellCentre(std::size_t row, std::size_t column) const;
    ui::Fader* volumeControl() const { return volume_; }
    ui::PanControl* panControl() const { return pan_; }
    static std::string channelsText(const MatrixModel::Send& x);
    std::string status() const;
    // The status line's text while the pointer is over a cell.
    std::string hoverText(std::size_t row, std::size_t col) const;

  private:
    // --- the window
    void addHeader(ui::Node& panel);
    void addGrid(ui::Node& panel);
    void addDetails(ui::Node& panel);
    void addControls(ui::Node& row);
    Status reload();
    AudioDeviceView audioDevice() const;
    // The buttons and controls, from the selection.
    void refresh();
    void showTitle();
    void showSend();
    void say(std::string message);  // in the status line until the next click
    Result<json::Value> exec(const std::string& command, json::Value args,
                             const std::string& step = {});

    // --- the selection
    void select(std::set<Cell> cells, std::optional<Cell> anchor);
    void clearSelection();
    void clickLine(bool row, std::size_t line, unsigned mods);
    Cell cellAt(std::size_t row, std::size_t col) const;
    std::optional<MatrixModel::At> locate(const Cell& c) const;
    std::vector<const MatrixModel::Send*> chosen() const;  // the sends at the selected cells
    const MatrixModel::Send* shown() const;                // the one the controls show
    // It as it plays: with what a drawn curve gives in place of its own level, pan and mute.
    MatrixModel::Send played(const MatrixModel::Send& send) const;

    // --- edits
    // What an input assigned to `dest` takes the place of ("" for nothing).
    std::string inputReplacement(const MatrixModel::Source& source,
                                 const MatrixModel::Destination& dest) const;
    using Edit = std::pair<std::string, json::Value>;  // a command and its arguments
    Status runAll(std::string_view label, const std::vector<Edit>& edits);  // one undo step
    Edit connection(const MatrixModel::Source& s, const MatrixModel::Destination& d) const;
    Edit parentSend(const MatrixModel::Source& s, bool on) const;
    // A device's channels to the selected cells, or away from them; `replace`:
    // also where another is.
    Status editHardwareAudio(bool remove, bool replace = false);
    void splitAudio(const std::string& signal, bool split);
    // route.set on every selected send, one undo step; the fields from `each`.
    using SendEdit = std::function<std::optional<json::Value>(const MatrixModel::Send&)>;
    Status editSends(const std::string& label, const SendEdit& each, const std::string& step);
    Status setSends(const std::string& label, const SendEdit& each);  // and shows them
    void toggleSends(const char* label, const char* field, bool MatrixModel::Send::* flag);
    // The level (`level`) or the pan of the selected sends.
    void adjust(bool level, double to, ui::Gesture g);
    void dragSends(bool level, double to, const MatrixModel::Send& lead);
    void channelsMenu();
    void midiChannelMenu(bool from);
    // A right-click at `p` on a send control: its MIDI learn menu for the
    // selected sends (false: no control there, or no send selected).
    bool learnAt(ui::Point p);
    void portContext(bool output, const std::string& port, ui::Point at);
    void portOffset(bool output, const std::string& port);

    ui::Root& root() const { return panel_.root(); }
    FloatingPanel& panel_;
    AppActions& actions_;
    engine::EngineApp& app_;
    Notices notices_;  // this window's own status line
    UiCommands commands_;
    RoutingMode mode_ = RoutingMode::Audio;
    MatrixModel model_;
    std::set<std::string> audioSplits_;  // the signals shown as an L and an R
    // What the model was read at.
    void idsMoved(const NotedIds& ids);
    std::shared_ptr<void> follows_ =
        commands_.heldIds().add([this](const NotedIds& ids) { idsMoved(ids); });
    std::uint64_t version_ = 0;
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    std::uint64_t midiPreferencesRevision_ = 0;
    AudioDeviceView audioDevice_;
    LiveAutomation liveAutomation_{commands_};
    views::AutomatedControls automated_;

    std::set<Cell> selection_;
    std::optional<Cell> anchor_;
    struct Line {
        bool row = false;
        std::size_t index = 0;
    };
    std::optional<Line> anchorLine_;  // Shift on a row's or a column's name
    std::string message_;             // say()'s
    // A drag of the level or pan: each send's value when it began.
    int steps_ = 0;
    std::map<std::string, double> dragStart_;

    RoutingGrid* grid_ = nullptr;
    ui::Label* status_ = nullptr;
    std::vector<std::pair<RoutingMode, ui::Toggle*>> tabs_;  // the active one lit
    ui::Node* details_ = nullptr;
    ui::Label* sendTitle_ = nullptr;
    ui::Button* splitAudio_ = nullptr;
    ui::Button* add_ = nullptr;
    ui::Button* remove_ = nullptr;
    ui::Node* controls_ = nullptr;  // the selected sends'
    std::vector<ui::Button*> taps_;
    ui::Fader* volume_ = nullptr;
    ui::Label* volumeText_ = nullptr;
    ui::PanControl* pan_ = nullptr;
    ui::Label* panText_ = nullptr;
    ui::Button* channels_ = nullptr;  // the channel map (a menu)
    ui::Button *midiFrom_ = nullptr, *midiTo_ = nullptr;
    ui::Button* phase_ = nullptr;
    ui::Button* mute_ = nullptr;
};

}  // namespace supple::gui
