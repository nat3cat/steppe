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
#include "music/music_sheet.h"

namespace supple::ui {
class Node;
class Button;
class TextField;
class Label;
class Canvas;
struct Rect;
struct KeyEvent;
}  // namespace supple::ui

namespace supple::gui {
class MusicEditor;

// The written scores of the song: open one, or update several to a new
// control value, recording or MIDI part in one undo step.
class MusicScores final : public MusicSheet {
  public:
    explicit MusicScores(MusicEditor& editor);
    void mount(ui::Node& pages, ui::Node& editor);
    void browse(bool atPlayhead = false);
    void control(const std::string& name, double value);
    bool key(const ui::KeyEvent& e) override;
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
        ui::Node* space = nullptr;
        ui::Label *title = nullptr, *summary = nullptr, *detail = nullptr;
        ui::TextField *search = nullptr, *amount = nullptr;
        ui::Button *location = nullptr, *back = nullptr, *refresh = nullptr, *edit = nullptr,
                   *catchUp = nullptr, *recording = nullptr, *answers = nullptr, *write = nullptr,
                   *cancel = nullptr, *undo = nullptr, *clear = nullptr;
    } w_;
    Mode mode_ = Mode::Song;
    std::optional<model::Id> anchor_, track_;
    std::string name_;
    double playhead_ = 0;
    std::vector<Score> rows_;
    std::vector<std::size_t> filtered_;
    std::string message_;
    std::optional<std::uint64_t> written_;  // the undo step of the update just made
    std::size_t pendingAnswers_ = 0;
    bool ready_ = false, repeating_ = false;
    Value checked_;

    bool following() const { return mode_ == Mode::Part || mode_ == Mode::Input; }
    bool changing() const { return mode_ == Mode::Control || following(); }
    bool begin(Mode mode);
    void read(bool keepSelection = false);
    void filter();
    void display() override;
    void paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool selected);
    const Score* selected() const;
    std::optional<model::Id> binding(std::string_view key) const;
    void update(model::Id id, Mode mode);
    void open();
    void toggle(std::size_t row);
    void check();
    void write();
    void finished(const Jobs::Finished& job) override;
    void updated(const Value& reply);
    void checked(const Value& reply);
    void forgetCheck() override;
    void forgetRows() override;
    void forgetWidgets() override { w_ = {}; }
    void undo();
    void reloadDraft(bool before = false);
    void undone();
};
}  // namespace supple::gui
