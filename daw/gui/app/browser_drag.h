// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What is dragged out of the side panel's browser (docs/specs/gui.md §4.14):
// a chip with its name follows the pointer, the place it would land is
// outlined, and the release there runs the caller's drop.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "supple/model/session.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"

namespace supple::gui {

// A track under the pointer and the part of the window that stands for it.
struct TrackTarget {
    model::Id track;
    ui::Rect rect;
};

class BrowserDrag {
  public:
    explicit BrowserDrag(ui::Root& root) : root_(root) {}
    // Where the tracks are, asked in the order added; the first that answers
    // wins (the mixer's strips, then the arrange view's rows).
    using TrackFinder = std::function<std::optional<TrackTarget>(ui::Point)>;
    void addTracks(TrackFinder finder) { finders_.push_back(std::move(finder)); }

    // One step of a drag that goes on a track (a plug-in, an FX chain): the
    // release runs `drop` with the track. Released elsewhere, nothing.
    void toTrack(const std::string& label, ui::DragPhase phase, ui::Point at,
                 const std::function<void(const model::Id& track)>& drop);
    // One step of a drag with its own places (a file into the arrangement):
    // `where` gives the part of the window to outline for a point, nothing
    // where it cannot land; `drop` runs with the point it was released at.
    using Place = std::function<std::optional<ui::Rect>(ui::Point)>;
    void toPlace(const std::string& label, ui::DragPhase phase, ui::Point at, const Place& where,
                 const std::function<void(ui::Point)>& drop);
    // Where the dragged things lie (the browser they are picked from). Over
    // it the pointer is the move cursor, as over every place a thing can
    // land: its own place refuses nothing. Elsewhere it is "not allowed".
    std::function<ui::Rect()> home;

    // The drag in progress, for the feedback layer and tests.
    struct View {
        bool active = false;
        std::string label;
        ui::Point pos;
        std::optional<ui::Rect> place;   // where a release now would land
        std::optional<model::Id> track;  // the track there, for a drag onto one
    };
    const View& view() const { return *view_; }

  private:
    void begin(const std::string& label);
    void end();
    // Moves the drag to `at` over `place`; true when it was released there.
    bool step(ui::DragPhase phase, ui::Point at, std::optional<ui::Rect> place);
    ui::Root& root_;
    std::vector<TrackFinder> finders_;
    std::shared_ptr<View> view_ = std::make_shared<View>();
    ui::Root::OverlayHandle ghost_;
};

}  // namespace supple::gui
