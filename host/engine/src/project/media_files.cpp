// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/media_files.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <utility>

#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/known_hashes.h"

namespace supple::engine::detail {
namespace {
namespace fs = std::filesystem;

constexpr std::size_t kChunkBytes = std::size_t(1) << 20;
// Copied bytes go to the disk in steps of this size. Without that a slow disk would have most of
// them to write at the end, when the progress says that all is done and nothing stops it.
constexpr std::size_t kSyncBytes = 64 * kChunkBytes;

struct Close {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using Stream = std::unique_ptr<std::FILE, Close>;

Error copyError(const fs::path& from, const fs::path& to, const std::string& why) {
    return Error("media.copy", "cannot copy " + from.string() + " to " + to.string() + ": " + why,
                 {}, "check that the file is readable and the folder writable with free space");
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
    if (std::fclose(reserved) != 0) return fail(std::strerror(errno));
    ec.clear();
    if (!cloneFile(from, temp)) fs::copy_file(from, temp, fs::copy_options::overwrite_existing, ec);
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

bool sameBytes(const fs::path& a, const fs::path& b, const std::function<bool()>& stop) {
    std::error_code ea, eb;
    const auto sa = fs::file_size(a, ea), sb = fs::file_size(b, eb);
    if (ea || eb || sa != sb) return false;
    const Stream fa(openRegular(a, FileOpen::ReadLinked, ea)),
        fb(openRegular(b, FileOpen::ReadLinked, eb));
    if (!fa || !fb) return false;
    std::vector<std::uint8_t> ca(kChunkBytes), cb(kChunkBytes);
    for (;;) {
        if (stop && stop()) return false;
        const std::size_t na = std::fread(ca.data(), 1, kChunkBytes, fa.get());
        const std::size_t nb = std::fread(cb.data(), 1, kChunkBytes, fb.get());
        if (na != nb || std::memcmp(ca.data(), cb.data(), na) != 0) return false;
        if (na < kChunkBytes) return !std::ferror(fa.get()) && !std::ferror(fb.get());
    }
}

fs::path mediaFile(const model::Session& s, const model::MediaSource& source,
                   const fs::path& projectDir) {
    const fs::path path = source.path;
    if (path.is_absolute()) return path;
    const auto inMedia = projectDir / s.project->mediaDir / path;
    std::error_code ec;
    return fs::exists(inMedia, ec) ? inMedia : projectDir / path;
}

Status copyBytes(const fs::path& from, const fs::path* to, Sha256* hash,
                 const std::function<bool(std::uint64_t)>& step) {
    std::error_code ec;
    const Stream in(openRegular(from, FileOpen::ReadLinked, ec));
    if (!in) return Error("file.open", ec.message(), from.string(), "check the path");
    const auto unwritten = [&] {
        return Error("file.write", std::generic_category().message(errno), to->string(),
                     "check the free space and the permissions of the folder");
    };
    Stream out(to ? openRegular(*to, FileOpen::Update, ec) : nullptr);
    if (to && !out) return Error("file.open", ec.message(), to->string(), "check the path");
    std::vector<std::uint8_t> chunk(kChunkBytes);
    std::size_t unsynced = 0;
    for (std::size_t n = 0; (n = std::fread(chunk.data(), 1, chunk.size(), in.get())) > 0;) {
        if (!step(n)) return Error("file.cancelled", "stopped", from.string());
        if (hash) hash->update(std::span(chunk).first(n));
        if (!out) continue;
        if (std::fwrite(chunk.data(), 1, n, out.get()) != n) return unwritten();
        if (unsynced += n; unsynced >= kSyncBytes) {
            if (!syncFileStream(out.get())) return unwritten();
            unsynced = 0;
        }
    }
    if (std::ferror(in.get()))
        return Error("file.read", "it could not be read to its end", from.string(),
                     "check the disk");
    if (!out) return okStatus();
    if (std::fclose(out.release()) != 0) return unwritten();
    return syncFile(*to);
}

std::vector<model::Id> missingMedia(const model::Session& s, const fs::path& projectDir) {
    std::vector<model::Id> out;
    std::error_code ec;
    for (const auto& e : s.media)
        if (!fs::exists(mediaFile(s, *e.value, projectDir), ec)) out.push_back(e.id);
    return out;
}

std::string numberedName(const fs::path& file, int n) {
    if (n == 1) return file.filename().string();
    return file.stem().string() + "-" + std::to_string(n) + file.extension().string();
}

Result<std::string> copyIntoFolder(const fs::path& file, const fs::path& dir, bool* created,
                                   const KnownHashes* hashes) {
    std::error_code ec;
    if (created) *created = false;
    if (!fs::is_regular_file(file, ec))
        return Error("media.missing", file.string() + " is missing", {},
                     "restore the file, or remove the items that use it");
    fs::create_directories(dir, ec);
    if (ec) return copyError(file, dir, ec.message());
    const auto same = [&](const fs::path& there) {
        const auto a = hashes ? hashes->known(file) : std::nullopt;
        const auto b = a ? hashes->known(there) : std::nullopt;
        return a && b ? *a == *b : sameBytes(file, there);
    };
    for (int n = 1; n < 10000; ++n) {
        const std::string name = numberedName(file, n);
        const fs::path target = dir / name;
        if (fs::equivalent(file, target, ec)) {
            SUPPLE_TRY(syncFile(target));
            SUPPLE_TRY(syncParentDirectories(target));
            return name;
        }
        if (fs::exists(target, ec)) {
            if (same(target)) {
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

bool hasEntryNamed(const fs::path& dir, const std::string& name) {
    std::error_code ec;
    const auto entries = listFolder(dir, ec);
    return std::any_of(entries.begin(), entries.end(), [&](const fs::directory_entry& entry) {
        return entry.path().filename().string() == name;
    });
}

bool isPendingFolder(const fs::path& folder) {
    const auto name = folder.filename();
    return name == kPendingFolder || name == ".freeze-pending" || name == ".mix-pending" ||
           name == ".consolidate-pending" || name.string().starts_with(".save-stage-");
}

Result<std::vector<fs::path>> filesToCopy(const fs::path& from, const fs::path& to) {
    std::vector<fs::path> files;
    std::error_code ec;
    if (!fs::is_directory(from, ec)) return files;
    if (fs::exists(to, ec) && fs::equivalent(from, to, ec)) return files;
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
        if (it->is_regular_file(ec)) files.push_back(it->path().lexically_relative(from));
    }
    if (ec) return copyError(from, to, ec.message());
    std::sort(files.begin(), files.end());
    return files;
}

Status copyFolder(const fs::path& from, const fs::path& to, std::vector<fs::path>* created) {
    const auto files = filesToCopy(from, to);
    if (!files) return files.error();
    std::error_code ec;
    for (const auto& file : *files) {
        const fs::path source = from / file, target = to / file;
        if (fs::exists(target, ec)) {
            if (sameBytes(source, target)) {
                SUPPLE_TRY(syncFile(target));
                SUPPLE_TRY(syncParentDirectories(target));
                continue;
            }
            return Error("media.conflict", target.string() + " already exists with other contents",
                         {}, "save into a folder of its own, without another project's media");
        }
        fs::create_directories(target.parent_path(), ec);
        if (ec) return copyError(source, target, ec.message());
        bool made = false;
        auto copied = copyNew(source, target, nullptr, &made);
        if (created && made) created->push_back(target);  // even if its directory barrier failed
        SUPPLE_TRY(std::move(copied));
    }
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
    try {
        return std::string(bytes->begin(), bytes->end());
    } catch (const std::bad_alloc&) {
        return Error("project.memory", file.string() + " does not fit in memory", {},
                     "close other programs, then retry");
    }
}

}  // namespace supple::engine::detail
