// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "disk/audio_files.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <system_error>

#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"
#include "supple/product.h"

namespace supple::engine::detail {
namespace fs = std::filesystem;

namespace {
// What this process has open or may open again. Another process's files are
// known by their time: it is renewed at every use.
class InUse {
  public:
    AudioFile take(const fs::path& path) {
        std::lock_guard lock(mutex_);
        auto& known = files_[path];
        auto file = known.lock();
        if (!file) known = file = std::make_shared<const fs::path>(path);
        return file;
    }
    bool has(const fs::path& path) {
        std::lock_guard lock(mutex_);
        std::erase_if(files_, [](const auto& entry) { return entry.second.expired(); });
        return files_.contains(path);
    }

  private:
    std::mutex mutex_;
    std::map<fs::path, std::weak_ptr<const fs::path>> files_;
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

void AudioFiles::discard(const AudioFile& file) {
    std::error_code ec;
    fs::remove(*file, ec);
}

Result<std::vector<AudioFile>> AudioFiles::files(std::span<const std::string> names,
                                                 std::uint64_t bytes, const Make& make) {
    if (folder_.empty()) return unwritable("there is no cache folder");
    std::vector<AudioFile> files;
    for (const std::string& name : names)
        files.push_back(inUse().take(folder_ / (sha256Hex(name).substr(0, 40) + ".wav")));
    std::error_code ec;
    if (std::all_of(files.begin(), files.end(),
                    [&](const AudioFile& file) { return fs::is_regular_file(*file, ec); })) {
        for (const AudioFile& file : files)
            fs::last_write_time(*file, fs::file_time_type::clock::now(), ec);
        return files;
    }
    fs::create_directories(folder_, ec);
    if (ec) return unwritable(ec.message());
    prune(bytes);
    const auto space = fs::space(folder_, ec);
    if (!ec && space.available < bytes + limits_.spare) return unwritable("the disk is full");

    struct Outputs {
        std::vector<Output> all;
        ~Outputs() {
            for (Output& output : all) {
                output.writer.abandon();
                std::error_code gone;
                fs::remove(output.path, gone);
            }
        }
    } outputs{std::vector<Output>(files.size())};
    for (Output& output : outputs.all) output.path = folder_ / (kUnfinished + uniqueFileTag());
    SUPPLE_TRY(make(outputs.all));
    for (std::size_t i = 0; i < files.size(); ++i) {
        Output& output = outputs.all[i];
        // On the disk before it has its name: a name is taken as a whole file.
        if (auto written = output.writer.sync(); !written)
            return unwritable(written.error().message);
        if (auto closed = output.writer.close(); !closed) return unwritable(closed.error().message);
        // Another process may have been faster with the same samples.
        if (auto named = moveFileNew(output.path, *files[i]);
            !named && named.error().code != "file.exists")
            return unwritable(named.error().message);
    }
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
    std::vector<Entry> entries;
    std::uint64_t held = 0;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (const auto& found : listFolder(folder_, ec)) {
        std::error_code gone;  // another process may be pruning too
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
        if (now - entry.time < std::chrono::hours(1) || inUse().has(entry.path)) continue;
        if (fs::remove(entry.path, ec)) held -= entry.bytes;
    }
}

}  // namespace supple::engine::detail
