// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/plan_media.h"
#include <utility>

namespace supple::engine {
namespace fs = std::filesystem;

PlanMedia::PlanMedia(const AppEnv& env, MediaCache& cache) : env_(env), cache_(cache) {
    cache_.leaveToWorker();
}
PlanMedia::~PlanMedia() = default;

bool PlanMedia::ready(const model::Session& s, const fs::path& folder, double rate) {
    if (!memo_ || memo_->of.folder != folder || memo_->of.rate != rate ||
        !playSameMedia(memo_->of.session, s)) {
        auto key = sourcePreparationKey(s, folder, rate);
        if (!key) {
            fail(key.error());
            return false;
        }
        memo_ = KeyMemo{{s, folder, rate}, std::move(*key)};
    }
    const auto& sources = cache_.sources();
    if (!preparing() && sources && sources->serve(memo_->key, s, folder)) return true;
    if (pending_ == memo_->key) return false;
    if (!job_)
        job_ = std::make_unique<Job>(
            env_.wake, [cache = std::make_shared<MediaCache>()](
                           const Request& r, const std::function<bool()>& cancelled) {
                auto prepared = cache->prepareSources(r.session, r.folder, r.rate, cancelled);
                cache->trimVariants();
                return prepared;
            });
    pending_ = memo_->key;
    error_.clear();
    job_->request({s, folder, rate});
    return false;
}

bool PlanMedia::service() {
    auto done = job_ ? job_->take() : std::nullopt;
    if (!done) return false;
    const std::string asked = std::exchange(pending_, {});
    if (!done->result) {
        fail(done->result.error());
        return false;
    }
    // A file without a hash may have changed between the two readings of it. What the worker found
    // is newer, and to ask again would find the same.
    if (memo_ && memo_->key == asked) memo_->key = (*done->result)->key;
    cache_.adoptSources(std::move(*done->result));
    error_.clear();
    return true;
}

void PlanMedia::fail(const Error& error) {
    error_ = error.toString();
    env_.emit("engine.error", error_);
}

void PlanMedia::pause() {
    if (job_) job_->pause();
    pending_.clear();
}

void PlanMedia::resume() {
    if (job_) job_->resume();
}

void PlanMedia::reset() {
    job_.reset();
    pending_.clear();
    error_.clear();
}

void PlanMedia::lookAgain() {
    reset();  // the worker keeps what it prepared last
    memo_.reset();
    cache_.adoptSources(nullptr);
}
}  // namespace supple::engine
