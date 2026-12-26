// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/model/project_file.h"
#include "supple/schema/schema.h"

namespace supple::engine {
// autosave-<n>.json's n, or none for another name.
std::optional<std::uint64_t> autosaveIndex(std::string_view name);
// The numbered autosaves in `folder`, newest first.
std::vector<std::filesystem::path> autosavesIn(const std::filesystem::path& folder);
// Where the autosaves of the project file `project` are: <file>-data beside it.
std::filesystem::path autosaveFolder(const std::filesystem::path& project);

// The highest number among the autosaves of `project` on disk, 0 without any.
// "project.autosave_folder" when the folder cannot be read: a number short of what it holds would
// offer those over the file once the folder reads again.
Result<std::uint64_t> highestAutosave(const std::filesystem::path& project);

// A project file as an autosave is compared with it. An autosave is newer when it is numbered above
// the file's autosaved_through; for a file without one (before 2.15), when it was written after.
struct SavedFile {
    std::optional<std::uint64_t> through;
    std::filesystem::file_time_type time;
};
bool isNewer(const std::filesystem::path& autosave, const SavedFile& than);
// The autosaves of `project` newer than the file as it is now, whose autosaved_through is
// `through`, newest first.
std::vector<std::filesystem::path> autosavesAfter(const std::filesystem::path& project,
                                                  std::optional<std::uint64_t> through);

// The next autosave of a project, as the project was when it was due.
struct NextAutosave {
    std::filesystem::path folder;
    std::uint64_t above = 0;  // it is numbered above this, and above every one in the folder
    model::VersionStore project;
    std::vector<model::HeldSettings> held;        // ProjectFile::held
    std::vector<std::filesystem::path> journals;  // of takes in it (ProjectFile::journals)
    std::size_t maxBytes = 0;                     // projectText()'s
};
struct WrittenAutosave {
    Status written;
    std::vector<std::filesystem::path> retired;  // journals that went, since it holds their takes
};
// Writes it, on any thread, and removes all but the newest five of the folder.
WrittenAutosave writeAutosave(NextAutosave next);
// One that a worker writes.
struct Autosaving {
    model::VersionStore::Heads heads;  // what it holds
    std::future<WrittenAutosave> written;
};

// An autosave and what it holds.
struct ReadAutosave {
    std::filesystem::path file;
    std::string text;
    model::OpenedProject project;
    std::vector<schema::Warning> warnings;
};
// The first of `files` in `folder` that opens. `unreadable` hears of each before it that does not.
std::optional<ReadAutosave> firstReadable(
    const std::filesystem::path& folder, const std::vector<std::filesystem::path>& files,
    const std::function<void(const std::filesystem::path& file, const Error& why)>& unreadable =
        {});

// Copies `file` to one of its own in `folder`: <base><extension>, or <base>-2<extension> and so on
// when that is taken. Whole or absent after a power loss, and never over a file another app is
// writing. A file whose bytes cannot be read gets a second name there instead; "file.unreadable"
// when it can't have one.
Result<std::filesystem::path> keepCopy(const std::filesystem::path& file,
                                       const std::filesystem::path& folder, const std::string& base,
                                       const std::string& extension);
}  // namespace supple::engine
