// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/scratch_session.h"
#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>
#include "app/autosaves.h"
#include "project/media_files.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {

bool within(const fs::path& inner, const fs::path& outer) {
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(inner, ec), b = fs::weakly_canonical(outer, ec);
    const auto rel = a.lexically_relative(b);
    return !rel.empty() && *rel.begin() != "..";
}

Error moveError(std::string message, const fs::path& path) {
    return Error("project.media_move", std::move(message), path.string(),
                 "save to a writable project directory with sufficient space and keep all scratch "
                 "media readable during the save");
}

bool absent(const std::error_code& ec) { return ec == std::errc::no_such_file_or_directory; }

// The folders of `file` below `root`.
void addFolders(std::vector<fs::path>& out, const fs::path& file, const fs::path& root) {
    for (auto folder = file.parent_path(); folder != root && within(folder, root);
         folder = folder.parent_path())
        out.push_back(folder);
}
}  // namespace

ScratchSession::ScratchSession(fs::path folder, fs::path workdir)
    : folder_(std::move(folder)), workdir_(std::move(workdir)) {}

void ScratchSession::hold() {
    if (folder_.empty() || lock_) return;
    // Another run may hold the lock for a moment while it looks at this folder (leftSessions()):
    // try again briefly.
    for (int attempt = 0; attempt < 40 && !lock_; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::error_code ec;
        fs::create_directories(folder_, ec);
        lock_ = detail::SessionLock::tryAcquire(folder_);
    }
}

void ScratchSession::discard() {
    if (folder_.empty() || folder_ == folder_.root_path() || within(workdir_, folder_)) return;
    if (lock_) lock_->releaseAndRemove();
    lock_.reset();
    std::error_code ec;
    fs::remove_all(folder_, ec);
}

void ScratchSession::release() {
    if (folder_.empty()) return;
    std::error_code ec;
    for (const fs::path& file : autosavesIn(folder_)) fs::remove(file, ec);
    if (lock_) lock_->releaseAndRemove();
    lock_.reset();
    fs::remove(folder_, ec);  // only when empty: media whose move failed stay
}

void ScratchSession::adopt(fs::path folder, detail::SessionLock lock) {
    folder_ = std::move(folder);
    lock_ = std::move(lock);
}

void ScratchSession::addReader(ScratchReader reader) {
    std::lock_guard guard(readersMutex_);
    readers_.push_back(std::move(reader));
}

Status ScratchSession::moveMedia(MediaStage& stage, const std::set<std::string>& named,
                                 const std::function<Status()>& publish,
                                 std::vector<schema::Warning>* warnings) {
    const fs::path &from = stage.from(), &to = stage.to();
    const auto files = filesToMove(from, to, named);
    if (!files) return files.error();
    SUPPLE_TRY(stage.make(*files));
    SUPPLE_TRY(stage.place(*files));
    const Status saved = publish();
    // After project.sync the project may be on disk already: its audio stays, as the originals do.
    if (saved || saved.error().code == "project.sync") stage.keep();
    std::error_code ec;
    if (!saved || !fs::exists(from, ec) || fs::equivalent(from, to, ec)) return saved;

    // Everything that reads the files lets go of them (Windows cannot remove an open file), and
    // goes on when this returns.
    struct Resume {
        std::vector<std::function<void()>> readers;
        ~Resume() {
            for (const auto& go : readers)
                if (go) go();
        }
    } resume;
    {
        std::lock_guard guard(readersMutex_);
        for (const auto& letGo : readers_) resume.readers.push_back(letGo(from, to));
    }
    removeMoved(from, to, *files, warnings);
    return okStatus();
}

