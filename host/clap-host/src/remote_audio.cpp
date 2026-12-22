// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio thread's side of a plug-in in a bridge: commands and blocks through shared memory,
// and what happens to a block whose answer does not come in time (ADR-0081).
#include <algorithm>
#include <chrono>
#include <cstring>

#include "bridge_timing.h"
#include "remote_instance.h"
#include "supple/base/rt.h"
#include "supple/host/bridge.h"

namespace supple::host {

using namespace bridge;

bool RemoteInstance::answered(std::uint32_t req, Cmd cmd) SUPPLE_RT {
    spun_ = true;
    for (int spin = 0; spin < 4000; ++spin)
        if (hdr_->done.load(std::memory_order_acquire) == req) return true;
    spun_ = false;
    if (const std::int64_t live = currentLiveBridgeDeadline()) {
        // The callback's wait (ADR-0081): timed waits on the done word up to
        // the cycle's deadline, and nothing else. Only the wait itself is
        // sanctioned, so RealtimeSanitizer checks the rest of this path.
        // While it blocks, its pool's idle helpers park (ADR-0085).
        const LiveBridgeBlocked blocked;
        for (;;) {
            const std::uint32_t seen = hdr_->done.load(std::memory_order_acquire);
            if (seen == req) return true;
            const std::int64_t left = live - steadyNanoseconds();
            if (left <= 0) return false;
            rt::ScopedSanctionedSyscall wait;
#if defined(__linux__)
            futexWaitNs(hdr_->done, seen, left);
#else
            events_.waitNs(hdr_->done, seen, left, true);
#endif
        }
    }
    // Off the callback (ADR-0013): waits with a failure deadline, checking
    // the bridge is alive and killing a hung one, all sanctioned there.
    rt::ScopedSanctionedSyscall background;
    // Lifecycle commands may page in a plugin's code; a block must not stall
    // the renderer long, but a loaded machine must not get a healthy plugin
    // killed either.
    const int own = callDeadlineMs_.load(std::memory_order_relaxed);
    const int deadlineMs = own > 0 ? own : bridgeDeadlineMs();
    int limitMs = cmd == Cmd::Process ? deadlineMs : lifecycleDeadlineMs(deadlineMs);
    // A start posted under a live deadline has been running since then
    // (ADR-0101): only the rest of its lifecycle deadline is left.
    if (cmd == Cmd::StartProcessing && startAskedNs_)
        limitMs = lifecycleLeftMs(limitMs, steadyNanoseconds() - startAskedNs_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(limitMs);
    for (;;) {
        const std::uint32_t seen = hdr_->done.load(std::memory_order_acquire);
        if (seen == req) return true;
#if defined(__linux__)
        futexWait(hdr_->done, seen, 10);
#else
        events_.wait(hdr_->done, seen, 10, true);
#endif
        if (hdr_->done.load(std::memory_order_acquire) == req) return true;
        // Abandoned (or failed by any other thread): nothing waits for it.
        if (process_->failed()) return false;
        if (!process_->alive()) {
            process_->fail(-1);  // the signal is read when the main thread reaps it
            return false;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            process_->fail(BridgeProcess::kHung);
            process_->killBridge();
            return false;
        }
    }
}

void RemoteInstance::late() SUPPLE_RT {
    gLateCalls.fetch_add(1, std::memory_order_relaxed);
    const std::int64_t now = steadyNanoseconds();
    if (!lateSince_)
        lateSince_ = now;
    else if (now - lateSince_ >= lateFailNs_)  // 50 ms (ADR-0081)
        process_->fail(BridgeProcess::kHung);  // main kills it when it reaps (ADR-0081)
}

namespace {
// Lifecycle commands kept while a late request is outstanding, sent in this
// order: a reset before a stop, as the engine asks for them, and a flush
// last, since it runs only while not processing.
constexpr std::uint8_t kKeepReset = 1, kKeepStop = 2, kKeepFlush = 4;
std::uint8_t keepBit(Cmd cmd) SUPPLE_RT {
    return cmd == Cmd::Reset            ? kKeepReset
           : cmd == Cmd::StopProcessing ? kKeepStop
           : cmd == Cmd::Flush          ? kKeepFlush
                                        : 0;
}
// Only global parameters survive a reset. A per-note amount belongs
// to the strike that created its voice.
bool isParam(const Event& e) SUPPLE_RT {
    return e.kind == Event::Kind::Param || (e.kind == Event::Kind::ParamMod && e.noteId == -1);
}
// The same parameter of the same voice (CLAP's wildcards included as such).
bool sameTarget(const Event& a, const Event& b) SUPPLE_RT {
    return a.kind == b.kind && a.paramId == b.paramId && a.port == b.port &&
           a.channel == b.channel && a.key == b.key && a.noteId == b.noteId;
}
// A value that only its latest matters for: a parameter, a modulation
// amount or a note expression. Everything else is a note event or MIDI.
bool isValue(const Event& e) SUPPLE_RT {
    return e.kind == Event::Kind::Param || e.kind == Event::Kind::ParamMod ||
           e.kind == Event::Kind::NoteExpression;
}
// A value addressed to voices rather than to the whole parameter.
bool isVoiceValue(const Event& e) SUPPLE_RT {
    return (e.kind == Event::Kind::ParamMod && e.noteId >= 0) ||
           e.kind == Event::Kind::NoteExpression;
}
bool fieldMatches(std::int32_t a, std::int32_t b) SUPPLE_RT { return a < 0 || b < 0 || a == b; }
// Whether event `n` may start, end or retrigger a voice value `v` reaches
// (or, for a global `v`, any voice): a later value of `v`'s target must not
// take the place of one before `n`. A MIDI note is a boundary for every
// target; other MIDI, such as a controller, is for none.
bool isBoundary(const Event& n, const Event& v) SUPPLE_RT {
    if (isValue(n)) return false;
    if (n.kind == Event::Kind::Midi) {
        const std::uint8_t status = n.midi[0] & 0xF0;
        return status == 0x80 || status == 0x90;
    }
    if (!isVoiceValue(v)) return true;
    if (n.noteId >= 0 && v.noteId >= 0) return n.noteId == v.noteId;
    if (v.kind == Event::Kind::ParamMod) return true;  // its address is the id alone
    return fieldMatches(n.port, v.port) && fieldMatches(n.channel, v.channel) &&
           fieldMatches(n.key, v.key);
}
// While carried, a strike's own amounts and expressions are marked by their
// time (any other carried event's is 0): they set up the voice at its
// note-on, so a later value never takes their place. The mark is cleared
// when they are sent.
constexpr std::uint32_t kStruck = 1;

// Puts `e` in the place of its target's last value in `carried`, unless a
// note boundary for it, or that value's strike, comes between. False:
// it was not taken.
bool coalesce(Event* carried, std::uint32_t count, const Event& e) SUPPLE_RT {
    if (!isValue(e)) return false;
    for (std::uint32_t j = count; j-- > 0;) {
        Event& c = carried[j];
        if (sameTarget(c, e)) {
            if (c.time == kStruck) return false;  // a strike's own: the value follows it
            c = e;
            c.time = 0;
            return true;
        }
        if (isBoundary(c, e)) return false;
    }
    return false;
}

// Drops up to `needed` of the oldest voice values in `carried` that are no
// strike's own, to make room for notes.
void yieldVoiceValues(Event* carried, std::uint32_t& count, std::uint32_t needed) SUPPLE_RT {
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const Event& c = carried[i];
        if (needed && isVoiceValue(c) && c.time != kStruck) {
            --needed;
            continue;
        }
        carried[kept++] = c;
    }
    count = kept;
}

void dropEndedVoiceValues(Event* carried, std::uint32_t& count,
                          std::span<const Event> events) SUPPLE_RT {
    // Values left for the block after `events`: a voice's must not cross a
    // note boundary for it there, so it is dropped (that voice's later
    // values are the plug-in's own). Global ones go on, as before.
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        bool ended = false;
        if (isVoiceValue(carried[i]))
            for (std::size_t j = 0; j < events.size() && !ended; ++j)
                ended = isBoundary(events[j], carried[i]);
        if (!ended) carried[kept++] = carried[i];
    }
    count = kept;
}
}  // namespace

