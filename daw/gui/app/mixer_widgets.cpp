// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer_widgets.h"

#include <SDL3/SDL_keycode.h>

#include <cmath>
#include <cstdio>

#include "supple/model/schemas.h"
#include "supple/ui/design.h"
#include "supple/ui/root.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/object_name.h"
#include "supple/views/track_layout.h"

namespace supple::gui::mixer_detail {

std::string consoleId(model::ConsoleAlgorithm a) {
    return model::consoleAlgorithmSchema().encode(a).asString();
}

std::string sendText(const model::Session& session, const model::Route& route) {
    std::string to = "?";
    if (route.to.track && session.tracks.find(*route.to.track))
        to = model::trackLabel(session, *route.to.track);
    if (route.to.fx) to = views::objectName(session, *route.to.fx) + " key";
    return "→ " + to + " " + ui::dbText(route.volumeDb);
}

bool DragTracker::move(ui::Point p) {
    if (!down_) return false;
    if (!dragging_) {
        if (std::hypot(p.x - origin_.x, p.y - origin_.y) < kDragThreshold) return false;
        dragging_ = true;
        if (notify) notify(Phase::Begin, p);
    }
    if (notify) notify(Phase::Move, p);
    return true;
}

bool DragTracker::release(ui::Point p) {
    const bool was = dragging_;
    down_ = dragging_ = false;
    if (was && notify) notify(Phase::End, p);
    return was;
}

bool DragTracker::cancel() {
    const bool was = dragging_;
    down_ = dragging_ = false;
    if (was && notify) notify(Phase::Cancel, {});
    return was;
}

bool DragButton::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Cancel) {
        drag.cancel();
        return Button::onPointer(e);
    }
    const bool left = e.button == 1;
    drag.mods = e.mods;
    if (e.type == ui::PointerEvent::Type::Down && left) drag.press(e.pos);
    if (e.type == ui::PointerEvent::Type::Move && drag.move(e.pos)) return true;
    if (e.type == ui::PointerEvent::Type::Up && left && drag.release(e.pos)) {
        // Release the button without a click: the pointer is "outside" it.
        Button::onPointer({e.type, {-1e6f, -1e6f}, e.button, e.clicks, e.mods});
        return true;
    }
    return Button::onPointer(e);
}

bool DragButton::onKey(const ui::KeyEvent& e) {
    if (e.key == SDLK_ESCAPE && drag.cancel()) {
        Button::onPointer({ui::PointerEvent::Type::Up, {-1e6f, -1e6f}, 1, 1, 0});
        if (root()) root()->capture(nullptr);
        return true;
    }
    return Button::onKey(e);
}

std::string FxSlot::valueText() const {
    const std::string name =
        Button::valueText() + (!modulated     ? std::string()
                               : modulationOn ? std::string(" (modulated)")
                                              : std::string(" (modulation off)"));
    return state == State::Disabled   ? name + " (disabled)"
           : state == State::Failed   ? name + " (failed)"
           : state == State::Bypassed ? name + " (bypassed)"
           : state == State::Offline  ? name + " (offline)"
                                      : name;
}

