// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an import asks first. A MIDI file can hold several instruments, and a
// tempo and metre of its own: only a person knows whether it is to be a track
// for each part and whether an empty project takes its tempo.
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

#include "shell/ui_commands.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

struct ImportChoice {
    bool parts = false;  // a new track for each part of a MIDI file
    bool tempo = false;  // the project takes the first MIDI file's tempo and metre
};

// Where the files go. Only at the start of the song can a tempo be taken over.
enum class ImportPlace { Start, Later, Launcher };

// Hands `then` the choice, or nothing when the question is closed. Files that
// leave nothing to choose are not asked about, and `then` runs at once.
void askImport(ui::Root& root, UiCommands& commands,
               const std::vector<std::filesystem::path>& files, ImportPlace place,
               std::function<void(std::optional<ImportChoice>)> then);

}  // namespace supple::gui
