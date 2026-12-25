// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The media files a save puts into another folder.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "project/pending_folder.h"
#include "supple/base/result.h"

namespace supple::engine {

// They are made in the new folder's ".pending", away from the model thread if need be, and get
// their places in one go when the project is written (docs/specs/session-model.md#media). All files
// here are named relative to the media folder.
class MediaStage {
  public:
    enum class Originals : std::uint8_t {
        Go,    // after the save: a second name for a file is enough, where the disk can give one
        Stay,  // another project goes on with them: the files made here have bytes of their own
    };
    MediaStage(std::filesystem::path from, std::filesystem::path to, Originals originals);
    MediaStage(const MediaStage&) = delete;
    MediaStage& operator=(const MediaStage&) = delete;
    // What has no place yet goes. So does what has one, where the originals go and keep() was not
    // called: they are still there.
    ~MediaStage();

    const std::filesystem::path& from() const { return from_; }
    const std::filesystem::path& to() const { return to_; }
    bool is(const std::filesystem::path& from, const std::filesystem::path& to,
            Originals originals) const {
        return from == from_ && to == to_ && originals == originals_;
    }

    // Any thread, one at a time.
    struct Work {
        std::function<bool()> stop;
        // How far it is, of all that was asked for so far, and with which file.
        std::function<void(double fraction, const std::filesystem::path& file)> progress;
    };
    // Makes each of `files`, checked and on the disk, unless it was made before and its original
    // has not changed since. A file that has its place already is used if it has the same bytes:
    // a save that crashed before the project was written leaves such. Another is refused:
    // "project.media_exists" where the originals go, else "media.conflict". One whose original is
    // gone is left out. "save.stopped" when `stop` says so.
    Status make(const std::vector<std::filesystem::path>& files, const Work& work = {});
    // Whether make() would find nothing to do.
    bool made(const std::vector<std::filesystem::path>& files) const;

    // Gives the files their places, on the disk when this succeeds. Nothing is replaced.
    Status place(const std::vector<std::filesystem::path>& files);
    // Those that place() put there, as full paths, also after it failed.
    const std::vector<std::filesystem::path>& placed() const { return placed_; }
    // A project on the disk uses them.
    void keep();

  private:
    struct Made {
        std::filesystem::path waits;  // its pending name; empty for one that has its place already
        bool linked = false;          // a second name of the original
        std::string original, there;  // the original it was made from, and the file in its place
    };
    bool isMade(const std::filesystem::path& file) const;
    Status makeOne(const std::filesystem::path& file, const Work& work);
    Status copy(const std::filesystem::path& file, const std::filesystem::path& to,
                const Work& work);
    Status makeFolders(const std::filesystem::path& folder);
    void advance(std::uint64_t bytes, const std::filesystem::path& file, const Work& work);
    Error failed(const std::string& why, const std::filesystem::path& file) const;

    const std::filesystem::path from_, to_;
    const Originals originals_;
    PendingFolder pending_;
    std::map<std::filesystem::path, Made> made_;
    std::vector<std::filesystem::path> placed_, folders_;  // folders it made, each before its own
    std::uint64_t bytes_ = 0, done_ = 0;                   // of all that was to be made so far
    bool begun_ = false, kept_ = false;
};

}  // namespace supple::engine
