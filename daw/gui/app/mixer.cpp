// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer.h"

#include "supple/views/object_name.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>

#include <SDL3/SDL_keycode.h>

#include "pan_menu.h"
#include "panel_grip.h"
#include "panel_height.h"
#include "param_menu.h"
#include "rack_controls.h"
#include "rack_engine.h"
#include "strip_learn.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/control_names.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/modulation_words.h"
#include "supple/views/tcp_geometry.h"
#include "supple/views/track_layout.h"
#include "workspace.h"

namespace supple::gui {
namespace {

const cmd::Origin kOrigin{cmd::Origin::Type::Ui, "gui", {}};

// A console algorithm's project.set value ("console_zero") and menu name.
std::string consoleId(model::ConsoleAlgorithm a) {
    return model::consoleAlgorithmSchema().encode(a).asString();
}
std::string_view consoleName(model::ConsoleAlgorithm a) {
    switch (a) {
        case model::ConsoleAlgorithm::None:
            return "None";
        case model::ConsoleAlgorithm::Console9:
            return "Console 9";
        case model::ConsoleAlgorithm::Original:
            return "Original";
        case model::ConsoleAlgorithm::SinAsin:
            return "Sin / Asin";
        case model::ConsoleAlgorithm::Console6:
            return "Console 6";
        case model::ConsoleAlgorithm::Console7:
            return "Console 7";
        case model::ConsoleAlgorithm::BShifty:
            return "BShifty";
        case model::ConsoleAlgorithm::ConsoleZero:
            return "Console Zero";
    }
    return "Console 9";
}
// Let a small set of strips share the available width. Once a mix
// grows dense, the channel bank scrolls and the masters stay fixed.
constexpr float kStripW = 104, kStripMax = 116, kStripGap = 2;
constexpr float kSlotH = 20, kSlotGap = 2;
constexpr float kGripH = 5, kHeaderH = 40, kFaderH = 146;
constexpr float kRoutingH = 20, kStateH = views::TcpRowGeometry::kCellHeight, kCellGap = 2;
constexpr float kColourBar = 3, kNameH = 22, kFxRowH = 20, kPositionH = 36, kReadoutH = 20;
constexpr float kRowGap = 4, kFooter = 6;
constexpr float kStripChrome = kColourBar + kNameH + kFxRowH + kRoutingH + kStateH + kPositionH +
                               kReadoutH + 8 * kRowGap + kFooter;
constexpr float kSendH = 18;
constexpr float kDragThreshold = 4;

// fx.move's index (among the chain without the plug-in) for dropping the
// plug-in at `from` into the gap before slot `gap`; nullopt when it stays.
std::optional<std::size_t> chainMoveIndex(std::size_t from, std::size_t gap) {
    const std::size_t index = gap > from ? gap - 1 : gap;
    if (index == from) return std::nullopt;
    return index;
}

constexpr float chainRows(int n) { return n <= 0 ? 0 : n * kSlotH + (n - 1) * kSlotGap; }
constexpr float panelHeight(int slots) {
    return kGripH + kHeaderH + kStripChrome + kFaderH + chainRows(slots);
}
constexpr int kDefaultSlots = 5, kMinSlots = 2;

std::string sendText(const model::Session& session, const model::Route& route) {
    std::string to = "?";
    if (route.to.track && session.tracks.find(*route.to.track))
        to = model::trackLabel(session, *route.to.track);
    if (route.to.fx) to = views::objectName(session, *route.to.fx) + " key";
    return "→ " + to + " " + ui::Fader::dbText(route.volumeDb);
}

// A left-button press that becomes a drag once it moves a few pixels; a press
// that never does stays a click for the node (nothing is reported then).
class DragTracker {
  public:
    using Phase = Mixer::DragPhase;
    std::function<void(Phase, ui::Point)> notify;
    unsigned mods = 0;  // the latest pointer event's modifiers
    bool down() const { return down_; }
    bool dragging() const { return dragging_; }
    void press(ui::Point p) {
        down_ = true;
        dragging_ = false;
        origin_ = p;
    }
    // A move: true while a drag is under way.
    bool move(ui::Point p) {
        if (!down_) return false;
        if (!dragging_) {
            if (std::hypot(p.x - origin_.x, p.y - origin_.y) < kDragThreshold) return false;
            dragging_ = true;
            if (notify) notify(Phase::Begin, p);
        }
        if (notify) notify(Phase::Move, p);
        return true;
    }
    // A release: true when it ended a drag (so it is not a click).
    bool release(ui::Point p) {
        const bool was = dragging_;
        down_ = dragging_ = false;
        if (was && notify) notify(Phase::End, p);
        return was;
    }
    bool cancel() {
        const bool was = dragging_;
        down_ = dragging_ = false;
        if (was && notify) notify(Phase::Cancel, {});
        return was;
    }

  private:
    bool down_ = false, dragging_ = false;
    ui::Point origin_;
};

// A button that can also be dragged: a press that moves becomes a drag (no
// click then); one that does not stays a click.
class DragButton : public ui::Button {
  public:
    using Button::Button;
    DragTracker drag;
    bool onPointer(const ui::PointerEvent& e) override {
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
    bool onKey(const ui::KeyEvent& e) override {
        if (e.key == SDLK_ESCAPE && drag.cancel()) {
            Button::onPointer({ui::PointerEvent::Type::Up, {-1e6f, -1e6f}, 1, 1, 0});
            if (root()) root()->capture(nullptr);
            return true;
        }
        return Button::onKey(e);
    }
};

// A plug-in in a strip's chain: a click opens its editor (a button), a drag
// reorders it within the chain or copies it onto another strip (with Ctrl,
// the whole chain), a right-click opens its own menu.
class FxSlot : public DragButton {
  public:
    FxSlot(std::string id, std::string text, std::function<void()> click, std::size_t at)
        : DragButton(std::move(id), std::move(text), std::move(click)), chainIndex(at) {}
    const std::size_t chainIndex;         // its place in the track's chain
    std::function<void()> remove;         // Alt+click
    std::function<void(ui::Point)> menu;  // a right-click (not the track's menu)
    // Disabled and failed take precedence over offline and bypassed. Both
    // keep the slot's solid outline and dim the name, with a bar inside the
    // left edge, amber for disabled and red for failed.
    enum class State { On, Bypassed, Offline, Disabled, Failed };
    State state = State::On;
    // A parameter of it is modulated (ADR-0096): views::kModMark at its right
    // in `signal-cv`, the name centred in the room left of it.
    bool modulated = false;
    bool modulationOn = true;  // false: every route is off, the mark dimmed
    std::string valueText() const override {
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
    void paint(ui::Canvas& c) override {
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
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && (e.mods & ui::kAlt) &&
            remove) {
            remove();  // the press goes no further: no click, no drag
            return true;
        }
        if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && menu) {
            menu(e.pos);
            return true;
        }
        return DragButton::onPointer(e);
    }
};

// A strip's name: a double-click edits it in place; Enter or a click anywhere
// else keeps the edit, Escape drops it. A single press goes on to the strip.
class NameEdit : public ui::Node {
  public:
    NameEdit(const std::string& tid, const std::string& name,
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
    ui::Label* label() const { return label_; }
    bool editing() const { return editing_; }
    void start() {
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
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override {
        setBounds(r);
        label_->arrange(canvas, r);
        field_->arrange(canvas, {r.x, r.y - 1, r.w, r.h + 2});
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1 || e.clicks < 2 || editing_)
            return false;
        start();
        return true;
    }

  private:
    void finish(const std::string& text, bool keep) {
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
    ui::Label* label_ = nullptr;
    ui::TextField* field_ = nullptr;
    std::function<void(const std::string&)> commit_;
    bool editing_ = false;
};

// A rack that feeds a channel, above its plug-ins (signal order): its name on
// a rack module's face, and a faint "rack". A modulator rack (one homed on the
// strip's track that holds a Mod Out, ADR-0096) is a mod slot: the same face
// with "mod" in signal-cv, the colour modulation has everywhere. A click opens
// the rack window on it (a double-click's second press does nothing more); a
// right-click is the strip's.
class RackSlot : public ui::Button {
  public:
    RackSlot(std::string id, std::string name, std::function<void()> click, bool mod = false)
        : Button(std::move(id), name, std::move(click)), name_(std::move(name)), mod_(mod) {}
    bool mod() const { return mod_; }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.button == 1 && e.clicks >= 2 &&
            (e.type == ui::PointerEvent::Type::Down || e.type == ui::PointerEvent::Type::Up))
            return true;
        return Button::onPointer(e);
    }
    void paint(ui::Canvas& c) override {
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

  private:
    std::string name_;
    bool mod_ = false;
};

// The dB marks of a strip's meter, beside it: 0, then how far under it.
class MeterScale : public ui::Node {
  public:
    // The levels it labels, in dB below full scale. Each has a tick that ends
    // at the scale's right edge, where the meter starts, and the meter draws
    // the same levels as lines across its bars (ui::Meter::setMarks).
    static std::vector<float> marks() { return {0, -12, -24, -36, -48}; }
    static constexpr float kTick = 4, kWidth = 24;
    explicit MeterScale(std::string id) : Node(std::move(id)) {
        layout.width = ui::SizeRule::fixed(kWidth);
        layout.height = ui::SizeRule::fraction();
    }
    void paint(ui::Canvas& c) override {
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
};

// The highest peak a strip's meter has shown, in dB, under the meter: empty
// until there is one, in the clip colour over 0 dB. A click clears it, as a
// click on the meter does.
class PeakReadout : public ui::Node {
  public:
    PeakReadout(std::string id, ui::Meter& meter) : Node(std::move(id), ui::Role::Label) {
        interactive = true;
        meter_ = &meter;
        meter.onPeak = [this] { invalidate(); };
    }
    std::string valueText() const override {
        const float db = meter_->maxPeakDb();
        if (db <= ui::Meter::kNoPeak) return {};
        char buf[24];
        std::snprintf(buf, sizeof buf, "%+.1f", static_cast<double>(db));
        return buf;
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const auto peak = valueText();
        c.text(bounds(), peak.empty() ? "—" : peak, ui::Font::Mono, t.type("caption"),
               t.color(meter_->maxPeakDb() > 0 ? "meter-clip" : "ink-quiet"),
               ui::kCenter | ui::kMiddle);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1) return false;
        meter_->clearPeak();
        return true;
    }

