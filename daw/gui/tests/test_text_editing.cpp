// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The text field and the text area: editing, undo, colours, and numbers dragged
// in the text.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/ui/controls.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "ui_fixture.h"

using namespace supple;
using namespace supple::ui;
using namespace supple::gui::test::toolkit;

TEST_CASE("a text field edits by UTF-8 character and word, with selection and clipboard") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    content->layout.padding = Insets::all(8);
    auto& field = content->emplace<TextField>("field", "", "Search");
    std::string submitted;
    int changes = 0;
    field.onChange = [&](const std::string&) { ++changes; };
    field.onSubmit = [&](const std::string& s) { submitted = s; };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(root.click("field"));
    CHECK(root.focused() == &field);
    root.text("héllo wörld");
    CHECK(field.text() == "héllo wörld");
    CHECK(changes == 1);
    root.key(SDLK_BACKSPACE);  // one character, two bytes
    CHECK(field.text() == "héllo wörl");
    root.key(SDLK_BACKSPACE, kCtrl);  // a word
    CHECK(field.text() == "héllo ");
    root.key(SDLK_HOME);
    root.key(SDLK_RIGHT);
    root.key(SDLK_RIGHT, kShift);  // select "é"
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{1, 3});
    root.text("e");
    CHECK(field.text() == "hello ");
    root.key(SDLK_A, kCtrl);
    root.key(SDLK_C, kCtrl);
    root.key(SDLK_END);
    root.key(SDLK_V, kCtrl);
    CHECK(field.text() == "hello hello ");
    root.key(SDLK_RETURN);
    CHECK(submitted == "hello hello ");
    // IME: composition shows inline and does not change the text until committed.
    root.composition("にほ", 2);
    CHECK(field.composition() == "にほ");
    CHECK(field.text() == "hello hello ");
    root.frame(false);  // paints with the composition
    root.text("日本");
    CHECK(field.composition().empty());
    CHECK(field.text() == "hello hello 日本");
}

TEST_CASE("a text field undoes its own edits and keeps the key from the project's undo") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& field = content->emplace<TextField>("field", "Bass");
    std::vector<std::string> changes;
    field.onChange = [&](const std::string& s) { changes.push_back(s); };
    int unhandled = 0;
    root.onUnhandledKey = [&](const KeyEvent&) {
        ++unhandled;
        return true;
    };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(root.click("field"));
    root.key(SDLK_END);
    root.text(" DI");
    root.key(SDLK_HOME, kShift);  // the selection ends the step
    root.text("Kick");
    CHECK(field.text() == "Kick");
    changes.clear();
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Bass DI");
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{0, 7});  // as it was replaced
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Bass");
    root.key(SDLK_Z, kCtrl);  // nothing left: the key is still the field's
    CHECK(field.text() == "Bass");
    root.key(SDLK_Z, kCtrl | kShift);
    root.key(SDLK_Y, kCtrl);
    CHECK(field.text() == "Kick");
    CHECK(changes == std::vector<std::string>{"Bass DI", "Bass", "Bass DI", "Kick"});
    CHECK(unhandled == 0);
    // A text its owner sets is not an edit to go back from.
    field.setText("Snare");
    root.key(SDLK_Z, kCtrl);
    CHECK(field.text() == "Snare");
}

TEST_CASE("a text field says as it is left whether there is an edit to apply") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& field = content->emplace<TextField>("field", "Bass");
    std::vector<std::pair<std::string, bool>> left;
    field.onSubmit = [](const std::string&) {};
    field.onBlur = [&](const std::string& text, bool typed) { left.emplace_back(text, typed); };
    root.setContent(std::move(content));
    root.frame(false);
    const auto leave = [&] {
        root.focus(nullptr);
        CHECK_FALSE(field.typed());
        REQUIRE(left.size() == 1);
        return std::exchange(left, {}).front();
    };
    using Left = std::pair<std::string, bool>;
    REQUIRE(root.click("field"));
    CHECK(leave() == Left{"Bass", false});
    REQUIRE(root.click("field"));
    root.key(SDLK_END);
    root.text(" DI");
    CHECK(field.typed());
    CHECK(leave() == Left{"Bass DI", true});
    // Enter has sent it; what is typed after that is another edit.
    REQUIRE(root.click("field"));
    root.key(SDLK_END);
    root.key(SDLK_BACKSPACE);
    root.key(SDLK_RETURN);
    CHECK_FALSE(field.typed());
    CHECK(leave() == Left{"Bass D", false});
    REQUIRE(root.click("field"));
    root.key(SDLK_END);
    root.key(SDLK_RETURN);
    root.key(SDLK_BACKSPACE);
    CHECK(leave() == Left{"Bass ", true});
    // Escape goes back to what is there by now, and only then is somebody else's.
    REQUIRE(root.click("field"));
    root.key(SDLK_END);
    root.text("DI");
    field.showText("Kick");
    CHECK(field.text() == "Bass DI");
    int passed = 0;
    root.onUnhandledKey = [&](const KeyEvent&) { return ++passed > 0; };
    root.key(SDLK_ESCAPE);
    CHECK(field.text() == "Kick");
    CHECK(passed == 0);
    root.key(SDLK_ESCAPE);
    CHECK(passed == 1);
    CHECK(leave() == Left{"Kick", false});
    field.showText("Bass");
    // A text its owner sets replaces the edit.
    REQUIRE(root.click("field"));
    root.text("x");
    field.setText("Snare");
    CHECK(leave() == Left{"Snare", false});
}