bool RemoteInstance::settle() SUPPLE_RT {
    if (pending_) {
        TimingCounters& timing = gTiming[currentLiveBridgeDeadline() ? 1 : 0];
        const std::int64_t from = steadyNanoseconds();
        const bool ok = answered(outstanding_, startAskedNs_ ? Cmd::StartProcessing : Cmd::Process);
        timing.settles.fetch_add(1, std::memory_order_relaxed);
        add(timing.waitMax, timing.waitSum, steadyNanoseconds() - from);
        if (!ok) {
            if (currentLiveBridgeDeadline()) {
                timing.lateSettles.fetch_add(1, std::memory_order_relaxed);
                late();
            }
            return false;
        }
        pending_ = false;  // that late request's output is not used
        startAskedNs_ = 0;
    }
    while (lifecycle_) {
        const Cmd cmd = lifecycle_ & kKeepReset  ? Cmd::Reset
                        : lifecycle_ & kKeepStop ? Cmd::StopProcessing
                                                 : Cmd::Flush;
        lifecycle_ = static_cast<std::uint8_t>(lifecycle_ & ~keepBit(cmd));
        if (post(cmd) != Sent::Answered) return false;
    }
    return true;
}

void RemoteInstance::lifecycle(Cmd cmd) SUPPLE_RT {
    if (cmd == Cmd::Reset) dropCarriedNotes();  // they came before it
    if (cmd == Cmd::StopProcessing) startUnanswered_ = false;
    if (!hdr_ || process_->failed()) return;
    // Behind a start still unanswered, in the callback: kept, not waited for
    // (ADR-0101); sent once the start's answer is seen.
    if (pending_ && startAskedNs_ && currentLiveBridgeDeadline()) {
        lifecycle_ = static_cast<std::uint8_t>(lifecycle_ | keepBit(cmd));
        return;
    }
    if (settle()) {
        (void)post(cmd);  // answered, or outstanding: either way the bridge has it
        return;
    }
    if (!process_->failed()) lifecycle_ = static_cast<std::uint8_t>(lifecycle_ | keepBit(cmd));
}

