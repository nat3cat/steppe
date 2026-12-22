// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include "supple/engine/music_results.h"

namespace supple::ui {
class Node;
class ScrollView;
class TextField;
}  // namespace supple::ui

namespace supple::gui {
namespace music_results = engine::music_results;

// The controls a score declares, each a slider with its number. The rows are
// built again only when the score declares different ones, and never under
// the musician's hand: a held slider keeps the mouse and a half-typed number
// stays. The values belong to the draft, which the editor changes.
class MusicControls {
  public:
    MusicControls() = default;
    MusicControls(const MusicControls&) = delete;
    MusicControls& operator=(const MusicControls&) = delete;

    std::function<void()> onStart;  // before the first change of a gesture or a typed number
    std::function<void(const std::string& name, double value, double initial)> onSet;
    std::function<void()> onRest;  // the slider was let go
    std::function<void(ui::Node& at, const std::string& name, double initial)> onMenu;
    std::function<void(std::string why)> onRefused;

    void build(ui::Node& right);
    // The panel closed and its widget tree is gone.
    void clear();

    // kept holds the values set in the draft, also one equal to the default.
    // With inSong the hints offer to set a control in other scores.
    void show(const std::vector<music_results::Control>& list,
              const std::map<std::string, double>& kept, bool inSong);
    // A list that show() put off until the musician lets go, who now has.
    bool overdue() const { return waiting_ && !adjusting(); }
    bool declares(std::string_view name) const;
    // Scrolls the control into view and focuses it.
    void reveal(std::string_view name);

  private:
    class Slider;
    struct Row {
        std::string name;
        double minimum = 0, maximum = 0, initial = 0;
        bool signal = false;
        ui::Node* caption = nullptr;
        ui::TextField* field = nullptr;
        Slider* slider = nullptr;
        bool declaredAs(const music_results::Control& c) const;
        double normalized(double value) const;
    };
    bool adjusting() const;
    void add(const music_results::Control& c);
    void rebuild(const std::vector<music_results::Control>& list);
    void update(const Row& row, double value, const std::map<std::string, double>& kept,
                bool inSong);

    ui::ScrollView* view_ = nullptr;
    std::vector<Row> rows_;
    bool built_ = false, waiting_ = false, dragging_ = false;
};
}  // namespace supple::gui
