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
    // Takes what the worker finished: true when the media asked for last has arrived.
    bool service();
    bool preparing() const { return !pending_.empty(); }
    const std::string& error() const { return error_; }

    // Around moving files the worker may be reading: pause() returns once it has let go of them and
    // drops what was asked for, so ready() is asked again after resume().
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
    // The last key and what it was computed from: most edits (a fader, a
    // plug-in parameter) share these collections, so the key is reused. An
    // unhashed file changed on disk is noticed at the next edit to them.
    struct KeyMemo {
        model::IdMap<model::Item> items;
        model::IdMap<model::Take> takes;
        model::IdMap<model::MediaSource> media;
        std::shared_ptr<const model::Project> project;
        std::shared_ptr<const time::TimeMap> timeMap;
        std::filesystem::path folder;
        double rate = 0;
        std::string key;
        bool describes(const model::Session& s, const std::filesystem::path& in, double at) const;
    };
    void fail(const Error& error);

    const AppEnv& env_;
    MediaCache& cache_;
    std::unique_ptr<Job> job_;  // from the first request on
    std::string pending_;       // the key the job works on
    std::string error_;
    std::optional<KeyMemo> memo_;
};
}  // namespace supple::engine
