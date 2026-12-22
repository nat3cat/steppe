// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A file audition's voice and state (ADR-0094).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace supple::engine {

// A file audition (ADR-0094): decoded audio at the device's rate, played on
// outputs 1/2 after the project's output and outside it. Immutable once
// published. `right` empty: mono, played on both. `loop`: its first frame
// follows its last until a stop or a replacement; otherwise it plays once.
struct AuditionVoice {
    std::vector<float> left, right;
    bool loop = false;
    std::size_t frames() const { return left.size(); }
};
// What the callback plays (Engine::auditionState): the voice's serial (0:
// none) and its frame (within one cycle of a loop), and the serial of the last
// request it took (a voice published and not yet taken is newer).
struct AuditionState {
    std::uint64_t serial = 0;
    bool playing = false;
    std::int64_t position = 0;
    std::uint64_t taken = 0;
};

}  // namespace supple::engine
