// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Running a plan's stages for one block (plan_stage.cpp).
#pragma once

#include <cstdint>
#include <vector>

#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

struct ClipLaneSource;

bool stageQuarantined(const Stage& st) noexcept SUPPLE_RT;
bool stageUnavailable(const Stage& st, const void* self) noexcept SUPPLE_RT;

// What a stage's run left in its buffer.
enum class StageRun : std::uint8_t {
    Failed,  // offline, a failure the render reports: it stops
    Ran,     // what it plays: its output, or idle, asleep or bypassed its compensated input
    Dry,     // its output not taken (unavailable, late, skipped or faulted): its compensated
             // input; a pinned stage passes every channel through instead
};
// `badInput`: the caller zeroed invalid samples of this stage's other channels.
StageRun runStage(Plan& p, Stage& st, Stereo& sum, std::uint32_t n,
                  const host::Transport& transport, std::int64_t pos, const void* self,
                  bool badInput = false) SUPPLE_RT;
// A stage of `chain` on the chain's channels: in its parallel group, or through its pins
// (ADR-0020). False: a failure the render reports.
bool runChainStage(Plan& p, std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                   std::uint32_t n, const host::Transport& transport, std::int64_t pos,
                   const void* self) SUPPLE_RT;
// A keyed stage's key for one block: silence, then what brings it, last its key pins. In the end
// it is as wide as the plug-in's: addKeyPins does that too.
void clearKey(Stage& st, std::uint32_t n) SUPPLE_RT;
void addKeyPins(Stage& st, const ChainAudio& audio, std::uint32_t n) SUPPLE_RT;
void finishKey(Stage& st, std::uint32_t n) SUPPLE_RT;

void automateStage(Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin,
                   const Plan* p = nullptr, const ClipLaneSource* clip = nullptr,
                   std::vector<host::Event>* sortScratch = nullptr) SUPPLE_RT;
void skipModulation(std::vector<Stage>& chain) SUPPLE_RT;

// Around a stage of a parallel group: its input the group's, its output
// added to the group's sum.
void enterGroup(std::vector<Stage>& chain, Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT;
void leaveGroup(std::vector<Stage>& chain, Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT;

}  // namespace supple::engine::detail
