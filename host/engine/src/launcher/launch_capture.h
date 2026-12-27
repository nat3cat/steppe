// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Capturing a performance of launches (ADR-0097): where it began and ends in
// the song, and whether its replay will be what was heard. Main thread.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "launcher/launch_queue.h"
#include "playback/playback_view.h"
#include "supple/base/result.h"
#include "supple/engine/launch.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {
class LaunchControl;

class LaunchCapturer {
  public:
    LaunchCapturer(const PlaybackView& playback, const LaunchQueue& queue, LaunchControl& launches)
        : playback_(playback), queue_(queue), launches_(launches) {}

    // Starts, or ends at the next `quantize` boundary (Engine::captureLaunches).
    Status set(bool on, std::optional<model::LaunchQuantize> quantize);
    // The capture so far, or the last one; none before the first.
    std::optional<LaunchCapture> read();
    bool on() const { return c_.on; }
    bool ending() const { return c_.on && c_.end.has_value(); }
    // Frames of the song until the end is heard, which service() is to notice.
    std::optional<std::int64_t> left() const;
    void committed(std::uint64_t version) { c_.committedIn = version; }

    // A pending start is placed once the clock reads.
    void place();
    // A quantized end heard ends it there; and what plays now is noted.
    void service();
    // The transport is about to relocate: a capture that ran ends here, one that
    // has not begins where the transport goes.
    void relocating();
    // It is about to relocate to song sample `to`, under `loop`, for a new tempo that leaves the
    // song on its beat: one that ran goes on there. `heard`: the session without that tempo.
    void retiming(const std::shared_ptr<const model::Session>& heard, std::int64_t to,
                  const LoopRange& loop);
    // Before a plan with the new tempo: what is known only with the one that plays.
    void beforeRetiming();
    // A plan is about to bring `retime`, which leaves the song at its seconds.
    void retimingInPlace(const std::shared_ptr<const model::Session>& heard,
                         const std::shared_ptr<const LaunchRetime>& retime);

    // What a render of it will not play as it was heard:
    void edited(const model::Session& before, const model::Session& after);
    void returnedByPlan();   // a plan put a track back on the arrangement
    void rateChanged();      // from outside the session
    void launchLost();       // the log misses a launch
    void launchUnsettled();  // whether one was heard is not certain

    // The oldest epoch it still reads.
    std::uint64_t epoch() const { return c_.before.empty() ? c_.epoch : c_.before[0].epoch; }
    // Begun, not only waiting to, and not ended.
    bool running() const { return c_.on && !c_.pending; }
    // The song's running count in `epoch` is `by` less from now on.
    void songMovedBack(std::uint64_t epoch, std::int64_t by);

  private:
    // What it heard in one tempo.
    struct Part {
        std::uint64_t epoch = 0;
        // Its start and end on the song's running count, the song sample it
        // began at, and its epoch's stream frame there.
        std::int64_t startSong = 0, endSong = 0, startSample = 0, startStream = 0;
        LoopRange loop;
        std::shared_ptr<const model::Session> endedIn;  // once it has
        // How many of the log's tempos had come (LaunchLog::playedIn).
        std::size_t retimes = SIZE_MAX;
        // The one that ended it left the song at its seconds.
        bool leftAtSeconds = false;
    };
    struct Capture : Part {
        std::vector<Part> before;  // the current one, in order
        // What the current one began with, until it is settled where that was
        // (settleStart()).
        std::shared_ptr<const LaunchRetime> cameWith;
        bool any = false;  // one was started
        bool on = false;
        bool pending = false;  // its start is not placed: relocating, or before it ran
        bool placed = false;
        // The boundary it ends at once heard there, on the song's running count.
        struct End {
            std::int64_t song = 0;
            double beat = 0;
        };
        std::optional<End> end;
        std::uint64_t version = 0, committedIn = 0;
        // What is known against its replay, and the counters as it began; fixed
        // once it ended (`closed`).
        CaptureFacts facts;
        std::uint64_t misses = 0, bridgeLate = 0, xruns = 0, errors = 0;
        bool closed = false;
        bool inNoteJudged = false;
    };

    std::int64_t heardSong() const;  // the song's count heard in its epoch
    CaptureFacts facts() const;      // so far, or as it ended
    void endHere(std::int64_t song);
    void endWhenHeard();
    // `now`: with where the tempo is expected, if no executor has taken it yet.
    void settleStart(bool now);
    // began_in_note, judged once with the plan playing then: as it is placed,
    // or once every launch due before its start is in the log (`now`: with what
    // is known).
    void judgeInNote(bool now);
    bool beganInNote() const;
    // Whether a launch due before its start has yet to switch on a target.
    bool launchDueBefore() const;
    // Whether the crossfade of `e` still ran where it began.
    bool fadingAtStart(const Part& part, const LaunchLogEntry& e) const;
    void addFirsts(LaunchCapture& out, const Part& part) const;
    void addWithin(LaunchCapture& out, const Part& part, std::int64_t end) const;

    const PlaybackView& playback_;
    const LaunchQueue& queue_;
    LaunchControl& launches_;
    Capture c_;
};

}  // namespace supple::engine::detail
