// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/popup.h"
#include "supple/ui/shortcut.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"

namespace supple::ui {
namespace {

class MenuList : public PopupRows {
  public:
    std::span<const MenuItem> items() const { return items_; }
    MenuList(std::string id, std::vector<MenuItem> items, std::function<void()> close)
        : PopupRows(std::move(id)), items_(std::move(items)), close_(std::move(close)) {
        for (auto& item : items_) item.shortcut = shortcutLabel(std::move(item.shortcut));
        rowHeight = 28;
        std::vector<float> heights;
        heights.reserve(items_.size());
        // Keep item indices stable even when a user's layout contains
        // leading, trailing or repeated dividers.
        bool divide = false;
        for (const auto& item : items_) {
            heights.push_back(item.separator ? 0.f : rowHeight);
            if (item.separator) continue;
            if (divide && heights.size() > 1 && heights[heights.size() - 2] == 0)
                heights[heights.size() - 2] = 9;
            divide = true;
            symbols_ |= item.icon != Icon::None || item.checked;
        }
        setRowHeights(heights);
        paintRow = [this](Canvas& c, std::size_t i, const Rect& r, bool) {
            const Theme& t = c.theme();
            const MenuItem& item = items_[i];
            if (item.separator) {
                c.fillRect({r.x + 8, r.y + r.h / 2, r.w - 16, 1}, t.color("rule"));
                return;
            }
            const Color ink = t.color(item.enabled ? "ink" : "ink-faint");
            const auto symbol = item.checked ? Icon::Check : item.icon;
            const auto iconInk = t.color(!item.enabled  ? "ink-faint"
                                         : item.checked ? "accent"
                                                        : "ink-quiet");
            drawIcon(c, symbol, {r.x + 6, r.y, 19, r.h}, iconInk, 16);
            float labelX = r.x + (symbols_ ? 32.f : 12.f);
            if (item.swatch) {
                const Rect chip{labelX, r.y + (r.h - 14) / 2, 14, 14};
                const float radius = t.design() == Design::Linen ? 1.f : 7.f;
                c.fillRound(chip, radius, *item.swatch);
                c.strokeRound(chip, radius, t.color("ink").withAlpha(0.26f));
                labelX += 21;
            }
            float end = r.right() - 9;
            if (!item.shortcut.empty()) {
                const float size = t.type("caption");
                const float width =
                    std::min(c.textWidth(item.shortcut, Font::Mono, size) + 12, r.w * 0.46f);
                const Rect key{end - width, r.y + (r.h - 18) / 2, width, 18};
                if (t.design() != Design::Linen) {
                    c.fillRound(key, t.radius("s"), t.color("field"));
                    c.strokeRound(key, t.radius("s"), t.color("rule"));
                }
                c.text(key.inset(2), item.shortcut, Font::Mono, size,
                       t.color(item.enabled ? "ink-quiet" : "ink-faint"), kCenter | kMiddle);
                end -= width + 8;
            }
            c.text({labelX, r.y, end - labelX, r.h}, item.label, Font::Ui, t.type("body") - 1, ink);
        };
        onActivate = [this](std::size_t i) {
            const MenuItem& item = items_[i];
            if (item.separator || !item.enabled) return;
            auto run = item.run;  // the menu is destroyed by close
            if (auto closing = close_)
                closing();
            else if (Root* r = root())
                r->closePopup();
            if (run) run();
        };
    }
    Size measure(const Canvas& c, Size room) override {
        float width = 186;
        float label = 0, shortcut = 0;
        for (const auto& item : items_) {
            if (item.separator) continue;
            label = std::max(label, c.textWidth(item.label, Font::Ui, c.theme().type("body") - 1) +
                                        (item.swatch ? 21.f : 0.f));
            if (!item.shortcut.empty())
                shortcut = std::max(
                    shortcut,
                    c.textWidth(item.shortcut, Font::Mono, c.theme().type("caption")) + 32);
        }
        const float height = List::measure(c, room).h;
        width = std::max(width, label + shortcut + (symbols_ ? 49.f : 29.f));
        if (height > room.h) width += ScrollBar::kThickness;
        return {width, height};
    }

