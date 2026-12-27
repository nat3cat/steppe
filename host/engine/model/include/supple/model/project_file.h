// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The project file with its branches (docs/specs/session-model.md#the-project-file). The
// document is main's head, as projectToJson writes it; a `branches` section
// beside it keeps the other branches, the versions merges and undo need, and
// which branch is current. Each version's state is stored as the objects in
// which it differs from main's head.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "supple/json/json.h"
#include "supple/model/versions.h"
#include "supple/schema/schema.h"

namespace supple::model {

// How deep a top-level section's objects sit in a project document, which decides what a
// saved branch's state names: 1 for a section whose members are objects by ID (or blobs
// by hash), 2 for one a level further down (`rulers`, `sources`, `context`), 0 for
// anything else, saved whole. A hand-kept list: a test checks it against every section
// projectToJson writes.
int objectDepth(std::string_view section);

// The largest autosave number, and so the largest `autosaved_through`: a JSON
// integer is signed 64-bit. autosave-<n> with n above it is not an autosave.
inline constexpr std::uint64_t kAutosaveNumberMax = 9'223'372'036'854'775'807ULL;

// The largest project file that is written, and so the largest that is read. It keeps a file that
// is no project from filling the memory. Plug-in states and the history are inside a project, and
// the history's budget alone may be 1 GiB.
inline constexpr std::size_t kMaxProjectBytes = std::size_t{8} << 30;

// The settings that a running plug-in has by now, where no step says so: automation played, or it
// changed them by itself. A file is given them, a version is not.
struct HeldSettings {
    Id fx;
    FxInstance project;                 // as the head has it
    FxInstance now;                     // the same with other `state`, `params` and `displaced`
    std::shared_ptr<const Blob> state;  // now.state's bytes
    // Somebody is at it, and it becomes a step of the current branch later on. What nobody edited
    // is so in every version with these settings, and going to one of them changes no plug-in.
    bool edited = false;
};
// `session` with them, where it has the plug-in with the settings that the head has. What is
// frozen stays as it was printed. `head`: it is the current branch's.
Session withHeld(Session session, std::span<const HeldSettings> held, bool head = true);

// `history`: keep every retained version, base and redo step (undo survives
// reopening); otherwise what VersionStore::saved(false) keeps. A store with
// main alone and nothing to undo writes no `branches` section.
// `autosavedThrough`: the highest numbered autosave (<file>-data/autosave-<n>)
// this file holds the work of, written as `autosaved_through` (schema 2.15):
// an autosave numbered above it is newer than the file. At most
// kAutosaveNumberMax (a larger value is written as it).
json::Value projectFileToJson(const VersionStore& store, bool history = false,
                              std::optional<std::uint64_t> autosavedThrough = std::nullopt,
                              std::span<const HeldSettings> held = {});
std::string serializeProjectFile(const VersionStore& store, bool history = false,
                                 std::optional<std::uint64_t> autosavedThrough = std::nullopt,
                                 std::span<const HeldSettings> held = {});

struct OpenedProject {
    VersionStore store;
    // The file's `autosaved_through`; absent in a file written before 2.15,
    // or by a program that does not autosave, and when it does not read.
    std::optional<std::uint64_t> autosavedThrough;
    // Set when the file had a branches section that could not be restored:
    // main opened alone, and saving over the file would drop the section.
    std::optional<Error> branchesDropped = {};
    std::optional<int> minor = {};  // the format's, when an older build wrote the file
};
// Which logged steps a saved branch may hold: a merge replays them, so a
// file from someone else must not be able to name a step that does more than
// edit the session. The engine passes its rule (EditHistory::replayable);
// without one only the structure is checked.
using InvocationCheck = std::function<Status(const Invocation&)>;
// Main's document must load (its errors are the project's); a damaged or
// stale branches section, or one with a step `check` refuses, only sets
// branchesDropped. A text of more than `maxBytes` is refused (tests lower it).
Result<OpenedProject> projectFileFromJson(const json::Value& doc,
                                          std::vector<schema::Warning>* warnings = nullptr,
                                          const InvocationCheck& check = {});
Result<OpenedProject> parseProjectFile(std::string_view text,
                                       std::vector<schema::Warning>* warnings = nullptr,
                                       const InvocationCheck& check = {},
                                       std::size_t maxBytes = kMaxProjectBytes);

}  // namespace supple::model