void RemoteInstance::dropCarriedNotes() SUPPLE_RT {
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; i < carriedCount_; ++i)
        if (isParam(carried_[i])) carried_[kept++] = carried_[i];
    carriedCount_ = kept;
}

void RemoteInstance::overflow() SUPPLE_RT {
    // Notes and MIDI cannot be merged, so if any is carried they all go and
    // a reset follows; it ends every voice, so their values go too. Values
    // alone are kept, the latest of each target: with no note between them
    // none crosses a note boundary, and no reset is needed.
    bool notes = false;
    for (std::uint32_t i = 0; i < carriedCount_ && !notes; ++i) notes = !isValue(carried_[i]);
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; i < carriedCount_; ++i) {
        if (notes ? !isParam(carried_[i]) : !isValue(carried_[i])) continue;
        bool later = false;
        for (std::uint32_t j = i + 1; j < carriedCount_ && !later; ++j)
            later = sameTarget(carried_[i], carried_[j]);
        if (!later) carried_[kept++] = carried_[i];
    }
    carriedCount_ = kept;
    // A dropped note's end may be among what was dropped: a reset, sent
    // before the next block, means none can hang.
    if (notes) lifecycle_ = static_cast<std::uint8_t>(lifecycle_ | kKeepReset);
}

void RemoteInstance::carry(std::span<const Event> events) SUPPLE_RT {
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& e = events[i];
        // Reserve the complete strike before storing its note-on. Otherwise
        // overflow in the middle could discard the note but keep its tail
        // of per-voice amounts in the next group.
        std::size_t end = i + 1;
        if (e.kind == Event::Kind::NoteOn && e.noteId >= 0) {
            while (end < events.size() &&
                   (events[end].kind == Event::Kind::ParamMod ||
                    events[end].kind == Event::Kind::NoteExpression) &&
                   events[end].noteId == e.noteId && events[end].time == e.time)
                ++end;
        }
        const auto size = static_cast<std::uint32_t>(end - i);
        // A later value takes the place of its target's last carried one
        // unless a note boundary for it, or its strike, lies between: a
        // stream of expressions and amounts carries its latest value only.
        if (size == 1 && coalesce(carried_.get(), carriedCount_, e)) continue;
        // Room for notes before resetting: a voice's values give way first.
        // Its next value restores one; a lost note end would hang.
        if (size > kMaxCarried - carriedCount_ && !isVoiceValue(e))
            yieldVoiceValues(carried_.get(), carriedCount_, size - (kMaxCarried - carriedCount_));
        // Still too much: unless only values are carried, notes go behind a
        // reset. A voice's value never forces one; it is lost when no room.
        if (size > kMaxCarried - carriedCount_ && !isVoiceValue(e)) overflow();
        if (size > kMaxCarried - carriedCount_) {
            // A strike lost whole behind its reset (never split), or a value
            // for a target with no room.
            if (size > 1) lifecycle_ = static_cast<std::uint8_t>(lifecycle_ | kKeepReset);
            // overflow() kept each target's latest: a later value of one
            // still takes its place.
            else if (!coalesce(carried_.get(), carriedCount_, e) && !isValue(e))
                lifecycle_ = static_cast<std::uint8_t>(lifecycle_ | kKeepReset);
            i = end - 1;
            continue;
        }
        for (std::size_t k = i; k < end; ++k) {
            Event& kept = carried_[carriedCount_++];
            kept = events[k];
            kept.time = k > i ? kStruck : 0;
        }
        i = end - 1;
    }
}