  private:
    ui::Meter* meter_;
};

// A strip's plug-ins, one per row, scrolled by the wheel or a bar when the
// chain is longer than the room the panel gives it.
class FxList : public ui::Node {
  public:
    explicit FxList(std::string id) : Node(std::move(id)) {
        clipsChildren = true;
        interactive = true;  // its empty part takes a double-click
        layout.height = ui::SizeRule::fraction();
        auto bar =
            std::make_unique<ui::ScrollBar>(this->id() + ".bar", ui::ScrollBar::Axis::Vertical);
        bar_ = bar.get();
        bar_->onScroll = [this](float v) {
            scroll_ = v;
            relayout();
            invalidate();
        };
        add(std::move(bar));
    }
    FxSlot& addSlot(std::unique_ptr<FxSlot> slot) {
        FxSlot& ref = *slot;
        slots_.push_back(&ref);
        add(std::move(slot));
        return ref;
    }
    // A rack that feeds the strip: above the plug-ins, in route order.
    RackSlot& addRack(std::unique_ptr<RackSlot> slot) {
        RackSlot& ref = *slot;
        racks_.push_back(&ref);
        add(std::move(slot));
        return ref;
    }
    const std::vector<FxSlot*>& slots() const { return slots_; }
    const std::vector<RackSlot*>& racks() const { return racks_; }
    float content() const { return chainRows(static_cast<int>(racks_.size() + slots_.size())); }
    // Where the list is scrolled to; a rebuilt strip's list takes the old
    // one's place (arrange clamps it to the new content).
    float scroll() const { return scroll_; }
    void setScroll(float v) { scroll_ = v; }
    // A scroll by `dy` units (the edge scroll): true when the list moved.
    bool scrollBy(float dy) {
        const float limit = std::max(0.0f, content() - bounds().h);
        const float next = std::clamp(scroll_ + dy, 0.0f, limit);
        if (next == scroll_) return false;
        scroll_ = next;
        relayout();
        invalidate();
        return true;
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override {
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
    void paint(ui::Canvas& c) override {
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
    std::function<void()> onDoubleClick;  // on the list's empty part: add a plug-in
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 &&
            onDoubleClick &&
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

  private:
    std::vector<RackSlot*> racks_;
    std::vector<FxSlot*> slots_;
    ui::ScrollBar* bar_ = nullptr;
    float scroll_ = 0;
};

// A send under a strip's plug-ins: a click opens the routing matrix, Alt+click
// deletes it, a right-click opens its menu (Delete). Its text brightens under
// the pointer, to show it can be clicked.
class SendRow : public ui::Button {
  public:
    SendRow(std::string id, std::string text, bool muted, std::function<void()> click)
        : Button(std::move(id), std::move(text), std::move(click)), muted_(muted) {}
    std::function<void()> remove;         // Alt+click
    std::function<void(ui::Point)> menu;  // a right-click (not the track's menu)
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && (e.mods & ui::kAlt) &&
            remove) {
            remove();
            return true;
        }
        if (e.type == ui::PointerEvent::Type::Down && e.button == 3 && menu) {
            menu(e.pos);
            return true;
        }
        return Button::onPointer(e);
    }
    // The text's colour: quiet (faint when muted), a third of the way to the
    // full ink while hovered or pressed.
    ui::Color ink(const ui::Theme& t) const {
        const ui::Color base = t.color(muted_ ? "ink-faint" : "ink-quiet");
        if (!hovered() && !pressed()) return base;
        const ui::Color full = t.color(muted_ ? "ink-quiet" : "ink");
        const auto mix = [](float a, float b) { return a + (b - a) * 0.4f; };
        return {mix(base.r, full.r), mix(base.g, full.g), mix(base.b, full.b), base.a};
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const auto b = bounds();
        const auto tint = t.color(muted_ ? "ink-faint" : "midi-send");
        c.fillRound(b.inset(1), t.radius("s"),
                    tint.withAlpha(pressed() || hovered() ? 0.24f : 0.11f));
        c.text({b.x + 6, b.y, b.w - 12, b.h}, valueText(), ui::Font::Ui, t.type("caption"), ink(t),
               ui::kLeft | ui::kMiddle);
    }

  private:
    bool muted_ = false;
};

// A strip's sends, one per row, up to two in view; more scroll by the wheel or
// a bar.
class SendList : public ui::Node {
  public:
    static constexpr int kShown = 2;
    explicit SendList(std::string id) : Node(std::move(id)) {
        clipsChildren = true;
        interactive = true;  // the wheel scrolls it
        auto bar =
            std::make_unique<ui::ScrollBar>(this->id() + ".bar", ui::ScrollBar::Axis::Vertical);
        bar_ = bar.get();
        bar_->onScroll = [this](float v) {
            scroll_ = v;
            relayout();
            invalidate();
        };
        add(std::move(bar));
    }
    SendRow& addRow(std::unique_ptr<SendRow> row) {
        SendRow& ref = *row;
        rows_.push_back(&ref);
        add(std::move(row));
        const auto n = static_cast<float>(std::min<std::size_t>(rows_.size(), kShown));
        layout.height = ui::SizeRule::fixed(n * kSendH);
        return ref;
    }
    const std::vector<SendRow*>& rows() const { return rows_; }
    float content() const { return static_cast<float>(rows_.size()) * kSendH; }
    float scroll() const { return scroll_; }
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override {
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
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Wheel || content() <= bounds().h + 0.5f) return false;
        scroll_ = std::clamp(scroll_ - e.wheelY * kSendH, 0.0f, content() - bounds().h);
        relayout();
        invalidate();
        return true;
    }

