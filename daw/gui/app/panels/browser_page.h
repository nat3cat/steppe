// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A page of the side panel's Browser: a search over a list, Add (with Play and
// the place it plays at beside it where files can be heard), and a status line.
// Its owner gives the items and what is done with one.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/ui/list.h"
#include "supple/ui/node.h"

namespace supple::ui {
class Button;
class Label;
class TextField;
}  // namespace supple::ui

namespace supple::gui {

// A path on one line. When it does not fit, its start is cut, at a separator
// where there is one, so that the last folders stay readable: the end of a
// path says where you are.
class PathLabel : public ui::Node {
  public:
    explicit PathLabel(std::string id) : Node(std::move(id), ui::Role::Label) {}
    void setText(const std::string& text);
    const std::string& shown() const { return shown_; }  // as last drawn
    std::string valueText() const override { return text_; }
    void paint(ui::Canvas& c) override;

  private:
    std::string text_, shown_;
};

// Where in a file it is: a press or a drag moves the place, and its release goes
// there; the arrows go five seconds on or back, Home to the start. Empty while
// nothing plays.
class PlaceBar : public ui::Node {
  public:
    explicit PlaceBar(std::string id);
    std::function<void(double seconds)> onGo;
    // `length` 0: nothing plays. A drag under way keeps its place.
    void setPlace(double seconds, double length);
    double place() const { return place_; }
    // "0:07", "3:25", "1:02:03".
    static std::string time(double seconds);

    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;
    std::string valueText() const override;
    bool coalescesDrag() const override { return true; }

  private:
    float x() const;  // of the place
    void go(double seconds);
    double place_ = 0, length_ = 0;
    bool dragging_ = false;
};

struct BrowserItem {
    std::string name, detail;  // detail: at the row's right ("3 effects", "WAV")
    std::filesystem::path path;
    ui::Icon icon = ui::Icon::Audio;
    bool folder = false;    // opens on Enter and does not drag
    bool playable = false;  // an audio file: Play is offered
    std::string id = {};    // tells two of one name apart
    bool missing = false;   // its file is not there: Add reads Find… and asks for it
    bool operator==(const BrowserItem&) const = default;
};

class BrowserPage : public ui::Node {
  public:
    struct Empty {
        ui::Icon icon;
        std::string title, hint;
    };
    struct Texts {
        std::string search;  // the search field's placeholder
        Empty none, noMatch;
        bool plays = false;  // Play and its place beside Add
    };
    explicit BrowserPage(std::string id);  // "side.browser.files"
    // The search, the list, the buttons and the status line, under what the
    // page holds already.
    void addResults(Texts texts);

    // Enter, a double click or Add on a row; Play; another place in what plays; and
    // a row dragged out: the one the drag began on, whatever the rows become. Set
    // before addResults. A missing file is not dragged, and is given to onFind in
    // Add's place.
    std::function<void(const BrowserItem&)> onAdd, onFind;
    std::function<void()> onPlay;
    std::function<void(double seconds)> onPlace;
    std::function<void(const BrowserItem&, ui::DragPhase, ui::Point)> onDrag;
    // Another row is chosen, or none is: a click, a key, a search, new items.
    std::function<void()> onChosen;

    // `keepChosen`: the chosen row (by id) stays chosen while it is listed.
    void setItems(std::vector<BrowserItem> items, bool keepChosen = false);
    const std::vector<BrowserItem>& items() const { return items_; }
    void clearSearch();
    // The rows, after the search.
    std::size_t rowCount() const { return shown_.size(); }
    const BrowserItem& row(std::size_t i) const { return items_.at(shown_.at(i)); }
    // A row is chosen by a click, the arrow keys or a search (its first hit).
    // Add does nothing until then: a stray click on it must not put the list's
    // first chain or file on every selected track.
    const BrowserItem* chosen() const;

    void setStatus(const std::string& text);
    std::string status() const;
    void setPlaying(bool playing);  // the Play button reads Stop meanwhile
    void setPlace(double seconds, double length);
    double place() const;  // as the bar shows it
    ui::TextField& search() { return *search_; }

  private:
    void filter(const std::string& keep = {});
    void choose();
    void add(std::optional<std::size_t> row);
    void drag(std::size_t row, ui::DragPhase phase, ui::Point at);

    Texts texts_;
    std::vector<BrowserItem> items_;
    std::vector<std::size_t> shown_;  // indices into items_, after the search
    std::optional<BrowserItem> dragged_;
    ui::TextField* search_ = nullptr;
    ui::List* list_ = nullptr;
    ui::Button *play_ = nullptr, *add_ = nullptr;
    PlaceBar* place_ = nullptr;
    ui::Label* status_ = nullptr;
};

}  // namespace supple::gui
