// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/audio_files.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <system_error>
#include <utility>

#include "project/pending_folder.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"
#include "supple/product.h"

namespace supple::engine::detail {
namespace fs = std::filesystem;

namespace {
// What this process has open or may open again. Each such file gets a second name, a
// hard link in a folder this process has locked. So whoever prunes the cache, here or
// in another process, sees by its number of names that it is in use, and the names a
// crash left are known by their free lock. On a volume without links another process's
// files are known by their time: it is renewed at every use.
class InUse {
  public:
    // The file at `path`; null when there is none.
    AudioFile take(const fs::path& path) {
        std::lock_guard lock(mutex_);
        std::error_code ec;
        auto& known = files_[path];
        if (auto file = known.lock(); file && fs::is_regular_file(*file, ec)) return file;
        if (!fs::is_regular_file(path, ec)) return nullptr;
        const auto lease = std::make_shared<Lease>();
        auto& last = names_[path.parent_path()];
        for (const bool again : {false, true}) {
            auto names = last.lock();
            if (!names || again) last = names = std::make_shared<PendingFolder>(path.parent_path());
            const auto own = names->add();
            if (!own || !names->locked()) break;
            fs::create_hard_link(path, *own, ec);
            if (!ec) {
                lease->names = std::move(names);
                lease->path = *own;
                break;
            }
            if (ec != std::errc::no_such_file_or_directory) break;
            if (!fs::is_regular_file(path, ec)) return nullptr;  // removed just now
            // The folder of the names is gone: somebody deleted the whole cache.
        }
        if (!lease->names) lease->path = path;
        AudioFile file(lease, &lease->path);
        known = file;
        return file;
    }
    bool has(const fs::path& path) {
        std::lock_guard lock(mutex_);
        std::erase_if(files_, [](const auto& entry) { return entry.second.expired(); });
        return files_.contains(path);
    }
    // Every name this process knows it by.
    void remove(const AudioFile& file) {
        std::lock_guard lock(mutex_);
        std::error_code ec;
        for (const auto& [path, known] : files_)
            if (known.lock() == file) fs::remove(path, ec);
        fs::remove(*file, ec);
    }

  private:
    struct Lease {
        std::shared_ptr<PendingFolder> names;  // null: `path` is the file's own
        fs::path path;
        ~Lease() {
            std::error_code ec;
            if (names) fs::remove(path, ec);
        }
    };
    std::mutex mutex_;
    std::map<fs::path, std::weak_ptr<const fs::path>> files_;
    std::map<fs::path, std::weak_ptr<PendingFolder>> names_;  // by the cache's folder
};
InUse& inUse() {
    static InUse files;
    return files;
}

constexpr const char* kUnfinished = ".part-";

Error unwritable(const std::string& why) {
    return Error("media.cache", "converted audio cannot be written: " + why, {},
                 "free some space in the user's cache folder, or shorten the source");
}
}  // namespace

AudioFiles::AudioFiles(fs::path folder, AudioFileLimits limits)
    : folder_(std::move(folder)), limits_(limits) {}

fs::path AudioFiles::userFolder() {
    const fs::path root = paths::cache();
    return root.empty() ? root : root / std::string(product::kSlug) / "audio";
}

fs::path AudioFiles::pathOf(const std::string& name) const {
    return folder_ / (sha256Hex(name).substr(0, 40) + ".wav");
}

void AudioFiles::discard(const AudioFile& file) { inUse().remove(file); }

Result<std::vector<AudioFile>> AudioFiles::files(std::span<const std::string> names,
                                                 std::uint64_t bytes, const Make& make,
                                                 std::size_t needed) {
    if (folder_.empty()) return unwritable("there is no cache folder");
    needed = std::min(needed, names.size());
    std::vector<AudioFile> files;
    const auto take = [&] {
        files.clear();
        for (const std::string& name : names.first(needed))
            files.push_back(inUse().take(pathOf(name)));
        return std::find(files.begin(), files.end(), nullptr) == files.end();
    };
    std::error_code ec;
    if (take()) {
        for (const AudioFile& file : files)
            fs::last_write_time(*file, fs::file_time_type::clock::now(), ec);
        return files;
    }
    fs::create_directories(folder_, ec);
    if (ec) return unwritable(ec.message());
    prune(bytes);
    const auto space = fs::space(folder_, ec);
    const auto fits = [&](std::uint64_t size) {
        return ec || space.available >= size + limits_.spare;
    };
    if (!fits(bytes)) {
        if (needed == names.size() || !fits(bytes / names.size() * needed))
            return unwritable("the disk is full");
        names = names.first(needed);
    }

    struct Outputs {
        std::vector<Output> all;
        ~Outputs() {
            for (Output& output : all) {
                output.writer.abandon();
                std::error_code gone;
                fs::remove(output.path, gone);
            }
        }
    } outputs{std::vector<Output>(names.size())};
    for (Output& output : outputs.all) output.path = folder_ / (kUnfinished + uniqueFileTag());
    SUPPLE_TRY(make(outputs.all));
    for (std::size_t i = 0; i < names.size(); ++i) {
        Output& output = outputs.all[i];
        // On the disk before it has its name: a name is taken as a whole file.
        if (auto written = output.writer.sync(); !written)
            return unwritable(written.error().message);
        if (auto closed = output.writer.close(); !closed) return unwritable(closed.error().message);
        // Another process may have been faster with the same samples.
        if (auto named = moveFileNew(output.path, pathOf(names[i]));
            !named && named.error().code != "file.exists")
            return unwritable(named.error().message);
    }
    if (!take()) return unwritable("the folder was emptied meanwhile");
    return files;
}

Status AudioFiles::Output::open(double sampleRate, std::size_t channels) {
    auto opened = writer.open(path, sampleRate, static_cast<std::uint32_t>(channels));
    return opened ? okStatus() : Status(unwritable(opened.error().message));
}

void AudioFiles::prune(std::uint64_t incoming) {
    struct Entry {
        fs::path path;
        fs::file_time_type time;
        std::uintmax_t bytes;
    };
    removeLeftPending(folder_);
    std::vector<Entry> entries;
    std::uint64_t held = 0;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (const auto& found : listFolder(folder_, ec)) {
        std::error_code gone;                        // another process may be pruning too
        if (!found.is_regular_file(gone)) continue;  // the names of files in use
        const Entry entry{found.path(), fs::last_write_time(found.path(), gone),
                          fs::file_size(found.path(), gone)};
        if (gone) continue;
        const std::string name = entry.path.filename().string();
        if (name.starts_with(".scratch-")) continue;  // it goes with who holds it open
        if (name.starts_with(kUnfinished)) {
            // Left by a process that died while it wrote.
            if (now - entry.time > std::chrono::hours(24)) fs::remove(entry.path, gone);
            continue;
        }
        held += entry.bytes;
        entries.push_back(entry);
    }
    std::uint64_t most = limits_.bytes;
    if (const auto space = fs::space(folder_, ec); !ec)
        most = std::min<std::uint64_t>(most, (space.available + held) / 2);
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& entry : entries) {
        if (held + incoming <= most) break;
        if (now - entry.time < std::chrono::hours(1) || inUse().has(entry.path) ||
            fs::hard_link_count(entry.path, ec) > 1)
            continue;
        if (fs::remove(entry.path, ec)) held -= entry.bytes;
    }
}

}  // namespace supple::engine::detail
