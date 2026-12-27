// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The parts a mixer strip is made of (docs/specs/gui-arrange.md#mixer), and their sizes. The
// mixer's own: mixer.cpp, mixer_strips.cpp and mixer_drag.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "mixer/mixer.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/tcp_geometry.h"

namespace supple::gui::mixer_detail {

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

constexpr float chainRows(int n) { return n <= 0 ? 0 : n * kSlotH + (n - 1) * kSlotGap; }
constexpr float panelHeight(int slots) {
    return kGripH + kHeaderH + kStripChrome + kFaderH + chainRows(slots);
}
constexpr int kDefaultSlots = 5, kMinSlots = 2;

// A console algorithm's project.set value ("console_zero").
std::string consoleId(model::ConsoleAlgorithm a);

// Whether two sessions make the same strips, so only their values can differ.
bool sameStripLayout(const model::Session& a, const model::Session& b);

// A send as its row says it: "→ Hall −6.0 dB".
std::string sendText(const model::Session& session, const model::Route& route);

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
    bool move(ui::Point p);
    // A release: true when it ended a drag (so it is not a click).
    bool release(ui::Point p);
    bool cancel();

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
    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;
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
    // A parameter of it is modulated: views::kModMark at its right in
    // `signal-cv`, the name centred in the room left of it.
    bool modulated = false;
    bool modulationOn = true;  // false: every route is off, the mark dimmed
    std::string valueText() const override;
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
};

// A strip's name: a double-click edits it in place; Enter or a click anywhere
// else keeps the edit, Escape drops it. A single press goes on to the strip.
class NameEdit : public ui::Node {
  public:
    NameEdit(const std::string& tid, const std::string& name,
             std::function<void(const std::string&)> commit);
    ui::Label* label() const { return label_; }
    bool editing() const { return editing_; }
    void start();
    std::optional<std::string> typed() const;              // none while the name is as it was
    void resume(const std::optional<std::string>& typed);  // start() with it, in a strip made anew
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override {
        setBounds(r);
        label_->arrange(canvas, r);
        field_->arrange(canvas, {r.x, r.y - 1, r.w, r.h + 2});
    }
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    void finish(const std::string& text, bool keep);
    ui::Label* label_ = nullptr;
    ui::TextField* field_ = nullptr;
    std::function<void(const std::string&)> commit_;
    bool editing_ = false;
};

// A rack that feeds a channel, above its plug-ins (signal order): its name on
// a rack module's face, and a faint "rack". A modulator rack (one homed on the
// strip's track that holds a Mod Out) is a mod slot: the same face with "mod"
// in signal-cv, the colour modulation has everywhere. A click opens the rack
// window on it (a double-click's second press does nothing more); a
// right-click is the strip's.
class RackSlot : public ui::Button {
  public:
    RackSlot(std::string id, std::string name, std::function<void()> click, bool mod = false)
        : Button(std::move(id), name, std::move(click)), name_(std::move(name)), mod_(mod) {}
    bool mod() const { return mod_; }
    bool onPointer(const ui::PointerEvent& e) override;
    void paint(ui::Canvas& c) override;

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
    void paint(ui::Canvas& c) override;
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
    std::string valueText() const override;
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1) return false;
        meter_->clearPeak();
        return true;
    }

  private:
    ui::Meter* meter_;
};

// Rows of one height under each other, scrolled by the wheel or a bar when they
// are more than the room the panel gives them.
class RowList : public ui::Node {
  public:
    RowList(std::string id, float rowHeight, float gap);
    int count() const { return static_cast<int>(rows_.size()); }
    float content() const;
    // Where the list is scrolled to; a rebuilt strip's list takes the old
    // one's place (arrange clamps it to the new content).
    float scroll() const { return scroll_; }
    void setScroll(float v) { scroll_ = v; }
    // A scroll by `dy` units: true when the list moved.
    bool scrollBy(float dy);
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override;
    bool onPointer(const ui::PointerEvent& e) override;

  protected:
    template <class Row>
    Row& append(std::unique_ptr<Row> row) {
        Row& ref = *row;
        rows_.push_back(&ref);
        add(std::move(row));
        return ref;
    }
    bool onRow(ui::Point p) const;
    float pitch() const { return rowHeight_ + gap_; }

  private:
    const float rowHeight_, gap_;
    std::vector<ui::Node*> rows_;
    ui::ScrollBar* bar_ = nullptr;
    float scroll_ = 0;
};

