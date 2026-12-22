// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer's drags: a strip among its siblings, a plug-in in its chain or onto
// another strip, a send from an output (gui.md §4.4).
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "mixer.h"
#include "mixer_widgets.h"
#include "supple/model/groups.h"
#include "supple/views/modulation_words.h"
#include "supple/views/track_layout.h"

namespace supple::gui {

using namespace mixer_detail;

namespace {

// fx.move's index (among the chain without the plug-in) for dropping the
// plug-in at `from` into the gap before slot `gap`; nullopt when it stays.
std::optional<std::size_t> chainMoveIndex(std::size_t from, std::size_t gap) {
    const std::size_t index = gap > from ? gap - 1 : gap;
    if (index == from) return std::nullopt;
    return index;
}

}  // namespace

// The visible part of the strip under `p` (a strip scrolled under the pinned
// masters or past the row's edge is not there).
const Mixer::Strip* Mixer::stripAt(ui::Point p) const {
    for (const Strip& st : strips_) {
        if (static_cast<const StripRow*>(row_)->visibleStrip(*st.node).contains(p)) return &st;
    }
    return nullptr;
}

void Mixer::dragStrip(const std::string& track, DragPhase phase, ui::Point p) {
    DragView& d = *drag_;
    if (phase == DragPhase::Cancel) return endDrag(false);
    if (phase == DragPhase::Begin) {
        endDrag(false);
        d.kind = DragView::Kind::Strip;
        d.active = true;
        d.track = track;
        ghost_ = root_.addOverlay(std::make_unique<DragGhost>(drag_));
    }
    if (d.kind != DragView::Kind::Strip) return;
    d.pos = p;
    resolveStripDrop();
    if (phase == DragPhase::End) return endDrag(true);
    showDragCursor();
    noteDragEdge(p);
    root_.requestAnimationFrame();
}

void Mixer::dragFx(const std::string& track, model::Id fx, DragPhase phase, ui::Point p,
                   unsigned mods) {
    DragView& d = *drag_;
    if (phase == DragPhase::Cancel) return endDrag(false);
    if (phase == DragPhase::Begin) {
        endDrag(false);
        d.kind = DragView::Kind::Fx;
        d.active = true;
        d.track = track;
        d.fx = fx.str();
        ghost_ = root_.addOverlay(std::make_unique<DragGhost>(drag_));
    }
    if (d.kind != DragView::Kind::Fx) return;
    d.pos = p;
    resolveFxDrop();
    // Ctrl onto another strip carries the whole chain; the chip says so.
    const auto id = model::Id::parse(track);
    const model::Track* t = id ? app_.head().tracks.find(*id) : nullptr;
    d.chain = (mods & ui::kCtrl) && d.drop == DragView::Drop::Copy && t;
    if (d.chain)
        d.label = "chain (" + std::to_string(t->chain.size()) + ")";
    else if (ui::Node* slot = root_.find("mixer.fx." + d.fx))
        d.label = slot->valueText();
    dragMods_ = mods;
    if (phase == DragPhase::End) return endDrag(true);
    showDragCursor();
    noteDragEdge(p, phase == DragPhase::Begin);
    root_.requestAnimationFrame();
}

void Mixer::dragSend(const std::string& track, DragPhase phase, ui::Point p) {
    DragView& d = *drag_;
    if (phase == DragPhase::Cancel) return endDrag(false);
    if (phase == DragPhase::Begin) {
        endDrag(false);
        d.kind = DragView::Kind::Send;
        d.active = true;
        d.track = track;
        ghost_ = root_.addOverlay(std::make_unique<DragGhost>(drag_));
    }
    if (d.kind != DragView::Kind::Send) return;
    d.pos = p;
    d.drop = DragView::Drop::None;
    for (const Strip& st : strips_)
        if (st.track == track && st.out) d.source = st.out->bounds();  // the wire's end
    // Busses and masters take sends; a channel takes only hardware input. A
    // strip the track already sends to takes no second one.
    const Strip* over = stripAt(p);
    d.home = over && over->track == track;  // still over the strip it leaves
    const auto from = model::Id::parse(track),
               to = over ? model::Id::parse(over->track) : std::nullopt;
    if (over && over->track != track && over->type != "channel" && from && to &&
        !model::sendsTo(app_.head(), *from, *to)) {
        d.drop = DragView::Drop::Copy;
        d.target = over->track;
        d.marker = static_cast<const StripRow*>(row_)->visibleStrip(*over->node);
    }
    if (phase == DragPhase::End) return endDrag(true);
    showDragCursor();
    noteDragEdge(p);
    root_.requestAnimationFrame();
}

// A strip dropped between two strips in its bank (a master among masters):
// the index track.move takes, among its parent's children.
void Mixer::resolveStripDrop() {
    DragView& d = *drag_;
    d.drop = DragView::Drop::None;
    d.home = false;
    d.moves.clear();
    const model::Session& s = app_.head();
    const auto dragged = model::Id::parse(d.track);
    const model::Track* track = dragged ? s.tracks.find(*dragged) : nullptr;
    if (!track) return;
    const bool master = track->type == model::StripType::Master;
    std::vector<const Strip*> group;  // its bank, in display order
    std::vector<model::Id> ids;
    for (const Strip& st : strips_) {
        if ((st.type == "master") != master) continue;
        if (!s.tracks.contains(st.id)) continue;  // removed before the next sync
        group.push_back(&st);
        ids.push_back(st.id);
        if (st.track == d.track)
            d.source = static_cast<const StripRow*>(row_)->visibleStrip(*st.node);
    }
    const ui::Rect row = static_cast<const StripRow*>(row_)->visibleArea();
    if (group.empty() || !row.contains(d.pos)) return;
    // Masters and the scrolling tracks cannot trade places.
    if (const Strip* over = stripAt(d.pos); over && (over->type == "master") != master) return;
    const ui::Rect first = group.front()->node->bounds(), last = group.back()->node->bounds();
    if (d.pos.x < first.x - first.w / 2 || d.pos.x > last.right() + last.w / 2) return;
    std::size_t gap = 0;
    for (const Strip* st : group)
        if (st->node->bounds().x + st->node->bounds().w / 2 < d.pos.x) ++gap;
    std::optional<std::size_t> index;
    if (track->type == model::StripType::Master) {
        // Among the masters, tr_0 staying first.
        const auto& masters = s.project->masters;
        std::size_t slot = 0;
        for (std::size_t i = 0; i < gap; ++i)
            if (ids[i] != *dragged) ++slot;
        slot = std::max<std::size_t>(slot, 1);
        const auto at = static_cast<std::size_t>(
            std::find(masters.begin(), masters.end(), *dragged) - masters.begin());
        if (slot != at) index = slot;
    } else {
        // Snap the marker to a real sibling boundary, never inside a nested kit.
        auto selected = [this](model::Id id) { return actions_.selection().hasTrack(id); };
        const auto moving = views::reorderGroup(s, *dragged, selected);
        std::optional<model::Id> before;
        std::optional<std::size_t> end;
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (s.tracks.find(ids[i])->parent != track->parent ||
                std::find(moving.begin(), moving.end(), ids[i]) != moving.end())
                continue;
            if (i >= gap) {
                before = ids[i];
                gap = i;
                break;
            }
            end = i + 1;
        }
        if (!before && end) {
            gap = *end;
            // In pre-order the entire subtree follows the last sibling.
            std::size_t pending = 0;
            for (std::size_t i = gap - 1; i < ids.size(); ++i) {
                const auto* t = s.tracks.find(ids[i]);
                if (t->folderCompact != 2) pending += t->children.size();
                gap = i + 1;
                if (!pending) break;
                --pending;
            }
        }
        d.moves = views::reorderMoves(s, *dragged, selected, before);
        if (!d.moves.empty()) index = 0;
    }
    d.home = !index;  // among its siblings, where it already is
    if (!index) return;
    float x = gap < group.size() ? group[gap]->node->bounds().x - 2
                                 : group.back()->node->bounds().right() + 1;
    // Among the strips that scroll, the bar stays where they show: at their
    // edge for a gap that is out of view, not on the masters beside them.
    if (track->type != model::StripType::Master) {
        const ui::Rect area = static_cast<StripRow*>(row_)->scrolledArea();
        x = std::clamp(x, area.x + 1, std::max(area.x + 1, area.right() - 2));
    }
    d.marker = ui::Rect{x - 1, row.y, 3, row.h}.intersect(row);
    d.index = *index;
    d.drop = DragView::Drop::Reorder;
}