Result<std::vector<fs::path>> ScratchSession::filesToMove(
    const fs::path& from, const fs::path& to, const std::set<std::string>& named) const {
    // What an earlier project's first save could not remove is not this project's, unless this one
    // names it (media imported in place, say).
    const auto leftover = [&](const fs::path& file) {
        if (named.count(file.lexically_relative(from).generic_string()) ||
            named.count(file.lexically_normal().generic_string()))
            return false;
        std::error_code error;
        const Leftover now{file, fs::file_size(file, error), fs::last_write_time(file, error)};
        return !error && std::find(leftovers_.begin(), leftovers_.end(), now) != leftovers_.end();
    };
    std::vector<fs::path> files;
    std::error_code ec;
    if (!fs::exists(from, ec)) {
        if (ec) return moveError(ec.message(), from);
        return files;
    }
    if (fs::equivalent(from, to, ec)) return files;
    ec.clear();  // there is no `to` yet
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        const auto status = it->symlink_status(ec);
        if (absent(ec)) {  // a temporary file of a recorder's, gone since the folder was read
            ec.clear();
            continue;
        }
        if (ec) break;
        if (fs::is_symlink(status))
            return Error("project.media_move", "scratch media contains a symlink",
                         it->path().string(),
                         "replace the scratch-media symlink with its actual media file, or save "
                         "into another project directory");
        if (fs::is_directory(status) && detail::isPendingFolder(it->path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (fs::is_regular_file(status) && !leftover(it->path()))
            files.push_back(it->path().lexically_relative(from));
    }
    if (ec) return moveError(ec.message(), from);
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        const auto status = fs::symlink_status(to / file, ec);
        if (ec && !absent(ec)) return moveError(ec.message(), to / file);
        // Said at once where no reading is needed. One of the same size may be this project's own,
        // from a save that crashed: MediaStage compares them.
        if (fs::exists(status) &&
            !(fs::is_regular_file(status) &&
              fs::file_size(to / file, ec) == fs::file_size(from / file, ec) && !ec))
            return Error("project.media_exists", (to / file).string() + " already exists", {},
                         "save into another folder; scratch media is unchanged");
        ec.clear();
    }
    return files;
}

// The project already uses the copies, so what stays here is said and not an error.
void ScratchSession::removeMoved(const fs::path& from, const fs::path& to,
                                 const std::vector<fs::path>& files,
                                 std::vector<schema::Warning>* warnings) {
    const auto warn = [&](std::string message, const fs::path& path) {
        if (warnings)
            warnings->push_back({"project.media_leftover", std::move(message), path.string()});
    };
    std::vector<fs::path> folders;
    // Those of an earlier first save first: tried again, silently, for they were reported.
    std::erase_if(leftovers_, [&](const Leftover& old) {
        std::error_code ec;
        fs::remove(old.file, ec);
        if (ec && !absent(ec)) return false;
        addFolders(folders, old.file, from);
        return true;
    });
    for (const auto& file : files) {
        const fs::path original = from / file;
        std::error_code ec, stat;
        fs::remove(original, ec);
        addFolders(folders, original, from);
        if (!ec || absent(ec)) continue;
        leftovers_.push_back(
            {original, fs::file_size(original, stat), fs::last_write_time(original, stat)});
        warn("the recording was copied to " + (to / file).string() +
                 ", which the project uses, but its scratch copy could not be removed: " +
                 ec.message() + "; delete it by hand",
             original);
    }
    std::sort(folders.begin(), folders.end(), [](const auto& a, const auto& b) {
        return std::pair(b.native().size(), b) < std::pair(a.native().size(), a);  // deepest first
    });
    folders.erase(std::unique(folders.begin(), folders.end()), folders.end());
    for (const auto& folder : folders) {
        std::error_code ec;
        fs::remove(folder, ec);
        const bool explained =
            std::any_of(leftovers_.begin(), leftovers_.end(),
                        [&](const Leftover& old) { return within(old.file, folder); });
        if (ec && !absent(ec) && !explained)
            warn("the scratch folder could not be removed: " + ec.message(), folder);
    }
    std::error_code ignored;
    fs::remove(from, ignored);
    fs::remove(folder_, ignored);  // only when empty
}
}  // namespace supple::engine
