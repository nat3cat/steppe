// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/media_stage.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <set>
#include <span>
#include <utility>

#include "project/media_files.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {
constexpr std::size_t kChunkBytes = std::size_t(1) << 20;
// Copied bytes go to the disk in steps of this size. Without that a slow disk would have most of
// them to write at the end, when the progress says that all is done and nothing stops it.
constexpr std::size_t kSyncBytes = 64 * kChunkBytes;

struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using Stream = std::unique_ptr<std::FILE, Close>;

Error stopped() { return {"save.stopped", "the save was stopped before the project was written"}; }

bool taken(const fs::path& path) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

// Whether `place` is a file with the bytes of `original` that stays when that one goes.
bool isCopy(const fs::path& original, const fs::path& place, const std::function<bool()>& stop) {
    std::error_code ec;
    // A link in the way may lead to the original itself.
    if (!fs::is_regular_file(fs::symlink_status(place, ec)) ||
        fs::equivalent(original.parent_path(), place.parent_path(), ec) || ec)
        return false;
    return fileIdentity(original) == fileIdentity(place) ||
           detail::sameBytes(original, place, stop);
}
}  // namespace

MediaStage::MediaStage(fs::path from, fs::path to, Originals originals)
    : from_(std::move(from)), to_(std::move(to)), originals_(originals), pending_(to_) {}

MediaStage::~MediaStage() {
    pending_.clear();
    if (kept_) return;
    std::error_code ignored;
    if (originals_ == Originals::Go)
        for (const auto& file : placed_) fs::remove(file, ignored);
    for (auto it = folders_.rbegin(); it != folders_.rend(); ++it)
        fs::remove(*it, ignored);  // only an empty one
}

void MediaStage::keep() {
    kept_ = true;
    pending_.clear();
}

Error MediaStage::failed(const std::string& why, const fs::path& file) const {
    if (originals_ == Originals::Go)
        return Error("project.media_move", why, (from_ / file).string(),
                     "save to a writable project directory with sufficient space and keep all "
                     "scratch media readable during the save");
    return Error(
        "media.copy",
        "cannot copy " + (from_ / file).string() + " to " + (to_ / file).string() + ": " + why, {},
        "check that the file is readable and the folder writable with free space");
}

Status MediaStage::makeFolders(const fs::path& folder) {
    std::error_code ec;
    std::vector<fs::path> missing;
    for (fs::path at = folder; !at.empty() && !fs::exists(at, ec); at = at.parent_path()) {
        missing.push_back(at);
        if (at == at.parent_path()) break;
    }
    fs::create_directories(folder, ec);
    if (ec) return failed("cannot make " + folder.string() + ": " + ec.message(), {});
    folders_.insert(folders_.end(), missing.rbegin(), missing.rend());
    return okStatus();
}

bool MediaStage::isMade(const fs::path& file) const {
    const auto it = made_.find(file);
    if (it == made_.end()) return false;
    const Made& made = it->second;
    const fs::path original = from_ / file, place = to_ / file;
    // A link shares its original's bytes, but not when a new file took the original's name. It
    // changed the time of change itself.
    if (made.linked) return fileIdentity(original) == fileIdentity(made.waits) && !taken(place);
    if (fileIdentity(original, true) != made.original) return false;
    return made.waits.empty() ? fileIdentity(place, true) == made.there : !taken(place);
}

bool MediaStage::made(const std::vector<fs::path>& files) const {
    return std::all_of(files.begin(), files.end(), [&](const fs::path& f) { return isMade(f); });
}

Status MediaStage::make(const std::vector<fs::path>& files, const Work& work) {
    if (!std::exchange(begun_, true)) removeLeftPending(to_);
    std::vector<fs::path> left;
    for (const auto& file : files) {
        if (isMade(file)) continue;
        left.push_back(file);
        std::error_code ec;
        if (const auto size = fs::file_size(from_ / file, ec); !ec) bytes_ += size;
    }
    for (const auto& file : left) {
        if (work.stop && work.stop()) return stopped();
        advance(0, file, work);
        if (auto one = makeOne(file, work); !one) {
            // One that went meanwhile is not the project's any more: a journal whose take is in a
            // saved file, a temporary file of the recording that goes on. Who still counts on it
            // learns it from made() or place().
            std::error_code ec;
            const auto now = fs::symlink_status(from_ / file, ec);
            if (now.type() != fs::file_type::not_found) return one;
        }
    }
    return okStatus();
}

void MediaStage::advance(std::uint64_t bytes, const fs::path& file, const Work& work) {
    done_ = std::min(done_ + bytes, bytes_);
    if (work.progress)
        work.progress(bytes_ ? static_cast<double>(done_) / static_cast<double>(bytes_) : 0.0,
                      file);
}

