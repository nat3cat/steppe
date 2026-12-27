// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the engine's main-thread classes see of playback: the plan and session
// in force, the transport and how far it was heard. Main thread only.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "playrate/playrate_timeline.h"
#include "supple/engine/realtime.h"
#include "supple/engine/transport.h"

namespace supple::model {
struct Session;
}

namespace supple::engine::detail {
struct Plan;

class PlaybackView {
  public:
    explicit PlaybackView(Engine::Impl& engine) : engine_(engine) {}

    // The newest plan published, or null. Another by its generation while an
    // executor may still use it, or null; and the oldest such generation.
    const Plan* plan() const;
    const Plan* planOf(std::uint64_t generation) const;
    std::uint64_t oldestPlan() const;
    std::uint64_t planGeneration() const;
    const model::Session* session() const;
    std::shared_ptr<const model::Session> sharedSession() const;

    bool anticipative() const;
    double sampleRate() const;
    std::int64_t blockSize() const;
    std::int64_t renderBlock() const;

    std::uint64_t epoch() const;
    bool playRequested() const;
    TransportState transport() const;
    // The epoch with the loop it runs under, as one write published them.
    struct Epoch {
        std::uint64_t epoch = 0;
        LoopRange loop;
    };
    Epoch epochAndLoop() const;

    // The callback's last published song position and the stream there; absent
    // before it has played any of `epoch`.
    struct Heard {
        std::int64_t stream = 0, pos = 0;
    };
    std::optional<Heard> heard(std::uint64_t epoch) const;
    std::int64_t playedStream(std::uint64_t epoch) const;
    // The song position `epoch` begins at, known before any of it is heard: from
    // the start when a seek opened it, else (a pause, a loop change) once the
    // renderer has relocated for it. Absent until then, and in-callback once the
    // callback is in it, as heard() then answers.
    std::optional<std::int64_t> epochStart(std::uint64_t epoch) const;
    // How much of `epoch` the renderer has rendered.
    std::int64_t renderedStream(std::uint64_t epoch) const;
    PlayedRateClock rateClock() const;
    // The song's running count (LaunchLogEntry::songFrame's unit) as `epoch`'s
    // executor last published it: the master playrate's timeline, or at unity
    // the epoch's start plus its stream. With the stream it was heard at and
    // the loop it wraps by. Absent before the epoch has played.
    struct HeardSong {
        double song = 0;
        std::int64_t stream = 0, loopStart = 0, loopEnd = 0;
        bool looping = false;
    };
    std::optional<HeardSong> heardSong(std::uint64_t epoch) const;

    // What can make a performance differ from its replay, counted so far
    // (xruns: absent without a device).
    std::uint64_t misses() const;
    std::uint64_t bridgeLate() const;
    std::optional<std::uint64_t> xruns() const;
    std::uint64_t processErrors() const;
    // Whether an instance of the session's effects failed or was refused.
    bool pluginFailed() const;

    void warn(std::string message) const;
    void wakeRenderer() const;

  private:
    Engine::Impl& engine_;
};

}  // namespace supple::engine::detail