TEST_CASE("a text prompt submits on Enter, stays while refused, and Escape drops the edit") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& button = content->emplace<Button>("rename", "Rename");
    root.setContent(std::move(content));
    root.frame(false);
    root.focus(&button);
    std::vector<std::string> sent;
    auto prompt = [&]() -> TextField& {
        return openTextPrompt(root, {.id = "name",
                                     .text = "Bass",
                                     .anchor = button.bounds(),
                                     .submit = [&](const std::string& text) {
                                         sent.push_back(text);
                                         return text != "Bass";
                                     }});
    };
    TextField& field = prompt();
    root.frame(false);
    CHECK(root.focused() == &field);
    CHECK(field.selection() == std::pair<std::size_t, std::size_t>{0, 4});  // typing replaces it
    root.key(SDLK_RETURN);
    CHECK(root.popupOpen());
    root.text("Keys");
    root.key(SDLK_RETURN);
    CHECK_FALSE(root.popupOpen());
    CHECK(root.focused() == &button);
    CHECK(sent == std::vector<std::string>{"Bass", "Keys"});
    prompt();
    root.text("Pad");
    root.key(SDLK_ESCAPE);
    CHECK_FALSE(root.popupOpen());
    CHECK(sent.size() == 2);
}

TEST_CASE("a text area edits across lines: vertical motion, indentation, undo, marks") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& area = content->emplace<TextArea>("area", "voice v\n  1: C4:q\nend");
    area.layout.height = SizeRule::fraction();
    std::string submitted;
    int changes = 0;
    area.onChange = [&](const std::string&) { ++changes; };
    area.onSubmit = [&](const std::string& s) { submitted = s; };
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(area.lineCount() == 3);
    root.focus(&area);
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN);
    root.key(SDLK_END);
    CHECK(area.caretLineColumn() == std::pair{2, 10});
    // Enter keeps the indentation.
    root.key(SDLK_RETURN);
    root.text("E4:q");
    CHECK(area.text() == "voice v\n  1: C4:q\n  E4:q\nend");
    // Up keeps the column where it can; shorter lines clamp.
    root.key(SDLK_DOWN);
    CHECK(area.caretLineColumn().first == 4);
    CHECK(area.caretLineColumn().second == 4);  // "end" is 3 long: clamped to its end
    root.key(SDLK_UP);
    CHECK(area.caretLineColumn() == std::pair{3, 7});  // back to the wanted column
    // A selection across lines, replaced.
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN, kShift);
    root.key(SDLK_DOWN, kShift);
    root.text("x\n");
    CHECK(area.text() == "x\n  E4:q\nend");
    // Undo: the replacement, then the typing burst together with the newline.
    root.key(SDLK_Z, kCtrl);
    CHECK(area.text() == "voice v\n  1: C4:q\n  E4:q\nend");
    root.key(SDLK_Z, kCtrl);
    root.key(SDLK_Z, kShift | kCtrl);
    CHECK(changes > 0);
    root.key(SDLK_RETURN, kCtrl);
    CHECK(submitted == area.text());
    // Marks paint and are kept; setText keeps the caret's line.
    area.setMarks({{2, 4, "unknown pitch", true}});
    root.frame(false);
    CHECK(area.marks().size() == 1);
    area.setText("a\nb\nc\nd");
    CHECK(area.lineCount() == 4);
}

TEST_CASE("text area replacement preserves the UTF-8 caret column") {
    TextArea area("text", "é界Z\nold");
    REQUIRE(area.onKey({SDLK_RIGHT, 0}));
    REQUIRE(area.onKey({SDLK_RIGHT, 0}));
    CHECK(area.caretLineColumn() == std::pair{1, 6});  // byte column after two code points
    area.setText("é界Z\nnew");
    CHECK(area.caretLineColumn() == std::pair{1, 6});
    area.setText("abcd\nnew");
    CHECK(area.caretLineColumn() == std::pair{1, 3});  // same code-point column
}

