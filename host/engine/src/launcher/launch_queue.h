// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's exchange between the main thread and the executors
// (ADR-0097, launcher.md): the main thread (LaunchControl) publishes
// slots, the executors apply them to their plan's nodes and acknowledge them,
// and where each epoch's hearing ended decides what is taken back.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "launcher/launch_retime.h"
#include "playback/executors.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/rt.h"
#include "supple/base/spsc.h"
#include "supple/engine/launch.h"
#include "supple/model/objects.h"

namespace supple::engine {
struct EngineTestAccess;
}

namespace supple::engine::detail {
struct LaunchUndo;
struct NotesFeed;
struct Node;
struct Plan;

// One launch of one track. `state` is generation << 3 | status, so an
// executor's compare-and-swap fails if the main thread rewrote the slot
// meanwhile (a seqlock); the fields are relaxed atomics for the same reason.
//
// A launch has several targets: its track's channel and every rack Notes feed
// whose source is that track, each switched at the target stream plus its own
// node's timeline shift, by whichever executor runs that node. Whether it is
// taken is decided once for all of them, and for the slots of all the tracks
// that are launched together (LaunchQueue::decide):
// - kPending: published. An executor that reaches one of its frames (or is past
//   one) refuses the launch if it is undecided, and marks the slot kMissed; the
//   main thread places it again. One that finds it taken commits the slot
//   itself.
// - kCommitted: taken, for the main thread found, after publishing, every
//   executor's horizon at or before the target (LaunchQueue::horizon), so each
//   will read the slot before it passes its frames.
// - kApplied: the first target switched (compare-and-swap from kCommitted,
//   against kVoided). Every other target follows at its frame, or, if its
//   executor relocated first, at its next block. `done` gathers the executor
//   classes finished with it; the slot is free once `done` covers `required`.
// - kVoided: committed, but its epoch ended before any target switched; placed
//   again, as kMissed.
struct LaunchSlot {
    enum : std::uint64_t {
        kFree = 0,
        kPending = 1,
        kApplied = 2,
        kMissed = 3,
        kCommitted = 4,
        kVoided = 5
    };
    static constexpr std::uint64_t kStatusMask = 7;
    static constexpr std::uint64_t status(std::uint64_t state) { return state & kStatusMask; }
    static constexpr std::uint64_t with(std::uint64_t state, std::uint64_t s) {
        return (state & ~kStatusMask) | s;
    }
    static constexpr std::uint64_t next(std::uint64_t state, std::uint64_t s) {
        return ((state >> 3) + 1) << 3 | s;
    }
    static constexpr std::uint64_t generation(std::uint64_t state) { return state >> 3; }
    // Published and not switched yet: LaunchQueue::queued() counts it.
    static constexpr bool undecided(std::uint64_t state) {
        return status(state) == kPending || status(state) == kCommitted;
    }
    // Waiting to switch, or to be placed again.
    static constexpr bool waiting(std::uint64_t state) {
        return undecided(state) || status(state) == kMissed || status(state) == kVoided;
    }

    std::atomic<std::uint64_t> state{0};
    std::atomic<std::uint64_t> track{0}, clip{0}, epoch{0};
    std::atomic<std::uint64_t> scene{0};   // a scene launch's scene id number; 0: none
    std::atomic<std::uint64_t> launch{0};  // its launch's number (LaunchQueue::openLaunch)
    std::atomic<std::uint8_t> action{0};
    AtomicExecutorMask done, required;
    std::atomic<std::int64_t> target{0}, anchorSample{0}, songFrame{0};
    std::atomic<double> anchorBeat{0};
    std::atomic<std::size_t> retimes{0};  // LaunchTempo's, with `epoch`
    std::atomic<double> shift{0};
    // Its switch frame as heard (target plus the channel's shift), set once by
    // the first executor to apply it (INT64_MIN until then): the one key every
    // executor records and the main thread judges.
    std::atomic<std::int64_t> key{INT64_MIN};
    // `key` is the switch's own: an early half sets it from its plan's shift,
    // the first switch sets it again from the shift it switches with, and a
    // later switch of the other executor that finds another shift marks the
    // capture.
    std::atomic<bool> keyAtSwitch{false};
    // Its verdict, written once by the callback as it leaves the slot's epoch
    // (an epoch it skipped: unheard). The executors' take-backs read it.
    enum : std::uint8_t { kNoVerdict = 0, kHeard = 1, kUnheard = 2 };
    std::atomic<std::uint8_t> verdict{kNoVerdict};
    // The executors that have left its epoch and taken back by its verdict: it
    // is voided and placed again only after all of them.
    AtomicExecutorMask left;
    // Placed while stopped, for the play start: never missed there; a path that
    // misses it anyway is counted and marks the capture.
    std::atomic<bool> playStart{false};
    // Applied in an epoch a relocation ended, before it was known heard: where
    // it is placed again in the epoch that relocation began (againEpoch;
    // UINT64_MAX: none), worked out by the main thread as it relocated, with
    // the clock of that epoch's start (the frame the callback's executor lands
    // it on). The renderer holds before it until the launch is placed again.
    std::atomic<std::uint64_t> againEpoch{UINT64_MAX};
    std::atomic<std::int64_t> againAt{0};