void FxSlot::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const auto face = t.color(!enabled    ? "lane"
                              : pressed() ? "selection"
                              : hovered() ? "hover"
                                          : "key");
    c.fillRound(b, t.radius("s"), face);
    if (state == State::Offline && !focused()) {
        // Dashes, three units on and three off, along each edge.
        const ui::Color ink = t.color("ink-faint");
        for (float x = b.x + 2; x < b.right() - 2; x += 6) {
            const float end = std::min(x + 3, b.right() - 2);
            c.line({x, b.y + 0.5f}, {end, b.y + 0.5f}, ink);
            c.line({x, b.bottom() - 0.5f}, {end, b.bottom() - 0.5f}, ink);
        }
        for (float y = b.y + 2; y < b.bottom() - 2; y += 6) {
            const float end = std::min(y + 3, b.bottom() - 2);
            c.line({b.x + 0.5f, y}, {b.x + 0.5f, end}, ink);
            c.line({b.right() - 0.5f, y}, {b.right() - 0.5f, end}, ink);
        }
    } else {
        c.strokeRound(b, t.radius("s"), focused() ? t.color("focus") : t.color("rule"));
    }
    const bool needsYou = state == State::Disabled || state == State::Failed;
    const ui::Point lamp{b.x + 10, b.y + b.h / 2};
    if (needsYou)
        ui::drawIcon(c, ui::Icon::Warning, {b.x + 4, b.y, 13, b.h}, t.color("meter-hot"), 12);
    else if (enabled && state == State::On)
        c.fillCircle(lamp, 2.6f, t.color("meter"));
    else
        c.strokeCircle(lamp, 2.5f, t.color("ink-faint"));
    if (needsYou) {
        const float inset = std::max(2.0f, t.radius("s"));
        c.fillRect({b.x + 1, b.y + inset, 2.0f, b.h - 2 * inset},
                   t.color(state == State::Failed ? "meter-clip" : "meter-hot"));
    }
    const std::string name = Button::valueText();
    const float size = t.type("small");
    ui::Rect room{b.x + 18, b.y, b.w - 22, b.h};
    if (modulated) {
        const std::string mark(views::kModMark);
        const float w = c.textWidth(mark, ui::Font::UiBold, size);
        c.text({b.right() - 5 - w, b.y, w + 1, b.h}, mark, ui::Font::UiBold, size,
               t.color(enabled && modulationOn ? "signal-cv" : "ink-faint"),
               ui::kLeft | ui::kMiddle);
        room.w = std::max(0.f, room.w - w - 4);
    }
    c.text(room, name, ui::Font::UiBold, size,
           t.color(needsYou                        ? "ink-quiet"
                   : enabled && state == State::On ? "ink"
                                                   : "ink-faint"),
           ui::kLeft | ui::kMiddle);
    if (state == State::Bypassed) {
        const float w = std::min(room.w - 4, c.textWidth(name, ui::Font::UiBold, size));
        const float mid = room.x + w / 2, y = std::round(b.y + b.h / 2) + 0.5f;
        c.line({mid - w / 2, y}, {mid + w / 2, y}, t.color("ink-quiet"));
    }
}

bool FxSlot::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && (e.mods & ui::kAlt) && remove) {
        remove();  // the press goes no further: no click, no drag
        return true;
    }
    if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && menu) {
        menu(e.pos);
        return true;
    }
    return DragButton::onPointer(e);
}

NameEdit::NameEdit(const std::string& tid, const std::string& name,
                   std::function<void(const std::string&)> commit)
    : Node("mixer.nameedit." + tid), commit_(std::move(commit)) {
    interactive = true;
    layout.width = ui::SizeRule::fraction();
    label_ = &emplace<ui::Label>("mixer.name." + tid, name, ui::Font::UiBold, "small");
    label_->align = ui::kLeft | ui::kMiddle;
    field_ = &emplace<ui::TextField>("mixer.rename." + tid, name);
    field_->visible = false;
    field_->onSubmit = [this](const std::string& text) { finish(text, true); };
    field_->onBlur = [this](const std::string& text) { finish(text, true); };
    field_->onCancel = [this] { finish({}, false); };
}

void NameEdit::start() {
    editing_ = true;
    field_->setText(label_->text());
    field_->selectAll();
    field_->visible = true;
    label_->visible = false;
    if (ui::Root* r = root()) {
        r->relayout();
        r->focus(field_);
    }
    invalidate();
}

bool NameEdit::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Down || e.button != 1 || e.clicks < 2 || editing_)
        return false;
    start();
    return true;
}

void NameEdit::finish(const std::string& text, bool keep) {
    if (!editing_) return;
    editing_ = false;
    field_->visible = false;
    label_->visible = true;
    if (ui::Root* r = root()) {
        r->releaseWithin(field_);  // Space plays again
        r->relayout();
    }
    invalidate();
    if (keep && text != label_->text() && commit_) commit_(text);
}

bool RackSlot::onPointer(const ui::PointerEvent& e) {
    if (e.button == 1 && e.clicks >= 2 &&
        (e.type == ui::PointerEvent::Type::Down || e.type == ui::PointerEvent::Type::Up))
        return true;
    return Button::onPointer(e);
}