  private:
    bool selectable(std::size_t i) const override {
        return i < items_.size() && items_[i].enabled && !items_[i].separator;
    }
    bool symbols_ = false;
    std::vector<MenuItem> items_;
    std::function<void()> close_;
};

}  // namespace

bool PopupRows::onPointer(const PointerEvent& e) {
    using Type = PointerEvent::Type;
    if (e.type == Type::Wheel) return List::onPointer(e);
    if (e.type == Type::Leave || e.type == Type::Cancel) {
        armed_ = false;
        if (selected()) select(std::nullopt);
        return true;
    }
    auto row = rowAt(e.pos);
    if (row && !selectable(*row)) row.reset();
    if (e.type == Type::Down && e.button == 3 && row && onContext) {
        auto context = onContext;
        select(row);
        context(*row, e.pos);
        return true;
    }
    if (e.type == Type::Move || e.type == Type::Enter || (e.type == Type::Down && e.button == 1)) {
        if (e.type == Type::Down) armed_ = row.has_value();
        if (row != selected()) select(row);
        return true;
    }
    if (e.type == Type::Up && e.button == 1) {
        // A popup opened under a held mouse button ignores the release.
        if (!std::exchange(armed_, false)) return true;
        auto activate = onActivate;
        if (row && row == selected() && activate) activate(*row);
        return true;
    }
    return false;
}

bool PopupRows::onKey(const KeyEvent& e) {
    if (count() == 0) return false;
    const auto last = static_cast<int>(count()) - 1;
    const int current = selected() ? static_cast<int>(*selected()) : -1;
    int next = current, dir = 1;
    bool wrap = false;
    switch (e.key) {
        case SDLK_HOME:
            next = 0;
            break;
        case SDLK_END:
            next = last;
            dir = -1;
            break;
        case SDLK_DOWN:
            next = current >= last ? 0 : current + 1;
            wrap = true;
            break;
        case SDLK_UP:
            next = current <= 0 ? last : current - 1;
            dir = -1;
            wrap = true;
            break;
        case SDLK_PAGEUP:
        case SDLK_PAGEDOWN: {
            dir = e.key == SDLK_PAGEUP ? -1 : 1;
            next = std::max(0, current);
            const auto here = rowBounds(static_cast<std::size_t>(next));
            const auto distance = std::max(1.f, bounds().h - here.h);
            while (next + dir >= 0 && next + dir <= last) {
                next += dir;
                const auto there = rowBounds(static_cast<std::size_t>(next));
                if (std::abs(there.y - here.y) >= distance) break;
            }
            break;
        }
        default:
            return List::onKey(e);
    }
    // A page ending in a run of disabled rows stops at the last usable
    // entry on that page. Only the up and down arrows wrap around.
    auto seek = [&](int start, int delta) {
        for (int i = start; i >= 0 && i <= last; i += delta) {
            if (selectable(static_cast<std::size_t>(i))) {
                select(static_cast<std::size_t>(i));
                return true;
            }
        }
        return false;
    };
    if (!seek(next, dir)) {
        if (wrap)
            seek(dir == 1 ? 0 : last, dir);
        else
            seek(next - dir, -dir);
    }
    return true;
}

std::unique_ptr<Node> makeMenu(std::string id, std::vector<MenuItem> items,
                               std::function<void()> close) {
    return std::make_unique<MenuList>(std::move(id), std::move(items), std::move(close));
}

void Root::openMenu(std::string id, std::vector<MenuItem> items, const Rect& anchor,
                    Placement placement, std::function<void()> onClose) {
    openPopup(makeMenu(std::move(id), std::move(items)), anchor, placement, std::move(onClose));
}

void openMenu(Node& owner, std::string id, std::vector<MenuItem> items, const Rect& anchor,
              Placement placement, std::function<void()> onClose) {
    if (Root* root = owner.root())
        root->openPopup(makeMenu(std::move(id), std::move(items)), anchor, placement,
                        std::move(onClose), &owner);
}

TextField& openTextPrompt(Root& root, TextPrompt prompt) {
    auto field = std::make_unique<TextField>(std::move(prompt.id), std::move(prompt.text));
    TextField& edit = *field;
    edit.layout.width = SizeRule::fixed(prompt.width);
    if (prompt.height) edit.layout.height = SizeRule::fixed(*prompt.height);
    edit.onSubmit = [&root, submit = std::move(prompt.submit)](const std::string& text) {
        if (!submit || submit(text)) root.closePopup();
    };
    edit.selectAll();
    root.openPopup(std::move(field), prompt.anchor);
    return edit;
}

// --- Root's popup stack

class PopupFrame : public Node {
  public:
    PopupFrame(std::unique_ptr<Node> content, Rect anchor, Placement placement,
               std::function<void()> closed, Node* focusAfter, Node* owner)
        : Node("popup", Role::Menu),
          onClose(std::move(closed)),
          anchor_(anchor),
          placement_(placement),
          owned_(owner != nullptr) {
        if (focusAfter) restoreFocus = focusAfter->weak_from_this();
        if (owner) owner_ = owner->weak_from_this();
        interactive = true;  // swallow clicks on the frame's padding
        content_ = &add(std::move(content));
    }
    void arrange(const Canvas& c, const Rect& window) override {
        constexpr float border = 3;
        const Size room{std::max(0.f, window.w - 16 - 2 * border),
                        std::max(0.f, window.h - 16 - 2 * border)};
        Size want = content_->measure(c, room);
        if (content_->layout.width.kind == SizeRule::Kind::Fixed)
            want.w = content_->layout.width.value;
        if (content_->layout.height.kind == SizeRule::Kind::Fixed)
            want.h = content_->layout.height.value;
        want.w = std::clamp(want.w, 0.f, room.w);
        want.h = std::clamp(want.h, 0.f, room.h);
        Rect r{anchor_.x - border, anchor_.bottom(), want.w + 2 * border, want.h + 2 * border};
        if (placement_ == Placement::Above ||
            (placement_ == Placement::Below && r.bottom() > window.bottom() - 8 &&
             anchor_.y - want.h - 4 > window.y))
            r.y = anchor_.y - r.h;
        if (placement_ == Placement::Right) r = {anchor_.right() + 2, anchor_.y, r.w, r.h};
        if (placement_ == Placement::Center)
            r = {window.x + (window.w - r.w) / 2, window.y + (window.h - r.h) * 0.42f, r.w, r.h};
        r.x = std::clamp(r.x, window.x + 8, std::max(window.x + 8, window.right() - r.w - 8));
        r.y = std::clamp(r.y, window.y + 8, std::max(window.y + 8, window.bottom() - r.h - 8));
        r.x = std::round(r.x);
        r.y = std::round(r.y);
        setBounds(r);
        content_->arrange(c, r.inset(border));
    }
    void paint(Canvas& c) override {
        const Theme& t = c.theme();
        const Rect b = bounds();
        const bool menu = dynamic_cast<PopupRows*>(content_) != nullptr;
        const bool paper = t.design() == Design::Linen;
        const float r = t.radius(menu ? "m" : "l");
        if (!menu && placement_ == Placement::Center && parent())
            c.fillRect(parent()->bounds(), t.color("shadow").withAlpha(paper ? 0.22f : 0.56f));
        c.shadow({b.x, b.y + 6, b.w, b.h}, r, 22,
                 t.color("shadow").withAlpha(paper ? 0.26f : 0.75f));
        c.fillRound(b, r, t.color(menu ? "raised" : "panel"));
        c.strokeRound(b, r, t.color("key-edge"));
    }
    // Its owner left the tree or was hidden: nobody is there to answer it.
    bool orphaned(const Root& root) const {
        if (!owned_) return false;
        const auto owner = owner_.lock();
        return !owner || owner->root() != &root || !owner->visibleInTree();
    }
    // A menu, wherever it is, or something else that was opened at a place: about what is there.
    // A prompt asks for a text and finds what it is for by itself.
    bool menu() const {
        return dynamic_cast<PopupRows*>(content_) ||
               (placement_ != Placement::Center && !dynamic_cast<TextField*>(content_));
    }
    Node& content() { return *content_; }
    std::function<void()> onClose;
    std::weak_ptr<Node> restoreFocus;

