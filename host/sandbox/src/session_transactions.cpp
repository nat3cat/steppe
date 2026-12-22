// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A session's transactions: snapshots of everything a batch may change, and putting them back.
#include <memory>
#include <utility>

#include "session_impl.h"

namespace supple::sandbox {

Status Session::begin() {
    if (txn_)
        return Error("sandbox.transaction_nested", "a transaction is already open", {},
                     "commit or roll back first");
    auto t = snapshot();
    if (!t) return t.error();
    txn_ = std::move(*t);
    return okStatus();
}

Result<std::unique_ptr<Session::Txn>> Session::snapshot() {
    auto t = std::make_unique<Txn>();
    t->settings = settings_;
    t->chain = chain_;
    for (const auto& [id, l] : instances_) {
        t->instanceIds.insert(id);
        t->infos.emplace(id, l->info);
        auto s = l->instance->saveState();
        if (!s) {
            Error error("sandbox.snapshot_failed", "cannot snapshot instance " + id,
                        "/instances/" + id, "repair or remove the instance and retry");
            error.details.push_back(s.error());
            return error;
        }
        t->states.emplace(id, std::move(*s));
    }
    for (const auto& [id, r] : renders_) t->renderIds.insert(id);
    return t;
}

void Session::commit() { txn_.reset(); }

Result<std::function<Status()>> Session::invocationSavepoint() {
    auto captured = snapshot();
    if (!captured) return captured.error();
    std::shared_ptr<Txn> saved(std::move(*captured));
    return std::function<Status()>([this, saved] { return restore(*saved); });
}

Status Session::rollback() {
    if (!txn_) return okStatus();
    auto t = std::move(txn_);
    return restore(*t);
}

Status Session::restore(Txn& snapshotState) {
    auto* t = &snapshotState;
    Error error("sandbox.rollback_failed", "some instances could not be restored", {},
                "reload the listed instances before continuing");
    // Drop instances loaded inside the transaction, bring back removed ones.
    for (auto it = instances_.begin(); it != instances_.end();)
        it = t->instanceIds.count(it->first) ? std::next(it) : instances_.erase(it);
    for (auto& [id, l] : t->removed) instances_.emplace(id, std::move(l));
    for (const auto& [id, info] : t->infos) {
        if (instances_.contains(id)) continue;
        if (txn_) {
            auto removed = txn_->removed.find(id);
            if (removed != txn_->removed.end()) {
                instances_.emplace(id, std::move(removed->second));
                txn_->removed.erase(removed);
                continue;
            }
        }
        auto created = makeLoaded(id, info);
        if (!created) {
            Error detail("sandbox.restore_failed", "cannot recreate instance " + id,
                         "/instances/" + id);
            detail.details.push_back(created.error());
            error.details.push_back(std::move(detail));
            continue;
        }
        instances_.emplace(id, std::move(*created));
    }
    for (auto& [id, bytes] : t->states)
        if (auto it = instances_.find(id); it != instances_.end())
            if (auto restored = it->second->instance->loadState(bytes); !restored) {
                Error detail("sandbox.restore_failed", "cannot restore instance " + id,
                             "/instances/" + id);
                detail.details.push_back(restored.error());
                error.details.push_back(std::move(detail));
            }
    for (auto it = renders_.begin(); it != renders_.end();) {
        if (t->renderIds.count(it->first)) {
            ++it;
        } else {
            removeRenderFiles(it->second);
            it = renders_.erase(it);
        }
    }
    chain_ = t->chain;
    const bool reconfigure = t->settings.sampleRate != settings_.sampleRate ||
                             t->settings.blockSize != settings_.blockSize;
    settings_ = t->settings;
    if (reconfigure)
        for (auto& [id, l] : instances_)
            if (l->instance->active()) l->instance->deactivate();
    if (!error.details.empty()) return error;
    return okStatus();
}

}  // namespace supple::sandbox