void RackSlot::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    c.fillRound(b, t.radius("s"),
                pressed()   ? t.color("selection")
                : hovered() ? t.color("raised")
                            : t.color("module"));
    c.strokeRound(b, t.radius("s"), t.color("rule"));
    const float size = t.type("small"), tagSize = t.type("caption");
    const char* tagText = mod_ ? "mod" : "rack";
    const float tagW = c.textWidth(tagText, ui::Font::Ui, tagSize);
    const float nameW = c.textWidth(name_, ui::Font::UiBold, size);
    // A rack's tag only where the name keeps its room; a mod slot's always
    // (the name is cut short instead), since "mod" is what marks it.
    const bool tag = mod_ || nameW + tagW + 14 <= b.w;
    const ui::Rect text{b.x + 4, b.y, b.w - 8 - (tag ? tagW + 4 : 0), b.h};
    c.text(text, name_, ui::Font::UiBold, size, t.color("ink"),
           (tag ? ui::kLeft : ui::kCenter) | ui::kMiddle);
    if (tag)
        c.text({b.right() - 4 - tagW, b.y, tagW, b.h}, tagText, ui::Font::Ui, tagSize,
               t.color(mod_ ? "signal-cv" : "ink-faint"), ui::kLeft | ui::kMiddle);
}

void MeterScale::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float top = b.y + ui::Meter::kClipLight, lane = b.h - ui::Meter::kClipLight;
    float nextLabel = top;
    for (float db : marks()) {
        const float y = std::round(top + (1 - ui::Meter::position(db)) * lane);
        const bool zero = db == 0;
        c.fillRect({b.right() - kTick, y, kTick, 1}, t.color(zero ? "ink-quiet" : "ink-faint"));
        if (y < nextLabel) continue;
        nextLabel = y + 13;
        c.text({b.x, y - 6, b.w - kTick - 2, 12}, std::to_string(static_cast<int>(-db)),
               ui::Font::Mono, t.type("caption"), t.color(zero ? "ink-quiet" : "ink-faint"),
               ui::kRight | ui::kMiddle);
    }
}

std::string PeakReadout::valueText() const {
    const float db = meter_->maxPeakDb();
    if (db <= ui::Meter::kNoPeak) return {};
    char buf[24];
    std::snprintf(buf, sizeof buf, "%+.1f", static_cast<double>(db));
    return buf;
}

void PeakReadout::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const auto peak = valueText();
    c.text(bounds(), peak.empty() ? "—" : peak, ui::Font::Mono, t.type("caption"),
           t.color(meter_->maxPeakDb() > 0 ? "meter-clip" : "ink-quiet"),
           ui::kCenter | ui::kMiddle);
}

FxList::FxList(std::string id) : Node(std::move(id)) {
    clipsChildren = true;
    interactive = true;  // its empty part takes a double-click
    layout.height = ui::SizeRule::fraction();
    auto bar = std::make_unique<ui::ScrollBar>(this->id() + ".bar", ui::ScrollBar::Axis::Vertical);
    bar_ = bar.get();
    bar_->onScroll = [this](float v) {
        scroll_ = v;
        relayout();
        invalidate();
    };
    add(std::move(bar));
}

FxSlot& FxList::addSlot(std::unique_ptr<FxSlot> slot) {
    FxSlot& ref = *slot;
    slots_.push_back(&ref);
    add(std::move(slot));
    return ref;
}

RackSlot& FxList::addRack(std::unique_ptr<RackSlot> slot) {
    RackSlot& ref = *slot;
    racks_.push_back(&ref);
    add(std::move(slot));
    return ref;
}

bool FxList::scrollBy(float dy) {
    const float limit = std::max(0.0f, content() - bounds().h);
    const float next = std::clamp(scroll_ + dy, 0.0f, limit);
    if (next == scroll_) return false;
    scroll_ = next;
    relayout();
    invalidate();
    return true;
}

