// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Layout of the main instrument panel. TransportBar owns the command bindings.
#pragma once

#include <vector>

#include "supple/ui/controls.h"
#include "supple/ui/widgets.h"
#include "supple/views/tcp_geometry.h"

namespace supple::gui {

// In Linen the nameplate, project card and full-size track list make
// a continuous column at the left edge of the window.
inline constexpr float kProjectColumn = views::TcpRowGeometry::kWidth;
inline constexpr float kMastheadThreshold = 1200;

class TransportDeck final : public ui::Node {
  public:
    TransportDeck();
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override;
    void paint(ui::Canvas& canvas) override;

    ui::Label* project = nullptr;
    ui::Label* branch = nullptr;
    ui::Button* open = nullptr;
    ui::Button* save = nullptr;
    std::vector<ui::Button*> keys;
    ui::Label* position = nullptr;
    ui::Label* time = nullptr;
    ui::Button* signature = nullptr;
    ui::Button* tempo = nullptr;
    ui::Knob* rate = nullptr;
    ui::Node* readout = nullptr;
    ui::Meter* master = nullptr;
    ui::Button* render = nullptr;
    void invalidatePeak() {
        if (!levels_.empty()) invalidate(levels_);
    }

  private:
    ui::Rect counterBox_, tempoBox_, projectBox_, levels_, gaugeLabel_, mainKeys_;
    bool split_ = false;
    float breakX_ = 0;
};

// A two-line display with a fixed footprint, so moving the playhead
// invalidates only the digits. Compact widths collapse the captions.
class Counter : public ui::Label {
  public:
    Counter(std::string id, std::string value, std::string caption, bool primary);
    void paint(ui::Canvas& canvas) override;

  private:
    std::string caption_;
    bool primary_ = false;
};

void drawTempoField(ui::Canvas& c, const ui::Rect& b, std::string_view caption,
                    std::string_view value, bool hover, bool pressed, bool focus,
                    const std::string& indicator = {});

}  // namespace supple::gui
