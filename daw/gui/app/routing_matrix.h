// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The routing matrix (docs/specs/gui.md §4.6): strips (in hierarchy) ×
// strips, plug-in keys and racks' In modules, from route.matrix. A strip with auxiliary channels
// (a multi-out instrument's outputs, ADR-0021) has a row per channel pair
// under its own, named by the outputs. A click selects a cell (Ctrl toggles,
// Shift extends; a row's or column's name takes all of it, the corner every
// cell); a double click sends from that pair. Every control below acts on the
// selection: Add and Remove, the tap, level and pan (a drag moves each send by
// the same amount), channels, polarity and mute. Cells the routing rules
// reject are drawn disabled and say why on hover.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app_actions.h"
#include "floating_panel.h"
#include "routing_model.h"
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
    RoutingMatrix(FloatingPanel& panel, AppActions& actions, cmd::Dispatcher& dispatcher,
                  engine::EngineApp& app);
    ~RoutingMatrix();
    void close() { panel_.close(); }
    void open(std::optional<ui::Rect> anchor = std::nullopt);
    bool isOpen() const { return grid_ != nullptr; }
    void setMidiMode(bool midi);
    bool midiMode() const { return midiMode_; }
    void setHardwareMidiMode();
    bool hardwareMidiMode() const { return hardwareMidiMode_; }
    void setHardwareAudioMode();
    bool hardwareAudioMode() const { return hardwareAudioMode_; }
    // View state only: project UI sidecar, never the engine/project model.
    json::Value saveAudioSplits() const;
    void loadAudioSplits(const json::Value& value);
    std::vector<ui::MenuItem> audioSignalMenu(bool row, std::size_t index);
    void splitAllAudio(bool split);
    // A hardware port header's right-click menu: Enabled; for outputs the
    // clock members (ADR-0073) and Reset notes on stop; Timing offset….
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
    std::string inputReplacement(const MatrixModel::Source&, const MatrixModel::Destination&) const;
    std::string statusMessage_;
    void midiChannelMenu(bool from);
    void setMode(bool midi, bool hardwareMidi, bool hardwareAudio);
    Status reload();
    Status adoptModel(MatrixModel next);
    Status reloadHardwareAudio();
    Status editHardwareAudio(bool remove, bool replace = false);
    bool hardwareAudioChanged() const;
    std::set<std::string> audioSplits_;
    const engine::Backend* audioBackend_ = nullptr;
    unsigned audioInputs_ = 0, audioOutputs_ = 0;
    int ltcOutput_ = 0;
    void refresh();  // the controls, from the selection
    void select(std::set<Cell> cells, std::optional<Cell> anchor);
    Cell cellAt(std::size_t row, std::size_t col) const;
    std::optional<std::pair<std::size_t, std::size_t>> locate(const Cell& c) const;
    bool parentCell(std::size_t row, std::size_t col) const;
    const MatrixModel::Send* sendById(const std::string& id) const;
    Result<json::Value> exec(const std::string& command, json::Value args,
                             const cmd::Origin* origin = nullptr);
    // route.set on every selected send, one undo step; `field` from `each`.
    Status setSends(const std::string& label,
                    const std::function<std::optional<json::Value>(const MatrixModel::Send&)>& each,
                    const std::string& gesture = {});
    void level(double db, ui::Gesture g);
    // A right-click at `p` on a send control: its MIDI learn menu for the
    // selected sends (false: no control there, or no send selected).
    bool learnAt(ui::Point p);
    void panTo(double pan, ui::Gesture g);
    ui::Root& root() const { return panel_.root(); }
    FloatingPanel& panel_;
    AppActions& actions_;
    cmd::Dispatcher& dispatcher_;
    engine::EngineApp& app_;
    MatrixModel model_;
    void portContext(bool output, const std::string& port, ui::Point at);
    void portOffset(bool output, const std::string& port);
    bool midiMode_ = false, hardwareMidiMode_ = false, hardwareAudioMode_ = false;
    std::uint64_t midiPreferencesRevision_ = 0;
    // The mode switch: two latching tabs, the active one lit (as the render
    // dialog's output tabs).
    ui::Toggle *audioMode_ = nullptr, *midiModeButton_ = nullptr, *hardwareModeButton_ = nullptr;
    ui::Toggle* hardwareAudioButton_ = nullptr;
    ui::Button* splitAudio_ = nullptr;
    ui::Button *midiFrom_ = nullptr, *midiTo_ = nullptr;
    std::uint64_t version_ = 0;
    std::uint64_t projectGeneration_ = ~std::uint64_t{0};
    std::set<Cell> selection_;
    std::optional<Cell> anchor_;
    std::optional<std::size_t> anchorRow_, anchorCol_;  // Shift on a row's / column's name
    // A drag of the level or pan: each send's value when it began.
    int gesture_ = 0;
    std::map<std::string, std::pair<double, double>> dragStart_;
    RoutingGrid* grid_ = nullptr;
    ui::Label* status_ = nullptr;
    ui::Label* sendTitle_ = nullptr;
    ui::Node* details_ = nullptr;
    ui::Fader* volume_ = nullptr;
    ui::Label* volumeText_ = nullptr;
    ui::PanControl* pan_ = nullptr;
    ui::Label* panText_ = nullptr;
    ui::Button* add_ = nullptr;
    ui::Button* remove_ = nullptr;
    ui::Button* mute_ = nullptr;
    ui::Button* channels_ = nullptr;  // the channel map (a menu)
    ui::Button* phase_ = nullptr;
    std::vector<ui::Button*> taps_;
};

}  // namespace supple::gui