// A strip's chain: the racks that feed it in route order, then its plug-ins.
class FxList : public RowList {
  public:
    explicit FxList(std::string id);
    FxSlot& addSlot(std::unique_ptr<FxSlot> slot);
    RackSlot& addRack(std::unique_ptr<RackSlot> slot) { return append(std::move(slot)); }
    const std::vector<FxSlot*>& slots() const { return slots_; }
    void paint(ui::Canvas& c) override;
    std::function<void()> onDoubleClick;  // on the list's empty part: add a plug-in
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    std::vector<FxSlot*> slots_;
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
    bool onPointer(const ui::PointerEvent& e) override;
    // The text's colour: quiet (faint when muted), a third of the way to the
    // full ink while hovered or pressed.
    ui::Color ink(const ui::Theme& t) const {
        const ui::Color base = t.color(muted_ ? "ink-faint" : "ink-quiet");
        if (!hovered() && !pressed()) return base;
        return base.toward(t.color(muted_ ? "ink-quiet" : "ink"), 0.4f);
    }
    void paint(ui::Canvas& c) override;

  private:
    bool muted_ = false;
};

// A strip's sends, up to two in view.
class SendList : public RowList {
  public:
    static constexpr int kShown = 2;
    explicit SendList(std::string id) : RowList(std::move(id), kSendH, 0) {}
    void addRow(std::unique_ptr<SendRow> row);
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
    void revealChild(const ui::Node& strip, ui::Rect& field) override;
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override;
};

// Strips side by side, scrolled horizontally (wheel or the bar); the masters
// stay pinned to the right edge.
class StripRow : public ui::Node {
  public:
    explicit StripRow(ui::ScrollView& viewport);
    void clear();
    void addStrip(std::unique_ptr<ui::Node> strip, bool pinned) {
        (pinned ? pinned_ : scrolled_)->add(std::move(strip));
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& b) override;
    void paint(ui::Canvas& c) override;
    // The part of the row that scrolls (the masters at its right do not),
    // and a scroll by `dx` units: true when the strips moved.
    ui::Rect scrolledArea() const { return scrolled_->bounds().intersect(viewport_.bounds()); }
    ui::Rect pinnedArea() const { return pinned_->bounds().intersect(viewport_.bounds()); }
    ui::Rect visibleStrip(const ui::Node& strip) const {
        return strip.bounds().intersect(strip.parent() == pinned_ ? pinnedArea() : scrolledArea());
    }
    ui::Rect visibleArea() const { return bounds().intersect(viewport_.bounds()); }
    const ui::ScrollView& viewport() const { return viewport_; }
    void revealChild(const ui::Node& child, ui::Rect& field) override;
    bool scrollBy(float dx);
    std::function<void()> onDoubleClick;           // on the row's empty space
    std::function<void(ui::Point)> onContextMenu;  // a right-click there
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    void relayout() {
        if (ui::Root* r = root()) r->relayout();
    }
    // A strip (as far as its group shows it) or the scroll bar is under `p`.
    bool overStrip(ui::Point p) const;
    ui::ScrollView& viewport_;
    StripGroup* scrolled_ = nullptr;
    StripGroup* pinned_ = nullptr;
    ui::ScrollBar* bar_ = nullptr;
};

// The track's colour, as a stripe under the strip's name (nothing when none).
class ColorStripe : public ui::Node {
  public:
    ColorStripe(std::string id, std::string colour);
    void paint(ui::Canvas& c) override {
        if (const auto colour = c.theme().trackColor(colour_)) c.fillRect(bounds(), *colour);
    }

  private:
    std::string colour_;
};

class ChannelNumber : public ui::Node {
  public:
    ChannelNumber(model::Id track, std::string color,
                  const std::function<std::size_t(model::Id)>& lookup);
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
    StripFrame(std::string id, const ui::ScrollView& viewport, std::function<void(ui::Point)> menu);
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
    // The track selection the TCP shares: a press on the strip's
    // empty part selects (Ctrl toggles, Shift extends); a right-click keeps a
    // selection the strip is part of.
    std::function<void(unsigned mods)> select;
    std::function<bool()> selected;
    void arrange(const ui::Canvas& canvas, const ui::Rect& r) override;
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;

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
    void paint(ui::Canvas& c) override;

  private:
    std::shared_ptr<const Mixer::DragView> view_;
};

}  // namespace supple::gui::mixer_detail