    // Main thread only.
    // The tracks launched together, by the number of their first launch: those
    // that are placed again are placed at one frame.
    std::uint64_t together = 0;
    std::optional<std::uint64_t> version;  // LaunchLogEntry::version
    LaunchRequest request;                 // what to place again after a miss or a new epoch
    LaunchPlaced again;                    // the placement againAt is the stream of
    // Taken back at a relocation that keeps the song going (a seek while
    // playing, a loop change, a recovery seek) while applied ahead and not
    // heard: whether a frame was worked out for it, and the boundary it was
    // queued for (LaunchControl::placedLater).
    enum class Again : std::int8_t { None, Frame, NoFrame };
    Again againWhy = Again::None;
    // Not to be placed again any more: nothing holds for it.
    void cancelAgain() {
        againEpoch.store(UINT64_MAX, std::memory_order_release);
        againWhy = Again::None;
    }
    std::int64_t queuedAnchor = 0;
    // How far the song's running count moved back since it was placed
    // (LaunchControl::songMovedBack): the executors go on acknowledging it by
    // `songFrame`.
    std::int64_t songBehind = 0;
    std::int64_t song() const { return songFrame.load(std::memory_order_relaxed) - songBehind; }
    model::LaunchQuantize quantize = model::LaunchQuantize::Bar;
    // The order its launch was made in (placed again, it keeps it), against
    // the track's newest.
    std::uint64_t order = 0;
};

// An executor's word that it switched a launch, or (`returned`) that a track
// went back to the arrangement as it adopted plan `generation` without the
// track's clip, at `stream`: the main thread works out the song frame.
struct LaunchAck {
    std::uint64_t track = 0, clip = 0, epoch = 0, scene = 0;
    std::uint8_t action = 0;
    std::int64_t stream = 0, anchorSample = 0, songFrame = 0;
    std::int64_t key = 0;  // its switch frame as heard (LaunchSlot::key)
    int slot = -1;         // the slot it applied (none: a return)
    std::uint64_t slotGeneration = 0;
    double anchorBeat = 0;
    LaunchTempo tempo;
    bool returned = false;
    std::uint64_t generation = 0;
};

// What the exchange could not do exactly, counted by the threads that met it;
// the main thread warns, and marks captures.
struct LaunchFaults {
    std::atomic<std::uint64_t> acksDropped{0};     // a full ring lost a launch's ack
    std::atomic<std::uint64_t> returnsDropped{0};  // or a return's: the main thread guesses it
    // A dropped ack a full ring could not even note for judging.
    std::atomic<std::uint64_t> dropsUnknown{0};
    // A verdict came late or had to be taken as unheard (a renderer that went
    // on before the callback left the epoch, an end reused before it was read):
    // a capture over it is not as heard.
    mutable std::atomic<std::uint64_t> unsettled{0};
    std::atomic<std::uint64_t> undoLost{0};        // a take-back needed a record already dropped
    std::atomic<std::uint64_t> againOutlasted{0};  // the renderer gave up holding for a launch

