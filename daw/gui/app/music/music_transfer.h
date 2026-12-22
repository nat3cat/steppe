// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include <supple/json/value.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "music/music_sheet.h"

namespace supple::ui {
class Button;
class Canvas;
class Label;
class Node;
class Toggle;
struct Rect;
struct KeyEvent;
}  // namespace supple::ui

namespace supple::gui {
class MusicEditor;

// The instruments a project plays: copy them into its folder to share it, or
// install the ones it brought into this studio.
class MusicTransfer final : public MusicSheet {
  public:
    explicit MusicTransfer(MusicEditor& editor);
    void mount(ui::Node& pages, ui::Node& draft);
    bool key(const ui::KeyEvent& event) override;
    void sync();

  private:
    using Value = json::Value;
    enum class Mode { Auto, Collect, Bring };
    struct Row {
        std::string key, name, owner, branch, recording, status, issue, hint;
        double seconds = 0;
        bool ticked = false;
        bool available() const {
            return status == "install" || status == "collect" || status == "unchecked" ||
                   status == "reload";
        }
    };
    struct Widgets {
        ui::Button *collect = nullptr, *bring = nullptr, *back = nullptr, *refresh = nullptr,
                   *all = nullptr, *clear = nullptr, *write = nullptr, *cancel = nullptr;
        ui::Label *summary = nullptr, *empty = nullptr, *detail = nullptr, *folder = nullptr,
                  *additional = nullptr;
        ui::Toggle* recordings = nullptr;
    } w_;
    Mode mode_ = Mode::Auto;
    std::string message_, folder_, additional_;
    std::filesystem::path projectPath_;
    std::vector<Row> rows_;
    Value options_, plan_;
    bool written_ = false, unsaved_ = false;
    bool collecting() const { return mode_ == Mode::Collect; }
    bool current() const override;
    bool consent() const;
    bool canWrite() const;
    bool reload(const Value& entry) const;
    void open(Mode mode);
    void read(Mode mode);
    void accept(const Value& report);
    void toggle(std::size_t index);
    void select(bool all);
    void recheck();
    void run(Value options, bool write);
    void write();
    void finished(const Jobs::Finished& job) override;
    void forgetCheck() override { plan_ = {}; }
    void forgetRows() override { rows_.clear(); }
    void forgetWidgets() override { w_ = {}; }
    void paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool chosen);
    void display() override;
};
}  // namespace supple::gui
