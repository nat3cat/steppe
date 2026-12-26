// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An audition's voice and state (ADR-0094).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace supple::engine {
namespace detail {
class DiskPins;
class DiskStream;
}  // namespace detail

// What an audition plays on outputs 1/2, after the project's output and outside
// it, at the device's rate. Immutable once published. Either audio in memory:
// `right` empty is mono, played on both, and with `loop` its first frame follows
// its last until a stop or a replacement (otherwise it plays once). Or a file's,
// read from the disk while it plays, once, from frame `start` on.
struct AuditionVoice {
    std::vector<float> left, right;
    bool loop = false;

    std::shared_ptr<detail::DiskStream> stream;  // of one channel or two
    std::shared_ptr<detail::DiskPins> entry;     // what plays before more of it has to come
    std::size_t streamFrames = 0, start = 0;

    std::size_t frames() const { return stream ? streamFrames : left.size(); }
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
