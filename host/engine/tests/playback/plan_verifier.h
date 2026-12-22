// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Checks that compiling is a function of the session: while one of these
// lives, every plan any engine loads is compiled a second time, and a load
// whose two plans differ fails (engine.plan_differs) with the first line
// where they do.
#pragma once

#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

#include "playback/plan.h"
#include "playback/plan_dump.h"
#include "realtime/realtime_internal.h"

namespace engine_fixture {

class PlanVerifier {
  public:
    PlanVerifier() {
        current_ = this;
        supple::engine::detail::planCheckForTests = check;
    }
    ~PlanVerifier() {
        current_ = outer_;
        if (!current_) supple::engine::detail::planCheckForTests = nullptr;
    }
    PlanVerifier(const PlanVerifier&) = delete;
    PlanVerifier& operator=(const PlanVerifier&) = delete;

    std::uint64_t verified = 0;  // the plans found equal
    // For the verifier's own tests: runs between the two compiles, and
    // changes the second before they are compared.
    std::function<void()> betweenCompiles;
    std::function<void(supple::engine::detail::Plan&)> changeSecond;

  private:
    static supple::Status check(std::unique_ptr<supple::engine::detail::Plan>& plan,
                                const supple::engine::detail::Recompile& compile,
                                const supple::engine::InstancePool& pool) {
        // A compile services each instance it takes, so a plug-in that asked
        // for a restart, or one the executors have since stopped, can change
        // the second: then the later compile is the plan, checked against
        // another, a few times at most.
        for (int tries = 0;; ++tries) {
            const auto changes = pool.availabilityChanges();
            if (tries == 0 && current_->betweenCompiles) current_->betweenCompiles();
            auto again = compile();
            if (!again) return std::move(again).error();
            if (pool.availabilityChanges() != changes && tries < 3) {
                plan = std::move(*again);
                continue;
            }
            if (current_->changeSecond) current_->changeSecond(**again);
            const auto difference = supple::engine::detail::firstDifference(
                supple::engine::detail::dumpPlan(*plan), supple::engine::detail::dumpPlan(**again));
            if (!difference.empty())
                return supple::Error("engine.plan_differs",
                                     "a second compile gave another plan: " + difference);
            ++current_->verified;
            return supple::okStatus();
        }
    }
    static inline PlanVerifier* current_ = nullptr;  // the innermost counts
    PlanVerifier* const outer_ = current_;
};

}  // namespace engine_fixture
