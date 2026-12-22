// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What the audio thread tells an open editor, kTelemetryHz times a second: the
// sample peaks of the main input and output, per channel, over each frame's
// interval (output measured after bypass), and the keys held.
#pragma once

#include <cstdint>

#include "core/Ring.h"

namespace supple {

inline constexpr int kMeterChannels = 2;
inline constexpr double kTelemetryHz = 120.0;

struct TelemetryFrame {
    float inputPeak[kMeterChannels]{};   // linear sample peak since the previous frame
    float outputPeak[kMeterChannels]{};
    int channels = 0;
    // Keys held down right now, from any source (the host, MIDI, the
    // editor's keyboard): bit k of keys[k / 64].
    uint64_t keys[2]{};
};

// An editor drains this every frame, so it only fills when the editor stalls;
// a full queue drops the newest frame.
using TelemetryRing = Ring<TelemetryFrame, 9>;

}  // namespace supple
