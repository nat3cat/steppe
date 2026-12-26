// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Basic widgets. Each reads theme tokens only and exposes its value for
// tests (valueText).
#pragma once

#include <functional>
#include <string>

#include "supple/ui/design.h"
#include "supple/ui/node.h"
#include "supple/ui/press.h"

namespace supple::ui {

class Label : public Node {
  public:
    Label(std::string id, std::string text, Font font = Font::Ui, std::string sizeToken = "body",
          std::string colorToken = "ink");
    void setText(std::string text);
    const std::string& text() const { return text_; }
    void setColor(const std::string& token);
    int align = kLeft | kMiddle;
    // A short mark right after a left-aligned text, in its own theme colour
    // ("" for the text's), in UiBold; "" for none. The text elides in the
    // room left of the mark, so the mark never covers it. Not part of
    // valueText().
    void setMark(std::string mark, std::string token = {});
    const std::string& mark() const { return mark_; }
    const std::string& markColor() const { return markColor_; }
    Size measure(const Canvas& canvas, Size available) override;
    void paint(Canvas& canvas) override;
    std::string valueText() const override { return text_; }

  private:
    std::string text_;
    Font font_;
    std::string size_, color_, mark_, markColor_;
};

// Consistent section titles on docks, sheets and secondary windows. Text
// retains the normal label semantics and can be changed by the owner.
class Heading : public Label {
  public:
    Heading(std::string id, Icon icon, std::string text);
    Size measure(const Canvas&, Size) override;
    void paint(Canvas&) override;

  private:
    Icon icon_;
};

// A dock's command row. Optional controls can give way at narrow widths.
// Only register children whose visibility follows the bar's width alone.
class PanelBar : public Node {
  public:
    explicit PanelBar(std::string id, float height = 40);
    void showFrom(Node& child, float width);
    void arrange(const Canvas&, const Rect&) override;
    void paint(Canvas&) override;

  private:
    std::vector<std::pair<Node*, float>> optional_;
};

class Button : public Node {
  public:
    Button(std::string id, std::string text, std::function<void()> onClick = {});
    std::function<void()> onClick;
    void setText(std::string text);
    Size measure(const Canvas& canvas, Size available) override;
    void paint(Canvas& canvas) override;
    bool onPointer(const PointerEvent& e) override;
    bool onKey(const KeyEvent& e) override;
    std::string valueText() const override { return text_; }
    // A quiet button has no box at rest: its text alone, in quiet ink; the
    // box appears under the pointer. For the secondary buttons that repeat
    // on every track row and mixer strip.
    bool quiet = false;
    // Explicitly assigned by the owner. The text is retained as the control's
    // accessible name when the glyph is shown alone.
    Icon icon = Icon::None;
    bool iconOnly = false, primary = false;
    // A compact command with an explicit, accessible name and hover hint.
    Button& symbol(Icon glyph, bool subtle = true);
    // A quiet button whose text is in full ink at rest, to say that what it
    // opens is not empty (a track's "fx" with plug-ins in its chain).
    void setEmphasis(bool on);
    bool emphasis() const { return emphasis_; }
    // The text in one theme colour whatever the state, while enabled ("" = the usual): for the
    // one feature that has a colour (a chain holding a disabled plug-in, `meter-hot`).
    void setTextColor(std::string token);
    const std::string& textColor() const { return textColor_; }
    // A short mark after the text, in its own theme colour, the two centred
    // together ("fx" and the modulation mark in `signal-cv`); "" for none.
    // Not part of valueText().
    void setMark(std::string mark, std::string token = {});
    const std::string& mark() const { return mark_; }
    const std::string& markColor() const { return markColor_; }
    // Drawn instead of the text when the text does not fit, rather than the
    // text elided ("2" for a narrow "Group 2" tab); "" elides as usual. Not
    // part of valueText().
    void setNarrowText(std::string text);
    const std::string& narrowText() const { return narrowText_; }

  protected:
    bool pressed() const { return press_.held(); }

  private:
    // The text, and the mark after it when there is one, centred in `b`.
    void paintText(Canvas& canvas, const Rect& b, Color ink) const;
    std::string text_;
    Press press_;
    bool emphasis_ = false;
    std::string textColor_, mark_, markColor_, narrowText_;
};

// Commands in a narrow window may give up their captions, keeping the
// action, hint and keyboard target. Each registered button must have an icon.
class CommandRow : public Node {
  public:
    explicit CommandRow(std::string id, float height = 32);
    void compact(Button& b);
    void arrange(const Canvas& c, const Rect& r) override;

  private:
    std::vector<Button*> compact_;
};

// A value that opens a menu or a related dialog. The existing callback still
// owns the entries and their checked state. The whole row is clickable.
class ChoiceButton : public Button {
  public:
    using Button::Button;
    void paint(Canvas&) override;
    Size measure(const Canvas&, Size) override;
    Icon indicator = Icon::Down;
};

// A binary preference. The accessible value stays with the explicit label
// and the position of the thumb conveys the same state without colour.
class SwitchButton : public Button {
  public:
    using Button::Button;
    void paint(Canvas&) override;
    Size measure(const Canvas&, Size) override;
    void setState(bool on);

  private:
    bool on_ = false;
};

// Action tabs can switch pages while preserving keyboard activation and
// the automation-facing labels of ordinary buttons.
class TabButton : public Button {
  public:
    TabButton(std::string id, Icon symbol, std::string text, std::function<void()> click,
              std::function<bool()> selected);
    void paint(Canvas&) override;

  private:
    std::function<bool()> selected_;
};

// A section divider with a caption, sized to fill one row of a form.
class Section : public Label {
  public:
    Section(std::string id, std::string text, Icon icon = Icon::None);
    void paint(Canvas&) override;

  private:
    Icon icon_;
};

}  // namespace supple::ui