// A plug-in dropped among its strip's plug-ins (reorder) or onto another strip
// (a copy, last in that chain).
void Mixer::resolveFxDrop() {
    DragView& d = *drag_;
    d.drop = DragView::Drop::None;
    d.home = false;
    const Strip* home = nullptr;
    for (const Strip& st : strips_)
        if (st.track == d.track) home = &st;
    auto* homeList = home ? dynamic_cast<FxList*>(home->chain) : nullptr;
    if (!homeList) return;
    const FxSlot* dragged = nullptr;
    for (const FxSlot* slot : homeList->slots())
        if (slot->id() == "mixer.fx." + d.fx) dragged = slot;
    if (!dragged) return;
    d.source = dragged->bounds().intersect(homeList->bounds());
    const Strip* over = stripAt(d.pos);
    if (!over) return;
    if (over != home) {
        d.drop = DragView::Drop::Copy;
        d.target = over->track;
        d.marker = static_cast<const StripRow*>(row_)->visibleStrip(*over->node);
        return;
    }
    const auto& slots = homeList->slots();
    std::size_t gap = 0;
    for (const FxSlot* slot : slots)
        if (slot->bounds().y + slot->bounds().h / 2 < d.pos.y) ++gap;
    const auto track = model::Id::parse(d.track);
    const model::Track* t = track ? app_.head().tracks.find(*track) : nullptr;
    if (!t) return;
    const std::size_t chainGap = gap < slots.size() ? slots[gap]->chainIndex : t->chain.size();
    const auto index = chainMoveIndex(dragged->chainIndex, chainGap);
    d.home = !index;  // in its own chain, where it already is
    if (!index) return;
    // The bar stays where the list shows: at its edge for a gap that is
    // scrolled out of view.
    const ui::Rect list = homeList->bounds();
    const float y = std::clamp(
        gap < slots.size() ? slots[gap]->bounds().y - 2 : slots.back()->bounds().bottom() + 0.5f,
        list.y + 0.5f, std::max(list.y + 0.5f, list.bottom() - 2.5f));
    d.marker = ui::Rect{list.x, y - 0.5f, list.w, 3}.intersect(list);
    d.index = *index;
    d.drop = DragView::Drop::Reorder;
}

