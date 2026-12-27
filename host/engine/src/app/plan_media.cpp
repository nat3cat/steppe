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

bool PlanMedia::name(const model::Session& s, const fs::path& folder, double rate) {
    if (memo_ && memo_->of.folder == folder && memo_->of.rate == rate &&
        playSameMedia(memo_->of.session, s))
        return true;
    auto key = sourcePreparationKey(s, folder, rate);
    if (!key) {
        fail(key.error());
        return false;
    }
    memo_ = KeyMemo{{s, folder, rate}, std::move(*key)};
    return true;
}

void PlanMedia::ask(const model::Session& s, const fs::path& folder, double rate) {
    if (!job_) {
        auto own = std::make_shared<MediaCache>();
        if (const auto& played = cache_.sources()) own->reuse(*played);
        job_ = std::make_unique<Job>(
            env_.wake, [cache = std::move(own), hook = env_.options.mediaHook](
                           const Request& r, const std::function<bool()>& cancelled) {
                if (hook) hook();
                auto prepared = cache->prepareSources(r.session, r.folder, r.rate, cancelled);
                cache->trimVariants();
                return prepared;
            });
    }
    pending_ = memo_->key;
    error_.clear();
    job_->request({s, folder, rate});
}

bool PlanMedia::ready(const model::Session& s, const fs::path& folder, double rate) {
    again_ = false;
    if (!name(s, folder, rate)) return false;
    const auto& sources = cache_.sources();
    const bool there = sources && sources->serve(memo_->key, s, folder);
    if (there && !sources->pending) {
        // What an undone edit asked for is not to replace them.
        if (!pending_.empty() && pending_ != memo_->key) {
            job_->cancel();
            pending_.clear();
        }
        return true;
    }
    if (pending_ != memo_->key) ask(s, folder, rate);
    return there;
}

void PlanMedia::begin(const model::Session& s, const fs::path& folder, double rate, double mostMs) {
    reset();
    const bool there = ready(s, folder, rate);
    if (there && cache_.sources()->complete()) return;
    if (!memo_) return;  // no key could be made for them: compiling says why
    if (!preparing()) ask(s, folder, rate);
    if (mostMs != 0 && job_->wait(mostMs)) {
        (void)service();
        return;
    }
    if (there) return;
    auto none = std::make_shared<PreparedSources>();
    none->key = memo_->key;
    none->sampleRate = rate;
    none->session = s;
    none->directory = folder;
    none->pending = true;
    cache_.adoptSources(std::move(none));
}

bool PlanMedia::service() {
    if (std::exchange(again_, false)) return true;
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
    dropped_ = dropped_ || preparing();
    pending_.clear();
}

void PlanMedia::resume() {
    if (job_) job_->resume();
    again_ = std::exchange(dropped_, false);
    if (again_ && env_.wake) env_.wake();
}

void PlanMedia::reset() {
    job_.reset();
    pending_.clear();
    error_.clear();
    memo_.reset();
    dropped_ = again_ = false;
}

void PlanMedia::lookAgain() {
    reset();  // the worker keeps what it prepared last
    cache_.adoptSources(nullptr);
}
}  // namespace supple::engine
