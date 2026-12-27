// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/recording_hashes.h"
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <set>
#include <span>
#include <utility>
#include "recording/recording_files.h"
#include "supple/base/sha256.h"

namespace supple::engine {
namespace fs = std::filesystem;

// The file one job reads, a chunk at a time under `mutex`. letGo() takes the mutex between two
// chunks and closes the file: Windows cannot remove an open one.
struct RecordingHashes::Reader {
    explicit Reader(fs::path file) : path(std::move(file)) {}
    std::mutex mutex;
    std::condition_variable wake;
    fs::path path;  // where the file is now
    std::ifstream in;
    bool held = false;             // closed for a move that has not finished
    std::uint64_t generation = 1;  // changes when the file moves
};

RecordingHashes::RecordingHashes(const AppEnv& env, EditHistory& history, App app)
    : env_(env), history_(history), app_(std::move(app)) {}

void RecordingHashes::start(model::Id source, fs::path file) {
    auto reader = std::make_shared<Reader>(std::move(file));
    std::erase_if(readers_, [](const auto& weak) { return weak.expired(); });
    readers_.push_back(reader);
    // The source as committed, without a hash. Its id may be another by the end of the job.
    app_.startJob([this, reader, expected = *history_.head().media.find(source),
                   branch = history_.versions().branch(),
                   generation = app_.projectGeneration()](StopToken stop) mutable {
        auto hash = hashFile(*reader, env_.options, stop);
        if (stop.stop_requested()) return;
        app_.post("record.hash",
                  [this, expected = std::move(expected), branch = std::move(branch), generation,
                   hash = std::move(hash)]() -> Status {
                      if (app_.projectGeneration() != generation) return okStatus();
                      if (!hash) return hash.error();
                      if (history_.store().updateMediaHash(expected, *hash, branch))
                          env_.emit("session.changed",
                                    json::Value::object(
                                        {{"version", history_.versions().headVersion(branch)},
                                         {"branch", branch}}));
                      return okStatus();
                  });
    });
}

void RecordingHashes::startMissing(const fs::path& folder) {
    std::set<fs::path> files;
    for (const auto& source : history_.head().media) {
        const fs::path file = folder / source.value->path;  // an absolute path stays as it is
        std::error_code ec;
        if (source.value->hash.empty() && fs::is_regular_file(file, ec) &&
            fs::is_regular_file(detail::sidecarPath(file), ec) && files.insert(file).second)
            start(source.id, file);
    }
}

Result<std::string> RecordingHashes::hashFile(Reader& reader, const AppOptions& options,
                                              const StopToken& stop) {
    const auto failed = [&](const char* code, const char* message) {
        return Error(code, message, reader.path.string(),
                     "restore a readable file and reimport it to retry hashing");
    };
    Sha256 digest;
    std::vector<std::uint8_t> buffer(options.hashChunkBytes ? options.hashChunkBytes : 65536);
    std::uint64_t seen = 0;
    for (bool first = true;; first = false) {
        if (!first && options.hashChunkHook) options.hashChunkHook();
        std::unique_lock lock(reader.mutex);
        reader.wake.wait(lock, [&] { return !reader.held; });
        if (stop.stop_requested()) {
            reader.in.close();
            return failed("file.read", "the job was stopped");
        }
        if (seen != reader.generation) {  // the first time, or the file moved
            seen = reader.generation;
            digest = Sha256();
            reader.in.close();
            reader.in.clear();
            reader.in.open(reader.path, std::ios::binary);
            if (!reader.in) return failed("file.open", "cannot open recording for hashing");
        }
        reader.in.read(reinterpret_cast<char*>(buffer.data()),
                       static_cast<std::streamsize>(buffer.size()));
        digest.update(std::span(buffer.data(), static_cast<std::size_t>(reader.in.gcount())));
        if (reader.in) continue;
        const bool complete = reader.in.eof();
        reader.in.close();
        if (!complete) return failed("file.read", "cannot read recording for hashing");
        return "sha256:" + sha256Hex(digest.finish());
    }
}

std::function<void()> RecordingHashes::letGo(const fs::path& from, const fs::path& to) {
    std::vector<std::pair<std::shared_ptr<Reader>, fs::path>> held;
    for (const auto& weak : readers_) {
        auto reader = weak.lock();
        if (!reader) continue;
        std::lock_guard guard(reader->mutex);
        const fs::path inside = reader->path.lexically_relative(from);
        if (inside.empty() || *inside.begin() == "..") continue;
        reader->in.close();
        reader->held = true;
        held.emplace_back(std::move(reader), to / inside);
    }
    return [held = std::move(held)] {
        for (const auto& [reader, now] : held) {
            std::lock_guard guard(reader->mutex);
            reader->path = now;
            reader->held = false;
            ++reader->generation;
            reader->wake.notify_all();
        }
    };
}
}  // namespace supple::engine