void FxList::arrange(const ui::Canvas& canvas, const ui::Rect& b) {
    setBounds(b);
    const bool bar = content() > b.h + 0.5f;
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, content() - b.h));
    bar_->visible = bar;
    const float w = b.w - (bar ? ui::ScrollBar::kThickness + 2 : 0);
    bar_->setRange(content(), b.h);
    bar_->setValue(scroll_);
    bar_->arrange(canvas,
                  {b.right() - ui::ScrollBar::kThickness, b.y, ui::ScrollBar::kThickness, b.h});
    float y = b.y - scroll_;
    for (RackSlot* slot : racks_) {
        slot->arrange(canvas, {b.x, y, w, kSlotH});
        y += kSlotH + kSlotGap;
    }
    for (FxSlot* slot : slots_) {
        slot->arrange(canvas, {b.x, y, w, kSlotH});
        y += kSlotH + kSlotGap;
    }
}

void FxList::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    const auto b = bounds();
    // Show available insert positions without adding any virtual
    // controls. A double-click anywhere in this well still adds an FX.
    const float start =
        b.y + static_cast<float>(racks_.size() + slots_.size()) * (kSlotH + kSlotGap) - scroll_;
    for (float y = start; y + kSlotH <= b.bottom() + 0.1f; y += kSlotH + kSlotGap) {
        const ui::Rect slot{b.x, y, b.w, kSlotH};
        c.fillRound(slot, t.radius("s"), t.color("ground").withAlpha(0.46f));
        if (t.design() == ui::Design::Linen)
            c.fillRect({slot.x, slot.bottom() - 1, slot.w, 1}, t.color("rule").withAlpha(.55f));
    }
}

bool FxList::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 && onDoubleClick &&
        std::none_of(slots_.begin(), slots_.end(),
                     [&](const FxSlot* slot) { return slot->bounds().contains(e.pos); }) &&
        std::none_of(racks_.begin(), racks_.end(),
                     [&](const RackSlot* slot) { return slot->bounds().contains(e.pos); })) {
        onDoubleClick();
        return true;
    }
    if (e.type != ui::PointerEvent::Type::Wheel || content() <= bounds().h + 0.5f) return false;
    scroll_ = std::max(0.0f, scroll_ - e.wheelY * (kSlotH + kSlotGap));
    relayout();
    invalidate();
    return true;
}

bool SendRow::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && (e.mods & ui::kAlt) && remove) {
        remove();
        return true;
    }
    if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && menu) {
        menu(e.pos);
        return true;
    }
    return Button::onPointer(e);
}

void SendRow::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const auto b = bounds();
    const auto tint = t.color(muted_ ? "ink-faint" : "midi-send");
    c.fillRound(b.inset(1), t.radius("s"), tint.withAlpha(pressed() || hovered() ? 0.24f : 0.11f));
    c.text({b.x + 6, b.y, b.w - 12, b.h}, valueText(), ui::Font::Ui, t.type("caption"), ink(t),
           ui::kLeft | ui::kMiddle);
}

SendList::SendList(std::string id) : Node(std::move(id)) {
    clipsChildren = true;
    interactive = true;  // the wheel scrolls it
    auto bar = std::make_unique<ui::ScrollBar>(this->id() + ".bar", ui::ScrollBar::Axis::Vertical);
    bar_ = bar.get();
    bar_->onScroll = [this](float v) {
        scroll_ = v;
        relayout();
        invalidate();
    };
    add(std::move(bar));
}

SendRow& SendList::addRow(std::unique_ptr<SendRow> row) {
    SendRow& ref = *row;
    rows_.push_back(&ref);
    add(std::move(row));
    const auto n = static_cast<float>(std::min<std::size_t>(rows_.size(), kShown));
    layout.height = ui::SizeRule::fixed(n * kSendH);
    return ref;
}

void SendList::arrange(const ui::Canvas& canvas, const ui::Rect& b) {
    setBounds(b);
    const bool bar = content() > b.h + 0.5f;
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, content() - b.h));
    bar_->visible = bar;
    const float w = b.w - (bar ? ui::ScrollBar::kThickness + 2 : 0);
    bar_->setRange(content(), b.h);
    bar_->setValue(scroll_);
    bar_->arrange(canvas,
                  {b.right() - ui::ScrollBar::kThickness, b.y, ui::ScrollBar::kThickness, b.h});
    float y = b.y - scroll_;
    for (SendRow* row : rows_) {
        row->arrange(canvas, {b.x, y, w, kSendH});
        y += kSendH;
    }
}

