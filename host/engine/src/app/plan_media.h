// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include "app/latest_job.h"
#include "supple/engine/app_env.h"
#include "supple/engine/media_cache.h"

namespace supple::engine {
// The media the engine's next plan plays, decoded and stretched on a worker so that an edit never
// waits for it on the model thread. Its results go to the MediaCache that compiles read. Model
// thread.
class PlanMedia {
  public:
    PlanMedia(const AppEnv& env, MediaCache& cache);
    ~PlanMedia();
    PlanMedia(const PlanMedia&) = delete;
    PlanMedia& operator=(const PlanMedia&) = delete;

    // Whether `session` can be compiled now. If not, its media is on its way, and service() says
    // when to ask again, or it cannot be read, which emits engine.error and sets error().
    bool ready(const model::Session& session, const std::filesystem::path& folder, double rate);
    // For the first plan of an engine that starts. It asks for the media, waits `mostMs` for them
    // (negative: as long as it takes), and leaves the cache with sources to compile from: those not
    // made by then are pending. What could not be read before is looked for again.
    void begin(const model::Session& session, const std::filesystem::path& folder, double rate,
               double mostMs);
    // Takes what the worker finished: true when the media asked for last has arrived, or when it
    // has to be asked for again (resume()).
    bool service();
    bool preparing() const { return !pending_.empty() || again_; }
    const std::string& error() const { return error_; }

    // Around moving files the worker may be reading: pause() returns once it has let go of them and
    // drops what was asked for, and service() says to ask again after resume().
    void pause();
    void resume();
    // Stops the worker and forgets what was asked for (the engine stopped).
    void reset();
    // Files that were missing are there: what was prepared without them is made again.
    void lookAgain();

  private:
    struct Request {
        model::Session session;
        std::filesystem::path folder;
        double rate = 0;
    };
    using Job = LatestJob<Request, Result<std::shared_ptr<const PreparedSources>>>;
    // The last key and what it was computed from (playSameMedia()). An unhashed file changed on
    // disk is noticed at the next edit to the media.
    struct KeyMemo {
        Request of;
        std::string key;
    };
    // The key of `session`'s media in memo_, or false after fail().
    bool name(const model::Session& session, const std::filesystem::path& folder, double rate);
    void ask(const model::Session& session, const std::filesystem::path& folder, double rate);
    void fail(const Error& error);

    const AppEnv& env_;
    MediaCache& cache_;
    std::unique_ptr<Job> job_;  // from the first request on
    std::string pending_;       // the key the job works on
    std::string error_;
    std::optional<KeyMemo> memo_;
    bool dropped_ = false, again_ = false;  // by pause(), and what service() says of it
};
}  // namespace supple::engine