namespace {

// The syntax colours' tokens, each with the colour given here.
Theme syntaxTheme(const Theme& base, const std::string& only, const std::string& hex) {
    Theme result = base;
    for (const char* token :
         {"track-violet", "track-teal", "track-orange", "track-blue", "ink-quiet"})
        if (only.empty() || only == token)
            result.setColor(token, hex.empty() ? base.color("ink") : parseColor(hex).value());
    return result;
}

// A text area alone in the window, set up by `setup`, as it paints.
gui::Image paintArea(const Theme& theme, const std::string& text, bool lua,
                     const std::function<void(Root&, TextArea&)>& setup = {},
                     bool beforeLayout = false) {
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& area = content->emplace<TextArea>("area", text);
    area.layout.height = SizeRule::fraction();
    area.lineNumbers = false;
    area.lua = lua;
    if (beforeLayout && setup) setup(root, area);
    root.setContent(std::move(content));
    root.frame(false);
    if (!beforeLayout && setup) setup(root, area);
    root.frame(false);
    CHECK(area.lua == lua);
    return root.readBack();
}

// `text` (ASCII) with every character that is not drawn in `token` as a dot:
// the cells whose pixels change with that token's colour.
std::string drawnIn(const std::string& token, const std::string& text) {
    const Theme dark = Theme::dark();
    const gui::Image a = paintArea(syntaxTheme(dark, token, "#ff0000"), text, true);
    const gui::Image b = paintArea(syntaxTheme(dark, token, "#00ff00"), text, true);
    REQUIRE(a.rgba.size() == b.rgba.size());
    Canvas canvas(fixture().window->vg(), fixture().fonts, dark);
    const float size = dark.type("mono");
    const float cell = canvas.textWidth("M", Font::Mono, size), row = std::round(size * 1.5f);
    const float ratio = static_cast<float>(a.width) / 320.0f;
    std::string out;
    int line = 0, column = 0;
    for (const char ch : text) {
        if (ch == '\n') {
            out += ch;
            ++line;
            column = 0;
            continue;
        }
        // The middle of the cell: a neighbour's edge may reach into the rest.
        const float x = 6 + static_cast<float>(column++) * cell;
        const float y = 6 + static_cast<float>(line) * row;
        bool changed = false;
        for (int py = static_cast<int>(y * ratio); py < static_cast<int>((y + row) * ratio); ++py)
            for (int px = static_cast<int>((x + 2) * ratio);
                 px < static_cast<int>((x + cell - 2) * ratio); ++px) {
                REQUIRE(px < a.width);
                REQUIRE(py < a.height);
                const auto i = (static_cast<std::size_t>(py) * static_cast<std::size_t>(a.width) +
                                static_cast<std::size_t>(px)) *
                               4;
                changed = changed || a.rgba[i] != b.rgba[i];
            }
        out += changed ? ch : '.';
    }
    return out;
}

}  // namespace

TEST_CASE("a text area colours Lua tokens when asked") {
    REQUIRE_GL();
    const std::string source =
        "local n = 0x1F + 2.5e-3 .. x\n"
        "endless = play(\"a\\\"end\", 'b')\n"
        "note{4} s:up (n) t[1] = nil\n"
        "--[[ if 1\n"
        "\"end\" ]] do\n"
        "t = [=[ 7 ]]\n"
        "end ]=] 8 -- for \"9\"\n"
        "print(\"open\n"
        "return";
    CHECK(drawnIn("track-violet", source) ==
          "local.......................\n"
          ".............................\n"
          "........................nil\n"
          ".........\n"
          ".........do\n"
          "............\n"
          "....................\n"
          "...........\n"
          "return");
    CHECK(drawnIn("track-orange", source) ==
          "..........0x1F...2.5e-3.....\n"
          ".............................\n"
          ".....4.............1.......\n"
          ".........\n"
          "...........\n"
          "............\n"
          "........8...........\n"
          "...........\n"
          "......");
    CHECK(drawnIn("track-blue", source) ==
          "............................\n"
          "..........play...............\n"
          "note......up...............\n"
          ".........\n"
          "...........\n"
          "............\n"
          "....................\n"
          "print......\n"
          "......");
    CHECK(drawnIn("track-teal", source) ==
          "............................\n"
          "...............\"a\\\"end\"..'b'.\n"
          "...........................\n"
          ".........\n"
          "...........\n"
          "....[=[.7.]]\n"
          "end.]=].............\n"
          "......\"open\n"
          "......");
    CHECK(drawnIn("ink-quiet", source) ==
          "............................\n"
          ".............................\n"
          "...........................\n"
          "--[[.if.1\n"
          "\"end\".]]...\n"
          "............\n"
          "..........--.for.\"9\"\n"
          "...........\n"
          "......");
}

TEST_CASE("a text area's Lua colours follow edits and leave the text alone") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    const std::string source = "local a = 1\nplay(a)";
    const gui::Image plain = paintArea(dark, source, false);
    CHECK(pixelDistance(plain, paintArea(dark, source, true)) > 0);
    auto focus = [](Root& root, TextArea& area) { root.focus(&area); };
    const gui::Image typed = paintArea(dark, source, true, [&](Root& root, TextArea& area) {
        focus(root, area);
        root.frame(false);  // coloured once before the edit
        root.text("--[[");
        CHECK(area.text() == "--[[" + source);
    });
    const gui::Image fresh =
        paintArea(dark, "--[[" + source, true, [&](Root& root, TextArea& area) {
            focus(root, area);
            area.setCaret(4);
        });
    CHECK(pixelDistance(typed, fresh) == 0);
    // Past the bound the text shows plain.
    const std::string large = source + "\n" + std::string(TextArea::kLuaMaxBytes, ' ');
    CHECK(pixelDistance(paintArea(dark, large, false), paintArea(dark, large, true)) == 0);
}