bool SendList::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Wheel || content() <= bounds().h + 0.5f) return false;
    scroll_ = std::clamp(scroll_ - e.wheelY * kSendH, 0.0f, content() - bounds().h);
    relayout();
    invalidate();
    return true;
}

void StripGroup::revealChild(const ui::Node& strip, ui::Rect& field) {
    if (strip.bounds().w <= bounds().w) {
        field.x = strip.bounds().x;
        field.w = strip.bounds().w;
    }
}

void StripGroup::arrange(const ui::Canvas& canvas, const ui::Rect& b) {
    setBounds(b);
    float x = b.x - scroll;
    for (const auto& c : children()) {
        if (!c->visible) continue;
        c->arrange(canvas, {x, b.y, width, b.h});
        x += width + kStripGap;
    }
}

StripRow::StripRow(ui::ScrollView& viewport) : Node("mixer.strips"), viewport_(viewport) {
    interactive = true;
    // Below the normal dock minimum, shrink the fader first, then
    // scroll the bank as a unit. Keep both masters and channels aligned.
    layout.minHeight = 258;
    layout.height = ui::SizeRule::fraction();
    scrolled_ = &emplace<StripGroup>("mixer.scrolled", true);
    pinned_ = &emplace<StripGroup>("mixer.pinned", false);
    auto bar = std::make_unique<ui::ScrollBar>("mixer.scroll", ui::ScrollBar::Axis::Horizontal);
    bar_ = bar.get();
    bar_->onScroll = [this](float v) {
        scrolled_->scroll = v;
        relayout();
        invalidate();
    };
    add(std::move(bar));
}

void StripRow::clear() {
    for (StripGroup* g : {scrolled_, pinned_}) {
        std::vector<ui::Node*> old;
        for (const auto& c : g->children()) old.push_back(c.get());
        for (ui::Node* n : old) (void)g->remove(n);
    }
}

void StripRow::arrange(const ui::Canvas& canvas, const ui::Rect& b) {
    setBounds(b);
    const float n = static_cast<float>(std::max(1, scrolled_->count() + pinned_->count()));
    const float width = std::clamp(std::floor(b.w / n) - kStripGap, kStripW, kStripMax);
    scrolled_->width = pinned_->width = width;
    const float pinnedW = std::min(b.w, pinned_->content());
    const float areaW = b.w - pinnedW;
    const float content = scrolled_->content();
    const float barH = content > areaW ? ui::ScrollBar::kThickness : 0;
    scrolled_->scroll = std::clamp(scrolled_->scroll, 0.0f, std::max(0.0f, content - areaW));
    bar_->setRange(content, areaW);
    bar_->setValue(scrolled_->scroll);
    bar_->visible = barH > 0;
    bar_->arrange(canvas, {b.x, b.bottom() - barH, areaW, barH});
    scrolled_->arrange(canvas, {b.x, b.y, areaW, b.h - barH});
    pinned_->arrange(canvas, {b.right() - pinnedW, b.y, pinnedW, b.h - barH});
}

void StripRow::paint(ui::Canvas& c) {
    const auto& t = c.theme();
    c.fillRect(bounds(), t.color("ground"));
    const ui::Rect bank = scrolled_->bounds();
    const float free = bank.w - scrolled_->content();
    if (free >= 122 && bank.h >= 100) {
        const float x = bank.right() - free / 2, y = bank.y + bank.h / 2;
        ui::drawIcon(c, ui::Icon::Plus, {x - 12, y - 30, 24, 24}, t.color("ink-faint"), 21);
        c.text({x - free / 2, y, free, 16}, "Double-click to", ui::Font::Ui, t.type("caption"),
               t.color("ink-faint"), ui::kCenter | ui::kMiddle);
        c.text({x - free / 2, y + 15, free, 16}, "add a channel", ui::Font::Ui, t.type("caption"),
               t.color("ink-faint"), ui::kCenter | ui::kMiddle);
    }
}

void StripRow::revealChild(const ui::Node& child, ui::Rect& field) {
    if (&child != scrolled_) return;
    const auto area = scrolledArea();
    const float before = scrolled_->scroll;
    if (field.x < area.x)
        scrollBy(field.x - area.x);
    else if (field.right() > area.right())
        scrollBy(field.right() - area.right());
    field.x += before - scrolled_->scroll;
}

