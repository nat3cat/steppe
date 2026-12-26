// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/plan_media.h"

namespace supple::engine {
namespace fs = std::filesystem;

PlanMedia::PlanMedia(const AppEnv& env, MediaCache& cache) : env_(env), cache_(cache) {}
PlanMedia::~PlanMedia() = default;

bool PlanMedia::KeyMemo::describes(const model::Session& s, const fs::path& in, double at) const {
    return items.sameStorage(s.items) && takes.sameStorage(s.takes) && media.sameStorage(s.media) &&
           project == s.project && timeMap == s.timeMap && folder == in && rate == at;
}

bool PlanMedia::ready(const model::Session& s, const fs::path& folder, double rate) {
    if (!memo_ || !memo_->describes(s, folder, rate)) {
        auto key = sourcePreparationKey(s, folder, rate);
        if (!key) {
            fail(key.error());
            return false;
        }
        memo_ =
            KeyMemo{s.items, s.takes, s.media, s.project, s.timeMap, folder, rate, std::move(*key)};
    }
    const auto& sources = cache_.sources();
    if (!preparing() && sources && sources->key == memo_->key && sources->readable()) return true;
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
    pending_.clear();
    if (!done->result) {
        fail(done->result.error());
        return false;
    }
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