TEST_CASE("a text area's Lua colours move no glyph, mark, caret or selection") {
    REQUIRE_GL();
    const std::string source =
        "local é界 = \"ü界…\" -- naïve 界 note\n"
        "for i = 1, 16 do play(\"C4\", i * 0.25, { velocity = 0.5 }) wait(1) end\n"
        "\tlead:note{'é', 2} return x";
    const std::vector<std::function<void(Root&, TextArea&)>> states = {
        {},
        [](Root&, TextArea& area) {
            area.lineNumbers = true;
            area.setMarks({{1, 7, "unknown", true}, {2, 18, "late", false}});
        },
        [](Root& root, TextArea& area) {  // a selection across lines, from inside a token
            root.focus(&area);
            area.setCaret(2);
            area.setCaret(area.text().find("play") + 2, true);
        },
        [](Root& root, TextArea& area) {  // scrolled sideways
            root.focus(&area);
            area.setCaret(area.text().find(" end\n") + 4);
        },
        [](Root& root, TextArea& area) {  // a composition inside a token
            root.focus(&area);
            area.setCaret(area.text().find("cal "));
            area.onComposition("に1", 1);
            area.invalidate();
        },
        [](Root& root, TextArea& area) {  // and at the end of the text
            root.focus(&area);
            area.setCaret(area.text().size());
            area.onComposition("end", 3);
            area.invalidate();
        },
    };
    for (const Theme& base : {Theme::dark(), Theme::light()}) {
        // With every syntax token in ink, only the placement could differ.
        const Theme theme = syntaxTheme(base, "", "");
        REQUIRE(theme.color("track-blue") == theme.color("ink"));
        for (std::size_t i = 0; i < states.size(); ++i) {
            CAPTURE(base.name());
            CAPTURE(i);
            CHECK(pixelDistance(paintArea(theme, source, false, states[i]),
                                paintArea(theme, source, true, states[i])) == 0);
        }
    }
}

TEST_CASE("a read-only text area navigates, selects and copies, and changes nothing") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    const std::string source = "local a = 1\n  play(a)\nend";
    auto& area = content->emplace<TextArea>("area", source);
    area.layout.height = SizeRule::fraction();
    area.lineNumbers = false;
    area.readOnly = true;
    auto& next = content->emplace<TextField>("next");
    next.layout.height = SizeRule::fixed(24);
    int edits = 0, cancels = 0;
    area.onChange = [&](const std::string&) { ++edits; };
    area.onUndoPoint = [&] { ++edits; };
    area.onSubmit = [&](const std::string&) { ++edits; };
    std::vector<int> unhandled;
    root.onUnhandledKey = [&](const KeyEvent& e) {
        unhandled.push_back(e.key);
        return false;
    };
    root.setContent(std::move(content));
    root.frame(false);
    using Selection = std::pair<std::size_t, std::size_t>;

    // The pointer: a click focuses, three select the line, a drag selects.
    const Rect b = area.bounds();
    const Point top{b.x + 6, b.y + 10};
    root.pointer({PointerEvent::Type::Down, top, 1, 3});
    root.pointer({PointerEvent::Type::Up, top, 1, 3});
    CHECK(root.focused() == &area);
    CHECK(area.selection() == Selection{0, 12});
    root.pointer({PointerEvent::Type::Down, top, 1});
    root.pointer({PointerEvent::Type::Move, {b.right() - 2, b.bottom() - 2}});
    root.pointer({PointerEvent::Type::Up, {b.right() - 2, b.bottom() - 2}, 1});
    CHECK(area.selection() == Selection{0, source.size()});

    // The keyboard: motion by line and word, with a selection, and copy.
    root.key(SDLK_HOME, kCtrl);
    root.key(SDLK_DOWN);
    root.key(SDLK_HOME);
    CHECK(area.caretLineColumn() == std::pair{2, 3});
    root.key(SDLK_RIGHT, kCtrl | kShift);
    CHECK(area.selection() == Selection{14, 18});
    root.key(SDLK_C, kCtrl);
    CHECK(root.clipboard() == "play");

    // No edit, with a selection or without; the keys go no further.
    for (const bool selected : {true, false}) {
        CAPTURE(selected);
        root.key(SDLK_HOME, kCtrl);
        root.key(SDLK_RIGHT, selected ? kShift : 0u);
        const auto before = area.selection();
        root.text("x");
        for (const unsigned mods : {0u, +kShift, +kCtrl, kCtrl | kShift})
            for (const int key : {SDLK_BACKSPACE, SDLK_DELETE, SDLK_RETURN, SDLK_KP_ENTER})
                root.key(key, mods);
        for (const int key : {SDLK_X, SDLK_V, SDLK_Z, SDLK_Y}) root.key(key, kCtrl);
        root.key(SDLK_Z, kCtrl | kShift);
        CHECK(area.text() == source);
        CHECK(area.selection() == before);
    }
    CHECK(root.clipboard() == "play");  // cut copies nothing either
    CHECK(edits == 0);
    root.key(SDLK_A, kCtrl);
    CHECK(area.selection() == Selection{0, source.size()});
    CHECK(unhandled.empty());

    // Other chords go on to the app, as from an editor.
    root.key(SDLK_S, kCtrl);
    CHECK(unhandled == std::vector<int>{SDLK_S});
    // Tab leaves the area instead of indenting.
    root.key(SDLK_TAB);
    CHECK(root.focused() == &next);
    root.key(SDLK_TAB, kShift);
    CHECK(root.focused() == &area);
    // Escape is the owner's.
    unhandled.clear();
    area.onCancel = [&] { ++cancels; };
    root.key(SDLK_ESCAPE);
    CHECK(cancels == 1);
    CHECK(unhandled.empty());

    // The owner replaces the text; there is nothing to undo.
    area.setCaret(14);
    area.setText("one\n  two");
    CHECK(area.text() == "one\n  two");
    CHECK(area.caretLineColumn() == std::pair{2, 3});
    root.key(SDLK_Z, kCtrl);
    CHECK(area.text() == "one\n  two");
    CHECK(edits == 0);
}

