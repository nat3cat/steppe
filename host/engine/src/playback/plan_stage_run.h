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
                  const host::Transport& transport, SongClock song, const void* self,
                  bool badInput = false) SUPPLE_RT;
// Before a stage of `chain`, and before its key: in a parallel group the chain's channels are the
// group's input again.
void enterGroup(std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                std::uint32_t n) SUPPLE_RT;
// Then the stage on the chain's channels, through its pins (ADR-0020), its output added to its
// group's. False: a failure the render reports.
bool runChainStage(Plan& p, std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                   std::uint32_t n, const host::Transport& transport, SongClock song,
                   const void* self) SUPPLE_RT;
// The steps that a new plan makes in the audio that comes to a stage, or to the parallel group it
// is the first of.
void smoothSteps(std::vector<ChainStep>& steps, const ChainAudio& audio, std::uint32_t n) SUPPLE_RT;
void smoothBefore(const std::vector<Stage>& chain, Stage& st, const ChainAudio& audio,
                  std::uint32_t n) SUPPLE_RT;
// While it lives, a run of `st` is a part of its block: it sees what the plug-in says in it alone.
// What the main thread takes of that goes behind what it said in the parts before, which start
// `offset` frames earlier. (Notes and MIDI stay on the audio path, and were for their part.)
class ReportsOfPart {
  public:
    ReportsOfPart(Stage& st, std::uint32_t offset) SUPPLE_RT;
    ~ReportsOfPart() SUPPLE_RT;
    ReportsOfPart(const ReportsOfPart&) = delete;
    ReportsOfPart& operator=(const ReportsOfPart&) = delete;

  private:
    host::OutputEvents& out_;
    const host::OutputEvents before_;
    const std::uint32_t offset_;
};
// A keyed stage's key for one block: silence, then what brings it, last its key pins. In the end
// it is as wide as the plug-in's: addKeyPins does that too.
void clearKey(Stage& st, std::uint32_t n) SUPPLE_RT;
void addKeyPins(Stage& st, const ChainAudio& audio, std::uint32_t n) SUPPLE_RT;
void finishKey(Stage& st, std::uint32_t n) SUPPLE_RT;

void automateStage(Stage& st, SongClock song, std::uint32_t n, std::int64_t origin,
                   const Plan* p = nullptr, const ClipLaneSource* clip = nullptr,
                   std::vector<host::Event>* sortScratch = nullptr) SUPPLE_RT;
void skipModulation(std::vector<Stage>& chain, std::uint32_t n) SUPPLE_RT;

}  // namespace supple::engine::detail
