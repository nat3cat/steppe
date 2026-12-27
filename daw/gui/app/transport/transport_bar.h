// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The transport bar (docs/specs/gui.md#transport-bar): play/stop, record, loop,
// punch, metronome, count-in and follow buttons drawn as symbols (the same
// actions the keymap runs), the position in bars|beats and time, the session
// tempo and meter (click to edit them). The engine's readout it reads is shown
// in the top bar (Chrome::setEngineReadout, through onEngineReadout).
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/ui/node.h"
#include "supple/views/arrange.h"

namespace supple::ui {
class Button;
class Label;
class Knob;
class Meter;
class Root;
}  // namespace supple::ui

namespace supple::gui {

// Seconds as the transport shows them, "1:04.250" (m:ss.mmm).
std::string timeText(double seconds);

class TransportButton;

// The engine readout, in words; the top bar shows it. `format` is what the
// device runs at ("48 kHz · 256 samples"; empty while the engine is stopped).
// `problems` is empty while all is well: otherwise "Audio stopped", or what has
// gone wrong since the engine started ("3 dropouts · 1 plug-in error"). A count
// of none is not shown.
struct EngineReadout {
    std::string format, problems;
};
EngineReadout engineReadout(const engine::DeviceReadout& status);

class TransportBar {
  public:
    TransportBar(AppActions& actions, ui::Root& root);
    std::unique_ptr<ui::Node> build();
    ui::Meter* masterMeter() const { return master_; }
    // Reads transport each pass. Counters have a 4 Hz deadline only during
    // playback/recording; stopped readouts refresh on model/input notifications.
    // The engine readout is read on the same rule and handed to onEngineReadout.
    void sync(bool event = true,
              std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const;
    json::Value saveLayout() const;
    void loadLayout(const json::Value& value);
    // Where the playrate's menu opens (under its readout); the master's
    // envelope menu, which that menu leads to, opens there too.
    ui::Rect rateAnchor() const;
    // The arrange view's follow mode, which the follow button shows (it runs
    // ui.follow.cycle). Unset: there is no follow button.
    void setFollow(std::function<views::Follow()> follow) { follow_ = std::move(follow); }
    // Where the engine readout goes (the top bar's): called from sync when the
    // readout is read again, which may be with the same text.
    std::function<void(const EngineReadout&)> onEngineReadout;
    // The click's level was chosen: the app keeps it as a preference.
    std::function<void(double db)> onClickLevel;

  private:
    void openTempoForm();
    void openMeterForm();
    void openRateMenu();
    void openSyncMenu();   // the tempo button's right click
    void openClickMenu();  // the metronome button's: its level

    engine::EngineApp& app_;
    AppActions& actions_;
    UiCommands& commands_;
    ui::Root& root_;
    TransportButton* play_ = nullptr;
    TransportButton* record_ = nullptr;
    TransportButton* loop_ = nullptr;
    TransportButton* punch_ = nullptr;
    TransportButton* click_ = nullptr;  // the metronome
    TransportButton* count_ = nullptr;  // count-in bars before recording
    TransportButton* followButton_ = nullptr;
    std::function<views::Follow()> follow_;
    ui::Button* tempo_ = nullptr;
    ui::Button* meter_ = nullptr;
    ui::Label* position_ = nullptr;
    ui::Label* time_ = nullptr;
    ui::Label* project_ = nullptr;
    ui::Label* branch_ = nullptr;
    std::filesystem::path displayedPath_;
    ui::Meter* master_ = nullptr;
    ui::Knob* rate_ = nullptr;
    ui::Label* rateValue_ = nullptr;
    ui::Node* rateReadout_ = nullptr;
    std::uint64_t rateGesture_ = 0;
    bool moving_ = false;
    // What the record button's hint says that it does now.
    enum class Press { Records, PunchesOut, ForgetsMachine, ForgetsTempo };
    static ui::Hint recordHint(Press press);
    Press press_ = Press::Records;
    bool syncOn_ = false;  // external sync is on: the tempo button refreshes at 4 Hz
    std::optional<std::chrono::steady_clock::time_point> lastStatus_;
};

}  // namespace supple::gui
