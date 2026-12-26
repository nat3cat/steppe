// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Copies of audio files into a project's or a template's own media folder
// (imports, Save as into another folder, project templates), so a project
// never depends on a file somewhere else. Main/I-O threads only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple {
class Sha256;
}  // namespace supple
namespace supple::engine {
class KnownHashes;
}  // namespace supple::engine

namespace supple::engine::detail {

// Where a command's unfinished files wait, inside the media folder.
inline constexpr const char* kPendingFolder = ".pending";
// Whether a folder in the media folder is that one, or one earlier versions
// used. What is in it was never the project's: whatever walks the media folder
// leaves it out, whether a job is still writing or a crash left it behind.
bool isPendingFolder(const std::filesystem::path& folder);

// The most bytes a file is given of the name of what it was made from (a track, an item, a rack).
// Windows takes 259 characters for a whole path, and a long name must not stop a recording.
inline constexpr std::size_t kNameInFile = 100;

// A source's file: in the media folder of the project at `projectDir`, or
// beside the project where older ones kept it.
std::filesystem::path mediaFile(const model::Session& s, const model::MediaSource& source,
                                const std::filesystem::path& projectDir);

// The audio sources of `s` whose file is not there.
std::vector<model::Id> missingMedia(const model::Session& s,
                                    const std::filesystem::path& projectDir);

// The `n`th name for a copy of a file: its own, then "loop-2.wav", "loop-3.wav"…
std::string numberedName(const std::filesystem::path& file, int n);

// Copies `file` into `dir` under the first numberedName() that is free or has
// the same bytes, which is then used, and returns that name. The copy is a
// clone where the filesystem supports one, and appears whole. `created`
// (optional) is set when a new file was written. Two files whose hashes are in
// `hashes` (optional) are told apart by these, without reading them.
Result<std::string> copyIntoFolder(const std::filesystem::path& file,
                                   const std::filesystem::path& dir, bool* created = nullptr,
                                   const KnownHashes* hashes = nullptr);

// Reads `from` to its end, into `hash` if given, and writes it to the empty
// file `to` if given, which is on the disk when this returns. For a long file:
// `step` hears how many bytes each run had, and stops the rest by returning
// false ("file.cancelled").
Status copyBytes(const std::filesystem::path& from, const std::filesystem::path* to, Sha256* hash,
                 const std::function<bool(std::uint64_t bytes)>& step);

// Whether `dir` has an entry spelled exactly `name`, not one in another case
// that the file system takes for it.
bool hasEntryNamed(const std::filesystem::path& dir, const std::string& name);

// Whether two regular files hold the same bytes. False once `stop` says so.
bool sameBytes(const std::filesystem::path& a, const std::filesystem::path& b,
               const std::function<bool()>& stop = {});

// The files copyFolder() copies, relative to `from`.
Result<std::vector<std::filesystem::path>> filesToCopy(const std::filesystem::path& from,
                                                       const std::filesystem::path& to);
// Every file under `from` to the same place under `to` (an absent `from`
// copies nothing). A file already there with the same bytes is kept; one
// with other bytes is an error, and nothing is overwritten. A destination
// strictly within `from` is excluded from traversal, including resolved symlink
// aliases. An ancestor destination receives the source files normally.
// `created`, if given, gets each file this copy created (not those it kept).
Status copyFolder(const std::filesystem::path& from, const std::filesystem::path& to,
                  std::vector<std::filesystem::path>* created = nullptr);

// The one test of where a path the engine reads or writes on a file's say
// leads (ADR-0008, ADR-0078): inside `root` when the deepest part of `path`
// that exists resolves, every link on the way followed (canonical, so its
// ancestors too), inside the resolved `root`, and the part that does not
// exist yet names no ".." (where that leads is unknown until it is made).
// `missing` (optional) receives the parts that do not exist, deepest first.
bool resolvedInside(const std::filesystem::path& root, const std::filesystem::path& path,
                    std::vector<std::filesystem::path>* missing = nullptr);

// Every file crash recovery opens goes through these: autosaves, the copies
// kept for the first save, recording sidecars and WAVs, MIDI journals. A
// file that does not resolve inside `root` (the folder recovery may use) is
// not opened: recover.outside. An empty `root` confines nothing. Only a
// regular file is read (a link to one is followed): a named pipe, a device
// or a folder is refused without being waited on, recover.not_file.
Status recoveryFileInside(const std::filesystem::path& root, const std::filesystem::path& file);
Result<std::vector<std::uint8_t>> readRecoveryFile(const std::filesystem::path& root,
                                                   const std::filesystem::path& file,
                                                   std::size_t limit);
Result<std::string> readRecoveryText(const std::filesystem::path& root,
                                     const std::filesystem::path& file, std::size_t limit);

}  // namespace supple::engine::detail
