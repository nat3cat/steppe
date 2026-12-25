// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Where the signals of a rack meet when some of its modules have latency
// (docs/specs/rack.md#latency): when each module hears the rack's input, and
// how long each cable has to wait so that all that reaches a module belongs to
// one moment. Sums of whole frames, on the main thread.
#pragma once

#include <cstdint>
#include <vector>

namespace supple::rack {

struct Alignment {
    // Frames after the rack's input, by module: when what a module hears was
    // there, and when what it makes of it comes out.
    std::vector<std::int64_t> input, output;
    // Frames each cable waits. 0 inside a loop.
    std::vector<std::int64_t> delay;
};

// A cable between two modules, by index.
struct Link {
    int from = 0, to = 0;
};

// `latencies`: each module's own. `prompt`: modules that play what the host
// gives them at the rack's input, whatever their cables bring (Notes): cables
// into them do not wait. In index order the cables of a loop that run forward
// carry this frame and the others the last, as Schedule runs them. A delay
// inside a loop would change its time, so what enters one waits instead, for
// the latest way into it.
Alignment align(const std::vector<Link>& cables, const std::vector<std::int64_t>& latencies,
                const std::vector<bool>& prompt);

}  // namespace supple::rack
