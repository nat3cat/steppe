// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Multi-line plain-text editing in the monospace face: caret and selection on
// UTF-8 boundaries across lines, line numbers, scrolling, local undo, IME
// composition inline, clipboard, and marks (located diagnostics: a gutter dot,
// a tinted line, the token underlined). No wrapping: long lines scroll.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/ui/node.h"

namespace supple::ui {

class TextArea : public Node {
  public:
    struct Mark {
        int line = 1, column = 1;  // 1-based; column in bytes (the compilers' convention)
        std::string message;
        bool error = true;  // false: a warning
    };

    // A token a drag can change: its bytes [begin, end) in the text, and what
    // to show in their place for a horizontal distance from the press (design
    // units) and the modifiers held. `render` is pure and is called after
    // onAdjust has returned: it must own what it needs of the text.
    struct Adjustment {
        std::size_t begin, end;
        std::function<std::string(float dx, unsigned mods)> render;
    };

    explicit TextArea(std::string id, std::string text = {});

    std::function<void(const std::string&)> onChange;  // every edit
    // For an editor with a shared undo history. Called before each new
    // typing group. Its owner provides undo and redo via Root::onShortcut.
    std::function<void()> onUndoPoint;
    std::function<void(const std::string&)> onSubmit;  // Ctrl+Enter
    std::function<void()> onCancel;                    // Escape
    std::function<void(bool focused)> onFocusChange;
    // Ctrl+drag on a glyph (Cmd on macOS) asks this for the token at its first
    // byte; nullopt, or a range that is empty, misses the glyph or splits a
    // character, leaves the press to the usual selection. Never asked while
    // readOnly or composing. The drag shows the replacement, selected, and
    // ignores typing; its release is one edit (onUndoPoint with the old text
    // and caret in place, then onChange), and Escape, a cancelled pointer,
    // another button, losing the focus or setText() puts the old text back.
    std::function<std::optional<Adjustment>(std::string_view text, std::size_t byte)> onAdjust;
    std::function<void()> onAdjusted;  // after onChange, when a drag changed the text
    // The gutter with the line numbers and the marks' dots. Off for prose
    // (a notes field); set before the first layout.
    bool lineNumbers = true;
    // Lua syntax colours (keywords, strings, numbers, comments, calls) over
    // the same glyphs. Display only: the text is never changed or checked, and
    // a text past kLuaMaxBytes shows plain. Set before the first layout, or
    // invalidate() after a change.
    bool lua = false;
    static constexpr std::size_t kLuaMaxBytes = 256 * 1024;
    // A viewer: focus, navigation, selection, scrolling, copy and Escape work
    // as ever, and nothing the user does changes the text or calls onChange,
    // onUndoPoint or onSubmit. The editing keys are still consumed, so they do
    // not reach the app's shortcuts; Tab moves the focus. setText() still works.
    bool readOnly = false;

    // While adjusting(), the provisional text on show.
    const std::string& text() const { return text_; }
    bool adjusting() const { return adjust_.has_value(); }
    // Replaces the text (no onChange); the caret stays at the same line and
    // column where possible, and local undo restarts.
    void setText(std::string text);
    void setMarks(std::vector<Mark> marks);
    const std::vector<Mark>& marks() const { return marks_; }
    std::pair<std::size_t, std::size_t> selection() const {
        return {std::min(anchor_, caret_), std::max(anchor_, caret_)};
    }
    std::size_t caret() const { return caret_; }
    void setCaret(std::size_t byte, bool extend = false) { moveTo(byte, extend); }
    std::pair<int, int> caretLineColumn() const;  // 1-based, column in bytes
    int lineCount() const { return static_cast<int>(lines_.size()); }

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
    enum class Syntax : std::uint8_t { Keyword, String, Number, Comment, Call };
    struct Span {  // a coloured token, in bytes; the rest is plain
        std::size_t begin, end;
        Syntax kind;
    };
    void reindex();
    void lexLua();  // text_ into spans_, when it changed
    void paintLuaLine(Canvas& c, int line, float x0, float y) const;
    int lineOf(std::size_t byte) const;
    std::size_t lineStart(int line) const { return lines_[static_cast<std::size_t>(line)]; }
    std::size_t lineEnd(int line) const;
    int columnOf(std::size_t byte) const;  // code points from the line start
    std::size_t byteAt(int line, int column) const;
    std::size_t hit(Point p) const;
    void replace(std::size_t from, std::size_t to, std::string_view with, bool typing);
    void moveTo(std::size_t pos, bool extend, bool keepColumn = false);
    bool snapshot(bool typing);  // false if the owner removed or replaced this edit
    void undo(bool redo);
    const std::vector<std::pair<std::size_t, float>>* measured(int line) const;
    std::optional<std::size_t> glyphAt(Point p) const;  // the glyph's first byte
    bool beginAdjust(const PointerEvent& e);
    void adjustTo(const PointerEvent& e);
    void endAdjust(bool commit);
    void ensureCaretVisible();
    float gutterWidth() const;
    Rect textBox() const;

    std::string text_, composing_;
    std::vector<std::size_t> lines_{0};  // byte offset of each line start
    std::vector<Mark> marks_;
    std::vector<Span> spans_;  // ascending, for `lua`; may cross lines
    bool spansStale_ = true;
    int composingCursor_ = 0;
    std::size_t caret_ = 0, anchor_ = 0;
    int wantColumn_ = -1;  // kept across Up/Down
    bool revealOnPaint_ = false;
    float scrollX_ = 0, scrollY_ = 0;
    float charW_ = 7.2f, lineH_ = 18.0f, fontSize_ = 12.0f;
    bool dragging_ = false;
    struct State {
        std::string text;
        std::size_t caret, anchor;
    };
    std::vector<State> undo_, redo_;
    std::chrono::steady_clock::time_point lastTyping_{};
    bool typingBurst_ = false;
    struct Adjusting {
        Adjustment token;  // `end` follows the replacement on show
        State before;
        float pressX, x;  // of the press and of the replacement on show
    };
    std::optional<Adjusting> adjust_;
    // With onAdjust, the painted lines whose glyphs may not be one cell wide
    // (a character from another face, a tab): each glyph's end, from the line.
    struct Measured {
        int line;
        std::vector<std::pair<std::size_t, float>> carets;
    };
    std::vector<Measured> measured_;
    std::shared_ptr<char> life_ = std::make_shared<char>();  // a callback may remove the area
};

}  // namespace supple::ui
