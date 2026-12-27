// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The loop changed while it plays: in the epoch that runs where every executor
// can still take it, else in a new one
// (docs/specs/realtime.md#a-loop-changed-while-the-song-plays).
#include "playback/engine_impl.h"

#include <algorithm>
#include <cmath>

#include "playback/plan.h"
#include "playback/plan_streams.h"

namespace supple::engine {

// --- the executors -------------------------------------------------------------------------

void Engine::Impl::playLoop(ExecutorState& x, const LoopRange& loop,
                            std::uint64_t request) SUPPLE_RT {
    callback().loopC_ = loop;
    x.loopSeen_ = request;
    if (x.plan_)
        detail::askAgain(
            *x.plan_, &x == &exec_[std::size_t(Executor::Live)] ? NodeClass::Live : NodeClass::All);
}

void Engine::Impl::refuseLoop(Side side, std::uint64_t request) SUPPLE_RT {
    shared_.xport.loopRefused_[side].store(request, std::memory_order_release);
    notifyMain();
}

void Engine::Impl::noteWrap(ExecutorState& x, std::int64_t stream) SUPPLE_RT {
    x.wrappedAt_ = stream;
    callback().wrapLoop_ = callback().loopC_;
}

void Engine::Impl::takeLoop(ExecutorState& cx) SUPPLE_RT {
    const TransportSnapshot& t = callback().xport_;
    if (t.epoch != callback().rtEpoch_ || t.loopSeq == cx.loopSeen_) return;
    // Before it has played any of the epoch, nothing it did depends on a loop.
    const bool untouched =
        !cx.playing_ || shared_.played.rtStream_.load(std::memory_order_relaxed) == 0;
    const std::int64_t to = cx.pos_ + (cx.plan_ ? cx.plan_->loopReach : 0);
    if (untouched ||
        (!(cx.plan_ && (cx.plan_->rateEnabled || !cx.plan_->takesLoop(cx.pos_, false))) &&
         !callback().loopC_.endsWithin(cx.pos_, to) && !t.loop.endsWithin(cx.pos_, to))) {
        playLoop(cx, t.loop, t.loopSeq);
        return;
    }
    cx.loopSeen_ = t.loopSeq;
    refuseLoop(Side::Callback, t.loopSeq);
}

void Engine::Impl::takeLoopMoves() SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    const std::uint64_t e = callback().rtEpoch_;
    for (Shared::Transport::LoopMove move; shared_.xport.loopMoves_.peek(move);) {
        if (move.epoch > e) return;  // the renderer is ahead in the next epoch
        shared_.xport.loopMoves_.consume();
        if (move.epoch < e) continue;
        const bool own = lx.plan_ && lx.plan_->split && lx.ready_;
        const std::int64_t here = own ? lx.stream_ : playedStream(e);
        bool fits = !callback().loopLost_;
        if (fits && here > 0) {
            // It plays up to the renderer's frame under either loop alike. Past
            // it (all its nodes are its own, so it need not wait for the renderer)
            // only if it met no end since.
            const std::int64_t late = std::max<std::int64_t>(0, here - move.stream);
            const std::int64_t pos =
                own ? lx.pos_ : shared_.played.rtPos_.load(std::memory_order_relaxed);
            const std::int64_t to = pos + std::max<std::int64_t>(own ? lx.plan_->loopReach : 0, 1);
            fits = (late == 0 || lx.wrappedAt_ <= move.stream) &&
                   (!own || lx.plan_->takesLoop(lx.pos_, true)) &&
                   !callback().loopC_.endsWithin(pos - late, to) &&
                   !move.loop.endsWithin(pos - late, to);
        }
        if (fits) {
            playLoop(lx, move.loop, move.request);
        } else {
            callback().loopLost_ = true;
            refuseLoop(Side::Callback, move.request);
        }
    }
}

// --- the main thread -----------------------------------------------------------------------

LoopRange Engine::Impl::loopRange(double startSeconds, double endSeconds, bool on) const {
    return {time::samplesAt(std::max(0., startSeconds), start_.config_.sampleRate),
            time::samplesAt(std::max(0., endSeconds), start_.config_.sampleRate), on};
}

void Engine::Impl::setLoop(const LoopRange& loop) {
    if (loop == readLoop()) return;
    if (!moveLoop(loop)) relocateLoop(loop);
}

bool Engine::Impl::moveLoop(const LoopRange& loop) {
    const TransportSnapshot now = transportSnapshot();
    if (!now.want) {
        // Nothing plays and nothing is rendered ahead: the epoch simply begins
        // with this one, which the executors take as they are.
        if (shared_.rate.rateScheduling_.load(std::memory_order_acquire)) return false;
        launcher().capture().relocating();  // placed again under it at the play start
        publishTransport([&] {
            shared_.xport.loop_.ask(loop);
            shared_.xport.startLoop_.store(loop, shared_.xport.loop_.request.load());
        });
        return true;
    }
    const detail::Plan* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    // A playrate's timelines are prepared with their loop; a capture has one loop.
    if (!plan || shared_.rate.rateScheduling_.load(std::memory_order_acquire) ||
        launcher().capture().running())
        return false;
    const auto clock = launcher().placer().clock();
    if (!clock) return false;
    // How far an executor may have read by the time it takes it. One that has
    // got farther refuses it.
    const std::int64_t block = start_.config_.blockSize;
    const std::int64_t ahead = start_.options_.anticipative
                                   ? start_.aheadFrames_ + start_.options_.renderBlock + block
                                   : block;
    const std::int64_t to = clock->pos + ahead + plan->loopReach + 1;
    if (now.loop.endsWithin(clock->pos, to) || loop.endsWithin(clock->pos, to)) return false;
    if (!launcher().voidPastLoopEnds(*clock, now.loop, loop)) return false;
    // The song's count goes on from its position now: what the wraps up to here
    // took back is behind it for good.
    const auto heard = playback_.heardSong(clock->epoch);
    const std::int64_t count =
        heard ? static_cast<std::int64_t>(std::floor(heard->song)) - heard->stream + clock->stream
              : clock->pos;
    auto& moved = control().loopMoved_;
    if (moved.epoch != clock->epoch) moved = {.epoch = clock->epoch};
    moved.behind += count - clock->pos;
    moved.from = clock->pos;
    moved.loop = loop;
    launcher().songMovedBack(clock->epoch, count - clock->pos);
    publishTransport([&] { shared_.xport.loop_.ask(loop); });
    launcher().placeVoided();
    return true;
}

void Engine::Impl::relocateLoop(const LoopRange& loop) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control().latest_) {
        control().rateLoopTarget_ = loop;
        const auto ready = prepareSeek(transport().seconds);
        control().rateLoopTarget_.reset();
        if (!ready) {
            control().warnings_.push_back(ready.error().toString());
            notifyMain();
        }
        return;
    }
    launcher().relocateUnplaced();
    writeTransport([&] { shared_.xport.loop_.ask(loop); });
}

bool Engine::Impl::settleLoop() {
    auto& xport = shared_.xport;
    const std::uint64_t asked = xport.loop_.request.load(std::memory_order_relaxed);
    if (xport.startLoop_.request.load(std::memory_order_relaxed) == asked) return false;
    bool refused = false;  // each once: a relocation that fails is not tried for ever
    for (auto& side : xport.loopRefused_)
        refused |= side.load(std::memory_order_acquire) == asked && side.exchange(0) == asked;
    if (!refused) return false;
    relocateLoop(readLoop());
    return true;
}

}  // namespace supple::engine
