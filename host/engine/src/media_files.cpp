// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "media_files.h"

#if defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <cstring>
#include <utility>

#include "supple/base/files.h"
#include "supple/base/sha256.h"

namespace supple::engine::detail {
namespace {
namespace fs = std::filesystem;

Error copyError(const fs::path& from, const fs::path& to, const std::string& why) {
    return Error("media.copy", "cannot copy " + from.string() + " to " + to.string() + ": " + why,
                 {}, "check that the file is readable and the folder writable with free space");
}

// Whether two regular files hold the same bytes.
bool sameBytes(const fs::path& a, const fs::path& b) {
    std::error_code ea, eb;
    const auto sa = fs::file_size(a, ea), sb = fs::file_size(b, eb);
    if (ea || eb || sa != sb) return false;
    auto ha = sha256File(a), hb = sha256File(b);
    return ha && hb && *ha == *hb;
}

// Whether the empty file `out` now shares the bytes of `from` (reflink).
bool cloneInto([[maybe_unused]] const fs::path& from, [[maybe_unused]] std::FILE* out) {
#if defined(__linux__)
    const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return false;
    const bool cloned = ::ioctl(::fileno(out), FICLONE, in) == 0;
    ::close(in);
    return cloned;
#else
    return false;
#endif
}

// A whole copy at `to`, which must not exist: a clone or a byte copy into a
// temporary name, published without replacing anything.
Status copyNew(const fs::path& from, const fs::path& to, bool* raced = nullptr,
               bool* created = nullptr) {
    if (raced) *raced = false;
    if (created) *created = false;
    std::error_code ec;
    fs::path temp;
    const auto fail = [&](const std::string& why) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        return copyError(from, to, why);
    };
    // Reserved, so cleanup can never remove an entry that was already there.
    // The check that it is not `to` itself comes after that: native identity
    // also catches case folding and other aliases of the file system.
    std::FILE* reserved = nullptr;
    while (!reserved) {
        temp = to.parent_path() / (".copy-" + uniqueFileTag() + ".copy-tmp");
        reserved = openRegular(temp, FileOpen::Create, ec);
        if (!reserved) {
            if (ec == std::errc::file_exists) continue;
            return copyError(from, to, ec.message());
        }
        if (fs::equivalent(temp, to, ec)) {
            std::fclose(std::exchange(reserved, nullptr));
            fs::remove(temp, ec);
            if (ec) return copyError(from, to, ec.message());
        }
    }
    const bool cloned = cloneInto(from, reserved);
    if (std::fclose(reserved) != 0) return fail(std::strerror(errno));
    ec.clear();
    if (!cloned) fs::copy_file(from, temp, fs::copy_options::overwrite_existing, ec);
#if defined(_WIN32)
    // CopyFile may copy the source's read-only attribute. This staging file
    // is ours; FlushFileBuffers needs a writable handle. The source stays as is.
    if (!ec) fs::permissions(temp, fs::perms::owner_write, fs::perm_options::add, ec);
#endif
    if (ec) return fail(ec.message());
    if (auto synced = syncFile(temp); !synced) return fail(synced.error().message);
    if (auto moved = moveFileNew(temp, to); !moved) {
        if (raced) *raced = moved.error().code == "file.exists";
        return fail(moved.error().message);
    }
    if (created) *created = true;
    if (auto synced = syncParentDirectories(to); !synced)
        return copyError(from, to, synced.error().message);
    return {};
}

}  // namespace

fs::path mediaFile(const model::Session& s, const model::MediaSource& source,
                   const fs::path& projectDir) {
    const fs::path path = source.path;
    if (path.is_absolute()) return path;
    const auto inMedia = projectDir / s.project->mediaDir / path;
    std::error_code ec;
    return fs::exists(inMedia, ec) ? inMedia : projectDir / path;
}

Result<std::string> copyIntoFolder(const fs::path& file, const fs::path& dir, bool* created) {
    std::error_code ec;
    if (created) *created = false;
    if (!fs::is_regular_file(file, ec))
        return Error("media.missing", file.string() + " is missing", {},
                     "restore the file, or remove the items that use it");
    fs::create_directories(dir, ec);
    if (ec) return copyError(file, dir, ec.message());
    const std::string stem = file.stem().string(), ext = file.extension().string();
    for (int n = 1; n < 10000; ++n) {
        const std::string name = n == 1 ? stem + ext : stem + "-" + std::to_string(n) + ext;
        const fs::path target = dir / name;
        if (fs::equivalent(file, target, ec)) {
            SUPPLE_TRY(syncFile(target));
            SUPPLE_TRY(syncParentDirectories(target));
            return name;
        }
        if (fs::exists(target, ec)) {
            if (sameBytes(file, target)) {
                SUPPLE_TRY(syncFile(target));
                SUPPLE_TRY(syncParentDirectories(target));
                return name;
            }
            continue;
        }
        bool raced = false;
        if (auto copied = copyNew(file, target, &raced, created); !copied) {
            if (raced) continue;  // only an actual no-replace race, never a failed barrier
            return std::move(copied).error();
        }
        if (created) *created = true;
        return name;
    }
    return copyError(file, dir, "too many files with this name");
}

