// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// File > Collect recordings… (docs/specs/project-transfer.md): copies the
// recordings the project names elsewhere into its own folder, so that the folder
// can be moved or sent. It checks first and says what it would copy and what it
// cannot; both are jobs, which the status line shows.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "shell/command_job.h"
#include "shell/ui_commands.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

class CollectMedia {
  public:
    // `save` gives a project without a file one, then runs what it was given.
    CollectMedia(ui::Root& root, UiCommands& commands,
                 std::function<void(std::function<void()>)> save)
        : root_(root), commands_(commands), save_(std::move(save)) {}

    void open();
    bool running() const { return job_.running(); }
    void cancel();
    void poll();  // each pass of the app
    // "Copying recordings… 42%", for the status line. Empty: nothing runs.
    std::string underway() const;
    // Another project is open: its recordings were not what was asked about.
    void withdraw();

  private:
    void check();
    void copy(const std::string& planHash);
    void start(json::Value args);
    void ask(const json::Value& plan);
    bool sameProject() const;

    ui::Root& root_;
    UiCommands& commands_;
    std::function<void(std::function<void()>)> save_;
    CommandJob job_{commands_};
    bool copying_ = false;          // the job that runs copies, else it checks
    double fraction_ = 0;           // of the job that runs
    std::uint64_t generation_ = 0;  // of the project asked about
};

}  // namespace supple::gui
