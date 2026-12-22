// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A drag in the lanes, one class for each kind: what it moves, its ghost and
// the one edit its release makes. ItemGestures finds what a press takes hold
// of and keeps the tool until the release.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "item_gestures_internal.h"
#include "supple/ui/node.h"

namespace supple::views {

class DragTool {
  public:
    DragTool(ItemGestures& gestures, const ui::PointerEvent& press);
    virtual ~DragTool() = default;

    // A move of the pointer; false when what it held changed under it, and
    // the drag is over.
    bool pointer(const ui::PointerEvent& e);
    void release(const ui::PointerEvent& e);
    virtual void cancelled() {}
    virtual void paint(ui::Canvas& c) const = 0;
    // A press that has not moved yet is still a click, and keeps the arrow.
    virtual ui::Cursor cursor() const { return ui::Cursor::Arrow; }
    virtual bool crossesRows() const { return false; }
    virtual bool drawsPoints() const { return false; }  // the selected ones, moved
    virtual ItemGestures::DragInfo info() const { return {}; }

  protected:
    virtual void move(const ui::PointerEvent& e) = 0;
    virtual void drop(const ui::PointerEvent& e) = 0;   // a release after moving
    virtual void click(const ui::PointerEvent& e) = 0;  // a release where it was pressed
    virtual bool holds() { return true; }

    ArrangeView& view() const { return g_.view(); }
    const model::Session& session() const { return g_.view().session(); }
    // The press is held in the content rather than on the screen: the view
    // can scroll, zoom or follow the song under a drag, and what is in hand
    // still measures from the time and row it was taken at.
    ui::Point pressPoint() const;  // where it is in the window now
    double pressBeat() const;
    float movedX(const ui::PointerEvent& e) const { return std::abs(e.pos.x - pressPoint().x); }
    float movedY(const ui::PointerEvent& e) const { return std::abs(e.pos.y - pressPoint().y); }
    double beatAt(const ui::PointerEvent& e) const { return g_.beatAtX(e.pos.x); }
    double travel(const ui::PointerEvent& e) const { return beatAt(e) - pressBeat(); }
    double snap(double beat) const { return g_.snap(beat, free_); }

    ItemGestures& g_;
    unsigned mods_;  // at the press
    bool free_;      // off the grid; with Shift, where the mouse map has no say
    bool moved_ = false;

  private:
    double pressSeconds_;
    float pressY_;  // from the first row's top
};

using Hit = ItemGestures::Hit;
using DragPtr = std::unique_ptr<DragTool>;

// The items under and around the pointer (drag_items.cpp).
DragPtr moveItems(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool copy, bool free);
DragPtr trimItems(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool stretch,
                  bool free);
DragPtr slipTake(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit);
// `cycles`: a click changes the fade's shape.
DragPtr dragFade(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool cycles);
DragPtr takeOut(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit);
// The stretch marker or transient at the press, if there is one.
DragPtr dragWarp(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit);
// A marquee from the press: on an automation lane (`env`), an item, or empty
// space, which says what a right-click there opens. `adds`: to the selection.
DragPtr dragMarquee(ItemGestures& g, const ui::PointerEvent& e, bool adds,
                    std::optional<model::Id> env, std::optional<model::Id> item);

// Comping (drag_comp.cpp): a swipe over a take's lane, a comp's seam, and its
// crossfade (`cycles`: a click changes its shape). The last two are null for
// a seam that went away.
DragPtr swipeComp(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit);
DragPtr dragSeam(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit);
DragPtr dragCrossfade(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool cycles);

// Automation (drag_automation.cpp). A press on envelope `env`: its nearest
// point with the selected ones, or a new one; inside an automation item, the
// item's own points. Null when the press was an edit or a selection by itself.
DragPtr pressPoints(ItemGestures& g, const ui::PointerEvent& e, model::Id env,
                    std::optional<ItemGestures::AutoHit> autoItem);
DragPtr dragAutoItem(ItemGestures& g, const ui::PointerEvent& e, const ItemGestures::AutoHit& hit);

}  // namespace supple::views
