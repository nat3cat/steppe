// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Templates (docs/specs/gui-dialogs.md#files) of the project (File > Save
// template… / Load template…) and of one strip (Track > …, the first selected
// track): a name prompt, and a list where a click starts a new project from a
// template, or adds a track template's strip and selects it, and a right click
// offers to delete it.
#pragma once

#include <optional>
#include <string>

#include "shell/ui_commands.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Label;
class Root;
}  // namespace supple::ui

namespace supple::gui {

class AppActions;
class FileActions;

class Templates {
  public:
    enum class Kind { Project, Track };

    Templates(ui::Root& root, AppActions& actions, FileActions& files);

    void openSave(Kind kind);
    void openList(Kind kind);
    void loadProject(const std::string& name);  // once the open one may go

  private:
    // The track a track template is saved from: the first selected one but a
    // master. Without one, that is said.
    std::optional<model::Id> source() const;
    void save(Kind kind, const std::string& name);
    void addTrack(const std::string& name);

    ui::Root& root_;
    UiCommands& commands_;
    views::Selection& selection_;
    FileActions& files_;
    std::string replace_;  // a name that exists: Save again replaces it
};

}  // namespace supple::gui
