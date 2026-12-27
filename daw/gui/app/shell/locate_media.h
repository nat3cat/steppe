// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// File > Find missing audio… and what else asks for a file that is not where
// the project names it (docs/specs/project-transfer.md): the person points at a
// folder, or at the file, and `project.media.locate` looks there as a job. What
// it found plays again; what it did not find is listed, with another try.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

#include "shell/command_job.h"
#include "shell/ui_commands.h"
#include "supple/model/ids.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

class LocateMedia {
  public:
    using Chosen = std::function<void(std::filesystem::path)>;
    struct Asks {
        // The system's dialogs: a folder, and one audio file.
        std::function<void(const std::filesystem::path& start, Chosen)> folder, file;
        // Gives a project without a file one, then runs what it was given.
        std::function<void(std::function<void()>)> save;
    };
    LocateMedia(ui::Root& root, UiCommands& commands, Asks asks)
        : root_(root), commands_(commands), asks_(std::move(asks)) {}

    void open();                        // lists what is missing
    void chooseFolder();                // asks where to look for all of it
    void chooseFile(model::Id source);  // asks for the one file
    bool running() const { return job_.running(); }
    void cancel();
    void poll();  // each pass of the app
    // "Looking for missing audio… 42%", for the status line. Empty: nothing runs.
    std::string underway() const;
    // Another project is open: its files were not what was asked about.
    void withdraw();

  private:
    struct Search {
        std::filesystem::path where;
        std::optional<model::Id> source;  // one file, else all that are missing
        bool other = false;               // a file with the name but other audio, too
        views::Selection::Renamed now{};  // what `source` is called when it is looked for
    };
    void chooseFile(model::Id source, views::Selection::Renamed now);
    // Runs `then` once there is a folder to put what is found in.
    void withFolder(std::function<void()> then);
    void look(Search search);
    void ended(const json::Value& result);
    std::string expected(const std::string& path) const;
    bool sameProject() const;

    ui::Root& root_;
    UiCommands& commands_;
    Asks asks_;
    CommandJob job_{commands_};
    Search search_;                 // the last one
    double fraction_ = 0;           // of the job that runs
    std::uint64_t generation_ = 0;  // of the project searched for
};

}  // namespace supple::gui
