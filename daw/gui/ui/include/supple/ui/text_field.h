// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Single-line text editing: caret and selection on UTF-8 boundaries, word
// motion, its own undo, clipboard, IME composition shown inline, horizontal
// scrolling.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "supple/ui/node.h"
#include "supple/ui/text_history.h"

namespace supple::ui {

class TextField : public Node {
  public:
    explicit TextField(std::string id, std::string text = {}, std::string placeholder = {});

    std::function<void(const std::string&)> onChange;  // every edit
    std::function<void(const std::string&)> onSubmit;  // Enter
    // Escape. Without it a field with onBlur goes back to what it showed, if it holds an edit.
    std::function<void()> onCancel;
    // The focus moved away (a click elsewhere). `typed`: the text was edited since setText() or
    // Enter. Without that there is nothing to apply: the text is what was shown or sent, and what
    // it stands for may have changed since.
    std::function<void(const std::string& text, bool typed)> onBlur;
    // Keys the field does not use (Up/Down for a list under a search field).
    std::function<bool(const KeyEvent&)> onOtherKey;
    // Show a search glyph inside the field and reserve its space for both
    // drawing and hit testing. The text and accessible value stay unchanged.
    bool search = false;
    bool secret = false;  // show dots (API keys); copy and cut are disabled

    const std::string& text() const { return text_; }
    const std::string& placeholder() const { return placeholder_; }
    void setPlaceholder(std::string placeholder) {
        if (placeholder == placeholder_) return;
        placeholder_ = std::move(placeholder);
        invalidate();
    }
    // Does not call onChange. A different text restarts the undo.
    void setText(std::string text);
    // What the field stands for reads `text` now: shown at once, or after Escape while an edit is
    // under way.
    void showText(std::string text);
    bool typed() const { return typed_; }  // whether the text is an edit under way (onBlur)
    void selectAll();
    // The selection, and the caret at its end: that of the field this one takes the place of.
    void select(std::size_t from, std::size_t to);
    std::pair<std::size_t, std::size_t> selection() const {
        return {std::min(anchor_, caret_), std::max(anchor_, caret_)};
    }
    std::size_t caret() const { return caret_; }
    const std::string& composition() const { return composing_; }

    Size measure(const Canvas& canvas, Size available) override;
    void paint(Canvas& canvas) override;
    bool onPointer(const PointerEvent& e) override;
    Cursor cursorAt(Point) const override { return Cursor::Text; }
    bool onKey(const KeyEvent& e) override;
    bool onText(std::string_view text) override;
    bool onComposition(std::string_view text, int cursor) override;
    void onFocus(bool focused) override;
    std::string valueText() const override { return text_; }

  private:
    void replace(std::size_t from, std::size_t to, std::string_view with, bool typing);
    void erase(std::size_t from, std::size_t to, bool typing);
    void undo(bool redo);
    void moveTo(std::size_t pos, bool extend);
    std::size_t hit(float x) const;
    static std::string dots(const std::string& s);
    std::size_t dotOffset(std::size_t byte) const;
    void changed();
    std::string text_, placeholder_, composing_;
    std::string shown_;  // what an edit started from, or what is there by now
    int composingCursor_ = 0;
    std::size_t caret_ = 0, anchor_ = 0;  // byte offsets on UTF-8 boundaries
    float scroll_ = 0;                    // design units scrolled left
    bool dragging_ = false, typed_ = false;
    TextHistory history_;
    std::vector<std::pair<std::size_t, float>> carets_;  // from the last paint
};

}  // namespace supple::ui