bool StripRow::scrollBy(float dx) {
    const float limit = std::max(0.0f, scrolled_->content() - scrolled_->bounds().w);
    const float next = std::clamp(scrolled_->scroll + dx, 0.0f, limit);
    if (next == scrolled_->scroll) return false;
    scrolled_->scroll = next;
    relayout();
    invalidate();
    return true;
}

bool StripRow::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 && onDoubleClick &&
        !overStrip(e.pos)) {
        onDoubleClick();
        return true;
    }
    if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && onContextMenu &&
        !overStrip(e.pos)) {
        onContextMenu(e.pos);
        return true;
    }
    if (e.type != ui::PointerEvent::Type::Wheel) return false;
    if (e.wheelY && viewport_.bounds().h < bounds().h) return false;
    scrolled_->scroll = std::max(0.0f, scrolled_->scroll - (e.wheelY + e.wheelX) * 60);
    relayout();
    invalidate();
    return true;
}

bool StripRow::overStrip(ui::Point p) const {
    if (bar_->visible && bar_->bounds().contains(p)) return true;
    for (const StripGroup* g : {scrolled_, pinned_})
        for (const auto& c : g->children())
            if (c->visible && c->bounds().intersect(g->bounds()).contains(p)) return true;
    return false;
}

ColorStripe::ColorStripe(std::string id, std::string colour)
    : Node(std::move(id)), colour_(std::move(colour)) {
    layout.height = ui::SizeRule::fixed(kColourBar);
}

ChannelNumber::ChannelNumber(model::Id track, std::string color,
                             const std::function<std::size_t(model::Id)>& lookup)
    : Node("mixer.number." + track.str()),
      track_(track),
      color_(std::move(color)),
      lookup_(lookup) {
    layout.width = ui::SizeRule::fixed(23);
    layout.height = ui::SizeRule::fixed(18);
}

StripFrame::StripFrame(std::string id, const ui::ScrollView& viewport,
                       std::function<void(ui::Point)> menu)
    : Node(std::move(id)), viewport_(viewport), menu_(std::move(menu)) {
    interactive = true;
    layout.dir = ui::Layout::Dir::Column;
    layout.padding = ui::Insets{6, 0, 6, kFooter};
    layout.gap = kRowGap;
}

void StripFrame::arrange(const ui::Canvas& canvas, const ui::Rect& r) {
    // In a full-height tab on a small display keep the readouts and at
    // least one insert visible. Scale the travel of the gain controls.
    if (controls) {
        const float space = r.h - kStripChrome;
        layout.gap = space < 100 ? 2.f : kRowGap;
        // The divider ends one unit above the fader row. Give the scale and
        // meter the same clearance from it as from the readout below.
        if (meterPair) meterPair->layout.padding.top = layout.gap - 1;
        // At the end of a vertical scroll keep the I/O row clear of the
        // pinned name even when a horizontal scrollbar is present.
        const float hidden = std::max(0.f, viewport_.contentHeight() - viewport_.bounds().h);
        const float fromRouting = kColourBar + kNameH + kRoutingH + kStateH + kPositionH +
                                  kReadoutH + kFooter + 6 * layout.gap;
        const float travel = std::clamp(space - chainRows(1), 44.f, kFaderH);
        controls->layout.height =
            ui::SizeRule::fixed(std::min(travel, std::max(36.f, r.h - hidden - fromRouting)));
    }
    const float dy = std::min(viewport_.scroll(), r.h);
    body_->layout.gap = layout.gap;
    body_->scroll = dy;
    Node::arrange(canvas, {r.x, r.y + dy, r.w, r.h - dy});
    // The colour bar runs the strip's whole width, over the padding.
    if (!children().empty()) {
        ui::Node& bar = *children().front();
        bar.arrange(canvas, {r.x, bounds().y, r.w - 1, bar.bounds().h});
    }
}