TEST_CASE("a text area made read-only keeps its undo for when it is editable again") {
    TextArea area("area", "a");
    area.setCaret(1);
    area.onText("b");
    REQUIRE(area.text() == "ab");
    area.readOnly = true;
    CHECK(area.onKey({SDLK_Z, kCtrl}));
    CHECK(area.text() == "ab");
    area.readOnly = false;
    CHECK(area.onKey({SDLK_Z, kCtrl}));
    CHECK(area.text() == "a");
    area.readOnly = true;
    CHECK(area.onKey({SDLK_Y, kCtrl}));
    CHECK(area.text() == "a");
}

namespace {

// A text area whose runs of digits a Ctrl+drag changes, by one a unit (ten
// with Shift), and the calls it makes, in order.
struct AdjustArea {
    Root root{*fixture().window, fixture().fonts, Theme::dark()};
    TextArea* area = nullptr;
    float cell = 0, row = 0;
    std::vector<std::string> log;
    std::vector<std::size_t> asked;

    explicit AdjustArea(const std::string& text) {
        auto content = std::make_unique<Node>("root");
        content->layout.dir = Layout::Dir::Column;
        area = &content->emplace<TextArea>("area", text);
        area->layout.height = SizeRule::fraction();
        area->onChange = [this](const std::string& s) { log.push_back("change " + s); };
        area->onUndoPoint = [this] { log.push_back("undo " + area->text()); };
        area->onAdjusted = [this] { log.push_back("adjusted " + area->text()); };
        area->onAdjust = [this](std::string_view s,
                                std::size_t byte) -> std::optional<TextArea::Adjustment> {
            asked.push_back(byte);
            auto digit = [s](std::size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
            if (!digit(byte)) return std::nullopt;
            std::size_t a = byte, z = byte;
            while (a > 0 && digit(a - 1)) --a;
            while (digit(z)) ++z;
            const int value = std::stoi(std::string(s.substr(a, z - a)));
            return TextArea::Adjustment{
                a, z, [value](float dx, unsigned mods) {
                    const int step = (mods & kShift) ? 10 : 1;
                    return std::to_string(value + step * static_cast<int>(std::lround(dx)));
                }};
        };
        root.setContent(std::move(content));
        root.frame(false);
        const Theme theme = Theme::dark();
        Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
        cell = canvas.textWidth("M", Font::Mono, theme.type("mono"));
        row = std::round(theme.type("mono") * 1.5f);
    }
    // `column` in cells from the text's left edge, at the middle of the line.
    Point at(float column, int line = 0) const {
        const float gutter = area->lineNumbers ? 2 * cell + 18 : 0;
        return {area->bounds().x + gutter + 6 + column * cell,
                area->bounds().y + 6 + (static_cast<float>(line) + 0.5f) * row};
    }
    void down(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Down, p, 1, 1, mods});
    }
    void move(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Move, p, 0, 1, mods});
    }
    void up(Point p, unsigned mods = kCtrl) {
        root.pointer({PointerEvent::Type::Up, p, 1, 1, mods});
    }
};

using Selection = std::pair<std::size_t, std::size_t>;

}  // namespace

TEST_CASE("a Ctrl+drag adjusts the token under the pointer as one edit") {
    REQUIRE_GL();
    AdjustArea t("a 10 b\nc 98 d");
    t.area->setCaret(1);
    const Point press = t.at(2.5f, 1);
    t.down(press);
    CHECK(t.area->adjusting());
    CHECK(t.asked == std::vector<std::size_t>{9});
    CHECK(t.area->selection() == Selection{9, 11});
    auto by = [&](float dx) { return Point{press.x + dx, press.y}; };
    t.move(by(1));
    CHECK(t.area->text() == "a 10 b\nc 99 d");
    t.move(by(2));  // a longer replacement
    CHECK(t.area->text() == "a 10 b\nc 100 d");
    CHECK(t.area->selection() == Selection{9, 12});
    t.move(by(2), kCtrl | kShift);  // from the press, with the modifiers held now
    CHECK(t.area->text() == "a 10 b\nc 118 d");
    t.move({press.x - 95, press.y + 500});  // only the horizontal distance counts
    CHECK(t.area->text() == "a 10 b\nc 3 d");
    CHECK(t.area->selection() == Selection{9, 10});
    CHECK(t.area->adjusting());
    CHECK(t.log.empty());  // provisional
    t.up({press.x - 95, press.y + 500}, 0);
    CHECK_FALSE(t.area->adjusting());
    CHECK(t.log == std::vector<std::string>{"undo a 10 b\nc 98 d", "change a 10 b\nc 3 d",
                                            "adjusted a 10 b\nc 3 d"});
    CHECK(t.area->selection() == Selection{9, 10});
    t.move(by(40));  // over
    CHECK(t.area->text() == "a 10 b\nc 3 d");
    CHECK(t.asked.size() == 1);

    // A release further on than the last move ends where it was.
    t.log.clear();
    t.down(press);
    t.up(by(4));
    CHECK(t.area->text() == "a 10 b\nc 7 d");
    CHECK(t.log.size() == 3);

    // Back at the start, or never moved: no edit.
    t.log.clear();
    t.down(press);
    t.move(by(5));
    t.move(press);
    t.up(press);
    t.down(press);
    t.up(press);
    CHECK_FALSE(t.area->adjusting());
    CHECK(t.area->text() == "a 10 b\nc 7 d");
    CHECK(t.log.empty());
}

