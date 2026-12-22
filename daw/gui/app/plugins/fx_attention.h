// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The mixer, track list, racks and FX window agree on which instances need attention.
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include "supple/engine/app.h"

namespace supple::gui {

class FxAttention {
  public:
    explicit FxAttention(engine::EngineApp& app) : reports(app.reportedFailures()), app_(app) {}

    enum class Mark { None, Disabled, Failed };
    Mark markOf(model::Id fx, const model::FxInstance& instance) const;
    bool chainNeeds(const model::Session& session, const model::Track& track) const;
    std::string failureMessage(model::Id fx, std::string label,
                               std::string_view recovery = "Restart it in the FX window.") const;

    // A tick updates one map for the whole app. Each view tracks just what it last drew.
    bool poll();
    const engine::FxFailures& failed() const { return failed_; }
    std::reference_wrapper<const engine::FxFailures> reports;  // tests supply their own

  private:
    engine::EngineApp& app_;
    engine::FxFailures failed_;
    std::uint64_t overrides_ = ~std::uint64_t{0};
};

}  // namespace supple::gui