    // Unreachable as far as known (the renderer holds before a launch it has
    // not switched, and the callback plays only what it rendered): a path that
    // gets there is counted and marks the capture.
    // A launch placed at a play start and missed all the same: its publication
    // found a horizon past it, or an executor passed it undecided or committed.
    enum class PlayStartMiss : std::uint8_t { Publishing, PassedPending, PassedCommitted };
    std::array<std::atomic<std::uint64_t>, 3> playStartMissed{};
    // A launch of the renderer's epoch that the callback applied first, and the
    // renderer passed while its leave was pending: switched late.
    std::atomic<std::uint64_t> passedPending{0};
};

class LaunchQueue {
  public:
    static constexpr std::size_t kSlots = 256;
    using Slots = std::array<LaunchSlot, kSlots>;

    // Main thread before the executors run; the wake outlives them.
    void setMainThreadWake(MainThreadWake* wake) { wake_ = wake; }

    // --- Executors ---
    // Applies the launches due at `stream` to the nodes of `cls` in `p`, marks
    // those already past as missed, and returns the frames until the next one
    // (at most `k`). 0: the renderer must hold (heldByLeave), for a launch that
    // was published since it looked.
    std::uint32_t switchesAt(Plan& p, NodeClass cls, std::uint64_t epoch, std::int64_t stream,
                             std::uint32_t k, Side side) SUPPLE_RT;
    // An executor of `cls` that has just adopted `p`, before it plays the frame `stream` of
    // `epoch`: each Notes feed of its that an edit brought to another track (NotesFeed::joins)
    // takes over what plays there, with the notes that are held. `wrappedAt`: where the song's last
    // loop pass began in that epoch.
    void joinFeeds(Plan& p, NodeClass cls, std::uint64_t epoch, std::int64_t stream,
                   std::int64_t wrappedAt, Side side) SUPPLE_RT;
    // An executor (`mine`) leaving epoch `left` for `entered`, heard up to
    // `end`: what it applied there and the listener did not hear is taken back,
    // while stopped too, so the main thread can place it again. With `judge`
    // (the callback, which plays the frames) it first writes the verdict of
    // every slot of `left`, by `end`, and as unheard of the epochs it skipped.
    // `p`: its plan, if any.
    void leave(ExecutorMask mine, NodeClass cls, Plan* p, std::uint64_t left, std::uint64_t entered,
               std::int64_t end, bool judge) SUPPLE_RT;
    // Where `epoch`'s hearing ended: the frames [0, end) of it reached the
    // device. Absent while the callback is still in it, or once its entry was
    // reused (kHeardEnds epochs on). Any thread.
    std::optional<std::int64_t> heardEnd(std::uint64_t epoch) const SUPPLE_RT;
    // The callback, in `entered`, taking over the live nodes of `p`, which the renderer handed on
    // in an epoch that has been left since: what it had switched there and the listener did not
    // hear is taken back, as the renderer does with the nodes it keeps.
    void takeBackJoined(Plan& p, std::uint64_t entered) SUPPLE_RT;
    std::uint64_t entered() const SUPPLE_RT {  // the newest epoch the callback entered
        return entered_.load(std::memory_order_acquire);
    }

    // The renderer leaving `left` before the callback had: its hearing's end is
    // not known, so its leave stays pending until it is. `undos`: it rendered
    // applied launches of its own there, so what it renders until then is not
    // as heard.
    void leavePending(std::uint64_t left, bool undos) SUPPLE_RT;
    // The renderer relocating again with a leave pending: that one still
    // settles first, and nothing of `left` applied.
    void leaveAgain(std::uint64_t left, std::uint64_t entered) SUPPLE_RT;
    bool pending() const SUPPLE_RT { return pendingLeave_ != UINT64_MAX; }
    // Whether the renderer holds before rendering [stream, end) of `epoch`: its
    // leave is pending and a launch of the epoch it has not switched has a
    // frame there. It waits for the callback's next cycle, which records the
    // end it needs and wakes it.
    bool heldByLeave(Plan& p, std::uint64_t epoch, std::int64_t stream, std::int64_t end) SUPPLE_RT;
    // Whether a launch waiting to be placed again in `epoch` (againAt) has its
    // first frame on the renderer's targets before `end`; with `giveUp`, such
    // launches are given up instead: placed later by the usual rule, counted.
    bool heldForAgain(Plan& p, std::uint64_t epoch, std::int64_t end, bool giveUp) SUPPLE_RT;