// The pointer while a strip, a plug-in or a send is in hand: the move
// cursor where a release would do something and over the thing's own place,
// "not allowed" over a place that refuses it.
void Mixer::showDragCursor() {
    const bool refused = drag_->drop == DragView::Drop::None && !drag_->home;
    root_.setDragCursor(refused ? ui::Cursor::NotAllowed : ui::Cursor::Move);
}

// Edge scroll (gui.md §4.4): a strip, a plug-in or an output held within
// the zone at the left or right edge of the strips that scroll, or past it,
// scrolls them that way at the arrange view's speeds, so a drop can reach a
// strip that is out of view. The masters, pinned at the right, do not scroll:
// a plug-in or an output over one of them is where it can be dropped, and
// scrolls nothing; a strip there is past the edge of the scrolling bank,
// and scrolls them on.
// A plug-in held over its own strip, within the zone at the top or bottom of
// the strip's plug-in list or past it, scrolls that list, so a drop can
// reach a place in a chain longer than the list shows. The zone the drag
// began in (`begin`: the drag's first point) waits until the pointer has
// left it once: the first and last rows in view lie inside the zones, and
// picking one of them up is not yet a wish to scroll.
void Mixer::noteDragEdge(ui::Point p, bool begin) {
    const auto* row = static_cast<const StripRow*>(row_);
    const ui::Rect area = row->scrolledArea();
    const bool onPinned = drag_->kind != DragView::Kind::Strip && row->pinnedArea().contains(p);
    edgeV_ = onPinned ? 0.0f : ui::edgeScrollSpeed(p.x, area.x, area.right());
    edgeListV_ = 0;
    int zone = 0;  // the list's zone the pointer is inside: top -1, bottom 1
    if (const Strip* over = stripAt(p);
        drag_->kind == DragView::Kind::Fx && over && over->track == drag_->track) {
        const ui::Rect list = over->chain->bounds();
        edgeListV_ = ui::edgeScrollSpeed(p.y, list.y, list.bottom());
        if (p.y >= list.y && p.y <= list.bottom()) zone = (edgeListV_ > 0) - (edgeListV_ < 0);
    }
    if (begin)
        edgeListHeld_ = zone;
    else if (zone != edgeListHeld_)
        edgeListHeld_ = 0;
    if (edgeListHeld_ != 0) edgeListV_ = 0;
    if (!edgeResolving_) edgeIdle_ = false;  // the pointer moved: there may be more to scroll
}

bool Mixer::autoScrolling() const {
    return (edgeV_ != 0 || edgeListV_ != 0) && drag_->kind != DragView::Kind::None;
}