Status MediaStage::makeOne(const fs::path& file, const Work& work) {
    const fs::path original = from_ / file, place = to_ / file;
    std::error_code ec;
    if (const auto before = made_.find(file); before != made_.end()) {
        if (!before->second.waits.empty()) fs::remove(before->second.waits, ec);
        made_.erase(before);
    }
    const auto size = fs::file_size(original, ec);
    if (ec) return failed(ec.message(), file);
    if (taken(place)) {
        const auto from = fileIdentity(original, true), there = fileIdentity(place, true);
        const bool same = from && there && isCopy(original, place, work.stop);
        if (work.stop && work.stop()) return stopped();
        if (!same && originals_ == Originals::Go)
            return Error("project.media_exists", place.string() + " already exists", {},
                         "save into another folder; scratch media is unchanged");
        if (!same)
            return Error("media.conflict", place.string() + " already exists with other contents",
                         {}, "save into a folder of its own, without another project's media");
        SUPPLE_TRY(syncFile(place));
        made_[file] = {.waits = {}, .original = *from, .there = *there};
        advance(size, file, work);
        return okStatus();
    }
    SUPPLE_TRY(makeFolders(to_));
    auto waits = pending_.add();
    if (!waits) return failed(waits.error().message, file);
    *waits += original.extension();  // whoever finds it after a crash can open it
    // A file with two names already may be another project's as well: an unsaved project that was
    // recovered although its first save got as far as the project file. Each has bytes of its own
    // from here on.
    if (originals_ == Originals::Go && fs::hard_link_count(original, ec) == 1 && !ec &&
        linkFile(original, *waits)) {
        if (syncFile(*waits)) {
            made_[file] = {.waits = *waits, .linked = true};
            advance(size, file, work);
            return okStatus();
        }
        fs::remove(*waits, ec);
    }
    const auto before = fileIdentity(original, true);
    if (!before) return failed("it cannot be read", file);
    SUPPLE_TRY(copy(file, *waits, work));
    // Of an original that changed meanwhile it holds a mixture: isMade() finds the difference.
    made_[file] = {.waits = *waits, .original = *before};
    return okStatus();
}

Status MediaStage::copy(const fs::path& file, const fs::path& to, const Work& work) {
    std::error_code ec;
    Stream out(openRegular(to, FileOpen::Create, ec));
    if (!out) return failed(ec.message(), file);
    out.reset();
    if (cloneFile(from_ / file, to)) {
        const auto size = fs::file_size(to, ec);
        advance(ec ? 0 : size, file, work);
        return syncFile(to);
    }
    const Stream in(openRegular(from_ / file, FileOpen::ReadLinked, ec));
    if (in) out.reset(openRegular(to, FileOpen::Update, ec));
    if (!in || !out) return failed(ec.message(), file);
    std::vector<std::uint8_t> chunk(kChunkBytes);
    Sha256 read;
    std::size_t unsynced = 0;
    for (std::size_t n = 0; (n = std::fread(chunk.data(), 1, chunk.size(), in.get())) > 0;) {
        if (work.stop && work.stop()) return stopped();
        if (originals_ == Originals::Go) read.update(std::span(chunk).first(n));
        if (std::fwrite(chunk.data(), 1, n, out.get()) != n)
            return failed(std::generic_category().message(errno), file);
        if (unsynced += n; unsynced >= kSyncBytes) {
            if (!syncFileStream(out.get()))
                return failed(std::generic_category().message(errno), file);
            unsynced = 0;
        }
        advance(n, file, work);
    }
    if (std::ferror(in.get())) return failed("it could not be read to its end", file);
    if (std::fclose(out.release()) != 0)
        return failed(std::generic_category().message(errno), file);
    SUPPLE_TRY(syncFile(to));
    if (originals_ == Originals::Stay) return okStatus();
    // Soon it is the only one: what the disk gives back must be what was read.
    const auto written = sha256File(to, work.stop);
    if (work.stop && work.stop()) return stopped();
    if (!written || *written != "sha256:" + sha256Hex(read.finish()))
        return Error("project.media_move", "staged media verification failed", file.string(),
                     "save into a directory with reliable writable storage");
    return okStatus();
}

Status MediaStage::place(const std::vector<fs::path>& files) {
    // What changed since it was made is not the project's file.
    for (const auto& file : files)
        if (!isMade(file)) return failed("it changed while it was copied; save again", file);
    std::set<fs::path> folders;
    for (const auto& file : files) {
        const Made& made = made_.at(file);
        const fs::path target = to_ / file;
        folders.insert(target.parent_path());
        if (made.waits.empty()) continue;
        SUPPLE_TRY(makeFolders(target.parent_path()));
        // A link gets one more name instead of another one: Windows doesn't rename a file that
        // another program has open.
        if (const Status put =
                made.linked ? linkFile(made.waits, target) : moveFileNew(made.waits, target);
            !put)
            return failed(put.error().message, file);
        placed_.push_back(target);
    }
    for (const auto& folder : folders) SUPPLE_TRY(syncParentDirectories(folder / "any"));
    return okStatus();
}

}  // namespace supple::engine