  private:
    std::vector<SendRow*> rows_;
    ui::ScrollBar* bar_ = nullptr;
    float scroll_ = 0;
};

// A run of strips side by side from `scroll` on (the scrolled ones clip).
class StripGroup : public ui::Node {
  public:
    explicit StripGroup(std::string id, bool clip) : Node(std::move(id)) { clipsChildren = clip; }
    float scroll = 0, width = kStripW;
    int count() const {
        return static_cast<int>(std::count_if(children().begin(), children().end(),
                                              [](const auto& child) { return child->visible; }));
    }
    float content() const { return static_cast<float>(count()) * (width + kStripGap); }
    void revealChild(const ui::Node& strip, ui::Rect& field) override {
        if (strip.bounds().w <= bounds().w) {
            field.x = strip.bounds().x;
            field.w = strip.bounds().w;
        }
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override {
        setBounds(b);
        float x = b.x - scroll;
        for (const auto& c : children()) {
            if (!c->visible) continue;
            c->arrange(canvas, {x, b.y, width, b.h});
            x += width + kStripGap;
        }
    }
};

// Strips side by side, scrolled horizontally (wheel or the bar); the masters
// stay pinned to the right edge.
class StripRow : public ui::Node {
  public:
    explicit StripRow(ui::ScrollView& viewport) : Node("mixer.strips"), viewport_(viewport) {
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
    void clear() {
        for (StripGroup* g : {scrolled_, pinned_}) {
            std::vector<ui::Node*> old;
            for (const auto& c : g->children()) old.push_back(c.get());
            for (ui::Node* n : old) (void)g->remove(n);
        }
    }
    void addStrip(std::unique_ptr<ui::Node> strip, bool pinned) {
        (pinned ? pinned_ : scrolled_)->add(std::move(strip));
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override {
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
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        c.fillRect(bounds(), t.color("ground"));
        const ui::Rect bank = scrolled_->bounds();
        const float free = bank.w - scrolled_->content();
        if (free >= 122 && bank.h >= 100) {
            const float x = bank.right() - free / 2, y = bank.y + bank.h / 2;
            ui::drawIcon(c, ui::Icon::Plus, {x - 12, y - 30, 24, 24}, t.color("ink-faint"), 21);
            c.text({x - free / 2, y, free, 16}, "Double-click to", ui::Font::Ui, t.type("caption"),
                   t.color("ink-faint"), ui::kCenter | ui::kMiddle);
            c.text({x - free / 2, y + 15, free, 16}, "add a channel", ui::Font::Ui,
                   t.type("caption"), t.color("ink-faint"), ui::kCenter | ui::kMiddle);
        }
    }
    // The part of the row that scrolls (the masters at its right do not),
    // and a scroll by `dx` units: true when the strips moved.
    ui::Rect scrolledArea() const { return scrolled_->bounds().intersect(viewport_.bounds()); }
    ui::Rect pinnedArea() const { return pinned_->bounds().intersect(viewport_.bounds()); }
    ui::Rect visibleStrip(const ui::Node& strip) const {
        return strip.bounds().intersect(strip.parent() == pinned_ ? pinnedArea() : scrolledArea());
    }
    ui::Rect visibleArea() const { return bounds().intersect(viewport_.bounds()); }
    const ui::ScrollView& viewport() const { return viewport_; }
    void revealChild(const ui::Node& child, ui::Rect& field) override {
        if (&child != scrolled_) return;
        const auto area = scrolledArea();
        const float before = scrolled_->scroll;
        if (field.x < area.x)
            scrollBy(field.x - area.x);
        else if (field.right() > area.right())
            scrollBy(field.right() - area.right());
        field.x += before - scrolled_->scroll;
    }
    bool scrollBy(float dx) {
        const float limit = std::max(0.0f, scrolled_->content() - scrolled_->bounds().w);
        const float next = std::clamp(scrolled_->scroll + dx, 0.0f, limit);
        if (next == scrolled_->scroll) return false;
        scrolled_->scroll = next;
        relayout();
        invalidate();
        return true;
    }
    std::function<void()> onDoubleClick;           // on the row's empty space
    std::function<void(ui::Point)> onContextMenu;  // a right-click there
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 &&
            onDoubleClick && !overStrip(e.pos)) {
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

  private:
    void relayout() {
        if (ui::Root* r = root()) r->relayout();
    }
    // A strip (as far as its group shows it) or the scroll bar is under `p`.
    bool overStrip(ui::Point p) const {
        if (bar_->visible && bar_->bounds().contains(p)) return true;
        for (const StripGroup* g : {scrolled_, pinned_})
            for (const auto& c : g->children())
                if (c->visible && c->bounds().intersect(g->bounds()).contains(p)) return true;
        return false;
    }
    ui::ScrollView& viewport_;
    StripGroup* scrolled_ = nullptr;
    StripGroup* pinned_ = nullptr;
    ui::ScrollBar* bar_ = nullptr;
};

// The track's colour, as a stripe under the strip's name (nothing when none).
class ColorStripe : public ui::Node {
  public:
    ColorStripe(std::string id, std::string colour)
        : Node(std::move(id)), colour_(std::move(colour)) {
        layout.height = ui::SizeRule::fixed(kColourBar);
    }
    void paint(ui::Canvas& c) override {
        if (const auto colour = c.theme().trackColor(colour_)) c.fillRect(bounds(), *colour);
    }

  private:
    std::string colour_;
};

class ChannelNumber : public ui::Node {
  public:
    ChannelNumber(model::Id track, std::string color,
                  const std::function<std::size_t(model::Id)>& lookup)
        : Node("mixer.number." + track.str()),
          track_(track),
          color_(std::move(color)),
          lookup_(lookup) {
        layout.width = ui::SizeRule::fixed(23);
        layout.height = ui::SizeRule::fixed(18);
    }
    void paint(ui::Canvas& c) override {
        const auto tint = c.theme().trackColor(color_).value_or(c.theme().color("channel"));
        ui::drawTrackNumber(c, bounds(), lookup_(track_), tint);
    }

  private:
    model::Id track_;
    std::string color_;
    std::function<std::size_t(model::Id)> lookup_;
};

// A frozen channel's mark: a snowflake before the strip's name, as in the
// track panel.
class FrozenMark : public ui::Node {
  public:
    explicit FrozenMark(std::string id) : Node(std::move(id)) {
        layout.width = ui::SizeRule::fixed(13);
        layout.height = ui::SizeRule::fixed(14);
    }
    void paint(ui::Canvas& c) override {
        const ui::Rect b = bounds();
        ui::drawSnowflake(c, {b.x + 6, b.y + b.h / 2}, 6.0f, c.theme().color("ink"));
    }
};

// A hairline that takes the room between two things in a row.
class RuleLine : public ui::Node {
  public:
    explicit RuleLine(std::string id) : Node(std::move(id)) {
        layout.width = ui::SizeRule::fraction();
        layout.height = ui::SizeRule::fixed(1);
    }
    void paint(ui::Canvas& c) override { c.fillRect(bounds(), c.theme().color("rule")); }
};

// A buss's or master's mark before its name (ui::drawTrackGlyph); a channel
// has none.
class TypeMark : public ui::Node {
  public:
    TypeMark(std::string id, ui::TrackGlyph glyph) : Node(std::move(id)), glyph_(glyph) {
        layout.width = ui::SizeRule::fixed(13);
        layout.height = ui::SizeRule::fixed(14);
    }
    void paint(ui::Canvas& c) override {
        const ui::Rect b = bounds();
        ui::drawTrackGlyph(c, {b.x, b.y, 10, b.h}, glyph_, c.theme().color("ink-quiet"));
    }
    std::string valueText() const override {
        return glyph_ == ui::TrackGlyph::Buss ? "buss" : "master";
    }

  private:
    ui::TrackGlyph glyph_;
};

// A strip's background; a right-click anywhere on it opens the track menu,
// and a drag from a part no control uses moves the strip among its siblings.
// Its first child is the colour bar across its top (the track's own colour:
// the type is a mark before the name, not a colour).
class StripFrame : public ui::Node {
    // The bank shares one scrollbar. Clip each strip below its actual name
    // control so it stays usable for selection, renaming and reordering.
    class Body final : public ui::Node {
      public:
        explicit Body(std::string key) : Node(std::move(key)) {
            layout.dir = ui::Layout::Dir::Column;
        }
        float scroll = 0;
        void arrange(const ui::Canvas& c, const ui::Rect& b) override {
            Node::arrange(c, {b.x, b.y - scroll, b.w, b.h + scroll});
            clipsChildren = scroll > 0;
            setBounds(b);
        }
        void revealChild(const ui::Node&, ui::Rect& field) override {
            const float header = bounds().y - parent()->bounds().y;
            field.y -= header;
            field.h += header;
        }
    };

  public:
    StripFrame(std::string id, const ui::ScrollView& viewport, std::function<void(ui::Point)> menu)
        : Node(std::move(id)), viewport_(viewport), menu_(std::move(menu)) {
        interactive = true;
        layout.dir = ui::Layout::Dir::Column;
        layout.padding = ui::Insets{6, 0, 6, kFooter};
        layout.gap = kRowGap;
    }
    ui::Node& addBody() {
        body_ = &emplace<Body>(id() + ".body");
        return *body_;
    }
    bool overBody(ui::Point p) const { return body_->bounds().contains(p); }
    bool master = false;
    std::string color;
    ui::Node* controls = nullptr;
    ui::Node* meterPair = nullptr;
    ui::Node* values = nullptr;
    DragTracker drag;  // notify unset: this strip cannot be dragged
    // The track selection the TCP shares (gui.md §4.2): a press on the strip's
    // empty part selects (Ctrl toggles, Shift extends); a right-click keeps a
    // selection the strip is part of.
    std::function<void(unsigned mods)> select;
    std::function<bool()> selected;
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override {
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
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const ui::Rect b = bounds();
        const bool picked = selected && selected();
        const auto base = t.color(master ? "raised" : "panel");
        const auto stripe = t.trackColor(color);
        const auto tint = stripe.value_or(t.color(master ? "accent" : "key-edge"));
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
        // Paint the track colour before selection so the right edge reaches the top.
        if (stripe) c.fillRect(children().front()->bounds(), *stripe);
        if (picked) {
            c.fillRect({b.right() - 2, b.y, 2, b.h}, t.color("accent"));
            c.fillRect({b.x, b.bottom() - 2, b.w, 2}, t.color("accent"));
        }
        if (master) c.fillRect({b.x, b.y, 1, b.h}, t.color("accent").withAlpha(0.55f));
    }
    bool onPointer(const ui::PointerEvent& e) override {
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
    bool onKey(const ui::KeyEvent& e) override {
        if (e.key == SDLK_ESCAPE && drag.cancel()) {
            if (root()) {
                root()->capture(nullptr);
                root()->focus(nullptr);
            }
            return true;
        }
        return false;
    }

  private:
    const ui::ScrollView& viewport_;
    Body* body_ = nullptr;
    std::function<void(ui::Point)> menu_;
    bool deferSelect_ = false;
};

// The drag's feedback, over everything: the dragged strip dimmed, an insertion
// bar where it would land, or the strip a plug-in would be copied onto; a plug-in
// drag carries a chip with its name.
class DragGhost : public ui::Node {
  public:
    explicit DragGhost(std::shared_ptr<const Mixer::DragView> view)
        : Node("mixer.drag"), view_(std::move(view)) {}
    void arrange(const ui::Canvas&, const ui::Rect&) override {
        if (parent()) setBounds(parent()->bounds());
    }
    void paint(ui::Canvas& c) override {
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
            c.text(chip, d.label, ui::Font::UiBold, size, t.color("ink"),
                   ui::kCenter | ui::kMiddle);
        }
    }

  private:
    std::shared_ptr<const Mixer::DragView> view_;
};

}  // namespace

Mixer::Mixer(ui::Root& root, AppActions& actions, cmd::Dispatcher& dispatcher,
             engine::EngineApp& app, MeterFeed& meters)
    : root_(root),
      actions_(actions),
      dispatcher_(dispatcher),
      app_(app),
      meters_(meters),
      selectionEdit_(dispatcher, app, actions.ui()),
      trackMenu_{root,
                 dispatcher,
                 app,
                 [this](const std::string& e) {
                     if (actions_.onError) actions_.onError(e);
                 },
                 [this] { return actions_.ui().selectedTracks; },
                 [this](std::vector<std::string> tracks) {
                     if (!tracks.empty()) actions_.ui().trackAnchor = tracks.front();
                     actions_.ui().selectedTracks = std::move(tracks);
                 },
                 [this](const char* id, const model::Id& track) {
                     const actions::Action* a = actions_.registry().find(id);
                     if (!a) return;
                     auto args = json::Value::object({{"track", track.str()}});
                     if (auto r = actions_.run(*a, args); !r && actions_.onError)
                         actions_.onError(r.error().message);
                 },
                 [this](const std::string& note) {
                     if (actions_.onNotice) actions_.onNotice(note);
                 }} {
    actions_.addUi("ui.mixer", "View: mixer", [this] { toggle(); });
    // Checked in View while shown; the track panel header's Mixer toggle reads it too.
    actions_.setChecked("ui.mixer", [this](const actions::Context&) { return visible(); });
}

Mixer::~Mixer() {
    ghost_.reset();
    for (const Strip& s : strips_) meters_.detach(s.meter);
}

float Mixer::defaultHeight() { return panelHeight(kDefaultSlots); }

float Mixer::maxHeight() const { return maxPanelHeight(panel_, panelHeight(kMinSlots)); }

void Mixer::setHeight(float height) {
    height_ = std::clamp(height, panelHeight(kMinSlots), 4000.0f);
    applyHeight();
}

json::Value Mixer::saveLayout() const {
    return json::Value::object({{"height", static_cast<double>(height_)}});
}

void Mixer::loadLayout(const json::Value& v) {
    if (const json::Value* h = v.find("height"); h && h->isNumber() && std::isfinite(h->asDouble()))
        setHeight(static_cast<float>(h->asDouble()));
}

// The height shown: the one asked for, within what the window gives now.
void Mixer::applyHeight() {
    const float shown = std::min(height_, maxHeight());
    if (!panel_ || shown == shown_) return;
    shown_ = shown;
    panel_->layout.height = ui::SizeRule::fixed(shown_);
    root_.relayout();
    root_.damageAll();
}

void Mixer::showSelection() {
    shownSelection_ = actions_.ui().selectedTracks;
    for (const Strip& st : strips_) st.node->invalidate();
}

void Mixer::run(std::string_view action, json::Value args) {
    const actions::Action* a = actions_.registry().find(action);
    if (!a) return;
    if (auto r = actions_.run(*a, args); !r && actions_.onError)
        actions_.onError(r.error().message);
}

std::unique_ptr<ui::Node> Mixer::build() {
    auto panel = std::make_unique<ui::Node>("mixer");
    panel_ = panel.get();
    panel->layout.dir = ui::Layout::Dir::Column;
    shown_ = height_;
    panel->layout.height = ui::SizeRule::fixed(shown_);
    panel->layout.minHeight = panelHeight(kMinSlots);
    panel->visible = false;
    auto& grip = panel->emplace<PanelGrip>("mixer.grip", kGripH);
    grip.height = [this] { return panel_->bounds().h; };
    grip.resize = [this](float h) { setHeight(std::min(h, maxHeight())); };
    grip.reset = [this] { setHeight(defaultHeight()); };
    auto& header = panel->emplace<ui::PanelBar>("mixer.header", kHeaderH);
    header.showFrom(header.emplace<ui::Heading>("mixer.title", ui::Icon::Mixer, "Mixer"), 398);
    // The project's console summing (ADR-0106): the encode every strip ends
    // with and the decode every buss and master starts with, each a menu of
    // the eight algorithms.
    std::vector<ui::Choice> consoles;
    for (unsigned i = 0; i < model::kConsoleAlgorithms; ++i) {
        const auto a = static_cast<model::ConsoleAlgorithm>(i);
        consoles.push_back({consoleId(a), std::string(consoleName(a))});
    }
    const auto console = [&](const char* id, const char* caption, const char* field) {
        header.showFrom(header.emplace<ui::Label>(std::string(id) + ".label", caption, ui::Font::Ui,
                                                  "caption", "ink-quiet"),
                        484);
        auto& pick = header.emplace<ui::Dropdown>(id, consoles,
                                                  consoleId(model::ConsoleAlgorithm::Console9));
        pick.layout.height = ui::SizeRule::fixed(26);
        pick.layout.width = ui::SizeRule::fixed(118);
        pick.hint = {std::string("Console ") + caption, {}};
        pick.onChange = [this, field](const std::string& value) { setConsole(field, value); };
        return &pick;
    };
    consoleEncode_ = console("mixer.console.encode", "Encode", "console_encode");
    consoleDecode_ = console("mixer.console.decode", "Decode", "console_decode");
    auto& note = header.emplace<ui::Label>("mixer.console.note", "Airwindows console summing",
                                           ui::Font::Ui, "caption", "ink-faint");
    header.showFrom(note, 724);
    header.emplace<ui::Node>("mixer.header.spring").layout.width = ui::SizeRule::fraction();
    auto& add =
        header.emplace<ui::Button>("mixer.add", "Add channel", [this] { addStrip("channel"); });
    add.icon = ui::Icon::Plus;
    add.quiet = true;
    header.showFrom(add, 610);
    auto& close = header.emplace<ui::Button>("mixer.close", "Close", [this] { setVisible(false); });
    close.quiet = close.iconOnly = true;
    close.icon = ui::Icon::Close;
    close.hint = {"Close mixer", "ui.mixer"};
    auto& viewport = panel->emplace<ui::ScrollView>("mixer.viewport");
    viewport.reserveScrollbar = false;
    viewport.stickToEnd = true;
    auto row = std::make_unique<StripRow>(viewport);
    row->onDoubleClick = [this] { addStrip("channel"); };
    // A right-click on the empty space: the TCP's "+ track" menu.
    row->onContextMenu = [this](ui::Point p) {
        std::vector<ui::MenuItem> items;
        for (const char* type : {"Channel", "Buss", "Master"}) {
            std::string lower(type);
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            items.push_back({type, {}, [this, lower] { addStrip(lower); }, true, false, false});
        }
        root_.openPopup(
            ui::makeMenu("mixer.addmenu", std::move(items), [this] { root_.closePopup(); }),
            {p.x, p.y, 1, 1});
    };
    row_ = &viewport.content().add(std::move(row));
    return panel;
}

bool Mixer::editing(const std::string& control) {
    if (projectGeneration_ != app_.projectGeneration()) return false;
    edited_.insert(control);
    return true;
}

void Mixer::setConsole(const char* field, const std::string& algorithm) {
    if (!editing(field)) return;
    json::Value args = json::Value::object();
    args[field] = algorithm;
    if (auto r = dispatcher_.execute({"project.set", std::move(args), kOrigin});
        !r && actions_.onError)
        actions_.onError("Console: " + r.error().message);
    // The project's choices (a refused one shows the project's again).
    const model::Project& p = *app_.head().project;
    consoleEncode_->setValue(consoleId(p.consoleEncode));
    consoleDecode_->setValue(consoleId(p.consoleDecode));
}

void Mixer::addStrip(const std::string& type) {
    if (onAddStrip) {
        onAddStrip(type);
        return;
    }
    auto args = json::Value::object({{"type", type}});
    if (auto r = dispatcher_.execute({"track.add", std::move(args), kOrigin});
        !r && actions_.onError)
        actions_.onError(r.error().message);
}

void Mixer::toggle() { setVisible(!visible()); }

bool Mixer::visible() const { return panel_ && panel_->visible; }

void Mixer::setVisible(bool visible) {
    if (!panel_ || panel_->visible == visible) return;
    panel_->visible = visible;
    if (visible) {
        revealDock(*panel_);
        follow();
    } else {
        root_.releaseWithin(panel_);
        displayed_.reset();
    }
    root_.relayout();
    root_.damageAll();
}

// Only fields used to construct the strip tree require a rebuild. Shared
// collections and untouched entries compare by identity, including on undo.
static bool sameStripLayout(const model::Session& a, const model::Session& b) {
    if (a.project->masters != b.project->masters || !a.racks.sameStorage(b.racks)) return false;
    if (!entriesMatch(a.tracks, b.tracks, [](model::Id, const auto& x, const auto& y) {
            return x.type == y.type && x.name == y.name && x.color == y.color &&
                   x.freeze.has_value() == y.freeze.has_value() && x.chain == y.chain &&
                   x.inputChain == y.inputChain && x.children == y.children &&
                   x.folderCompact == y.folderCompact;
        }))
        return false;
    if (!entriesMatch(a.fx, b.fx, [](model::Id, const auto& x, const auto& y) {
            return x.offline == y.offline && x.bypass == y.bypass && x.label == y.label &&
                   x.plugin == y.plugin;
        }))
        return false;
    if (!entriesMatch(a.modules, b.modules, [](model::Id, const auto& x, const auto& y) {
            return x.rack == y.rack && x.type == y.type;
        }))
        return false;
    if (!entriesMatch(a.modulations, b.modulations, [](model::Id, const auto& x, const auto& y) {
            return x.target == y.target && x.enabled == y.enabled;
        }))
        return false;
    if (!entriesMatch(a.routes, b.routes, [](model::Id, const auto& x, const auto& y) {
            return x.from == y.from && x.to == y.to && x.mute == y.mute;
        }))
        return false;
    return entriesMatch(a.groups, b.groups, [](model::Id, const auto& x, const auto& y) {
        return x.name == y.name && x.color == y.color && x.active == y.active &&
               x.vca.has_value() == y.vca.has_value() && x.members == y.members &&
               x.links == y.links;
    });
}

Result<json::Value> Mixer::set(const std::string& track, const char* field, json::Value value,
                               const std::string& gesture, bool bypassGroups) {
    if (!editing(track))
        return Error("gui.mixer.stale", "the project changed; edit the control again", "/track",
                     "wait for the mixer to refresh");
    auto args = json::Value::object({{"track", track}, {"bypass_groups", bypassGroups}});
    args[field] = std::move(value);
    auto r = selectionEdit_.set(std::move(args), gesture);
    if (!r && actions_.onError) actions_.onError(std::string("mixer: ") + r.error().message);
    return r;
}

void Mixer::rebuild(bool keepLists) {
    endDrag(false);  // the nodes it points at are about to go
    // A strip's plug-in list stays where it is scrolled to (a plug-in dropped
    // at the end of a long chain is still in view after it); a new project's
    // lists start at their tops.
    std::vector<std::pair<std::string, float>> listScroll;
    if (keepLists)
        for (const Strip& st : strips_)
            if (auto* list = dynamic_cast<FxList*>(st.chain); list && list->scroll() > 0)
                listScroll.emplace_back(st.track, list->scroll());
    for (const Strip& s : strips_) meters_.detach(s.meter);
    strips_.clear();
    vcaStrips_.clear();
    sendRows_.clear();
    // Remove the old strips (the row keeps its scroll bar).
    auto& bank = *static_cast<StripRow*>(row_);
    bank.clear();
    const model::Session& s = app_.head();
    // Track tree in panel order, with masters pinned at the end.
    for (model::Id id : views::stripOrder(s, true)) {
        const model::Track& t = *s.tracks.find(id);
        const std::string tid = id.str();
        const std::string type(model::stripTypeName(t.type));
        Strip st;
        st.id = id;
        st.track = tid;
        st.type = type;
        auto frame = std::make_unique<StripFrame>(
            "mixer.strip." + tid, bank.viewport(), [this, id](ui::Point p) {
                // Strip coordinates are the window's (the row lays them out in place).
                // On a fader, pan or button: the parameter menu (MIDI learn, lane,
                // reset; a pan's mode and law), as in the track panel.
                if (const char* param = learnableAt(id.str(), p)) {
                    openParamMenu(root_, actions_, id, param, {p.x, p.y, 1, 1});
                    return;
                }
                trackMenu_.open(id, {p.x, p.y, 1, 1}, {});
            });
        st.node = frame.get();
        frame->master = t.type == model::StripType::Master;
        frame->color = t.color;
        // The track's colour across the top, then the header: the type's mark
        // (a buss or a master), a frozen track's snowflake and the name, which
        // has the strip's width to itself (a double-click renames it).
        frame->emplace<ui::Node>("mixer.color." + tid).layout.height =
            ui::SizeRule::fixed(kColourBar);
        auto& nameRow = frame->emplace<ui::Node>("mixer.namerow." + tid);
        nameRow.layout.dir = ui::Layout::Dir::Row;
        nameRow.layout.height = ui::SizeRule::fixed(kNameH);
        nameRow.layout.align = ui::Layout::Align::Center;
        nameRow.layout.gap = t.type == model::StripType::Buss ? 2.f : 4.f;
        if (trackNumber && t.type != model::StripType::Master)
            nameRow.emplace<ChannelNumber>(id, t.color, trackNumber);
        if (t.type != model::StripType::Channel)
            nameRow.emplace<TypeMark>("mixer.type." + tid, t.type == model::StripType::Buss
                                                               ? ui::TrackGlyph::Buss
                                                               : ui::TrackGlyph::Master);
        if (t.freeze) nameRow.emplace<FrozenMark>("mixer.frozen." + tid);
        auto& nameEdit = nameRow.emplace<NameEdit>(
            tid, model::trackLabel(s, id),
            [this, tid](const std::string& name) { (void)set(tid, "name", json::Value(name)); });
        if (t.type == model::StripType::Buss && !t.children.empty()) {
            const bool folded = t.folderCompact == 2;
            auto& fold = nameRow.emplace<ui::Button>(
                "mixer.fold." + tid, folded ? "Expand buss" : "Collapse buss",
                [this, tid, folded] { (void)set(tid, "collapsed", !folded); });
            fold.symbol(folded ? ui::Icon::Next : ui::Icon::Down);
            fold.layout.width = ui::SizeRule::fixed(18);
            fold.layout.height = ui::SizeRule::fixed(18);
        }
        st.name = nameEdit.label();
        st.rename = &nameEdit;
        auto& body = frame->addBody();
        // The plug-in list's own line: "fx" (the chain window) at its left
        // and "+" (the plugin browser) at its right, a rule between them.
        auto& fxRow = body.emplace<ui::Node>("mixer.fxrow." + tid);
        fxRow.layout.dir = ui::Layout::Dir::Row;
        fxRow.layout.height = ui::SizeRule::fixed(kFxRowH);
        fxRow.layout.align = ui::Layout::Align::Center;
        fxRow.layout.gap = 4;
        st.fx = &fxRow.emplace<ui::Button>("mixer.fxadd." + tid, "FX", [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            run("ui.fx.chain", std::move(args));
        });
        st.fx->layout.width = ui::SizeRule::fixed(28);
        st.fx->layout.height = ui::SizeRule::fixed(kFxRowH);
        fxRow.emplace<RuleLine>("mixer.fxrule." + tid);
        st.addFx = &fxRow.emplace<ui::Button>("mixer.addfx." + tid, "+", [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            run("ui.fx.add", std::move(args));
        });
        st.addFx->icon = ui::Icon::Plus;
        st.addFx->iconOnly = true;
        st.addFx->layout.width = ui::SizeRule::fixed(22);
        st.addFx->layout.height = ui::SizeRule::fixed(kFxRowH);
        // As in the TCP: text alone at rest, "fx" in full ink over a chain.
        st.fx->quiet = st.addFx->quiet = true;
        st.fx->setEmphasis(!t.chain.empty() || !t.inputChain.empty());
        // The plug-in chain (a click opens or closes the plug-in's editor); the
        // one section that takes the room the panel's height gives.
        auto& chain = body.emplace<FxList>("mixer.fx." + tid);
        st.chain = &chain;
        for (const auto& [track, scroll] : listScroll)
            if (track == tid) chain.setScroll(scroll);
        chain.onDoubleClick = [this, tid] {
            auto args = json::Value::object({{"track", tid}});
            run("ui.fx.add", std::move(args));
        };
        // The racks that feed it (their Outs route to its input), first, then
        // its modulator racks (mod slots). A modulator that also feeds it
        // shows once, where it feeds, as a mod slot.
        const std::vector<model::Id> modulators = racks::modRacks(s, id);
        auto isMod = [&](model::Id rack) {
            return std::find(modulators.begin(), modulators.end(), rack) != modulators.end();
        };
        std::vector<model::Id> slotted;
        auto addRackSlot = [&](model::Id rack) {
            const bool mod = isMod(rack);
            auto slot = std::make_unique<RackSlot>(
                std::string(mod ? "mixer.mod." : "mixer.rack.") + tid + "." + rack.str(),
                model::rackLabel(s, rack),
                [this, rack] {
                    if (openRack) openRack(rack);
                },
                mod);
            st.racks.push_back(&chain.addRack(std::move(slot)));
            slotted.push_back(rack);
        };
        if (t.type == model::StripType::Channel)
            for (model::Id rack : racks::racksFeeding(s, id)) addRackSlot(rack);
        for (model::Id rack : modulators)
            if (std::find(slotted.begin(), slotted.end(), rack) == slotted.end()) addRackSlot(rack);
        for (std::size_t at = 0; at < t.chain.size(); ++at) {
            const model::Id fx = t.chain[at];
            const model::FxInstance* f = s.fx.find(fx);
            if (!f) continue;
            std::string label = f->label.empty()
                                    ? (f->plugin.name.empty() ? f->plugin.id : f->plugin.name)
                                    : f->label;
            auto slot = std::make_unique<FxSlot>(
                "mixer.fx." + fx.str(), label,
                [this, fx, label] {
                    // Disabled or failed plug-ins have no editor to open.
                    const model::FxInstance* now = app_.head().fx.find(fx);
                    const auto mark = now ? attention_.markOf(fx, *now) : FxAttention::Mark::None;
                    if (mark == FxAttention::Mark::Disabled) {
                        if (actions_.onError)
                            actions_.onError(label +
                                             " is disabled for this run and not loaded. "
                                             "Right-click it to enable it.");
                        return;
                    }
                    if (mark == FxAttention::Mark::Failed) {
                        if (actions_.onError)
                            actions_.onError(attention_.failureMessage(fx, label));
                        return;
                    }
                    auto args = json::Value::object({{"fx", fx.str()}});
                    run("ui.fx.editor", std::move(args));
                },
                at);
            slot->drag.notify = [this, tid, fx, s = slot.get()](DragPhase phase, ui::Point p) {
                dragFx(tid, fx, phase, p, s->drag.mods);
            };
            slot->menu = [this, fx, s = slot.get()](ui::Point p) {
                openFxMenu(fx, s->bounds(), p);
            };
            slot->remove = [this, fx] { removeFx(fx); };
            slot->enabled = !t.freeze;
            slot->modulated = views::fxModulated(s, fx);
            slot->modulationOn = views::fxModulationOn(s, fx);
            switch (attention_.markOf(fx, *f)) {
                case FxAttention::Mark::Disabled:
                    slot->state = FxSlot::State::Disabled;
                    break;
                case FxAttention::Mark::Failed:
                    slot->state = FxSlot::State::Failed;
                    break;
                case FxAttention::Mark::None:
                    slot->state = f->offline  ? FxSlot::State::Offline
                                  : f->bypass ? FxSlot::State::Bypassed
                                              : FxSlot::State::On;
                    break;
            }
            chain.addSlot(std::move(slot));
        }
        // One rule for the warning colour of "fx", here and in the track list: the chain holds a
        // plug-in that is disabled or failed.
        st.fx->setTextColor(attention_.chainNeeds(s, t) ? "meter-hot" : "");
        frame->select = [this, tid](unsigned mods) {
            std::vector<std::string> shown;
            for (const Strip& x : strips_) shown.push_back(x.track);
            selectTrack(actions_.ui(), tid, mods, shown);
            const bool selected = trackSelected(actions_.ui(), tid);
            for (auto peer :
                 model::linkedTracks(app_.head(), *model::Id::parse(tid), "selection")) {
                if (!selected)
                    std::erase(actions_.ui().selectedTracks, peer.str());
                else if (!trackSelected(actions_.ui(), peer.str()))
                    actions_.ui().selectedTracks.push_back(peer.str());
            }
            const auto seeds = actions_.ui().selectedTracks;
            for (const auto& seed : seeds)
                if (auto selectedId = model::Id::parse(seed))
                    for (auto peer : model::linkedTracks(app_.head(), *selectedId, "selection"))
                        if (!trackSelected(actions_.ui(), peer.str()))
                            actions_.ui().selectedTracks.push_back(peer.str());
            showSelection();
        };
        frame->selected = [this, tid] { return trackSelected(actions_.ui(), tid); };
        // Everything but masters can be dragged (tr_0 stays first).
        if (id != model::kMaster)
            frame->drag.notify = [this, tid](DragPhase phase, ui::Point p) {
                dragStrip(tid, phase, p);
            };
        if (!s.groups.empty()) {
            const auto groups = model::trackGroups(s, id);
            auto& tabs = body.emplace<ui::Node>("mixer.groups." + tid);
            tabs.layout.dir = ui::Layout::Dir::Row;
            tabs.layout.height = ui::SizeRule::fixed(14);
            for (auto gid : groups) {
                const auto& group = *s.groups.find(gid);
                auto& color = tabs.emplace<ColorStripe>(
                    "mixer.group.color." + tid + "." + gid.str(), group.color);
                color.layout.width = ui::SizeRule::fixed(3);
                color.layout.height = ui::SizeRule::fixed(14);
                auto& tab = tabs.emplace<ui::Button>(
                    "mixer.group." + tid + "." + gid.str(),
                    (group.active ? "" : "· ") + views::objectName(s, gid));
                // The group's menu opens at its tab.
                tab.onClick = [this, gid, tid, b = &tab] {
                    trackMenu_.openGroup(gid, {tid}, b->bounds());
                };
                // An unnamed group's tab too narrow for "Group N" says the
                // number alone; a named one elides.
                if (group.name.empty()) {
                    const std::string words = views::objectName(s, gid);
                    if (words.starts_with("Group "))
                        tab.setNarrowText((group.active ? "" : "· ") + words.substr(6));
                }
                tab.layout.width = ui::SizeRule::fraction();
                tab.layout.height = ui::SizeRule::fixed(14);
            }
        }
        // Sends: name and level, two in view (more scroll); none leaves the
        // room to the chain. A click opens the routing matrix as "out" does,
        // Alt+click or Delete in a send's menu removes it.
        auto& sends = body.emplace<SendList>("mixer.sends." + tid);
        for (const auto& e : s.routes) {
            if (e.value->from.track != id) continue;
            const model::Id route = e.id;
            auto row = std::make_unique<SendRow>(
                "mixer.send." + route.str(), sendText(s, *e.value), e.value->mute, [this, tid] {
                    auto args = json::Value::object({{"track", tid}});
                    run("ui.routing", std::move(args));
                });
            row->remove = [this, route] { removeSend(route); };
            row->menu = [this, route](ui::Point p) { openSendMenu(route, p); };
            sendRows_.emplace_back(route, row.get());
            sends.addRow(std::move(row));
        }
        sends.visible = !sends.rows().empty();
        // Routing, where the signal enters and leaves: the record input
        // (channels) and the output ("out": a click opens the routing matrix,
        // a drag onto a buss or master makes a send), as in the TCP. A
        // master's "out" picks the device outputs it plays to (ADR-0056).
        auto& io = body.emplace<ui::Node>("mixer.io." + tid);
        io.layout.dir = ui::Layout::Dir::Row;
        io.layout.height = ui::SizeRule::fixed(kRoutingH);
        io.layout.gap = kCellGap;
        if (t.type == model::StripType::Master) {
            st.out = &io.emplace<ui::Button>("mixer.out." + tid, "out");
            st.out->onClick = [this, id, button = st.out] {
                if (pickOutput) pickOutput(id, button->bounds());
            };
            st.out->layout.width = ui::SizeRule::fraction();
        } else {
            if (t.type == model::StripType::Channel) {
                st.input = &io.emplace<ui::Button>("mixer.input." + tid, "in \u2014");
                st.input->onClick = [this, id, button = st.input] {
                    if (pickInput) pickInput(id, button->bounds());
                };
                st.input->layout.width = ui::SizeRule::fraction();
                st.input->layout.height = ui::SizeRule::fixed(kRoutingH);
            }
            auto out = std::make_unique<DragButton>("mixer.out." + tid, "out", [this, tid] {
                auto args = json::Value::object({{"track", tid}});
                run("ui.routing", std::move(args));
            });
            out->drag.notify = [this, tid](DragPhase phase, ui::Point p) {
                dragSend(tid, phase, p);
            };
            out->layout.width = t.type == model::StripType::Channel ? ui::SizeRule::fixed(30)
                                                                    : ui::SizeRule::fraction();
            st.out = static_cast<ui::Button*>(&io.add(std::move(out)));
        }
        st.out->layout.height = ui::SizeRule::fixed(kRoutingH);
        if (st.input) st.input->quiet = true;
        st.out->quiet = true;
        if (!st.input) st.out->icon = ui::Icon::Routing;
        // The pan shares the centre of the stereo row with utility switches
        // on either side. Dual pan and width each get their own dial.
        auto& util = body.emplace<ui::Node>("mixer.util." + tid);
        util.layout.dir = ui::Layout::Dir::Row;
        util.layout.height = ui::SizeRule::fixed(kPositionH);
        util.layout.gap = 1;
        util.layout.align = ui::Layout::Align::Center;
        st.polarity = &util.emplace<ui::Toggle>(
            "mixer.polarity." + tid, "\u00d8", "polarity",
            [this, tid](bool on) { (void)set(tid, "phase_invert", json::Value(on)); });
        st.pan = &util.emplace<ui::PanControl>("mixer.pan." + tid);
        st.pan->rotary = true;
        st.pan->layout.height = ui::SizeRule::fixed(kPositionH);
        st.mono = &util.emplace<ui::Toggle>(
            "mixer.mono." + tid, "mono", "mono",
            [this, tid](bool on) { (void)set(tid, "mono", json::Value(on)); });
        st.polarity->layout.width = st.mono->layout.width = ui::SizeRule::fixed(22);
        st.polarity->icon = ui::Icon::Polarity;
        st.mono->icon = ui::Icon::Mono;
        st.polarity->quiet = st.mono->quiet = true;
        st.polarity->layout.height = st.mono->layout.height = ui::SizeRule::fixed(kRoutingH);
        st.polarity->cell = st.mono->cell = true;
        // Each bar sets what the strip's pan mode gives it (ADR-0066).
        auto panBar = [this, tid, id, control = st.pan](int part) {
            return [this, tid, id, control, part](double value, ui::Gesture g) {
                if (g == ui::Gesture::End) edited_.insert(tid);
                if (g == ui::Gesture::Begin) ++gesture_;
                if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
                const model::Track* now = app_.head().tracks.find(id);
                if (!now) return;
                const char* field = panField(*now, part);
                (void)set(tid, field, json::Value(value),
                          g == ui::Gesture::Move ? "mixer." + std::string(field) + ":" + tid + ":" +
                                                       std::to_string(gesture_)
                                                 : "",
                          bool(control->gestureModifiers() & ui::kAlt));
            };
        };
        st.pan->onChange = panBar(0);
        st.pan->onSecondChange = panBar(1);
        // A drag on a modulated bar edits its route's depth (ADR-0096).
        st.pan->onDepth = [this, id](int part, double depth, ui::Gesture g) {
            const model::Track* now = app_.head().tracks.find(id);
            if (!now) return;
            const char* field = panField(*now, part);
            setDepth({id, field}, depth, g);
        };
        showPan(*st.pan, t);
        // The state row, over the fader: arm, monitor, mute, solo, one cell
        // each and always in that place. A buss has no arm or monitor and a
        // master no monitor: their cells stay empty, so M and S line up
        // across every strip (ADR-0057: a master records its output).
        auto& state = body.emplace<ui::Node>("mixer.state." + tid);
        state.layout.dir = ui::Layout::Dir::Row;
        state.layout.height = ui::SizeRule::fixed(kStateH);
        state.layout.gap = kCellGap;
        ui::Node* first = nullptr;
        ui::Node* second = nullptr;
        if (t.type != model::StripType::Buss) {
            st.arm = &state.emplace<ui::ArmButton>("mixer.arm." + tid, [this, tid](bool on) {
                (void)set(tid, "armed", json::Value(on));
            });
            first = st.arm;
        } else {
            first = &state.emplace<ui::Node>("mixer.state.1." + tid);
        }
        if (t.type == model::StripType::Channel) {
            st.monitor = &state.emplace<ui::MonitorButton>("mixer.monitor." + tid, [this, tid] {
                const auto parsed = model::Id::parse(tid);
                const model::Track* tr = parsed ? app_.head().tracks.find(*parsed) : nullptr;
                if (!tr) return;
                const char* next = tr->record.monitor == model::Monitor::Off  ? "on"
                                   : tr->record.monitor == model::Monitor::On ? "auto"
                                                                              : "off";
                (void)set(tid, "monitor", json::Value(std::string(next)));
            });
            second = st.monitor;
        } else {
            second = &state.emplace<ui::Node>("mixer.state.2." + tid);
        }
        st.mute = &state.emplace<ui::Toggle>(
            "mixer.mute." + tid, "M", "mute",
            [this, tid](bool on) { (void)set(tid, "mute", json::Value(on)); });
        st.solo =
            &state.emplace<ui::Toggle>("mixer.solo." + tid, "S", "solo", [this, tid](bool on) {
                (void)set(tid, "solo", json::Value(std::string(on ? "on" : "off")));
            });
        st.mute->cell = st.solo->cell = true;
        for (ui::Node* cell :
             {first, second, static_cast<ui::Node*>(st.mute), static_cast<ui::Node*>(st.solo)}) {
            cell->layout.width = ui::SizeRule::fraction();
            cell->layout.height = ui::SizeRule::fixed(kStateH);
        }
        auto& faderRow = body.emplace<ui::Node>("mixer.faderrow." + tid);
        frame->controls = &faderRow;
        faderRow.layout.dir = ui::Layout::Dir::Row;
        faderRow.layout.height = ui::SizeRule::fixed(kFaderH);
        // The fader, then the meter with its scale: the scale's ticks end
        // where the meter starts, so its numbers belong to the meter.
        auto& spacer = faderRow.emplace<ui::Node>("mixer.spacer." + tid);
        spacer.layout.width = ui::SizeRule::fraction();
        st.fader = &faderRow.emplace<ui::Fader>("mixer.fader." + tid);
        st.fader->layout.width = ui::SizeRule::fixed(36);
        constexpr float meterWidth = 22;
        auto& pair = faderRow.emplace<ui::Node>("mixer.meterpair." + tid);
        frame->meterPair = &pair;
        pair.layout.dir = ui::Layout::Dir::Row;
        pair.layout.width = ui::SizeRule::fixed(MeterScale::kWidth + meterWidth);
        pair.emplace<MeterScale>("mixer.scale." + tid);
        st.meter = &pair.emplace<ui::Meter>("mixer.meter." + tid);
        st.meter->layout.width = ui::SizeRule::fixed(meterWidth);
        st.meter->setMarks(MeterScale::marks());
        auto& spacer2 = faderRow.emplace<ui::Node>("mixer.spacer2." + tid);
        spacer2.layout.width = ui::SizeRule::fraction();
        st.fader->onDepth = [this, id](double depth, ui::Gesture g) {
            setDepth({id, "volume"}, depth, g);
        };
        // Under the fader its value; under the meter the highest peak shown.
        auto& values = body.emplace<ui::Node>("mixer.values." + tid);
        values.layout.dir = ui::Layout::Dir::Row;
        frame->values = &values;
        values.layout.height = ui::SizeRule::fixed(kReadoutH);
        st.value = &values.emplace<ui::Label>("mixer.value." + tid, ui::Fader::dbText(t.volumeDb),
                                              ui::Font::MonoBold, "small", "ink");
        st.fader->onChange = [this, tid, control = st.fader, label = st.value](double db,
                                                                               ui::Gesture g) {
            if (g == ui::Gesture::End) edited_.insert(tid);
            label->setText(ui::Fader::dbText(db));
            if (g == ui::Gesture::Begin) ++gesture_;
            if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
            (void)set(tid, "volume_db", json::Value(db),
                      g == ui::Gesture::Move
                          ? "mixer.volume:" + tid + ":" + std::to_string(gesture_)
                          : "",
                      bool(control->gestureModifiers() & ui::kAlt));
        };
        st.value->align = ui::kCenter | ui::kMiddle;
        st.value->layout.width = ui::SizeRule::fraction();
        st.peak = &values.emplace<PeakReadout>("mixer.peak." + tid, *st.meter);
        st.peak->layout.width = ui::SizeRule::fraction();
        // What the status line calls each control, as on the track's row.
        namespace names = views::names;
        st.fx->hint = names::kChain;
        st.addFx->hint = names::kAddFx;
        st.out->hint =
            t.type == model::StripType::Master ? names::kHardwareOutput : names::kRouting;
        if (st.input) st.input->hint = names::kInput;
        st.polarity->hint = names::kPolarity;
        st.mono->hint = names::kMono;
        st.pan->hint = names::kPan;
        st.mute->hint = names::kMute;
        st.solo->hint = names::kSolo;
        st.fader->hint = names::kVolume;
        meters_.attach(tid, st.meter);
        bank.addStrip(std::move(frame), t.type == model::StripType::Master);
        strips_.push_back(st);
    }
    for (const auto& e : s.groups) {
        if (!e.value->vca) continue;
        const auto gid = e.id;
        const auto tid = gid.str();
        Strip st;
        st.id = gid;
        st.track = tid;
        st.type = "vca";
        auto frame = std::make_unique<StripFrame>(
            "mixer.vca." + tid, bank.viewport(), [this, gid](ui::Point p) {
                // On the fader, mute or solo: the parameter menu.
                if (const char* param = learnableAt(gid.str(), p)) {
                    openParamMenu(root_, actions_, gid, param, {p.x, p.y, 1, 1});
                    return;
                }
                trackMenu_.openGroup(gid, {}, {p.x, p.y, 1, 1});
            });
        st.node = frame.get();
        frame->emplace<ColorStripe>("mixer.vca.color." + tid, e.value->color);
        frame->emplace<ui::Label>("mixer.vca.name." + tid, views::objectName(s, gid),
                                  ui::Font::UiBold, "small", "ink");
        auto& body = frame->addBody();
        body.emplace<ui::Label>("mixer.vca.badge." + tid, "VCA", ui::Font::Ui, "caption",
                                "ink-quiet");
        auto& filler = body.emplace<ui::Node>("mixer.vca.space." + tid);
        filler.layout.height = ui::SizeRule::fraction();
        // Their menus open at the button.
        auto& members =
            body.emplace<ui::Button>("mixer.vca.members." + tid,
                                     std::to_string(e.value->members.size()) +
                                         (e.value->members.size() == 1 ? " member" : " members"));
        members.onClick = [this, gid, b = &members] {
            trackMenu_.openGroup(gid, actions_.ui().selectedTracks, b->bounds());
        };
        auto& env = body.emplace<ui::Button>("mixer.vca.env." + tid, "env");
        env.onClick = [this, gid, b = &env] {
            if (envelopes) envelopes(gid, b->bounds());
        };
        auto setVca = [this, gid](const char* field, json::Value value,
                                  const std::string& gesture = {}) {
            if (!editing(gid.str())) return;
            auto args = json::Value::object();
            args["group"] = gid.str();
            args[field] = std::move(value);
            auto origin = kOrigin;
            origin.gesture = gesture;
            auto r = dispatcher_.execute({"vca.set", std::move(args), origin});
            if (!r && actions_.onError) actions_.onError(r.error().message);
        };
        // M and S in the cells they have on every strip, over the fader.
        auto& ms = body.emplace<ui::Node>("mixer.vca.ms." + tid);
        ms.layout.dir = ui::Layout::Dir::Row;
        ms.layout.height = ui::SizeRule::fixed(kStateH);
        ms.layout.gap = kCellGap;
        ui::Node* first = &ms.emplace<ui::Node>("mixer.vca.ms.1." + tid);
        ui::Node* second = &ms.emplace<ui::Node>("mixer.vca.ms.2." + tid);
        st.mute = &ms.emplace<ui::Toggle>("mixer.vca.mute." + tid, "M", "mute",
                                          [setVca](bool on) { setVca("mute", on); });
        st.solo = &ms.emplace<ui::Toggle>("mixer.vca.solo." + tid, "S", "solo",
                                          [setVca](bool on) { setVca("solo", on); });
        st.mute->cell = st.solo->cell = true;
        for (ui::Node* cell :
             {first, second, static_cast<ui::Node*>(st.mute), static_cast<ui::Node*>(st.solo)}) {
            cell->layout.width = ui::SizeRule::fraction();
            cell->layout.height = ui::SizeRule::fixed(kStateH);
        }
        st.fader = &body.emplace<ui::Fader>("mixer.vca.fader." + tid);
        frame->controls = st.fader;
        members.hint = {"The group's tracks", {}};
        env.hint = views::names::kEnvelopes;
        st.mute->hint = views::names::kMute;
        st.solo->hint = views::names::kSolo;
        st.fader->hint = views::names::kVolume;
        st.fader->layout.height = ui::SizeRule::fixed(kFaderH);
        st.fader->setValue(e.value->vca->volumeDb);
        st.value = &body.emplace<ui::Label>("mixer.vca.value." + tid,
                                            ui::Fader::dbText(e.value->vca->volumeDb),
                                            ui::Font::Mono, "caption", "ink-quiet");
        st.fader->onChange = [this, setVca, tid, label = st.value](double db, ui::Gesture g) {
            if (g == ui::Gesture::End) edited_.insert(tid);
            label->setText(ui::Fader::dbText(db));
            if (g == ui::Gesture::Begin) ++gesture_;
            if (g == ui::Gesture::Move || g == ui::Gesture::Set)
                setVca("volume_db", db,
                       g == ui::Gesture::Move ? "vca:" + tid + ":" + std::to_string(gesture_) : "");
        };
        bank.addStrip(std::move(frame), false);
        vcaStrips_.push_back(st);
    }
    root_.relayout();
    root_.damageAll();
}

const char* Mixer::learnableAt(const std::string& track, ui::Point p) const {
    for (const Strip& st : strips_) {
        if (st.track != track) continue;
        if (!static_cast<const StripFrame*>(st.node)->overBody(p)) return nullptr;
        const std::pair<const ui::Node*, const char*> controls[] = {
            {st.fader, "volume"}, {st.pan, "pan"},        {st.mute, "mute"},
            {st.solo, "solo"},    {st.arm, "armed"},      {st.polarity, "phase_invert"},
            {st.mono, "mono"},    {st.monitor, "monitor"}};
        for (const auto& [node, param] : controls)
            if (node && node->visible && node->bounds().contains(p)) return param;
    }
    for (const Strip& st : vcaStrips_) {
        if (st.track != track) continue;
        if (!static_cast<const StripFrame*>(st.node)->overBody(p)) return nullptr;
        const std::pair<const ui::Node*, const char*> controls[] = {
            {st.fader, "volume"}, {st.mute, "mute"}, {st.solo, "solo"}};
        for (const auto& [node, param] : controls)
            if (node && node->visible && node->bounds().contains(p)) return param;
    }
    return nullptr;
}

// The visible part of the strip under `p` (a strip scrolled under the pinned
// masters or past the row's edge is not there).
const Mixer::Strip* Mixer::stripAt(ui::Point p) const {
    for (const Strip& st : strips_) {
        if (static_cast<const StripRow*>(row_)->visibleStrip(*st.node).contains(p)) return &st;
    }
    return nullptr;
}

std::optional<TrackTarget> Mixer::trackTargetAt(ui::Point p) const {
    if (!visible() || !panel_->visibleInTree()) return std::nullopt;
    const Strip* strip = stripAt(p);
    const auto id = strip ? model::Id::parse(strip->track) : std::nullopt;
    if (!id || !app_.head().tracks.find(*id)) return std::nullopt;
    return TrackTarget{*id, static_cast<const StripRow*>(row_)->visibleStrip(*strip->node)};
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
        auto selected = [this](model::Id id) { return trackSelected(actions_.ui(), id.str()); };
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

// A plug-in's own menu (a right-click on it in the chain).
void Mixer::openFxMenu(model::Id fx, const ui::Rect& slot, ui::Point at) {
    const model::FxInstance* inst = app_.head().fx.find(fx);
    if (!inst) return;
    std::vector<ui::MenuItem> items;
    // First, for a plug-in this run has disabled: loading it again is the likeliest thing wanted.
    if (app_.loadModeOf(inst->plugin) == engine::LoadMode::Disable) {
        ui::MenuItem enable;
        enable.label = "Enable";
        enable.run = [this, fx] {
            auto args = json::Value::object({{"fx", fx.str()}});
            run("ui.fx.enable", std::move(args));
        };
        items.push_back(std::move(enable));
    }
    ui::MenuItem rename, duplicate, remove;
    rename.label = "Rename…";
    rename.run = [this, fx, slot] { openFxRename(fx, slot); };
    duplicate.label = "Duplicate";
    duplicate.run = [this, fx] { duplicateFx(fx); };
    remove.label = "Delete";
    remove.run = [this, fx] { removeFx(fx); };
    items.push_back(std::move(rename));
    items.push_back(std::move(duplicate));
    items.push_back(std::move(remove));
    root_.openPopup(
        ui::makeMenu("mixer.fxmenu." + fx.str(), std::move(items), [this] { root_.closePopup(); }),
        ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

// A copy of the plug-in with its live settings, right after it in its chain
// (fx.copy, one undo step).
void Mixer::duplicateFx(model::Id fx) {
    const auto& s = app_.head();
    const auto track = model::trackOfFx(s, fx);
    const model::Track* t = track ? s.tracks.find(*track) : nullptr;
    if (!t) return;
    const auto at = std::find(t->chain.begin(), t->chain.end(), fx);
    if (at == t->chain.end()) return;  // an input-chain plug-in: not shown here
    auto args =
        json::Value::object({{"fx", fx.str()},
                             {"track", track->str()},
                             {"index", static_cast<std::int64_t>(at - t->chain.begin() + 1)}});
    if (auto r = dispatcher_.execute({"fx.copy", std::move(args), kOrigin}); !r && actions_.onError)
        actions_.onError("mixer: " + r.error().message);
}

// Alt+click on a plug-in, or Delete in its menu (one undo step).
void Mixer::removeFx(model::Id fx) {
    auto args = json::Value::object({{"fx", fx.str()}});
    const model::Session before = app_.head();  // names a route that goes with it
    auto r = dispatcher_.execute({"fx.remove", std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError("mixer: " + r.error().message);
    } else if (const std::string note = views::modulationNote(before, "fx.remove", *r);
               !note.empty() && actions_.onNotice) {
        actions_.onNotice(note);
    }
}

// A send's own menu (a right-click on it under the chain).
void Mixer::openSendMenu(model::Id route, ui::Point at) {
    if (!app_.head().routes.find(route)) return;
    std::vector<ui::MenuItem> items(1);
    items[0].label = "Delete";
    items[0].run = [this, route] { removeSend(route); };
    root_.openPopup(ui::makeMenu("mixer.sendmenu." + route.str(), std::move(items),
                                 [this] { root_.closePopup(); }),
                    ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

// Alt+click on a send, or Delete in its menu (one undo step).
void Mixer::removeSend(model::Id route) {
    auto args = json::Value::object({{"route", route.str()}});
    const model::Session before = app_.head();  // names a route that goes with it
    auto r = dispatcher_.execute({"route.remove", std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError("mixer: " + r.error().message);
    } else if (const std::string note = views::modulationNote(before, "route.remove", *r);
               !note.empty() && actions_.onNotice) {
        actions_.onNotice(note);
    }
}

// A name for this instance over its slot; an empty one goes back to the
// plug-in's own name (fx.set label).
void Mixer::openFxRename(model::Id fx, const ui::Rect& slot) {
    const model::FxInstance* f = app_.head().fx.find(fx);
    if (!f) return;
    const std::string shown = f->label.empty() ? f->plugin.name : f->label;
    auto field = std::make_unique<ui::TextField>("mixer.fxrename." + fx.str(), shown);
    ui::TextField* edit = field.get();
    edit->layout.width = ui::SizeRule::fixed(std::max(slot.w, 160.0f));
    edit->layout.height = ui::SizeRule::fixed(24);
    edit->onSubmit = [this, fx](const std::string& text) {
        json::Value args = json::Value::object();
        args["fx"] = fx.str();
        args["label"] = text;  // a copy: closing destroys the field and its text
        ui::Root& r = root_;
        if (auto done = dispatcher_.execute({"fx.set", std::move(args), kOrigin});
            !done && actions_.onError)
            actions_.onError("mixer: " + done.error().message);
        r.closePopup();  // last: it destroys this lambda's field
    };
    edit->onCancel = [this] { root_.closePopup(); };
    root_.openPopup(std::move(field), ui::Rect{slot.x, slot.y, slot.w, 0});
    edit->selectAll();
    root_.focus(edit);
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

std::optional<views::ControlModulation> Mixer::modulationOf(const model::Session& s,
                                                            const model::EnvTarget& target) {
    const auto catalog = racks::catalog(app_);
    return views::controlModulation(
        s, target,
        [&catalog](const model::Session& at, const model::ModSource& source) {
            return catalog && racks::unipolarSource(at, *catalog, source);
        },
        &live_);
}

void Mixer::setDepth(const model::EnvTarget& target, double depth, ui::Gesture g) {
    if (!editing(target.object.str())) return;
    if (g == ui::Gesture::Begin) ++gesture_;
    if (g == ui::Gesture::Begin || g == ui::Gesture::End) return;
    const auto mod = modulationOf(app_.head(), target);
    if (!mod) return;
    auto args = json::Value::object({{"modulation", mod->route.str()}, {"depth", depth}});
    cmd::Origin origin = kOrigin;
    if (g == ui::Gesture::Move)
        origin.gesture = "mixer.depth:" + mod->route.str() + ":" + std::to_string(gesture_);
    if (auto r = dispatcher_.execute({"modulation.set", std::move(args), origin});
        !r && actions_.onError)
        actions_.onError(std::string("mixer: ") + r.error().message);
}

// The fader's and each pan bar's modulation: a bar beside it, and a drag on
// the bar for depth (ui::ModulationView). A dual pan's bars take none.
void Mixer::showModulation(Strip& st, const model::Track& t) {
    const model::Session& s = app_.head();
    const model::Id id = st.id;
    auto view = [&](const char* param) -> std::optional<ui::ModulationView> {
        if (!views::stripModulatable(s, id, param)) return std::nullopt;
        const auto mod = modulationOf(s, {id, param});
        return mod ? std::optional(mod->view) : std::nullopt;
    };
    st.fader->setModulation(view("volume"));
    const bool dual = t.type != model::StripType::Master && t.panMode == model::PanMode::Dual;
    st.pan->setModulation(0, dual ? std::nullopt : view("pan"));
    st.pan->setModulation(
        1, !dual && t.type != model::StripType::Master ? view("width") : std::nullopt);
}

void Mixer::update() {
    const model::Session& s = app_.head();
    if (consoleEncode_) consoleEncode_->setValue(consoleId(s.project->consoleEncode));
    if (consoleDecode_) consoleDecode_->setValue(consoleId(s.project->consoleDecode));
    if (displayed_ && !displayed_->routes.sameStorage(s.routes)) {
        for (const auto& [id, row] : sendRows_) {
            const auto* route = s.routes.find(id);
            if (route != displayed_->routes.find(id)) row->setText(sendText(s, *route));
        }
    }
    for (auto& st : vcaStrips_) {
        const auto* g = s.groups.find(st.id);
        if (!g || !g->vca) continue;
        if (!st.fader->dragging() && st.fader->value() != g->vca->volumeDb) {
            st.fader->setValue(g->vca->volumeDb);
            st.value->setText(ui::Fader::dbText(g->vca->volumeDb));
        }
        st.mute->setOn(g->vca->mute);
        st.solo->setOn(g->vca->solo);
    }
    const bool sameModulation = displayed_ && s.modulations.sameStorage(displayed_->modulations) &&
                                s.modules.sameStorage(displayed_->modules) &&
                                s.cables.sameStorage(displayed_->cables);
    for (Strip& st : strips_) {
        const model::Id id = st.id;
        const auto* t = s.tracks.find(id);
        // Port labels can change independently of the track's revision.
        if (st.input && inputText) st.input->setText(inputText(id));
        if (t->type == model::StripType::Master && st.out && outputText)
            st.out->setText(outputText(id));
        if (!st.fader->dragging() && st.fader->value() != t->volumeDb) {
            st.fader->setValue(t->volumeDb);
            st.value->setText(ui::Fader::dbText(t->volumeDb));
        }
        if (sameModulation && t == displayed_->tracks.find(id) && !edited_.contains(st.track))
            continue;
        showPan(*st.pan, *t);
        showModulation(st, *t);
        st.mute->setOn(t->mute);
        st.solo->setOn(t->solo != model::Solo::Off);
        st.polarity->enabled = st.mono->enabled = !t->freeze;
        st.addFx->enabled = !t->freeze;
        st.fx->setEmphasis(!t->chain.empty() || !t->inputChain.empty());
        st.fx->setMark(views::chainModulated(s, id) ? std::string(views::kModMark) : std::string(),
                       views::chainModulationOn(s, id) ? "signal-cv" : "ink-faint");
        if (st.arm) st.arm->enabled = !t->freeze;
        if (st.monitor) st.monitor->enabled = !t->freeze;
        st.polarity->setOn(t->phaseInvert);
        st.mono->setOn(t->mono);
        if (st.arm) st.arm->setOn(t->record.armed);
        if (st.monitor)
            st.monitor->setMode(
                t->record.monitor == model::Monitor::Off  ? ui::MonitorButton::Mode::Off
                : t->record.monitor == model::Monitor::On ? ui::MonitorButton::Mode::On
                                                          : ui::MonitorButton::Mode::Auto);
    }
}

void Mixer::sync(std::chrono::steady_clock::time_point now) {
    if (!visible()) return;
    // A drag held at the strips' edge scrolls by the time since the last pass
    // (capped, so a stalled frame is not a jump).
    if (autoScrolling()) {
        const double seconds = edgeClock_.step(now);
        if (autoScroll(seconds) || seconds == 0) root_.requestAnimationFrame();
    } else {
        edgeClock_.reset();
    }
    follow();
    // Modulation telemetry (ADR-0096, M2): the modulated controls' live
    // values, redrawn only when they move.
    if (auto live = liveModulation_.read(dispatcher_, app_); live != live_) {
        live_ = std::move(live);
        const model::Session& s = app_.head();
        for (Strip& st : strips_)
            if (const model::Track* t = s.tracks.find(st.id)) showModulation(st, *t);
    }
}

// The pass without its time: what the panel shows follows the window, the
// selection and the session.
void Mixer::follow() {
    if (!visible()) return;
    applyHeight();  // the window may have been resized
    if (actions_.ui().selectedTracks != shownSelection_) showSelection();  // the TCP changed it
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    // A load override or a failed plug-in changes the strips without a new project version.
    const bool attention = attention_.poll();
    auto current = app_.versions().head();
    if (!replaced && !attention && current == displayed_ && edited_.empty()) return;
    projectGeneration_ = app_.projectGeneration();
    if (replaced || attention || !displayed_ || !sameStripLayout(*displayed_, *current)) {
        displayed_.reset();
        rebuild(!replaced);
    }
    update();
    edited_.clear();
    displayed_ = std::move(current);
}

}  // namespace supple::gui