bool Mixer::autoScroll(double seconds) {
    if (!autoScrolling()) {
        edgeV_ = edgeListV_ = 0;
        return false;
    }
    // At an end of the strips nothing more happens until the pointer moves.
    if (edgeIdle_) return false;
    // The drop is resolved again first, against the strips as the last step
    // left them and the layout has since placed them; then the next step.
    const DragView d = *drag_;
    edgeResolving_ = true;
    switch (d.kind) {
        case DragView::Kind::Strip:
            dragStrip(d.track, DragPhase::Move, d.pos);
            break;
        case DragView::Kind::Fx:
            if (const auto fx = model::Id::parse(d.fx))
                dragFx(d.track, *fx, DragPhase::Move, d.pos, dragMods_);
            break;
        case DragView::Kind::Send:
            dragSend(d.track, DragPhase::Move, d.pos);
            break;
        case DragView::Kind::None:
            break;
    }
    edgeResolving_ = false;
    bool moved = static_cast<StripRow*>(row_)->scrollBy(edgeV_ * static_cast<float>(seconds));
    if (edgeListV_ != 0)
        for (const Strip& st : strips_)
            if (auto* list = dynamic_cast<FxList*>(st.chain); list && st.track == drag_->track)
                moved = list->scrollBy(edgeListV_ * static_cast<float>(seconds)) || moved;
    edgeIdle_ = !moved && seconds > 0;
    return moved;
}

// The drag is over: drop it (one command, one undo step) or let it go.
void Mixer::endDrag(bool commit) {
    const DragView done = *drag_;
    edgeV_ = edgeListV_ = 0;
    edgeListHeld_ = 0;
    edgeIdle_ = false;
    *drag_ = DragView{};
    root_.setDragCursor(std::nullopt);
    ghost_.reset();
    if (done.kind == DragView::Kind::None) return;
    root_.requestAnimationFrame();
    if (!commit || done.drop == DragView::Drop::None) return;
    json::Value args = json::Value::object();
    const char* command = "fx.move";
    if (done.kind == DragView::Kind::Send) {
        command = "route.add";
        args["from"] = done.track;
        args["to"] = done.target;
    } else if (done.kind == DragView::Kind::Strip && !done.moves.empty()) {
        auto r = dispatcher_.transact(
            done.moves.size() == 1 ? "Move track" : "Move tracks", kOrigin,
            [&]() -> Result<json::Value> {
                for (const views::TrackMove& m : done.moves) {
                    auto one = json::Value::object(
                        {{"track", m.track.str()}, {"index", static_cast<std::int64_t>(m.index)}});
                    SUPPLE_TRY(dispatcher_.execute({"track.move", std::move(one), kOrigin}));
                }
                return json::Value::object();
            });
        if (!r && actions_.onError)
            actions_.onError(
                std::string("mixer: ") +
                views::modulationRefusal(app_.head(), "track.move", r.error()).message);
        return;
    } else if (done.kind == DragView::Kind::Strip) {
        command = "track.move";
        args["track"] = done.track;
        args["index"] = static_cast<std::int64_t>(done.index);
    } else if (done.drop == DragView::Drop::Copy && done.chain) {
        // The whole chain, in order, after the target's own plug-ins.
        const auto id = model::Id::parse(done.track);
        const model::Track* t = id ? app_.head().tracks.find(*id) : nullptr;
        const std::vector<model::Id> chain = t ? t->chain : std::vector<model::Id>{};
        auto r = dispatcher_.transact("Copy FX chain", kOrigin, [&]() -> Result<json::Value> {
            for (const model::Id fx : chain) {
                auto one = json::Value::object({{"fx", fx.str()}, {"track", done.target}});
                SUPPLE_TRY(dispatcher_.execute({"fx.copy", std::move(one), kOrigin}));
            }
            return json::Value::object();
        });
        if (!r && actions_.onError) actions_.onError("mixer: " + r.error().message);
        return;
    } else if (done.drop == DragView::Drop::Copy) {
        command = "fx.copy";
        args["fx"] = done.fx;
        args["track"] = done.target;
    } else {
        args["fx"] = done.fx;
        args["index"] = static_cast<std::int64_t>(done.index);
    }
    if (auto r = dispatcher_.execute({command, std::move(args), kOrigin}); !r && actions_.onError)
        actions_.onError(std::string("mixer: ") +
                         views::modulationRefusal(app_.head(), command, r.error()).message);
}

}  // namespace supple::gui