TEST_CASE("an adjustment is one step of the text area's own undo") {
    REQUIRE_GL();
    AdjustArea t("v 10");
    t.area->onUndoPoint = nullptr;
    t.area->setCaret(1);
    const Point press = t.at(2.5f);
    t.down(press);
    for (int i = 1; i <= 5; ++i) t.move({press.x + static_cast<float>(i), press.y});
    t.up({press.x + 5, press.y});
    CHECK(t.area->text() == "v 15");
    t.root.key(SDLK_Z, kCtrl);
    CHECK(t.area->text() == "v 10");
    CHECK(t.area->selection() == Selection{1, 1});
    t.root.key(SDLK_Z, kCtrl);
    CHECK(t.area->text() == "v 10");
    t.root.key(SDLK_Y, kCtrl);
    CHECK(t.area->text() == "v 15");
}

TEST_CASE("an adjustment starts only on a glyph of the text") {
    REQUIRE_GL();
    AdjustArea t("°1 x2\n\n3");
    auto ask = [&](Point p) {
        t.asked.clear();
        t.down(p);
        t.up(p);
        return t.asked;
    };
    using Bytes = std::vector<std::size_t>;
    CHECK(ask(t.at(0.9f)) == Bytes{0});  // the glyph, not the caret nearest to it
    CHECK(ask(t.at(1.1f)) == Bytes{2});
    CHECK(ask(t.at(1.9f)) == Bytes{2});
    CHECK(ask(t.at(4.9f)) == Bytes{5});
    CHECK(ask(t.at(0.9f, 2)) == Bytes{8});
    CHECK(ask(t.at(5.5f)).empty());      // past the line's end
    CHECK(ask(t.at(0.5f, 1)).empty());   // an empty line
    CHECK(ask(t.at(0.5f, 3)).empty());   // below the text
    CHECK(ask(t.at(-1.5f, 2)).empty());  // the gutter

    // A character from another face is not one cell wide: the glyph drawn
    // under the pointer is meant all the same.
    const std::string wide = "\xE2\x80\xA6\xE2\x80\xA6\xE2\x80\xA6\xE2\x80\xA6";
    t.area->setText(wide + "12 34");
    t.root.frame(false);
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    const float before = canvas.textWidth(wide, Font::Mono, theme.type("mono"));
    const std::vector<std::pair<float, std::size_t>> glyphs = {
        {0.5f, 12}, {1.5f, 13}, {3.5f, 15}, {4.5f, 16}};
    for (const auto& glyph : glyphs)
        CHECK(ask(t.at(before / t.cell + glyph.first)) == Bytes{glyph.second});
    CHECK(t.log.empty());
}

TEST_CASE("a declined or unusable adjustment leaves the press to the selection") {
    REQUIRE_GL();
    AdjustArea t("°10 word");
    auto drags = [&](unsigned mods) {
        t.area->setCaret(0);
        t.down(t.at(1.1f), mods);
        CHECK_FALSE(t.area->adjusting());
        t.move(t.at(5.1f), mods);
        t.up(t.at(5.1f), mods);
        CHECK(t.area->selection() == Selection{2, 6});
        CHECK(t.area->text() == "°10 word");
    };
    drags(0);
    CHECK(t.asked.empty());  // a plain drag never asks
    auto render = [](float, unsigned) { return std::string("!"); };
    const std::size_t npos = std::string::npos;
    std::optional<TextArea::Adjustment> answer;
    t.area->onAdjust = [&](std::string_view, std::size_t) { return answer; };
    drags(kCtrl);
    const std::vector<Selection> unusable = {{2, 2}, {3, 4},  {0, 2},    {1, 4},
                                             {4, 2}, {2, 10}, {2, npos}, {npos, npos}};
    for (const Selection& range : unusable) {
        CAPTURE(range.first);
        CAPTURE(range.second);
        answer = TextArea::Adjustment{range.first, range.second, render};
        drags(kCtrl);
    }
    answer = TextArea::Adjustment{2, 4, {}};  // nothing to show
    drags(kCtrl);
    answer = TextArea::Adjustment{2, 4, render};
    t.area->readOnly = true;
    drags(kCtrl);
    t.area->readOnly = false;
    t.area->onAdjust = nullptr;
    drags(kCtrl);
    CHECK(t.log.empty());

    // While composing, the glyphs on show are not all the text's.
    t.area->onAdjust = [&](std::string_view, std::size_t) { return answer; };
    t.root.composition("に", 3);
    t.down(t.at(1.5f));
    CHECK_FALSE(t.area->adjusting());
    t.up(t.at(1.5f));
    t.root.composition("", 0);

    // An end inside a character: "°" from its first byte to its second.
    answer = TextArea::Adjustment{0, 1, render};
    t.down(t.at(0.5f));
    CHECK_FALSE(t.area->adjusting());
    t.up(t.at(0.5f));
    answer = TextArea::Adjustment{0, 2, render};
    t.down(t.at(0.5f));
    CHECK(t.area->adjusting());
    t.move(t.at(1.5f));
    CHECK(t.area->text() == "!10 word");
    t.root.focus(nullptr);
    CHECK(t.area->text() == "°10 word");
}