    // Returns to the arrangement (LaunchAck::returned). The executor adopting
    // `next`: one ack per node of `cls` that lost its clip (ReadsOn::returned), at `stream`
    // of `epoch`, and one per node it ran in `previous` with something launched
    // that `next` lacks: a track that is removed is on the arrangement should
    // it come back.
    void ackReturns(const Plan* previous, const Plan& next, NodeClass cls, Side side,
                    std::uint64_t epoch, std::int64_t stream) SUPPLE_RT;
    // The callback adopting `next` from `old`, its own previous plan (the
    // anticipative executor's handoff): a node that changed class without a
    // carry (while stopped, or a late handoff) restarts on the arrangement; one
    // whose state before was not the arrangement is acked as a return. By the
    // node's class in `old`: one live there is the callback's own, which its
    // adoption carries on, so only `next` rendering it is a move. One rendered
    // there is the renderer's, judged in its chain: `skipped` is the last
    // handoff skipped since (null: none), whose live nodes were acked at that
    // skip; else a join is a move unless the renderer carried it (`carried`).
    void ackClassMoves(const Plan& old, const Plan* skipped, const Plan& next, bool carried,
                       std::uint64_t epoch, std::int64_t stream) SUPPLE_RT;
    // The callback, running `live`'s live region, skipping `skipped` (an
    // old-epoch rate plan, never adopted) after `base`, the last one it skipped
    // since its adoption: a node rendered before that it would run live for the
    // first time is acked there whatever the renderer carried (nobody plays a
    // skipped plan's live region), and marked (Node::skipLive) so that nothing
    // more is acked for it.
    void ackSkipped(const Plan* live, const Plan* base, Plan& skipped) SUPPLE_RT;

    // --- Main thread ---
    Slots& slots() { return *slots_; }
    const Slots& slots() const { return *slots_; }
    // How far each executor may have read: the epoch and the stream its current
    // block may reach, stored before it reads the queue (sequentially
    // consistent, against the main thread's publish then read).
    struct Horizon {
        std::uint64_t epoch = 0;
        std::int64_t end = 0;
    };
    // `end` belongs to `epoch` if that is the newest there is: the epoch is
    // read first, and an executor stores it after an end of its own.
    Horizon horizon(Side s) const {
        const std::uint64_t epoch = horizon_[s].epoch.load();
        return {epoch, horizon_[s].end.load()};
    }
    // Slots the executors still act on (pending, committed, or applied and not
    // yet done): they skip the queue at 0.
    std::uint32_t queued() const { return queued_.load(); }
    // One decision for all the slots of a launch, so that its tracks start
    // together whatever happens between committing one and the next. The main
    // thread opens it before the first of them is pending, and has moved each of
    // them on from kPending before it opens another. In between, whoever is first
    // closes it: the main thread takes the launch once it found it in time, or an
    // executor refuses it at a frame of one of its slots.
    // - Refused first: the main thread learns it here, and no slot is ever
    //   committed.
    // - Taken first: an executor at a frame of a slot not committed yet learns it
    //   here, and commits the slot as the main thread would.
    // - An executor that held a slot so long that another launch is open closes
    //   nothing. That slot has moved on, so its compare-and-swap fails and says to
    //   what. (Had it been written anew meanwhile and the number read is the open
    //   launch's, that one is refused without need, and placed again whole.)
    std::uint64_t openLaunch() {
        decision_.store(++launches_ << 2 | kOpen);
        return launches_;
    }
    // Closes `launch`'s decision unless it is closed; whether it is taken.
    bool decide(std::uint64_t launch, bool take) SUPPLE_RT {
        std::uint64_t was = launch << 2 | kOpen;
        if (decision_.compare_exchange_strong(was, launch << 2 | (take ? kTaken : kRefused)))
            return take;
        return was == (launch << 2 | kTaken);
    }
    void addQueued() { queued_.fetch_add(1); }
    void dropQueued() { queued_.fetch_sub(1); }
    bool popAck(Side side, LaunchAck& out) { return acks_[side]->pop(out); }
    // A launch ack a full ring dropped: its epoch and switch frame, so that it
    // counts as unlogged only once the switch is known to have been heard.
    struct AckDrop {
        std::uint64_t epoch = 0;
        std::int64_t frame = 0;
    };
    bool popAckDrop(Side side, AckDrop& out) { return ackDrops_[side]->pop(out); }
    // Whether a capture begun at `stream` of `epoch` begins over frames the
    // renderer rendered after a late leave, before it settled, which may still
    // hold an unheard switch.
    bool overLateSpan(std::uint64_t epoch, std::int64_t stream) const {
        return epoch == lateEpoch_.load(std::memory_order_acquire) &&
               stream < lateEnd_.load(std::memory_order_acquire);
    }
    void playStartMissed(LaunchFaults::PlayStartMiss path) SUPPLE_RT;

