// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <vector>
#include "supple/engine/music_results.h"

namespace supple::ui {
class Button;
class Label;
class Node;
class Toggle;
struct MenuItem;
}  // namespace supple::ui

namespace supple::gui {
namespace music_results = engine::music_results;

// The lane widgets of a draft: the MIDI controller lane shown under the
// notes with its code-or-played switch, and the automation lane a drawing
// writes to. The lane choice is kept here. The draft's code lanes, the
// cover choice and every check stay with the editor.
class MusicLanes {
  public:
    MusicLanes() = default;
    MusicLanes(const MusicLanes&) = delete;
    MusicLanes& operator=(const MusicLanes&) = delete;

    std::function<void()> onLaneMenu;
    // Only called for a lane the player changed while it is selected.
    std::function<void(const std::string& lane, bool code)> onCodeLane;
    std::function<void(bool on)> onCover;
    std::function<void()> onCopy;

    void buildMidi(ui::Node& right);
    void buildDrawing(ui::Node& right);
    // The panel closed and its widget tree is gone. The lane choice stays.
    void clear();

    const std::string& selected() const { return lane_; }
    void choose(std::string lane) { lane_ = std::move(lane); }
    void forget() { lane_.clear(); }
    // A new piano-roll edit is heard before the code's lane is offered again.
    void withdrawReset() { canReset_ = false; }
    // Prefer the current lane, then a player's, then the damper. Null when
    // the check has no MIDI lanes. Needs buildMidi.
    const music_results::MidiLane* select(const music_results::Check& check,
                                          const std::set<std::string>& codeLanes);
    void showMidi(const music_results::Check& check, bool visible, bool ready, bool keepEdits);
    ui::Node& midiAnchor() const;
    std::vector<ui::MenuItem> menu(const std::vector<music_results::MidiLane>& lanes,
                                   const std::function<void(std::string)>& choose) const;

    struct Drawing {
        bool visible = false, varying = false, copy = false, ready = false, cover = false;
        std::string info;
    };
    void showDrawing(const Drawing& drawing);

  private:
    std::string lane_;
    bool canReset_ = false;
    ui::Button* midiLane_ = nullptr;
    ui::Label* midiInfo_ = nullptr;
    ui::Toggle* codeLane_ = nullptr;
    ui::Label* laneInfo_ = nullptr;
    ui::Toggle* cover_ = nullptr;
    ui::Button* copy_ = nullptr;
};
}  // namespace supple::gui
