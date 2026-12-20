// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/widgets.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>

namespace supple::ui {

Label::Label(std::string id, std::string text, Font font, std::string sizeToken,
             std::string colorToken)
    : Node(std::move(id), Role::Label),
      text_(std::move(text)),
      font_(font),
      size_(std::move(sizeToken)),
      color_(std::move(colorToken)) {
    layout.width = SizeRule::content();
    layout.height = SizeRule::content();
}

void Label::setText(std::string text) {
    if (text == text_) return;
    text_ = std::move(text);
    invalidate();
    if (layout.width.kind == SizeRule::Kind::Content) relayout();
}

void Label::setMark(std::string mark, std::string token) {
    if (mark == mark_ && token == markColor_) return;
    mark_ = std::move(mark);
    markColor_ = std::move(token);
    invalidate();
    if (layout.width.kind == SizeRule::Kind::Content) relayout();
}

namespace {
constexpr float kMarkGap = 4;  // between a label's text and its mark
}

Size Label::measure(const Canvas& canvas, Size) {
    const float size = canvas.theme().type(size_);
    const Insets& p = layout.padding;
    const float mark =
        mark_.empty() ? 0.0f : canvas.textWidth(mark_, Font::UiBold, size) + kMarkGap;
    return {canvas.textWidth(text_, font_, size) + mark + p.left + p.right,
            size * 1.4f + p.top + p.bottom};
}

void Label::paint(Canvas& canvas) {
    const Insets& p = layout.padding;
    const Rect b = bounds();
    const Rect inner{b.x + p.left, b.y + p.top, std::max(0.0f, b.w - p.left - p.right),
                     std::max(0.0f, b.h - p.top - p.bottom)};
    const Theme& t = canvas.theme();
    const float size = t.type(size_);
    if (mark_.empty()) {
        canvas.text(inner, text_, font_, size, t.color(color_), align);
        return;
    }
    const float mw = canvas.textWidth(mark_, Font::UiBold, size);
    Rect room = inner;
    room.w = std::max(0.0f, inner.w - mw - kMarkGap);
    canvas.text(room, text_, font_, size, t.color(color_), align);
    const float tw = std::min(canvas.textWidth(text_, font_, size), room.w);
    canvas.text({room.x + tw + kMarkGap, inner.y, mw + 1, inner.h}, mark_, Font::UiBold, size,
                t.color(markColor_.empty() ? color_ : markColor_), kLeft | kMiddle);
}

Heading::Heading(std::string id, Icon symbol, std::string name)
    : Label(std::move(id), std::move(name), Font::UiBold, "heading"), icon_(symbol) {}
Size Heading::measure(const Canvas& c, Size available) {
    const auto& t = c.theme();
    const float width = c.textWidth(text(), titleFace(t.design()), t.type("heading"));
    const float badge =
        mark().empty() ? 0.f : c.textWidth(mark(), Font::UiBold, t.type("caption")) + 24;
    return {std::ceil(width) + (icon_ == Icon::None ? 4 : 30) + badge, std::min(available.h, 24.f)};
}
void Heading::paint(Canvas& c) {
    auto b = bounds();
    if (!mark().empty()) {
        const auto& t = c.theme();
        const auto tint = t.color(markColor().empty() ? "accent" : markColor());
        const float size = t.type("caption");
        const float width = c.textWidth(mark(), Font::UiBold, size) + 14;
        if (b.w > width + 76) {
            const float textWidth = c.textWidth(text(), titleFace(t.design()), t.type("heading"));
            const float x = std::min(b.right() - width,
                                     b.x + (icon_ == Icon::None ? 0.f : 25.f) + textWidth + 10);
            const Rect badge{x, b.y + (b.h - 20) / 2, width, 20};
            c.fillRound(badge, t.radius("s"), tint.withAlpha(0.14f));
            c.text(badge, mark(), Font::UiBold, size, tint, kCenter | kMiddle);
            b.w = x - b.x - 8;
        }
    }
    drawHeading(c, b, icon_, text());
}

PanelBar::PanelBar(std::string id, float height) : Node(std::move(id)) {
    layout.height = SizeRule::fixed(height);
    layout.dir = Layout::Dir::Row;
    layout.align = Layout::Align::Center;
    layout.padding = Insets::xy(10, 5);
    layout.gap = 8;
}
void PanelBar::showFrom(Node& child, float width) { optional_.emplace_back(&child, width); }
void PanelBar::arrange(const Canvas& c, const Rect& r) {
    for (auto [child, width] : optional_) child->visible = r.w >= width;
    Node::arrange(c, r);
}
void PanelBar::paint(Canvas& c) { drawPanelBar(c, bounds()); }

Button::Button(std::string id, std::string text, std::function<void()> click)
    : Node(std::move(id), Role::Button), onClick(std::move(click)), text_(std::move(text)) {
    focusable = true;
    interactive = true;
    layout.width = SizeRule::content();
    layout.height = SizeRule::fixed(28);
}

Button& Button::symbol(Icon glyph, bool subtle) {
    icon = glyph;
    iconOnly = true;
    quiet = subtle;
    if (hint.name.empty()) hint.name = text_;
    return *this;
}

CommandRow::CommandRow(std::string key, float height) : Node(std::move(key)) {
    layout.dir = Layout::Dir::Row;
    layout.height = SizeRule::fixed(height);
    layout.gap = 6;
    layout.align = Layout::Align::Center;
}
void CommandRow::compact(Button& button) { compact_.push_back(&button); }
void CommandRow::arrange(const Canvas& c, const Rect& r) {
    for (auto* button : compact_) button->iconOnly = false;
    for (auto* button : compact_) {
        if (!button->visible || button->icon == Icon::None) continue;
        if (Node::measure(c, {r.w, r.h}).w <= r.w) break;
        button->iconOnly = true;
        if (button->hint.name.empty()) button->hint.name = button->valueText();
    }
    Node::arrange(c, r);
}

Size ChoiceButton::measure(const Canvas& c, Size available) {
    auto size = Button::measure(c, available);
    size.w += 18;
    return size;
}
void ChoiceButton::paint(Canvas& c) {
    const auto b = bounds();
    const auto& t = c.theme();
    drawField(c, b, focused(), hovered() || pressed(), enabled);
    const auto ink = t.color(enabled ? "ink" : "ink-faint");
    if (icon != Icon::None) drawIcon(c, icon, {b.x + 9, b.y, 16, b.h}, ink, 16);
    const float left = icon == Icon::None ? 10.f : 32.f;
    c.text({b.x + left, b.y, std::max(0.f, b.w - left - 27), b.h}, valueText(), Font::Ui,
           t.type("small"), ink);
    drawIcon(c, indicator, {b.right() - 23, b.y, 16, b.h},
             t.color(enabled ? "ink-quiet" : "ink-faint"), 15);
}

Size SwitchButton::measure(const Canvas& c, Size available) {
    auto size = Button::measure(c, available);
    size.w += 42;
    return size;
}
void SwitchButton::setState(bool on) {
    setText(on ? "On" : "Off");
    if (on_ == on) return;
    on_ = on;
    invalidate();
}
void SwitchButton::paint(Canvas& c) {
    const auto b = bounds();
    const auto& t = c.theme();
    const auto sw = Rect{b.x + 4, b.y + (b.h - 18) / 2, 34, 18};
    const auto active = t.color("accent");
    const auto face = on_ && enabled ? active : t.color("field");
    const bool paper = t.design() == Design::Linen;
    c.fillRound(sw, paper ? 3 : 9, face);
    if (!on_ || !enabled) c.strokeRound(sw, paper ? 3 : 9, t.color("key-edge"));
    const auto thumb = Rect{sw.x + (on_ ? 19.f : 3.f), sw.y + 3, 12, 12};
    c.fillRound(thumb, paper ? 2 : 6, on_ ? t.on(face) : t.color(hovered() ? "ink" : "ink-faint"));
    c.text({sw.right() + 9, b.y, std::max(0.f, b.w - 48), b.h}, valueText(), Font::UiBold,
           t.type("small"), t.color(on_ && enabled ? "ink" : "ink-quiet"));
    if (focused() || hovered() || pressed())
        c.strokeRound({sw.x - 3, sw.y - 3, sw.w + 6, sw.h + 6}, paper ? 4 : 12,
                      t.color(focused() ? "focus" : "ink-quiet"));
}

TabButton::TabButton(std::string id, Icon glyph, std::string name, std::function<void()> click,
                     std::function<bool()> selected)
    : Button(std::move(id), std::move(name), std::move(click)), selected_(std::move(selected)) {
    icon = glyph;
    layout.height = SizeRule::fixed(30);
}
void TabButton::paint(Canvas& c) {
    drawTab(c, bounds(), icon, iconOnly ? std::string() : valueText(), selected_(),
            hovered() || pressed(), focused());
}

Section::Section(std::string id, std::string name, Icon glyph)
    : Label(std::move(id), std::move(name), Font::UiBold, "small", "ink-quiet"), icon_(glyph) {
    layout.height = SizeRule::fixed(28);
    layout.width = SizeRule::fraction();
}
void Section::paint(Canvas& c) {
    auto b = bounds();
    const auto& t = c.theme();
    if (icon_ != Icon::None && b.w > 32) {
        drawIcon(c, icon_, {b.x, b.y, 17, b.h}, t.color("accent"), 16);
        b.x += 23;
        b.w -= 23;
    }
    const auto face = t.design() == Design::Linen ? Font::Serif
                      : t.design() == Design::Ion ? Font::Mono
                                                  : Font::UiBold;
    const float size = t.type(t.design() == Design::Linen ? "heading" : "small");
    c.text(b, text(), face, size, t.color("ink"));
    const float start = b.x + c.textWidth(text(), face, size) + 12;
    if (start + 8 < b.right())
        c.fillRect({start, std::floor(b.y + b.h / 2), b.right() - start, 1}, t.color("rule"));
}

void Button::setText(std::string text) {
    if (text == text_) return;
    text_ = std::move(text);
    invalidate();
    relayout();
}

Size Button::measure(const Canvas& canvas, Size) {
    const Theme& t = canvas.theme();
    if (icon != Icon::None && iconOnly) return {28, 28};
    const float mark =
        (icon == Icon::None ? 0.f : 20.f) +
        (mark_.empty() ? 0.0f : canvas.textWidth(mark_, Font::UiBold, t.type("small")) + 1);
    return {canvas.textWidth(text_, Font::UiBold, t.type("small")) + mark + 2 * t.space("m"), 28};
}

void Button::setMark(std::string mark, std::string token) {
    if (mark == mark_ && token == markColor_) return;
    mark_ = std::move(mark);
    markColor_ = std::move(token);
    invalidate();
    relayout();
}

void Button::paintText(Canvas& canvas, const Rect& b, Color ink) const {
    const Theme& t = canvas.theme();
    const float size = t.type("small");
    if (icon != Icon::None && mark_.empty()) {
        const float tw = canvas.textWidth(text_, Font::UiBold, size);
        if (iconOnly || text_.empty()) {
            drawIcon(canvas, icon, b, ink, std::min(18.f, b.h - 2));
            return;
        }
        if (tw + 23 <= b.w) {
            const float x = b.x + (b.w - tw - 20) / 2;
            drawIcon(canvas, icon, {x, b.y, 15, b.h}, ink, 15);
            canvas.text({x + 20, b.y, tw + 1, b.h}, text_, Font::UiBold, size, ink);
            return;
        }
    }
    if (mark_.empty()) {
        const bool narrow =
            !narrowText_.empty() && canvas.textWidth(text_, Font::UiBold, size) > b.w;
        canvas.text(b, narrow ? narrowText_ : text_, Font::UiBold, size, ink, kCenter | kMiddle);
        return;
    }
    const float tw = canvas.textWidth(text_, Font::UiBold, size);
    const float mw = canvas.textWidth(mark_, Font::UiBold, size);
    const float x = b.x + std::max(0.0f, (b.w - tw - mw - 1) / 2);
    canvas.text({x, b.y, tw + 1, b.h}, text_, Font::UiBold, size, ink, kLeft | kMiddle);
    canvas.text({x + tw + 1, b.y, mw + 1, b.h}, mark_, Font::UiBold, size,
                !enabled || markColor_.empty() ? ink : t.color(markColor_.c_str()),
                kLeft | kMiddle);
}

void Button::setNarrowText(std::string text) {
    if (text == narrowText_) return;
    narrowText_ = std::move(text);
    invalidate();
}

void Button::setEmphasis(bool on) {
    if (on == emphasis_) return;
    emphasis_ = on;
    invalidate();
}

void Button::setTextColor(std::string token) {
    if (token == textColor_) return;
    textColor_ = std::move(token);
    invalidate();
}

void Button::paint(Canvas& canvas) {
    const Theme& t = canvas.theme();
    const Rect b = bounds();
    KeyState state{enabled, hovered(), pressed_, focused(), quiet};
    if (primary) state.active = t.color("accent");
    auto ink = drawKey(canvas, b, state);
    if (enabled && !primary) {
        if (!textColor_.empty())
            ink = t.color(textColor_);
        else if (emphasis_)
            ink = t.color("ink");
    }
    paintText(canvas, b, ink);
}

bool Button::onPointer(const PointerEvent& e) {
    if (e.button != 1 && e.type != PointerEvent::Type::Move && e.type != PointerEvent::Type::Cancel)
        return false;
    switch (e.type) {
        case PointerEvent::Type::Down:
            pressed_ = true;
            invalidate();
            return true;
        case PointerEvent::Type::Cancel:
            pressed_ = false;
            invalidate();
            return true;
        case PointerEvent::Type::Up: {
            const bool fire = pressed_ && bounds().contains(e.pos);
            pressed_ = false;
            invalidate();
            auto callback = onClick;
            if (fire && callback) callback();
            return true;
        }
        default:
            return false;
    }
}

// Enter activates; Space is never a button's (it is play/stop everywhere).
bool Button::onKey(const KeyEvent& e) {
    if (e.key == SDLK_RETURN || e.key == SDLK_KP_ENTER) {
        auto callback = onClick;
        if (callback) callback();
        return true;
    }
    return false;
}

}  // namespace supple::ui
