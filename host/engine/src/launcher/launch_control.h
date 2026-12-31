// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher on the main thread (ADR-0097, launcher.md): it
// publishes launches to the executors (LaunchQueue), logs what they applied,
// and takes back and places again what a relocation left unheard.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "launcher/clip_launch.h"
#include "launcher/launch_capture.h"
#include "launcher/launch_log.h"
#include "launcher/launch_place.h"
#include "launcher/launch_queue.h"
#include "playback/playback_view.h"
#include "supple/base/result.h"
#include "supple/engine/launch.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {

class LaunchControl {
  public:
    LaunchControl(const PlaybackView& playback, LaunchQueue& queue)
        : playback_(playback),
          queue_(queue),
          placer_(playback, queue),
          capture_(playback, queue, *this) {}

    // Engine's, documented there.
    Result<LaunchPlaced> launch(std::span<const LaunchRequest> requests,
                                model::LaunchQuantize quantize) {
        return queue(requests, quantize, {}, nullptr);
    }
    std::optional<Error> refusal(const LaunchRequest& request) const;
    std::vector<LaunchPending> pending() const;
    std::vector<TrackLaunch> state() const;
    // What `clip`'s player on `track` follows; absent when the plan lacks it.
    std::optional<ClipFollowed> followed(model::Id track, model::Id clip) const;

    // Whether the log misses a launch that was heard; or may, as a lost ack is
    // not judged yet; or whether one was lost that is not.
    bool acksLost() const { return acksLost_; }
    bool unlogged() const;
    bool acksUnjudged() const;

    LaunchCapturer& capture() { return capture_; }
    const LaunchCapturer& capture() const { return capture_; }
    const LaunchLog& log() const { return log_; }
    std::set<std::uint64_t> versions();  // Engine::launchVersions
    const LaunchPlacer& placer() const { return placer_; }

    // `plan`, about to be published, has its Notes feeds begin with what is heard of their tracks:
    // those that an edit brings there (LaunchQueue::joinFeeds).
    void giveFeeds(Plan& plan);

    // The clips `track` reads from a play start or a seek to song sample `pos`:
    // the one launched for that start, and what it plays now, which goes on with
    // its anchor or fades out at that launch.
    struct Start {
        model::Id clip;
        std::int64_t anchorSample = 0;
        detail::StartsAs as = detail::StartsAs::Going;
    };
    std::vector<Start> startsWith(model::Id track, std::int64_t pos) const;
    // What `track` plays as heard, from its newest entry; null: the arrangement.
    const LaunchLogEntry* playing(model::Id track) const;
    // `e`, of the log, with the anchor that `epoch` plays it by.
    LaunchLogEntry playedIn(std::uint64_t epoch, const LaunchLogEntry& e) const;
    // How many launches were made: another count, another start.
    std::uint64_t made() const { return orderNext_; }

    // Collects the executors' reports, and places again the launches that
    // missed their frame or whose epoch ended.
    void service();
    // The executors' acknowledgements into the log.
    void readAcks();

    // play() is about to begin `epoch` at song sample `pos`: what was launched
    // while stopped, and what the stop left unheard, is placed at that start
    // before the transport runs (service() would find the next boundary).
    void placeForPlay(std::uint64_t epoch, std::int64_t pos);
    // A seek while playing is about to begin `epoch` at song sample `pos`: works
    // out where each launch applied ahead and not heard by now is placed again
    // once its verdict is in. The renderer holds for it meanwhile.
    void placeForRelocation(std::uint64_t epoch, std::int64_t pos);
    // The loop is about to begin an epoch while playing: where that begins is the
    // callback's, so no frame is worked out. Each launch applied ahead and not
    // heard is compared, once placed again, with the boundary it was queued for.
    void relocateUnplaced();
    // The loop is about to change from `before` to `after` in the epoch that
    // runs, at `now`: what waits past an end of either is voided, for its
    // boundary may lie elsewhere now. False when an executor has switched one.
    bool voidPastLoopEnds(const LaunchPlacer::Clock& now, const LoopRange& before,
                          const LoopRange& after);
    void placeVoided() { placeAgain(); }
    // The song's running count in `epoch` is `by` less from now on: what was
    // logged or placed on it moves with it.
    void songMovedBack(std::uint64_t epoch, std::int64_t by);
    // The next epoch comes with a tempo that moves what is launched; or it doesn't after all.
    void retiming(const std::shared_ptr<LaunchRetime>& retime) {
        retime->epoch = playback_.epoch() + 1;
        log_.retimed(retime);
    }
    void notRetimed() { log_.notRetimed(); }
    // The plan about to be published has another tempo, with the song left at its seconds
    // (LaunchRetime::before).
    void retimingInPlace(const std::shared_ptr<LaunchRetime>& retime) {
        retime->epoch = playback_.epoch() + (retime->begins ? 1 : 0);
        log_.retimed(retime);
    }
    // `plan` is published with it: what waits for a boundary that has moved is voided, for
    // service() to place again.
    void voidMoved(const LaunchRetime& retime, const Plan& plan);
    // How many beats behind the song's bars the clips that play in `epoch` have theirs, since such
    // a tempo. What is launched then joins them.
    double besideBars(std::uint64_t epoch) const;
    // All of them, in order, for a plan.
    const std::vector<std::shared_ptr<const LaunchRetime>>& retimes() const {
        return log_.retimes();
    }
    // Whether what is launched would lie elsewhere in the song after `retime`, though the song
    // stays where it is.
    bool movedBy(const LaunchRetime& retime);
    // `plan` is being published: when its rate controls differ from the last
    // plan's, the launches placed on the old trajectory that switch after its
    // handover are voided, for service() to place again. Not later: a launch
    // made since was placed on this plan's trajectory.
    void voidOldTrajectory(const Plan& plan);
    // The playrate becomes `scalar` at device frame `device` without a new plan:
    // the same, from there.
    void scalarMoved(double scalar, std::int64_t device);

