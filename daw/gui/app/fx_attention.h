// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The mixer, track list and FX window agree on which instances need attention.
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include "supple/engine/app.h"
#include "supple/model/session.h"

namespace supple::gui {

struct FxFailure {
    std::string reason, incident;
    bool operator==(const FxFailure&) const = default;
    std::string message(const std::string& label) const;
};
using FxFailures = std::map<std::string, FxFailure>;
FxFailures fxFailures(const engine::EngineStatus& status);

class FxAttention {
  public:
    explicit FxAttention(engine::EngineApp& app) : app_(app) {}

    // What a plug-in's slot is at: disabled wins over failed, since a disabled plug-in is not
    // loaded and cannot have failed since.
    enum class Mark { None, Disabled, Failed };
    Mark markOf(const model::Id& fx, const model::FxInstance& instance) const;

    // The chain (or the input chain) of `track` holds a plug-in that is disabled or failed: the
    // one rule for the warning colour of "fx", in the mixer and in the track list.
    bool chainNeeds(const model::Session& session, const model::Track& track) const;

    // Reads the engine's status at most twice a second (`now` is replaceable by tests) and the
    // overrides' version; true when what it shows has changed since the last call.
    bool poll();
    // The same from a status the caller has (tests): true when the failed set changed.
    bool apply(const engine::EngineStatus& status);
    const FxFailures& failed() const { return failed_; }

    // What a mixer folds into its structure so a change rebuilds the strips.
    std::string signature() const;

    std::function<std::chrono::steady_clock::time_point()> now = [] {
        return std::chrono::steady_clock::now();
    };

  private:
    engine::EngineApp& app_;
    FxFailures failed_;
    std::uint64_t overrides_ = ~std::uint64_t{0};
    std::chrono::steady_clock::time_point polled_{};
    bool polledOnce_ = false;
    bool dirty_ = false;  // changed since poll() last said so
};

}  // namespace supple::gui