TEST_CASE("an abandoned adjustment puts the text back without an edit") {
    REQUIRE_GL();
    AdjustArea t("v 10 w");
    int cancels = 0;
    t.area->onCancel = [&] { ++cancels; };
    const Point press = t.at(2.5f), far{press.x + 30, press.y};
    auto start = [&] {
        t.area->setCaret(1);
        t.area->setCaret(5, true);
        t.down(press);
        t.move(far);
        REQUIRE(t.area->adjusting());
        REQUIRE(t.area->text() == "v 40 w");
    };
    auto restored = [&] {
        CHECK_FALSE(t.area->adjusting());
        CHECK(t.area->text() == "v 10 w");
        CHECK(t.area->selection() == Selection{1, 5});
        t.move({far.x + 9, far.y});  // the rest of the drag does nothing
        t.up(far);
        CHECK(t.area->text() == "v 10 w");
        CHECK(t.area->selection() == Selection{1, 5});
        CHECK(t.log.empty());
    };
    start();
    t.root.key(SDLK_ESCAPE);
    CHECK(cancels == 0);  // Escape ended the drag, and only that
    restored();
    start();
    t.root.pointer({PointerEvent::Type::Cancel, {}, 1});
    restored();
    start();
    t.root.focus(nullptr);
    restored();
    start();
    t.root.releaseWithin(t.area);  // hidden
    restored();
    start();
    t.root.pointer({PointerEvent::Type::Down, far, 3});
    restored();
    start();
    t.area->readOnly = true;
    t.move(far);
    t.area->readOnly = false;
    restored();
    start();
    t.area->setText("v 10 w");  // the text it had
    restored();
    start();
    t.area->setText("new 5");
    CHECK_FALSE(t.area->adjusting());
    t.up(far);
    CHECK(t.area->text() == "new 5");
    CHECK(t.log.empty());
}

TEST_CASE("typing does not reach a provisional adjustment") {
    REQUIRE_GL();
    AdjustArea t("v 10");
    const Point press = t.at(2.5f);
    t.down(press);
    t.move({press.x + 2, press.y});
    t.root.text("x");
    t.root.composition("に", 3);
    for (const auto key : {SDLK_BACKSPACE, SDLK_DELETE, SDLK_RETURN, SDLK_TAB, SDLK_LEFT})
        t.root.key(static_cast<int>(key));
    t.root.key(SDLK_Z, kCtrl);
    t.root.key(SDLK_LSHIFT, kShift);
    CHECK(t.area->adjusting());
    CHECK(t.area->text() == "v 12");
    CHECK(t.area->selection() == Selection{2, 4});
    t.up({press.x + 2, press.y});
    CHECK(t.log == std::vector<std::string>{"undo v 10", "change v 12", "adjusted v 12"});
    t.root.text("x");  // and it is an editor again
    CHECK(t.area->text() == "v x");
}

TEST_CASE("an adjustment paints its replacement as the selected text, and nothing before") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    const std::string source = "a \xE2\x80\xA6 10";
    auto picture = [&](const std::string& text, const std::function<void(AdjustArea&)>& setup) {
        AdjustArea t(text);
        t.root.focus(t.area);
        setup(t);
        t.root.frame(false);
        return t.root.readBack();
    };
    const gui::Image plain = picture(source, [](AdjustArea& t) {
        t.area->onAdjust = nullptr;
        t.area->invalidate();
    });
    CHECK(pixelDistance(plain, picture(source, [](AdjustArea&) {})) == 0);
    const gui::Image adjusting = picture("a 10 b", [](AdjustArea& t) {
        const Point press = t.at(2.5f);
        t.down(press);
        t.move({press.x + 90, press.y});
        CHECK(t.area->text() == "a 100 b");
    });
    const gui::Image selected = picture("a 100 b", [](AdjustArea& t) {
        t.area->setCaret(2);
        t.area->setCaret(5, true);
    });
    CHECK(pixelDistance(adjusting, selected) == 0);
}

TEST_CASE("a text area reveals a caret requested before its first layout") {
    REQUIRE_GL();
    std::string source;
    for (int i = 0; i < 50; ++i) source += "note(" + std::to_string(i) + ", 61, .5)\n";
    for (auto pos : {std::size_t{0}, source.size()}) {
        auto place = [pos](Root&, TextArea& area) { area.setCaret(pos); };
        const auto normal = paintArea(Theme::dark(), source, true, place);
        CHECK(pixelDistance(normal, paintArea(Theme::dark(), source, true, place, true)) == 0);
    }
}

TEST_CASE("the wheel scrolls a text area sideways no further than its longest line") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    using Setup = std::function<void(Root&, TextArea&)>;
    const auto across = [](float notches) -> Setup {
        return [notches](Root& root, TextArea&) {
            PointerEvent e{PointerEvent::Type::Wheel, {100, 100}};
            e.wheelX = -notches;
            root.pointer(e);
        };
    };
    const gui::Image still = paintArea(dark, "one line\n", false, across(0));
    CHECK(pixelDistance(still, paintArea(dark, "one line\n", false, across(20))) == 0);
    const std::string wide = std::string(300, 'x') + "end\n";
    const gui::Image end = paintArea(dark, wide, false, across(200));
    CHECK(pixelDistance(end, paintArea(dark, wide, false, across(400))) == 0);
    CHECK(pixelDistance(end, paintArea(dark, wide, false, across(0))) > 0);
}

