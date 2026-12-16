// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/trace.h>
#include <span>
#include "plan.h"

namespace supple::music::detail {
struct Inspector {
    static const Plan& plan(const Program& program) { return *program.plan_; }
    static Program finish(Plan&& plan) {
        return Program(std::make_shared<const Plan>(std::move(plan)));
    }
};

Result<std::shared_ptr<Plan>> keyPlan(const Plan&, const KeyPress&);
Result<int> stageOrigin(const Program&, const Strike&, std::string_view address);
std::vector<std::string> alternatives(const Node&);

// The player keeps its per-block scratch buffers. Only the selected stereo
// output, if any, needs storage for the length of the note.
struct Observation {
    std::vector<Node> nodes;
    enum class Change { None, Bypass, MuteA, MuteB };
    Change change = Change::None;
    int first = -1, second = -1;  // operation to change, optionally a stereo pair
    std::function<void(int, std::int64_t, std::span<const double>)> collect;
    double peak = 0;  // complete dry signal
};
Status observe(const Plan&, std::size_t event, Observation&, audio::AudioData* audio,
               const std::function<bool()>& cancelled);
}  // namespace supple::music::detail
