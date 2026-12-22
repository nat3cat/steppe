// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <map>
#include <string>
#include "supple/engine/app_env.h"
#include "supple/model/ids.h"

namespace supple::engine {
struct EngineStatus;
class InstancePool;

// A failed FX as fx.failed reported it, kept current while it stays failed.
struct FxFailure {
    std::string reason, incident;  // incident: empty, or a crash report id (ADR-0083)
    bool operator==(const FxFailure&) const = default;
};
using FxFailures = std::map<model::Id, FxFailure>;

// The plug-ins that have failed, each told once. Model thread.
class PluginFailures {
  public:
    explicit PluginFailures(const AppEnv& env) : env_(env) {}

    // Emits fx.failed for each instance that failed since the last call. `status` gets every one
    // that has.
    void check(const InstancePool& pool, EngineStatus* status = nullptr);
    const FxFailures& reported() const { return reported_; }

    void forget(model::Id fx) { reported_.erase(fx); }  // a fresh instance may fail again
    void clear() { reported_.clear(); }

  private:
    const AppEnv& env_;
    FxFailures reported_;
};
}  // namespace supple::engine
