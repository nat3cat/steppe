// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's state as the engine has it, in the shape the arrange
// view draws (ADR-0097).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "supple/engine/app.h"
#include "supple/views/arrange.h"

namespace supple::gui {

// The engine's launch state as the arrange view draws it (ADR-0097).
views::LaunchViews launchViews(const std::vector<engine::TrackLaunch>& state);
// The engine app's answers (EngineApp::launchRefusals: what a press on each
// clip and scene would be refused for now) as the views draw them, by code.
views::LaunchRefusals launchRefusalViews(const engine::EngineApp::LaunchRefusals& refusals);
// Keeps the arrange view's refusals current while its launcher pane is
// shown: asks them again whenever EngineApp::launchRefusalGeneration moves
// (a plan published, an edit, an engine started or stopped, a project
// opened), and only then. While the pane is hidden nothing draws them and
// nothing is asked (a fader drag edits every frame); the pane shown, the
// first pass asks if anything moved meanwhile. Each frame.
class RefusalWatch {
  public:
    // Where an ask goes: one EngineApp::launchRefusals call, every clip and
    // scene in one pass (the default; a test wraps it to count the calls).
    using Source = std::function<engine::EngineApp::LaunchRefusals(const engine::EngineApp& app)>;
    explicit RefusalWatch(Source source = {}) : source_(std::move(source)) {}
    void update(const engine::EngineApp& app, views::ArrangeView& view);
    // How many times the refusals were asked for (tests pin the bound).
    std::size_t asked() const { return asked_; }

  private:
    Source source_;
    std::optional<std::uint64_t> seen_;  // nullopt: never asked yet
    std::size_t asked_ = 0;
};

}  // namespace supple::gui