    LaunchFaults faults;

    // Test hooks the executors read.
    struct TestHooks {
        std::atomic<bool> dropRendererAcks{false};  // as by a full ring
        // The renderer's leave of an epoch acts as when its wait for the
        // callback timed out, without a clock.
        std::atomic<bool> rendererLeavesLate{false};
        // The renderer's leave is pending: the test driver runs meanwhile.
        std::atomic<bool> leavePending{false};
        // Called by an executor, if set.
        struct Hook {
            std::atomic<void (*)(void*)> call{nullptr};
            void* context = nullptr;
            void operator()() const SUPPLE_RT {
                if (const auto run = call.load(std::memory_order_acquire)) run(context);
            }
        };
        Hook pendingMet;   // it read a launch as undecided at its frame, and marks it missed next
        Hook epochStored;  // its horizon has gone to a new epoch, and not yet past its first block
    };
    TestHooks testHooks;

  private:
    friend struct ::supple::engine::EngineTestAccess;
    static constexpr std::size_t kHeardEnds = 64, kAcks = 1024, kAckDrops = 64;
    struct HeardEnd {
        std::atomic<std::uint64_t> epoch{UINT64_MAX};
        std::atomic<std::int64_t> end{0};
    };
    // An executor's last look at the queue, so that once relocated it knows
    // which of its targets of an applied launch it switched before leaving the
    // epoch.
    struct LastPass {
        std::uint64_t epoch = 0;
        std::int64_t stream = 0;
        bool valid = false;
    };
    struct SlotView;
    struct Pass;
    void notifyMain() SUPPLE_RT {
        if (wake_) wake_->notify();
    }
    int indexOf(const LaunchSlot& s) const SUPPLE_RT {
        return static_cast<int>(&s - slots_->data());
    }
    void unsettle() SUPPLE_RT;  // counted, and the main thread told
    void passedPending() SUPPLE_RT;

