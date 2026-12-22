// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// File > Recover unsaved work… (docs/specs/gui-dialogs.md#files, ADR-0078),
// also offered at start and after a project opens when there is some: the open
// project's newer autosave and leftover recordings, then unsaved projects
// earlier runs left behind (project.recoverable), newest first, each with
// Recover and Delete. Nothing loads until the user chooses.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "shell/ui_commands.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

class FileActions;

class Recovery {
  public:
    Recovery(ui::Root& root, UiCommands& commands, FileActions& files)
        : root_(root), commands_(commands), app_(commands.app()), files_(files) {}

    void open();
    // An offer made for a project that another has replaced no longer applies.
    void withdraw();

  private:
    // An autosave of the open project, and the project it was offered for.
    struct Offer {
        std::string file;
        std::uint64_t generation = 0;
        std::filesystem::path project;
    };
    bool stands(const Offer& offer, const char* refusal) const;
    // Opened even if the question before it saves the file over it.
    void openAutosave(const Offer& offer);
    void putRecordingsBack();
    struct Session {
        std::string id, title, details, size;
    };
    static Session describe(const json::Value& session);
    void openSession(const Session& session);
    void askDelete(const Session& session);

    ui::Root& root_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    FileActions& files_;
};

}  // namespace supple::gui