Status copyIntoFolderAs(const fs::path& file, const fs::path& dir, const std::string& name,
                        bool* created) {
    std::error_code ec;
    if (created) *created = false;
    if (!fs::is_regular_file(file, ec))
        return Error("media.missing", file.string() + " is missing", {},
                     "restore the file, or remove the items that use it");
    fs::create_directories(dir, ec);
    if (ec) return copyError(file, dir, ec.message());
    const fs::path target = dir / name;
    const auto conflict = [&] {
        return Error("media.conflict",
                     target.string() + " is taken by another entry; nothing was replaced", {},
                     "check the media again");
    };
    // What is there must be an ordinary file spelled exactly `name` (not a
    // case variant a case-insensitive volume resolves to) with the bytes.
    const auto reuse = [&]() -> Status {
        std::error_code e;
        if (fs::symlink_status(target, e).type() != fs::file_type::regular || e) return conflict();
        bool exact = false;
        for (auto it = fs::directory_iterator(dir, e); !e && it != fs::end(it); it.increment(e))
            if (it->path().filename().string() == name) {
                exact = true;
                break;
            }
        if (e || !exact) return conflict();
        if (!fs::equivalent(file, target, e) && !sameBytes(file, target)) return conflict();
        SUPPLE_TRY(syncFile(target));
        SUPPLE_TRY(syncParentDirectories(target));
        return {};
    };
    if (fs::symlink_status(target, ec).type() != fs::file_type::not_found) return reuse();
    bool raced = false;
    if (auto copied = copyNew(file, target, &raced, created); !copied) {
        if (raced) return reuse();
        return std::move(copied).error();
    }
    return {};
}

bool isPendingFolder(const fs::path& folder) {
    const auto name = folder.filename();
    return name == kPendingFolder || name == ".freeze-pending" || name == ".mix-pending" ||
           name == ".consolidate-pending";
}

Status copyFolder(const fs::path& from, const fs::path& to, std::vector<fs::path>* created) {
    std::error_code ec;
    if (!fs::is_directory(from, ec)) return {};
    if (fs::exists(to, ec) && fs::equivalent(from, to, ec)) return {};
    const auto source = fs::canonical(from, ec);
    if (ec) return copyError(from, to, ec.message());
    const auto absolute = fs::absolute(to, ec);
    if (ec) return copyError(from, to, ec.message());
    const auto destination = fs::weakly_canonical(absolute, ec);
    if (ec) return copyError(from, to, ec.message());
    const auto relativeDestination = destination.lexically_relative(source);
    const bool excludeDestination = !relativeDestination.empty() && relativeDestination != "." &&
                                    *relativeDestination.begin() != "..";
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::end(it);
         it.increment(ec)) {
        // Save As may put the destination inside the old media folder, including
        // through a symlink. Exclude it only then: an ancestor destination must
        // still receive every source file when saving back to the old project.
        if (excludeDestination) {
            const auto resolved = fs::weakly_canonical(it->path(), ec);
            if (ec) break;
            const auto inside = resolved.lexically_relative(destination);
            if (!inside.empty() && *inside.begin() != "..") {
                it.disable_recursion_pending();
                continue;
            }
        }
        if (it->is_directory(ec) && isPendingFolder(it->path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const fs::path rel = it->path().lexically_relative(from);
        const fs::path target = to / rel;
        if (fs::exists(target, ec)) {
            if (sameBytes(it->path(), target)) {
                SUPPLE_TRY(syncFile(target));
                SUPPLE_TRY(syncParentDirectories(target));
                continue;
            }
            return Error("media.conflict", target.string() + " already exists with other contents",
                         {}, "save into a folder of its own, without another project's media");
        }
        fs::create_directories(target.parent_path(), ec);
        if (ec) return copyError(it->path(), target, ec.message());
        bool made = false;
        auto copied = copyNew(it->path(), target, nullptr, &made);
        if (created && made) created->push_back(target);  // even if its directory barrier failed
        SUPPLE_TRY(std::move(copied));
    }
    if (ec) return copyError(from, to, ec.message());
    return {};
}

bool resolvedInside(const fs::path& root, const fs::path& path, std::vector<fs::path>* missing) {
    std::error_code ec;
    const fs::path base = fs::canonical(root, ec);
    if (ec) return false;
    fs::path existing = path;
    std::vector<fs::path> absent;
    while (!existing.empty() && !fs::exists(fs::symlink_status(existing, ec))) {
        absent.push_back(existing);
        if (existing == existing.parent_path()) return false;
        existing = existing.parent_path();
    }
    for (const auto& part : path.lexically_relative(existing))
        if (part == "..") return false;
    const fs::path rel = fs::canonical(existing, ec).lexically_relative(base);
    if (ec || rel.empty() || *rel.begin() == "..") return false;
    if (missing) *missing = std::move(absent);
    return true;
}

Status recoveryFileInside(const fs::path& root, const fs::path& file) {
    if (root.empty() || resolvedInside(root, file)) return okStatus();
    return Error("recover.outside",
                 file.string() + " leads outside " + root.string() + "; recovery does not open it",
                 {}, "copy the file into " + root.string() + " if it belongs there");
}

Result<std::vector<std::uint8_t>> readRecoveryFile(const fs::path& root, const fs::path& file,
                                                   std::size_t limit) {
    SUPPLE_TRY(recoveryFileInside(root, file));
    auto bytes = readRegularFile(file, limit);
    if (bytes) return bytes;
    const auto& code = bytes.error().code;
    if (code == "file.not_regular")
        return Error("recover.not_file",
                     file.string() + " is not a regular file; recovery does not open it", {},
                     "move it out of the folder: recovery reads only the regular files a "
                     "recording or an autosave leaves");
    if (code == "file.too_large")
        return Error(code, bytes.error().message, {},
                     "this is not a file recovery wrote; move it out of the folder");
    return bytes;
}

Result<std::string> readRecoveryText(const fs::path& root, const fs::path& file,
                                     std::size_t limit) {
    auto bytes = readRecoveryFile(root, file, limit);
    if (!bytes) return std::move(bytes).error();
    return std::string(bytes->begin(), bytes->end());
}

}  // namespace supple::engine::detail