    // What `x` does about one slot at its frame; returns the next frame at
    // which the launch concerns it (INT64_MAX: none).
    std::int64_t actOn(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT;
    // A launch applied in an epoch before `x`'s: its targets `x` had not
    // switched there.
    void switchInherited(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT;
    // Its early halves due at `x`'s frame (prelaunch, prewarm).
    void reachEarly(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT;
    // The first launch of its track that feed `feed` of `n` has missed, being new there.
    LaunchSlot* missedBy(const Node& n, const NotesFeed& feed, const Pass& x) SUPPLE_RT;
    // Switches `x`'s targets whose frame `when` accepts, and acknowledges it.
    // `relocated`: they play by their phase from here.
    template <class When>
    void switchTargets(LaunchSlot& slot, const SlotView& v, const Pass& x, bool relocated,
                       When&& when) SUPPLE_RT;
    void settleKey(LaunchSlot& slot, std::int64_t atSwitch) SUPPLE_RT;
    LaunchUndo* noteUndo(const LaunchSlot& slot, Node& n, int feed, std::int64_t key,
                         const Pass& x) SUPPLE_RT;
    void pushAck(Side side, const LaunchAck& ack) SUPPLE_RT;
    // An executor (`mine`) is finished with an applied slot.
    void done(LaunchSlot& slot, ExecutorMask mine) SUPPLE_RT;

    // The pending leave, settled once the callback's end for it is known. False
    // while it is not. `epoch`: the one the renderer renders, at `stream`.
    bool settleLeave(Plan& p, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT;
    // A launch of `epoch` that the renderer has not switched has a frame on a
    // target of its own before `end`.
    bool unswitchedBefore(Plan& p, std::uint64_t epoch, std::int64_t end) const SUPPLE_RT;
    // The renderer renders in `epoch` all the same.
    void renderPending(std::uint64_t epoch) SUPPLE_RT;
    void noteHeardEnd(std::uint64_t left, std::uint64_t entered, std::int64_t end) SUPPLE_RT;
    // By its verdict once written, else its key against `end`.
    bool slotHeard(const LaunchSlot& s, const Plan* plan, std::int64_t end) const SUPPLE_RT;
    void leaveSlots(ExecutorMask mine, const Plan* plan, std::uint64_t left, std::int64_t end,
                    bool judge = false, std::uint64_t entered = 0) SUPPLE_RT;
    void takeBackNodes(Plan& p, NodeClass cls, std::uint64_t epoch, std::int64_t end) SUPPLE_RT;
    void takeBackNode(Plan& p, Node& n, std::uint64_t epoch, std::int64_t end) SUPPLE_RT;
    // The applied slots of the epochs [left, entered) are left by `mine`.
    void markLeft(ExecutorMask mine, std::uint64_t left, std::uint64_t entered) SUPPLE_RT;
    void ackReturn(Side side, const Node& n, std::uint64_t epoch, std::int64_t stream,
                   std::uint64_t generation) SUPPLE_RT;

    std::unique_ptr<Slots> slots_ = std::make_unique<Slots>();
    std::atomic<std::uint32_t> queued_{0};
    enum : std::uint64_t { kOpen = 0, kTaken = 1, kRefused = 2 };
    std::atomic<std::uint64_t> decision_{kRefused};  // a launch's number << 2 | one of these
    std::uint64_t launches_ = 0;                     // the main thread's: the number given last
    struct StoredHorizon {
        std::atomic<std::uint64_t> epoch{0};
        std::atomic<std::int64_t> end{0};
    };
    PerSide<StoredHorizon> horizon_{};
    PerSide<std::unique_ptr<SpscRing<LaunchAck, kAcks>>> acks_{
        {std::make_unique<SpscRing<LaunchAck, kAcks>>(),
         std::make_unique<SpscRing<LaunchAck, kAcks>>()}};
    PerSide<std::unique_ptr<SpscRing<AckDrop, kAckDrops>>> ackDrops_{
        {std::make_unique<SpscRing<AckDrop, kAckDrops>>(),
         std::make_unique<SpscRing<AckDrop, kAckDrops>>()}};
    // Where each epoch's hearing ended, by epoch number modulo the size,
    // written by the callback as it leaves the epoch (one it skipped: 0).
    std::array<HeardEnd, kHeardEnds> heardEnds_{};
    std::atomic<std::uint64_t> entered_{0};
    PerSide<LastPass> last_{};  // each side's own
    // The renderer's: the epoch whose leave is pending (UINT64_MAX: none), and
    // whether it left switches of its own behind there.
    std::uint64_t pendingLeave_ = UINT64_MAX;
    bool pendingUndos_ = false;
    // The renderer's span after a late leave, until its settle: the epoch it
    // went on in and the stream where it settled (INT64_MAX until then, and for
    // good when that epoch ended first).
    std::atomic<std::uint64_t> lateEpoch_{UINT64_MAX};
    std::atomic<std::int64_t> lateEnd_{INT64_MAX};
    MainThreadWake* wake_ = nullptr;
};

// The switch frame of `track`'s launches in `plan` is its target plus this,
// the channel's shift.
std::int64_t launchShift(const Plan* plan, model::Id track) SUPPLE_RT;
// A slot's key, or, before any executor set it, its target plus the channel's
// shift in `plan`.
std::int64_t slotKey(const LaunchSlot& s, const Plan* plan) SUPPLE_RT;

}  // namespace supple::engine::detail