TEST_CASE("a read-only text area paints as an editor does, scrolls, and shows no composition") {
    REQUIRE_GL();
    const Theme dark = Theme::dark();
    std::string source;
    for (int i = 0; i < 40; ++i) source += "play(" + std::to_string(i) + ") -- note\n";
    using Setup = std::function<void(Root&, TextArea&)>;
    const Setup select = [](Root& root, TextArea& area) {
        root.focus(&area);
        area.setCaret(2);
        area.setCaret(30, true);
    };
    const Setup wheel = [&](Root& root, TextArea& area) {
        select(root, area);
        PointerEvent e{PointerEvent::Type::Wheel, {100, 100}};
        e.wheelY = -2;
        root.pointer(e);
        CHECK(area.selection() == std::pair<std::size_t, std::size_t>{2, 30});
    };
    const Setup end = [](Root& root, TextArea& area) {
        root.focus(&area);
        root.key(SDLK_END, kCtrl);
    };
    auto viewer = [](const Setup& setup) -> Setup {
        return [setup](Root& root, TextArea& area) {
            area.readOnly = true;
            setup(root, area);
        };
    };
    for (const bool lua : {false, true}) {
        CAPTURE(lua);
        const gui::Image still = paintArea(dark, source, lua, viewer(select));
        for (const Setup& setup : {select, wheel, end})
            CHECK(pixelDistance(paintArea(dark, source, lua, setup),
                                paintArea(dark, source, lua, viewer(setup))) == 0);
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(wheel))) > 0);
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(end))) > 0);
        const Setup compose = [&](Root& root, TextArea& area) {
            select(root, area);
            root.composition("にほ", 2);
        };
        CHECK(pixelDistance(still, paintArea(dark, source, lua, viewer(compose))) == 0);
    }
}

TEST_CASE("a disabled text field lies flat and its text is faint; it takes no click or text") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 16;
    auto make = [&](const char* id) -> TextField& {
        auto& f = content->emplace<TextField>(id, "Bass line");
        f.layout.width = SizeRule::fixed(120);
        f.layout.height = SizeRule::fixed(22);
        return f;
    };
    TextField& live = make("live");
    TextField& off = make("off");
    off.enabled = false;
    root.setContent(std::move(content));
    root.frame(false);
    const gui::Image image = root.readBack();
    const float ratio = root.pixelRatio();
    // The light a field gives off: its red channel summed over its bounds,
    // one unit inside (the two share an outline colour).
    auto light = [&](const Node& node) {
        const Rect r = node.bounds().inset(1.5f);
        long sum = 0;
        for (float y = r.y; y < r.bottom(); y += 1 / ratio)
            for (float x = r.x; x < r.right(); x += 1 / ratio)
                sum += image.rgba[(static_cast<std::size_t>(y * ratio) *
                                       static_cast<std::size_t>(image.width) +
                                   static_cast<std::size_t>(x * ratio)) *
                                  4];
        return sum;
    };
    CHECK(light(off) < light(live));  // a darker face and fainter text
    CHECK_FALSE(root.click("off"));
    CHECK(root.focused() == nullptr);
    CHECK(root.click("live"));
    CHECK(root.focused() == &live);
    root.text("!");
    CHECK(off.text() == "Bass line");
}

TEST_CASE("the round knob: vertical relative drag, fine adjustment, readback and reset") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& knob = content->emplace<Knob>("knob");
    std::vector<std::pair<double, Gesture>> calls;
    knob.onChange = [&](double v, Gesture g) { calls.emplace_back(v, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = knob.bounds();
    const Point p{b.x + b.w / 2, b.y + b.h / 2};
    root.pointer({PointerEvent::Type::Down, p, 1});
    CHECK(knob.value() == 0.5);
    CHECK(calls.back().second == Gesture::Begin);
    root.pointer({PointerEvent::Type::Move, {p.x + 100, p.y - 30}, 1});
    CHECK(knob.value() == doctest::Approx(0.7));
    CHECK(calls.back().second == Gesture::Move);
    knob.setValue(0.1);
    CHECK(knob.value() == doctest::Approx(0.7));
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(calls.back().second == Gesture::End);
    knob.setValue(0.5);
    root.pointer({PointerEvent::Type::Down, p, 1});
    root.pointer({PointerEvent::Type::Move, {p.x, p.y - 30}, 1, 1, kShift});
    CHECK(knob.value() == doctest::Approx(0.52));
    root.pointer({PointerEvent::Type::Cancel, p, 1});
    CHECK_FALSE(knob.dragging());
    CHECK(calls.back().second == Gesture::End);
    root.pointer({PointerEvent::Type::Down, p, 1, 2});
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(knob.value() == 0.5);
    CHECK(calls.back().second == Gesture::Set);
    const auto beforeReset = calls.size();
    root.pointer({PointerEvent::Type::Down, p, 1, 2});
    root.pointer({PointerEvent::Type::Up, p, 1});
    CHECK(calls.size() == beforeReset + 1);
    CHECK(calls.back().second == Gesture::Set);
    root.focus(&knob);
    root.key(SDLK_UP);
    CHECK(knob.value() > 0.5);
    root.frame(false);
}
