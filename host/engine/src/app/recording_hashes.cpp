// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/recording_hashes.h"
#include <condition_variable>
#include <fstream>
#include <span>
#include <utility>
#include "recording/recording_files.h"
#include "supple/base/files.h"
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

void RecordingHashes::start(model::Id source, RecordedTake take) {
    auto reader = std::make_shared<Reader>(take.file);
    std::erase_if(readers_, [](const auto& weak) { return weak.expired(); });
    readers_.push_back(reader);
    Job job{source,
            *history_.head().media.find(source),
            std::move(take),
            history_.versions().branch(),
            app_.projectGeneration(),
            {}};
    job.take.sampleRate = job.expected.sampleRate;
    app_.startJob([this, job = std::move(job), reader](StopToken stop) mutable {
        auto hash = hashFile(*reader, env_.options, stop);
        if (stop.stop_requested()) return;
        app_.post("record.hash",
                  [this, job = std::move(job), hash = std::move(hash)]() mutable -> Status {
                      if (app_.projectGeneration() != job.generation) return okStatus();
                      if (!hash) return std::move(hash).error();
                      job.hash = std::move(*hash);
                      finish(std::move(job));
                      return okStatus();
                  });
    });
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

fs::path RecordingHashes::fileOf(const Job& job, const model::Session& session) const {
    return app_.mediaFolder(session) / job.expected.path;  // an absolute path stays as it is
}

// The sidecar is written by a job, for it is flushed to the disk; a save may move the recording
// meanwhile, and then it is written again at the new place.
void RecordingHashes::finish(Job job) {
    const auto head = history_.versions().head(job.branch);
    if (!head || !head->media.find(job.source)) return;
    const fs::path file = fileOf(job, *head);
    app_.startJob([this, job = std::move(job), file](StopToken stop) mutable {
        if (stop.stop_requested()) return;
        const RecordedTake& take = job.take;
        detail::RecordingInfo side{take.track,    take.startSample, take.sampleRate,
                                   take.segments, take.loop.start,  take.loop.end,
                                   job.hash};
        side.frames = take.frames;
        side.punch = take.punch;
        Status written;
        {
            std::lock_guard lock(sidecars_);
            std::error_code ec;
            written =
                fs::is_regular_file(file, ec)
                    ? detail::writeSidecar(file, side)
                    : Status(Error("file.open", "recording moved or disappeared", file.string(),
                                   "restore the recording WAV at the reported path before "
                                   "finalizing its hash or recovering it"));
        }
        if (stop.stop_requested()) return;
        app_.post(
            "record.finalize",
            [this, job = std::move(job), file, written = std::move(written)]() mutable -> Status {
                if (app_.projectGeneration() != job.generation) return okStatus();
                const auto now = history_.versions().head(job.branch);
                if (!now || !now->media.find(job.source)) return okStatus();
                if (fileOf(job, *now) != file) {
                    finish(std::move(job));
                    return okStatus();
                }
                SUPPLE_TRY(written);
                if (history_.store().updateMediaHash(job.source, job.expected, job.hash,
                                                     job.branch))
                    env_.emit("session.changed",
                              json::Value::object(
                                  {{"version", history_.versions().headVersion(job.branch)},
                                   {"branch", job.branch}}));
                return okStatus();
            });
    });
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