    // `epoch`'s hearing end: absent while not judged yet; an inner absence when
    // it was lost, which is taken as unheard.
    std::optional<std::optional<std::int64_t>> judgedEnd(std::uint64_t epoch) const;
    // Whether a return after song frame `song` of `epoch` was only guessed at.
    bool returnGuessedAfter(std::uint64_t epoch, std::int64_t song) const {
        return returnGuessEpoch_ == epoch && returnGuessSong_ > song;
    }

    // Launches taken back and placed again later than queued, by cause.
    enum class Later : std::uint8_t {
        GivenUp,  // the renderer gave its hold up
        Passed,   // an executor's horizon had passed the frame worked out
        NoFrame,  // no frame could be worked out (relocateUnplaced)
    };
    using PlacedLater = std::array<std::uint64_t, 3>;  // by Later
    const PlacedLater& placedLater() const { return placedLater_; }
    // A return acked twice: never expected, as each node's return is acked by
    // one executor.
    std::uint64_t returnsDuplicated() const { return returnsDuplicated_; }

    // Tests: run while a launch is being published, as a main thread preempted
    // there: with each slot written and not yet pending, with all of them
    // pending and none decided, with all found reachable and none committed, and
    // after each is committed.
    struct Hook {
        void (*run)(void*) = nullptr;
        void* context = nullptr;
        void operator()() const {
            if (run) run(context);
        }
    };
    Hook slotWritten, slotsPending, slotsReachable, slotCommitted;

  private:
    friend struct ::supple::engine::EngineTestAccess;
    using Slots = std::span<LaunchSlot* const>;
    // Places and publishes. `into`: launches placed again keep their slots, one
    // for each request, and their order. One pass works from one `clock`, even
    // when publishing a launch lets the renderer advance.
    Result<LaunchPlaced> queue(std::span<const LaunchRequest> requests,
                               model::LaunchQuantize quantize, Slots into,
                               const LaunchPlacer::Clock* clock);
    // False when it missed its frame, on all of its tracks.
    Result<bool> publish(std::span<const LaunchRequest> requests, model::LaunchQuantize quantize,
                         const LaunchPlaced& placed, Slots into);
    // Takes a slot for a launch of `track`, with a new generation: the track's
    // waiting one, else a spent one that is not among `taken`. Null when too many
    // launches wait.
    LaunchSlot* takeSlot(model::Id track, Slots taken);
    // Takes `s` from state `st` on; false when an executor decided it first.
    bool take(LaunchSlot& s, std::uint64_t st);
    void write(LaunchSlot& s, const LaunchRequest& r, model::LaunchQuantize quantize,
               const LaunchPlaced& placed);
    // Makes `s` its track's newest launch and drops those it replaces.
    void replaceOlder(LaunchSlot& s, model::Id track);
    std::optional<Error> refused(const Plan& plan, const LaunchRequest& r) const;
    // Whether `s`, in state `st`, can be used again: free, or applied and heard,
    // every executor done with it. Its log entries are settled as it is taken,
    // so none is judged against a reused slot.
    bool spent(const LaunchSlot& s, std::uint64_t st, const Plan* plan) const;
    // Whether a newer launch on its track replaced it: dropped, not placed
    // again.
    bool replaced(const LaunchSlot& s) const;
    void freeSlot(LaunchSlot& s, std::uint64_t st);
    // Voids `s`, in state `st`, for service() to place again; false when an
    // executor decided it first.
    bool voidSlot(LaunchSlot& s, std::uint64_t st);
    // An applied slot of an ended epoch still to be taken back (unheard, or
    // that epoch's end not known yet): never reused meanwhile.
    bool unheardApplied(const LaunchSlot& s) const;
    // Voids the undecided launches of the running epoch from `stream` on.
    void voidFrom(std::int64_t stream);
    // Whether `s` was applied ahead in `epoch` and not heard by now.
    bool appliedAhead(const LaunchSlot& s, std::uint64_t epoch, const Plan* plan) const;
    // An executor has applied what is in the slot, which isn't heard yet, and the log doesn't have
    // it.
    bool takenUnlogged(std::size_t slot, std::uint64_t epoch, const Plan* plan) const;
    static LaunchPending pendingIn(const LaunchSlot& s);

