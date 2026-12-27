// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "supple/base/stop.h"
#include "supple/engine/app_env.h"
#include "supple/engine/edit_history.h"

namespace supple::engine {
// Hashes recordings in the background once their takes are in the project, and puts the hash into
// their media source. Model thread.
class RecordingHashes {
  public:
    struct App {
        std::function<void(std::function<void(StopToken)>)> startJob;
        // Runs `work` on the model thread, as the job event `name`. Any thread.
        std::function<void(std::string name, std::function<Status()> work)> post;
        // Changes when another project is opened.
        std::function<std::uint64_t()> projectGeneration;
    };
    RecordingHashes(const AppEnv& env, EditHistory& history, App app);

    // `file` is the recording behind `source`, on the current branch.
    void start(model::Id source, std::filesystem::path file);
    // The same for each recording that the project was saved with before its hash was known. They
    // have a sidecar beside them; what else has no hash stays without. `folder`: the media's.
    void startMissing(const std::filesystem::path& folder);

    // Around moving recordings: a job that reads a file under `from` closes it, and starts over at
    // the file's place under `to` when the function returned here is called.
    std::function<void()> letGo(const std::filesystem::path& from, const std::filesystem::path& to);

  private:
    struct Reader;
    static Result<std::string> hashFile(Reader& reader, const AppOptions& options,
                                        const StopToken& stop);

    const AppEnv& env_;
    EditHistory& history_;
    const App app_;
    std::vector<std::weak_ptr<Reader>> readers_;
};
}  // namespace supple::engine