void RemoteInstance::supersede(std::span<const Event> events) SUPPLE_RT {
    // Only values are carried here (overflow() ran), so no strike's own.
    // One that `events` sets again gives way whatever comes between: left
    // for the next block, it would undo that later value.
    std::uint32_t kept = 0;
    for (std::uint32_t i = 0; i < carriedCount_; ++i) {
        bool later = false;
        for (std::size_t j = 0; j < events.size() && !later; ++j)
            later = sameTarget(carried_[i], events[j]);
        if (!later) carried_[kept++] = carried_[i];
    }
    carriedCount_ = kept;
}

bool RemoteInstance::command(Cmd cmd) SUPPLE_RT {
    if (!hdr_ || process_->failed()) return false;
    if (!settle()) return false;
    return post(cmd) == Sent::Answered;
}

RemoteInstance::Sent RemoteInstance::post(Cmd cmd) SUPPLE_RT {
    if (!hdr_ || process_->failed()) return Sent::Unsent;
    // The sanctioned exception to the audio thread's no-syscall rule is
    // waking the bridge and waiting for it (ADR-0013, and in the callback
    // ADR-0081): each scoped where it happens, here and in answered().
    // The class the bridge's thread runs this in: live under a live deadline
    // (ADR-0081), else the background class (ADR-0026).
    const ThreadPolicy background = bridgeAudioPolicy(), live = liveBridgeAudioPolicy();
    hdr_->audioClass = currentLiveBridgeDeadline() ? 2 : 1;
    hdr_->audioPolicy = static_cast<std::uint32_t>(background.kind);
    hdr_->audioPriority = static_cast<std::uint32_t>(background.priority);
    hdr_->livePolicy = static_cast<std::uint32_t>(live.kind);
    hdr_->livePriority = static_cast<std::uint32_t>(live.priority);
    hdr_->livePeriodNs = liveBridgePeriodNs();
    hdr_->cmd = static_cast<std::uint32_t>(cmd);
    TimingCounters& timing = gTiming[currentLiveBridgeDeadline() ? 1 : 0];
    const std::int64_t posted = steadyNanoseconds();
    if (currentLiveBridgeDeadline() && posted >= currentLiveBridgeDeadline())
        timing.pastDeadline.fetch_add(1, std::memory_order_relaxed);
    hdr_->postedNs = posted;
    const std::uint32_t req = ++seq_;
    hdr_->request.store(req, std::memory_order_release);
    {
        rt::ScopedSanctionedSyscall wake;
#if defined(__linux__)
        futexWake(hdr_->request);
#else
        events_.wake(hdr_->request);
#endif
    }
    const bool ok = answered(req, cmd);
    const std::int64_t back = steadyNanoseconds();
    timing.calls.fetch_add(1, std::memory_order_relaxed);
    add(timing.waitMax, timing.waitSum, back - posted);
    if (ok) {
        if (spun_) timing.spun.fetch_add(1, std::memory_order_relaxed);
        const std::int64_t wake = hdr_->seenNs - posted;
        add(timing.wakeMax, timing.wakeSum, wake);
        add(timing.workMax, timing.workSum, hdr_->finishedNs - hdr_->seenNs);
        add(timing.returnMax, timing.returnSum, back - hdr_->finishedNs);
        bucket(timing.wakeBuckets, wake);
        bucket(timing.returnBuckets, back - hdr_->finishedNs);
        if (wake > 200'000) timing.wakesOver200us.fetch_add(1, std::memory_order_relaxed);
        if (wake > 1'000'000) timing.wakesOver1ms.fetch_add(1, std::memory_order_relaxed);
        if (hdr_->cpu >= 0 && hdr_->cpu < 64)
            timing.bridgeCpus.fetch_or(std::uint64_t{1} << hdr_->cpu, std::memory_order_relaxed);
        std::uint32_t most = timing.migrations.load(std::memory_order_relaxed);
        while (hdr_->migrations > most && !timing.migrations.compare_exchange_weak(
                                              most, hdr_->migrations, std::memory_order_relaxed)) {
        }
#if defined(__linux__)
        // The class asked for, as the thread reads it back (Linux applies the
        // policy itself; macOS and Windows map it to their audio classes).
        const ThreadPolicy asked = hdr_->audioClass == 2 ? live : background;
        if (asked.kind != ThreadPolicy::Kind::None &&
            (hdr_->appliedPolicy != static_cast<std::uint32_t>(asked.kind) ||
             hdr_->appliedPriority != static_cast<std::uint32_t>(asked.priority)))
            timing.classMismatches.fetch_add(1, std::memory_order_relaxed);
#endif
        lateSince_ = 0;
        classRefused_.store(hdr_->classRefused != 0, std::memory_order_relaxed);
        return Sent::Answered;
    }
    if (!currentLiveBridgeDeadline()) return Sent::Unsent;  // answered() failed the bridge
    timing.late.fetch_add(1, std::memory_order_relaxed);
    outstanding_ = req;
    pending_ = true;
    // A start is judged by the lifecycle deadline from here (ADR-0101), not
    // by the late rule, which is for blocks (ADR-0081 §4).
    if (cmd == Cmd::StartProcessing)
        startAskedNs_ = posted;
    else
        late();
    return Sent::Late;
}

bool RemoteInstance::startProcessing() SUPPLE_RT {
    startUnanswered_ = false;
    if (!hdr_ || process_->failed()) return false;
    // A start a live deadline passed (ADR-0101): looked at, never waited for
    // again, so the cycles until its answer are not late; failed as hung only
    // once the lifecycle deadline has passed since it was posted, as a start
    // off the callback is. The main thread kills the bridge when it reaps.
    if (pending_ && startAskedNs_ && currentLiveBridgeDeadline()) {
        if (hdr_->done.load(std::memory_order_acquire) != outstanding_) {
            const int own = callDeadlineMs_.load(std::memory_order_relaxed);
            const std::int64_t limitNs =
                std::int64_t{lifecycleDeadlineMs(own > 0 ? own : bridgeDeadlineMs())} * 1'000'000;
            if (steadyNanoseconds() - startAskedNs_ >= limitNs)
                process_->fail(BridgeProcess::kHung);
            else
                startUnanswered_ = true;
            return false;
        }
        pending_ = false;  // answered: whether it started is in the header
        startAskedNs_ = 0;
        lateSince_ = 0;
    }
    if (!settle()) {
        startUnanswered_ = pending_ && !process_->failed();
        return false;
    }
    // A start left outstanding by a late call may have been answered since.
    if (hdr_->processing != 0) return true;
    const Sent sent = post(Cmd::StartProcessing);
    startUnanswered_ = sent == Sent::Late;
    return sent == Sent::Answered && hdr_->processing != 0;
}

void RemoteInstance::stopProcessing() SUPPLE_RT { lifecycle(Cmd::StopProcessing); }
void RemoteInstance::reset() SUPPLE_RT { lifecycle(Cmd::Reset); }
void RemoteInstance::flushParams() SUPPLE_RT { lifecycle(Cmd::Flush); }

static_assert(kMaxEvents == Instance::kBridgeBlockEvents, "the engine plans around this cut");

Instance::ProcessResult RemoteInstance::process(const ProcessBlock& b,
                                                OutputEvents* out) SUPPLE_RT {
    const std::uint32_t frames = std::min(b.frames, layout_.maxFrames);
    sleeping_.store(false, std::memory_order_relaxed);  // unless this block says so
    auto silence = [&] {
        for (std::uint32_t c = 0; c < b.outputChannels; ++c)
            std::fill_n(b.outputs[c], b.frames, 0.0f);
        for (std::uint32_t c = 0; b.auxOutputs && c < b.auxOutputChannels; ++c)
            std::fill_n(b.auxOutputs[c], b.frames, 0.0f);
    };
    // Its output never arrives (ADR-0088): the engine ends what it held.
    // Late for this call whether or not it has a sink to mark.
    auto lose = [&] {
        silence();
        if (out) out->lost = true;
        return Instance::ProcessResult::Late;
    };
    if (!hdr_ || process_->failed())
        return lose();  // a failed node is silent; the session plays on
    const auto own = static_cast<std::uint32_t>(std::min<std::size_t>(b.events.size(), kMaxEvents));
    if (carriedCount_ && carriedCount_ + own > kMaxEvents) overflow();
    if (!settle()) {
        // Still busy with a late request: this block is skipped too. Its
        // output is silence and its audio is lost, but what it tells the
        // plug-in reaches it with the next block it processes (ADR-0081 §4).
        carry(b.events);
        return lose();
    }
    auto* base = static_cast<std::uint8_t*>(map_);
    auto* inAudio = reinterpret_cast<float*>(base + layout_.inAudio);
    auto* outAudio = reinterpret_cast<float*>(base + layout_.outAudio);
    for (std::uint32_t c = 0; c < layout_.inChannels; ++c) {
        float* dst = inAudio + static_cast<std::size_t>(c) * layout_.maxFrames;
        if (b.inputs && c < b.inputChannels)
            std::copy_n(b.inputs[c], frames, dst);
        else
            std::fill_n(dst, frames, 0.0f);
    }
    auto* keyAudio = reinterpret_cast<float*>(base + layout_.keyAudio);
    hdr_->hasKey = b.sidechain && b.sidechainChannels > 0 && layout_.keyChannels > 0 ? 1 : 0;
    if (hdr_->hasKey)
        for (std::uint32_t c = 0; c < layout_.keyChannels; ++c) {
            float* dst = keyAudio + static_cast<std::size_t>(c) * layout_.maxFrames;
            if (c < b.sidechainChannels)
                std::copy_n(b.sidechain[c], frames, dst);
            else
                std::fill_n(dst, frames, 0.0f);
        }
    // Events carried from skipped blocks first, at its start, then its own,
    // every one of them (a legal block loses nothing to the carry). When the
    // carry does not fit beside them, overflow() above left only parameters:
    // those this block sets again go (it sends the later value), as many of
    // the rest as fit go first, and the others wait for the next block.
    auto* events = reinterpret_cast<Event*>(base + layout_.events);
    if (carriedCount_ + own > kMaxEvents) supersede(b.events.first(own));
    const std::uint32_t lead = std::min(carriedCount_, kMaxEvents - own);
    std::copy_n(carried_.get(), lead, events);
    for (std::uint32_t i = 0; i < lead; ++i) events[i].time = 0;  // clears kStruck
    std::copy_n(b.events.begin(), own, events + lead);
    hdr_->eventCount = lead + own;
    hdr_->frames = frames;
    hdr_->steadyTime = b.steadyTime;
    hdr_->hasTransport = b.transport ? 1 : 0;
    if (b.transport) hdr_->transport = *b.transport;
    const std::uint32_t room = out ? static_cast<std::uint32_t>(std::min<std::size_t>(
                                         out->storage.size() - out->count, kMaxOutEvents))
                                   : 0;
    hdr_->outSink = out ? 1 : 0;
    hdr_->outEventCapacity = room;
    const Sent sent = post(Cmd::Process);
    // The bridge has those it sent, whether it answers in time or not.
    std::copy(carried_.get() + lead, carried_.get() + carriedCount_, carried_.get());
    carriedCount_ -= lead;
    if (carriedCount_) dropEndedVoiceValues(carried_.get(), carriedCount_, b.events.first(own));
    if (sent != Sent::Answered) return lose();
    // The acknowledged arena is untrusted. Snapshot once, before copying any
    // output, and fail through the same atomic path as a dead bridge.
    const std::uint32_t outEventCount = hdr_->outEventCount;
    bool kindsValid = outEventCount <= room;
    if (kindsValid && outEventCount) {
        // Copied, then checked: the plug-in's process can still write the arena.
        const std::span<OutputEvent> copied = out->storage.subspan(out->count, outEventCount);
        std::memcpy(copied.data(), base + layout_.outEvents, copied.size_bytes());
        for (const OutputEvent& e : copied)
            kindsValid &= static_cast<std::uint8_t>(e.kind) <=
                          static_cast<std::uint8_t>(OutputEvent::Kind::Midi);
    }
    if (!kindsValid) {
        process_->fail(BridgeProcess::kProtocolViolation);
        return lose();
    }
    for (std::uint32_t c = 0; c < b.outputChannels; ++c) {
        if (c < layout_.outChannels)
            std::copy_n(outAudio + static_cast<std::size_t>(c) * layout_.maxFrames, frames,
                        b.outputs[c]);
        else
            std::fill_n(b.outputs[c], b.frames, 0.0f);
    }
    auto* auxOutAudio = reinterpret_cast<float*>(base + layout_.auxOutAudio);
    for (std::uint32_t c = 0; b.auxOutputs && c < b.auxOutputChannels; ++c) {
        if (c < layout_.auxOutChannels)
            std::copy_n(auxOutAudio + static_cast<std::size_t>(c) * layout_.maxFrames, frames,
                        b.auxOutputs[c]);
        else
            std::fill_n(b.auxOutputs[c], b.frames, 0.0f);
    }
    if (out) {
        out->count += outEventCount;
        out->dropped += hdr_->outEventsDropped;
        out->unsupported += hdr_->outEventsUnsupported;
    }
    // What is still carried goes with the next block, so there has to be one.
    sleeping_.store(hdr_->sleeping != 0 && carriedCount_ == 0, std::memory_order_relaxed);
    // The bridge's word for the plug-in's call (Header::result): 1 processed,
    // 0 its error (the bridge's instance is local, never late).
    return hdr_->result != 0 ? Instance::ProcessResult::Ok : Instance::ProcessResult::Fault;
}

}  // namespace supple::host
