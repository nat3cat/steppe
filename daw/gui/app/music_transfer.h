// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include <supple/json/value.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace supple::ui {
class Button;
class Canvas;
class Label;
class List;
class Node;
class Toggle;
struct Rect;
struct KeyEvent;
}  // namespace supple::ui

namespace supple::gui {
class MusicEditor;

class MusicTransfer {
  public:
    explicit MusicTransfer(MusicEditor& editor);
    void mount(ui::Node& pages, ui::Node& draft);
    void closed();
    bool visible() const;
    void showEditor();
    bool writing() const { return writing_; }
    const std::string& jobId() const { return job_; }
    bool key(const ui::KeyEvent& event);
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
        ui::Node *page = nullptr, *draft = nullptr;
        ui::Button *collect = nullptr, *bring = nullptr, *back = nullptr, *refresh = nullptr,
                   *all = nullptr, *clear = nullptr, *write = nullptr, *cancel = nullptr;
        ui::Label *summary = nullptr, *empty = nullptr, *detail = nullptr, *notice = nullptr,
                  *folder = nullptr, *additional = nullptr;
        ui::Toggle* recordings = nullptr;
        ui::List* list = nullptr;
    } w_;
    MusicEditor& editor_;
    Mode mode_ = Mode::Auto;
    std::string branch_, job_, notice_, folder_, additional_;
    std::filesystem::path projectPath_;
    std::uint64_t project_ = 0, version_ = 0;
    std::vector<Row> rows_;
    Value options_, plan_;
    bool writing_ = false, stale_ = false, written_ = false, unsaved_ = false;
    bool collecting() const { return mode_ == Mode::Collect; }
    bool current() const;
    bool consent() const;
    bool canWrite() const;
    bool reload(const Value& entry) const;
    void open(Mode mode);
    void back();
    void read(Mode mode);
    void accept(const Value& report);
    void toggle(std::size_t index);
    void select(bool all);
    void recheck();
    void start(Value options, bool write);
    void stopChecking();
    void write();
    void poll();
    void cancel();
    void paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool chosen);
    void display();
};
}  // namespace supple::gui
