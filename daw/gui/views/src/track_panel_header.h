// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The head of the track panel, beside the ruler: "Tracks", Add track, and the
// toggles of the mixer, the racks, the chord row and the clip launcher.
#pragma once

#include <functional>
#include <string>

#include "supple/ui/node.h"
#include "supple/views/arrange.h"

namespace supple::views {

class HeaderAction;
class HeaderToggle;

class TcpHeader : public ui::Node {
  public:
    explicit TcpHeader(ArrangeView& view);
    // The app's windows may open or close by any route (a key, a menu, the
    // window's own close): redraw when the Mixer or Racks toggle changes.
    void refreshToggles();
    void arrange(const ui::Canvas& c, const ui::Rect& r) override;
    std::string valueText() const override { return "Tracks"; }
    void paint(ui::Canvas& c) override;

  private:
    static bool shown(const std::function<bool()>& f) { return f && f(); }
    ArrangeView& view_;
    HeaderAction* add_ = nullptr;
    HeaderToggle* mixer_ = nullptr;
    HeaderToggle* racks_ = nullptr;
    HeaderToggle* chords_ = nullptr;
    HeaderToggle* clips_ = nullptr;
    bool mixerShown_ = false, racksShown_ = false;
};

}  // namespace supple::views
