// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include <supple/json/value.h>
#include <supple/model/ids.h>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace supple::ui {
class Node;
class Button;
class List;
class TextField;
class Label;
class Canvas;
struct Rect;
struct KeyEvent;
}  // namespace supple::ui

namespace supple::gui {
class MusicEditor;

// A second page of the Music window. It reads only written scores. No
// draft, check or rendering job is shared between the two pages.
class MusicScores {
  public:
    explicit MusicScores(MusicEditor& editor);
    void mount(ui::Node& pages, ui::Node& editor);
    void closed();
    void browse(bool atPlayhead = false);
    void control(const std::string& name, double value);
    void back();
    void showEditor();
    bool visible() const;
    bool writing() const { return writing_; }
    const std::string& jobId() const { return job_; }
    bool key(const ui::KeyEvent& e);
    void sync();

  private:
    using Value = json::Value;
    enum class Mode { Song, Here, Part, Input, Control };
    struct Score {
        model::Id id;
        std::string name, owner, section, kind, sourceName, sourceTracks, sourceState, info, issue;
        int bar = 1;
        double beat = 0;
        Value facts;
        bool draft = false, adjusted = false, ticked = false;
        bool eligible() const;
    };
    struct ControlGroup {
        std::uint64_t project = 0;
        std::string branch, control;
        std::optional<model::Id> anchor;
        // Only the exact takes or drawings we just updated.
        std::map<model::Id, std::string> results;
    } last_;
    struct Widgets {
        ui::Node *page = nullptr, *editor = nullptr, *space = nullptr;
        ui::Label *title = nullptr, *summary = nullptr, *detail = nullptr, *notice = nullptr;
        ui::TextField *search = nullptr, *amount = nullptr;
        ui::List* list = nullptr;
        ui::Button *location = nullptr, *back = nullptr, *refresh = nullptr, *edit = nullptr,
                   *catchUp = nullptr, *recording = nullptr, *answers = nullptr, *write = nullptr,
                   *cancel = nullptr, *undo = nullptr, *clear = nullptr;
    } w_;
    MusicEditor& editor_;
    Mode mode_ = Mode::Song;
    std::uint64_t project_ = 0, version_ = 0;
    std::string branch_;
    std::optional<model::Id> anchor_, track_;
    std::string name_;
    double playhead_ = 0;
    std::vector<Score> rows_;
    std::vector<std::size_t> filtered_;
    std::string job_, message_;
    std::optional<std::uint64_t> written_, redo_;
    std::map<model::Id, std::string> applied_;
    std::string appliedAmount_;
    std::size_t pendingAnswers_ = 0;
    bool writing_ = false, ready_ = false, stale_ = false, repeating_ = false;
    std::uint64_t observed_ = 0;
    Value checked_;

    bool following() const { return mode_ == Mode::Part || mode_ == Mode::Input; }
    bool changing() const { return mode_ == Mode::Control || following(); }
    bool sameSong() const;
    bool current() const;
    bool begin(Mode mode);
    void read(bool keepSelection = false);
    void filter();
    void display();
    void paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool selected);
    const Score* selected() const;
    std::optional<model::Id> binding(std::string_view key) const;
    void update(model::Id id, Mode mode);
    void open();
    void toggle(std::size_t row);
    void check();
    void write();
    void cancel();
    void stopChecking();
    void poll();
    void undo();
    void reloadDraft(bool before = false);
    void undone();
};
}  // namespace supple::gui
