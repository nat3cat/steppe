// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The delay memory of a generated script: the DSP text of a DelayPool with
// DelayNote's rings, tap convention and arithmetic (delay_pool.h), for
// several voices or channels at once.
//
//   delays.prepare(sampleRate());   in prepare()
//   delays.start(v);                in startVoice(v), never clearing memory
//   delays.read(v, k, samples)      before delays.push(v, k, x)
//
// v counts voices and k stages. checkDelayLayout() decides what can be laid
// out; past Script Player's memory limit the runtime stops the script and
// reports script.runtime.memory. There is no dry fallback.
#pragma once

#include <string>
#include <vector>

#include "delay_pool.h"

namespace supple::music::detail {

struct DelayPoolSource {
    std::string text;
    int voices;  // the script must never start a voice at or past this
};

// The pool of a live instrument that plays `voices` at once. Up to about
// 0.34 s of rings in all, one Buffer holds kDelayVoices voices at any rate,
// so the voice-limit knob can be turned up while playing; a host reset clears
// it. A longer layout gets a ScratchBuffer for each voice the instrument
// plays, which a reset leaves alone: only the lane table is restored, and the
// ages keep every read off memory the lane has not written since.
//
// Installed instruments are verified by writing their script again, so each
// layout keeps its text byte for byte.
Result<DelayPoolSource> delayPoolSource(const std::vector<double>& seconds, int voices);

// One ScratchBuffer for each of `voices`, whatever the layout.
Result<DelayPoolSource> delayVoicePoolSource(const std::vector<double>& seconds, int voices);

}  // namespace supple::music::detail