void StripFrame::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const bool picked = selected && selected();
    const auto base = t.color(master ? "raised" : "panel");
    const auto tint = t.trackColor(color).value_or(t.color(master ? "accent" : "key-edge"));
    const auto face = picked ? base.toward(t.color("selection"), 0.67f) : base;
    c.fillRect(b, face);
    c.fillRect({b.x, b.y, b.w, kNameH + kColourBar + 2 * kRowGap}, face.toward(tint, 0.16f));
    if (controls) {
        const float y = controls->bounds().y - 2;
        c.fillRect({b.x, y, b.w, b.bottom() - y}, face.toward(t.color("ground"), 0.22f));
        c.fillRect({b.x + 5, y, b.w - 10, 1}, t.color("rule").withAlpha(0.65f));
    }
    if (values) {
        const auto readout = values->bounds();
        c.fillRound(readout, t.radius("s"), t.color("field"));
        c.fillRect({std::floor(readout.x + readout.w / 2), readout.y + 4, 1, readout.h - 8},
                   t.color("rule"));
    }
    if (picked) c.fillRect({b.x, b.bottom() - 2, b.w, 2}, t.color("accent"));
}

bool StripFrame::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 3) {
        if (select && !(selected && selected())) select(0);
        if (menu_) menu_(e.pos);
        return true;
    }
    // A plain press on a selected strip keeps the selection (a drag moves
    // all of it); a release without a drag selects it alone.
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && select) {
        deferSelect_ =
            selected && selected() && drag.notify && !(e.mods & (ui::kShift | ui::kCtrl));
        select(deferSelect_ ? views::kSelectKeep : e.mods);
    }
    if (e.type == ui::PointerEvent::Type::Cancel) {
        drag.cancel();
        return true;
    }
    if (!drag.notify) return e.type == ui::PointerEvent::Type::Down && e.button == 1 && select;
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1) {
        drag.press(e.pos);
        return true;
    }
    if (e.type == ui::PointerEvent::Type::Move && drag.down()) {
        const bool was = drag.dragging();
        const bool now = drag.move(e.pos);
        if (now && !was && root()) root()->focus(this);  // Escape cancels
        return now;
    }
    if (e.type == ui::PointerEvent::Type::Up && e.button == 1 && drag.down()) {
        const bool dragged = drag.release(e.pos);
        if (root() && root()->focused() == this) root()->focus(nullptr);
        if (std::exchange(deferSelect_, false) && !dragged && select) select(0);
        return true;
    }
    return false;
}

bool StripFrame::onKey(const ui::KeyEvent& e) {
    if (e.key == SDLK_ESCAPE && drag.cancel()) {
        if (root()) {
            root()->capture(nullptr);
            root()->focus(nullptr);
        }
        return true;
    }
    return false;
}

void DragGhost::paint(ui::Canvas& c) {
    const Mixer::DragView& d = *view_;
    if (!d.active) return;
    const ui::Theme& t = c.theme();
    const ui::Color accent = t.color("focus");
    if (d.kind == Mixer::DragView::Kind::Send) {
        // As the TCP's: the strip it would feed outlined, a wire from "out".
        if (d.drop == Mixer::DragView::Drop::Copy) {
            c.fillRect(d.marker, accent.withAlpha(0.2f));
            c.strokeRect(d.marker.inset(0.5f), accent, 1);
        }
        c.line({d.source.x + d.source.w / 2, d.source.y + d.source.h / 2}, d.pos, accent, 2);
        return;
    }
    c.fillRect(d.source, t.color("ground").withAlpha(0.45f));
    if (d.drop == Mixer::DragView::Drop::Reorder) {
        c.fillRect(d.marker, accent);
    } else if (d.drop == Mixer::DragView::Drop::Copy) {
        c.fillRect(d.marker, accent.withAlpha(0.18f));
        c.strokeRect(d.marker.inset(0.5f), accent, 2);
    }
    if (!d.label.empty()) {
        const float size = t.type("small");
        const float w = c.textWidth(d.label, ui::Font::UiBold, size) + 16;
        const ui::Rect chip{d.pos.x + 12, d.pos.y + 10, w, kSlotH + 2};
        c.fillRound(chip, t.radius("s"), t.color("raised"));
        c.strokeRound(chip, t.radius("s"), accent);
        c.text(chip, d.label, ui::Font::UiBold, size, t.color("ink"), ui::kCenter | ui::kMiddle);
    }
}

}  // namespace supple::gui::mixer_detail
