// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "supple/base/stop.h"
#include "supple/engine/app_env.h"
#include "supple/engine/edit_history.h"
#include "supple/engine/realtime.h"

namespace supple::engine {
// Hashes recordings in the background once their takes are in the project: the media source gets
// its hash, and the sidecar the hash and the final length. Model thread.
class RecordingHashes {
  public:
    struct App {
        std::function<void(std::function<void(StopToken)>)> startJob;
        // Runs `work` on the model thread, as the job event `name`. Any thread.
        std::function<void(std::string name, std::function<Status()> work)> post;
        // Changes when another project is opened.
        std::function<std::uint64_t()> projectGeneration;
        // Where the project keeps relative media paths.
        std::function<std::filesystem::path(const model::Session&)> mediaFolder;
    };
    RecordingHashes(const AppEnv& env, EditHistory& history, App app);

    // `take` is the recording behind `source`, on the current branch.
    void start(model::Id source, RecordedTake take);

    // Around moving recordings: a job that reads a file under `from` closes it, and starts over at
    // the file's place under `to` when the function returned here is called.
    std::function<void()> letGo(const std::filesystem::path& from, const std::filesystem::path& to);
    // Held while recordings move, so that no sidecar is written to a place being left.
    std::mutex& sidecars() { return sidecars_; }

  private:
    struct Reader;
    struct Job {
        // The source as committed, without a hash. Its id may be another by the end of the job.
        model::MediaSource expected;
        RecordedTake take;
        std::string branch;
        std::uint64_t generation = 0;
        std::string hash;
    };
    static Result<std::string> hashFile(Reader& reader, const AppOptions& options,
                                        const StopToken& stop);
    void finish(Job job);
    std::filesystem::path fileOf(const Job& job, const model::Session& session) const;

    const AppEnv& env_;
    EditHistory& history_;
    const App app_;
    std::mutex sidecars_;
    std::vector<std::weak_ptr<Reader>> readers_;
};
}  // namespace supple::engine