    // Whether log entry `i` was heard; absent while its verdict is not in.
    std::optional<bool> heard(std::size_t i) const;
    void readHeardEnds() const;
    // What was applied in an ended epoch but not heard: its log entries go (a
    // return moves to the epoch the transport went on in) and its slots are
    // voided, to be placed again.
    void takeBackUnheard();
    void takeBackEntries();
    void takeBackSlots();
    void forgetHeardEnds();
    // The newest entry of `track` heard by `played` of the running epoch; the
    // newest one after it not heard yet, if any, in `unheard`.
    const LaunchLogEntry* newestHeard(model::Id track, std::int64_t played,
                                      std::optional<LaunchPending>& unheard) const;
    // The dropped acks that can be judged by now: one heard is a launch the log
    // misses.
    void judgeAckDrops();
    void dropUnplayable();
    void placeAgain();
    // `together`: those that wait of one launch.
    void placeAgain(Slots together, const LaunchPlacer::Clock* clock);

    // The tracks whose newest entry `plan` cannot play any more (its clip, or
    // all its players, gone), in track order.
    std::vector<model::Id> tracksLosingLaunch(const Plan* plan) const;
    // Where an immediate launch.arrangement of `track` would land now.
    std::optional<LaunchPlaced> immediateReturn(model::Id track) const;
    // LaunchLogEntry::version of its newest entry.
    std::optional<std::uint64_t> versionOf(model::Id track) const;
    void logReturn(const LaunchAck& ack);
    void logLostReturns();
    void placeReturns();
    void guessReturn(std::uint64_t epoch, std::int64_t song);

    const PlaybackView& playback_;
    LaunchQueue& queue_;
    LaunchPlacer placer_;
    LaunchCapturer capture_;
    LaunchLog log_;
    bool acksAdded_ = false;  // since the last service

    // Each track's newest launch, by the order launches were made in.
    std::uint64_t orderNext_ = 0;
    std::map<std::uint32_t, std::uint64_t> newest_;
    PlacedLater placedLater_{};

    // The rate controls of the newest plan.
    struct RateControls {
        bool enabled = false, sync = false;
        double scalar = 1;
        std::vector<double> points;  // sample, value pairs
        bool operator==(const RateControls&) const = default;
    };
    RateControls rateControls_;

    // Each ended epoch's hearing end, copied from the ring the first time it is
    // read (absent: the ring entry was reused before that); epochs from
    // `judgedUpTo_` on are not judged yet.
    mutable std::map<std::uint64_t, std::optional<std::int64_t>> judgedEnds_;
    mutable std::uint64_t judgedUpTo_ = 0;

    // LaunchFaults' counts as last handled.
    std::uint64_t acksDropSeen_ = 0, returnsDropSeen_ = 0, dropsUnknownSeen_ = 0;
    std::uint64_t unsettledSeen_ = 0, undoLostSeen_ = 0;
    std::vector<LaunchQueue::AckDrop> ackDrops_;  // not judged yet
    // Sticky: the log may miss a launch that any later capture's first frame
    // depends on.
    bool acksLost_ = false;

    // The returns logged, by track, epoch and plan generation: one acked twice
    // is logged once.
    struct ReturnKey {
        model::Id track;
        std::uint64_t epoch = 0, generation = 0;
        bool operator==(const ReturnKey&) const = default;
    };
    std::vector<ReturnKey> returnKeys_;
    std::uint64_t returnsDuplicated_ = 0;
    // Under a playrate, a published plan without a track's clip, which its
    // executor adopts at `stream` of `epoch`: the song frame of its return,
    // worked out before the song passes it. An ack takes it only on the same
    // epoch and stream.
    struct ReturnPlace {
        model::Id track;
        std::uint64_t generation = 0, epoch = 0;
        std::int64_t stream = 0;
        LaunchPlaced placed;
    };
    std::vector<ReturnPlace> returnPlaces_;
    std::uint64_t returnsPlacedFor_ = UINT64_MAX;  // the plan generation last looked at
    // The latest song frame a return was guessed at, in its epoch: a capture
    // placed before it is not as heard.
    std::uint64_t returnGuessEpoch_ = UINT64_MAX;
    std::int64_t returnGuessSong_ = INT64_MIN;
};

}  // namespace supple::engine::detail