  private:
    Node* content_ = nullptr;
    Rect anchor_;
    Placement placement_;
    bool owned_;
    std::weak_ptr<Node> owner_;
};

Node& Root::openPopup(std::unique_ptr<Node> content, const Rect& anchor, Placement placement,
                      std::function<void()> onClose, Node* owner) {
    Dispatch dispatch(*this);
    auto frame = std::make_unique<PopupFrame>(std::move(content), anchor, placement,
                                              std::move(onClose), focused_, owner);
    PopupFrame& f = static_cast<PopupFrame&>(overlay_->add(std::move(frame)));
    popups_.push_back(&f);
    relayout();
    requestAnimationFrame();
    // Focus the first focusable node inside.
    std::function<Node*(Node&)> first = [&](Node& n) -> Node* {
        if (!n.visible || !n.enabled) return nullptr;
        if (n.focusable) return &n;
        for (const auto& c : n.children())
            if (Node* hit = first(*c)) return hit;
        return nullptr;
    };
    focus(first(f.content()));
    window_.activate();
    return f.content();
}

void Root::closePopup() {
    Dispatch dispatch(*this);
    if (popups_.empty()) return;
    auto* f = static_cast<PopupFrame*>(popups_.back());
    popups_.pop_back();
    auto onClose = std::move(f->onClose);
    const auto restore = f->restoreFocus.lock();
    releaseWithin(f);
    focus(nullptr);
    overlay_->remove(f);  // destroys it
    requestAnimationFrame();
    // Focus returns only to a node still in the tree, shown and enabled.
    if (attached(restore.get()) && restore->visibleInTree()) {
        bool enabled = true;
        for (const Node* n = restore.get(); n; n = n->parent()) enabled &= n->enabled;
        if (enabled) focus(restore.get());
    }
    if (onClose) onClose();
}

void Root::closeOrphanedPopups() {
    for (std::size_t i = 0; i < popups_.size(); ++i)
        if (static_cast<const PopupFrame*>(popups_[i])->orphaned(*this)) {
            while (popups_.size() > i) closePopup();
            return;
        }
}

std::span<const MenuItem> menuItems(const Node& menu) {
    const auto* list = dynamic_cast<const MenuList*>(&menu);
    return list ? list->items() : std::span<const MenuItem>{};
}

Point menuRowCentre(const Node& menu, std::size_t index) {
    if (const auto* list = dynamic_cast<const PopupRows*>(&menu)) {
        const auto row = list->rowBounds(index);
        return {row.x + row.w / 2, row.y + row.h / 2};
    }
    return {};
}

void Root::closeMenus() {
    const auto menu = [](Node* frame) { return static_cast<PopupFrame*>(frame)->menu(); };
    while (std::ranges::any_of(popups_, menu)) closePopup();
}

void Root::closePopups() {
    while (!popups_.empty()) closePopup();
}

}  // namespace supple::ui
