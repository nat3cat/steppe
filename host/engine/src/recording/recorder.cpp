// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "recording/recorder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <system_error>

#include "supple/base/files.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"

namespace supple::engine::detail {

void FrameRing::init(std::uint32_t channels, std::size_t frames) {
    channels_ = channels;
    capacity_ = frames;
    buf_.assign(frames * channels, 0.0f);
    positions_.assign(frames, 0);
    write_ = 0;
    read_ = 0;
}

template <class Sample>
std::size_t FrameRing::put(std::uint32_t frames, std::int64_t firstFrame,
                           const Sample& sample) SUPPLE_RT {
    const std::size_t w = write_.load(std::memory_order_relaxed);
    const std::size_t room = capacity_ - (w - read_.load(std::memory_order_acquire));
    const std::size_t n = std::min<std::size_t>(frames, room);
    for (std::size_t i = 0; i < n; ++i) {
        float* dst = buf_.data() + ((w + i) % capacity_) * channels_;
        positions_[(w + i) % capacity_] = firstFrame + static_cast<std::int64_t>(i);
        for (std::uint32_t c = 0; c < channels_; ++c) dst[c] = sample(c, i);
    }
    write_.store(w + n, std::memory_order_release);
    return n;
}

std::size_t FrameRing::write(const float* const* in, std::uint32_t inChannels,
                             std::span<const int> select, std::uint32_t frames,
                             std::int64_t firstFrame) SUPPLE_RT {
    return put(frames, firstFrame, [&](std::uint32_t c, std::size_t i) SUPPLE_RT {
        const int src = c < select.size() ? select[c] : -1;
        return in && src >= 0 && static_cast<std::uint32_t>(src) < inChannels && in[src]
                   ? in[src][i]
                   : 0.0f;
    });
}

std::size_t FrameRing::write(std::span<const float* const> in, std::uint32_t skip,
                             std::uint32_t frames, std::int64_t firstFrame) SUPPLE_RT {
    return put(frames, firstFrame, [&](std::uint32_t c, std::size_t i) SUPPLE_RT {
        return c < in.size() ? in[c][skip + i] : 0.0f;
    });
}

std::size_t FrameRing::read(float* out, std::size_t maxFrames, std::int64_t* firstFrame) {
    const std::size_t r = read_.load(std::memory_order_relaxed);
    const std::size_t available = std::min(maxFrames, write_.load(std::memory_order_acquire) - r);
    if (available && firstFrame) *firstFrame = positions_[r % capacity_];
    std::size_t n = 0;
    for (; n < available; ++n) {
        if (firstFrame &&
            positions_[(r + n) % capacity_] != *firstFrame + static_cast<std::int64_t>(n))
            break;
        std::copy_n(buf_.data() + ((r + n) % capacity_) * channels_, channels_,
                    out + n * channels_);
    }
    read_.store(r + n, std::memory_order_release);
    return n;
}

Recorder::Recorder(std::vector<RecordTarget> targets, double rate, std::int64_t latency,
                   LoopRange loop, RecordedPunch punch, bool stood)
    : rate_(rate),
      latency_(latency),
      stood_(stood),
      startPunch_(punch),
      punch_(punch),
      loop_(loop.active() ? RecordedLoop{loop.start, loop.end} : RecordedLoop{}),
      playing_(loop) {
    for (RecordTarget& t : targets) {
        if (t.midi) {
            auto track = std::make_unique<MidiTrack>();
            track->target = std::move(t);
            midiTracks_.push_back(std::move(track));
            continue;
        }
        auto track = std::make_unique<Track>();
        track->target = std::move(t);
        track->ring.init(recordedChannels(track->target),
                         static_cast<std::size_t>(rate * 10.0));  // ten seconds
        // A rendered signal (a master's output or a rack input) at P belongs to
        // the timeline at P - outputShift, device input at P - latency: its
        // frames go that much later in its file (earlier when negative, the
        // first ones dropped), so every file starts at the same position.
        if (track->target.output || track->target.rackInput) {
            track->shift = track->target.outputShift - latency_;
            track->skip = std::max<std::int64_t>(0, track->shift);
        }
        tracks_.push_back(std::move(track));
    }
}

Status Recorder::setPunch(RecordedPunch punch) {
    SUPPLE_TRY(validateRecordingPunch(punch));
    std::lock_guard lock(punchMutex_);
    punch_ = punch;
    return okStatus();
}
RecordedPunch Recorder::getPunch() {
    std::lock_guard lock(punchMutex_);
    return punch_;
}

Recorder::~Recorder() {
    stop_ = true;
    if (writer_.joinable()) writer_.join();
}

Status Recorder::open() {
    SUPPLE_TRY(validateRecordingPunch(startPunch_));
    std::promise<Status> opened;
    auto ready = opened.get_future();
    try {
        writer_ = std::thread([this, opened = std::move(opened)]() mutable {
            auto status = openFiles();
            if (!status) discardFiles();
            const bool run = status.ok();
            opened.set_value(std::move(status));
            if (run) {
                writerLoop();
                if (started_.load(std::memory_order_acquire))
                    closeFiles();
                else
                    discardFiles();
            }
        });
    } catch (const std::system_error& error) {
        return Error("record.thread",
                     std::string("the recording writer could not start: ") + error.what(),
                     "/recording", "close other programs or projects and record again");
    }
    return ready.get();
}

Status Recorder::openFiles() {
    for (auto& t : tracks_) {
        std::error_code ec;
        std::filesystem::create_directories(t->target.file.parent_path(), ec);
        SUPPLE_TRY(t->writer.open(t->target.file, rate_, t->ring.channels()));
    }
    for (auto& t : tracks_) {
        t->journal.open(audioJournalPath(t->target.file));
        rememberError(*t, t->journal.status());
    }
    openMidiJournals();
    updateHeaders();  // establish the initial audio file and namespace checkpoint
    return okStatus();
}

// A take whose journal cannot be created goes on in memory, with a warning.
void Recorder::openMidiJournals() {
    for (auto& t : midiTracks_) {
        if (t->target.file.empty() || t->journal.created()) continue;
        std::error_code ec;
        std::filesystem::create_directories(t->target.file.parent_path(), ec);
        t->journal.open(t->target.file);
    }
}

// After a failed start, or one nothing was captured of: their names stay free.
void Recorder::discardFiles() {
    std::error_code ignored;
    const auto discard = [&](RecordingJournal& journal) {
        journal.close();
        if (journal.created()) std::filesystem::remove(journal.file(), ignored);
    };
    for (auto& t : tracks_) {
        discard(t->journal);
        if (!t->writer.isOpen()) continue;
        t->writer.abandon();
        std::filesystem::remove(t->target.file, ignored);
    }
    for (auto& t : midiTracks_) discard(t->journal);
}

void Recorder::closeFiles() {
    for (auto& t : tracks_) {
        const bool opened = t->writer.isOpen();
        rememberError(*t, t->writer.close());
        if (opened) rememberError(*t, syncParentDirectories(t->target.file));
    }
    for (auto& t : tracks_) {
        t->journal.close();
        rememberError(*t, t->journal.status());
    }
    for (auto& t : midiTracks_) t->journal.close();
}

std::vector<RecordingError> Recorder::takeErrors() {
    std::vector<RecordingError> errors;
    for (auto& t : tracks_)
        if (t->errorPending.exchange(false, std::memory_order_acquire))
            errors.push_back({t->target.track, t->target.file, t->firstError.error()});
    if (segmentOverflowPending_.exchange(false, std::memory_order_acquire)) {
        const Error err = segmentOverflowError();
        for (auto& t : tracks_) errors.push_back({t->target.track, t->target.file, err});
        for (auto& t : midiTracks_) errors.push_back({t->target.track, t->target.file, err});
        if (tracks_.empty() && midiTracks_.empty()) errors.push_back({{}, {}, err});
    }
    return errors;
}

bool Recorder::goesOn(double from, RecordedLoop& wrapped) const SUPPLE_RT {
    // One plan ends on a fraction of a sample where the next begins on a whole one.
    constexpr double kNear = 1;
    if (std::abs(from - expected_) < kNear) return true;
    const double over = expected_ - static_cast<double>(played_.end);
    if (played_.active() && over > -kNear &&
        std::abs(from - (static_cast<double>(played_.start) + over)) < kNear)
        wrapped = {played_.start, played_.end};
    return false;
}

void Recorder::capture(const float* const* in, std::uint32_t inChannels, std::uint32_t frames,
                       SongSpan song, std::span<const ProcessedInput> processed) SUPPLE_RT {
    if (frames == 0 || runsFull_.load(std::memory_order_relaxed)) return;
    const std::int64_t pos = std::llround(song.from);
    RecordedLoop wrapped;
    bool begins = false;
    if (!started_.load(std::memory_order_relaxed)) {
        // What the performer heard at `pos` reaches us a round trip later.
        start_.store(pos - latency_, std::memory_order_relaxed);
        startSpeed_ = (song.to - song.from) / frames;
        started_.store(true, std::memory_order_release);
        begins = true;
    } else if (!goesOn(song.from, wrapped)) {
        if (!segmentRing_.push({captured_, pos, wrapped})) {
            runsFull_.store(true, std::memory_order_release);
            segmentOverflowPending_.store(true, std::memory_order_release);
            if (mainWake_) mainWake_->notify();
            return;
        }
        begins = true;
    }
    expected_ = song.to;
    played_ = playing_;
    anchor(song, frames, begins);
    for (auto& t : tracks_) {
        const ProcessedInput* own = nullptr;
        if (!processed.empty()) {
            if (t->processedHint < processed.size() &&
                processed[t->processedHint].track == t->target.track) {
                own = &processed[t->processedHint];
            } else {
                for (std::size_t i = 0; i < processed.size(); ++i)
                    if (processed[i].track == t->target.track) {
                        t->processedHint = i;
                        own = &processed[i];
                        break;
                    }
            }
        }
        if (t->target.output ||
            t->target.rackInput) {  // rendered signal; none this part: pad silence
            const auto from = static_cast<std::uint32_t>(std::min<std::int64_t>(frames, t->skip));
            t->skip -= from;
            if (!own || from == frames) continue;
            const std::uint32_t count = frames - from;
            const std::size_t n =
                t->ring.write(own->channels, from, count, captured_ + from - t->shift);
            if (n < count) t->overflow.fetch_add(count - n, std::memory_order_relaxed);
            continue;
        }
        if (!own) {
            const std::size_t n =
                t->ring.write(in, inChannels, t->target.inputs, frames, captured_);
            if (n < frames) t->overflow.fetch_add(frames - n, std::memory_order_relaxed);
            continue;
        }
        if (captured_ == 0) t->skip = t->shift = own->latency;
        const auto from = static_cast<std::uint32_t>(std::min<std::int64_t>(frames, t->skip));
        t->skip -= from;
        if (from == frames) continue;
        const std::uint32_t count = frames - from;
        const std::size_t n =
            t->ring.write(own->channels, from, count, captured_ + from - t->shift);
        if (n < count) t->overflow.fetch_add(count - n, std::memory_order_relaxed);
    }
    captured_ += frames;
    published_.store(captured_, std::memory_order_release);
}

void Recorder::anchor(const SongSpan& song, std::uint32_t frames, bool begins) SUPPLE_RT {
    if (!anchored_) {
        if (std::abs(song.to - song.from - frames) <= 1e-6) return;
        anchored_ = begins = true;
    }
    if (song.followed) followed_.store(true, std::memory_order_release);
    std::uint32_t at = 0;
    double from = song.from;
    for (std::size_t k = 0; k <= song.between.size(); ++k) {
        const bool last = k == song.between.size();
        const std::uint32_t to = last ? frames : song.between[k].frame;
        const double goes = last ? song.to : song.between[k].song;
        anchorAt({captured_ + at, from}, (goes - from) / (to - at), song.followed, begins && !k);
        at = to;
        from = goes;
    }
}

void Recorder::anchorAt(RecordedAnchor at, double speed, bool followed, bool begins) SUPPLE_RT {
    // The clock of a machine sways all the time, which is not worth following. A playrate is as
    // exact as the anchors are.
    constexpr double kOff = .00002;  // seconds
    const double straight =
        anchor_.timeline + static_cast<double>(at.fileFrame - anchor_.fileFrame) * anchorSpeed_;
    const bool turned = !begins && !followed && std::abs(at.timeline - straight) > kOff * rate_;
    if (turned && lastSeen_.fileFrame > anchor_.fileFrame) (void)anchorRing_.push(lastSeen_);
    lastSeen_ = at;
    if ((!begins && !turned && at.fileFrame < nextAnchor_) || !anchorRing_.push(at)) return;
    anchor_ = at;
    anchorSpeed_ = speed;
    // The second is there at once, so that a crash finds the speed of what has just begun.
    nextAnchor_ = at.fileFrame + (begins && !followed ? 1 : static_cast<std::int64_t>(rate_ / 10));
}

void Recorder::endAnchors() {
    if (!anchored_ || followed_.load(std::memory_order_acquire) ||
        (!anchors_.empty() && anchors_.back().fileFrame >= captured_))
        return;
    std::scoped_lock lock(drainMutex_);
    anchors_.push_back({captured_, expected_});
}

void Recorder::captureMidi(std::span<const MidiInputEvent> events, std::uint32_t offset,
                           std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed) || midiTracks_.empty() || events.empty() ||
        !started_.load(std::memory_order_relaxed))
        return;
    // capture() has counted this part: it began at captured_ - frames.
    const std::int64_t base = captured_ - frames;
    for (const MidiInputEvent& ev : events) {
        if (ev.frame < offset) continue;
        if (ev.frame >= offset + frames) break;
        hearMidi(ev, base + (ev.frame - offset));
    }
}

void Recorder::hearMidi(const MidiInputEvent& event, std::int64_t at) SUPPLE_RT {
    for (auto& t : midiTracks_) {
        MidiEvent slot;
        if (!routeMidi(event, t->target.midi->ports, t->target.midi->fromChannel,
                       t->target.midi->toChannel, slot.bytes))
            continue;
        slot.at = at + midiClock(*t->target.midi, latency_) - latency_;
        pushMidi(*t, slot);
    }
}

void Recorder::takeOver(const HeldMidi& held, std::int64_t device) SUPPLE_RT {
    if (midiTracks_.empty()) return;
    // The take begins when the first beat has been heard and answered.
    const auto early = static_cast<std::int64_t>(HeldMidi::kEarly * rate_);
    held.takeOver(device + (stood_ ? latency_ : 0) - early, asked_, rate_,
                  [&](const MidiInputEvent& event, std::int64_t at)
                      SUPPLE_RT { hearMidi(event, at - device); });
}

void Recorder::writeJournals(bool sync) {
    if (!started_.load(std::memory_order_acquire)) return;
    const auto captured = published_.load(std::memory_order_acquire);
    drainRuns();
    const auto punch = getPunch();
    const std::int64_t start = start_.load(std::memory_order_relaxed);
    const auto write = [&](auto& t, std::span<const MidiEvent> events, std::uint64_t frames) {
        t.journal.append({t.target, rate_, start, latency_, stood_, loop_, startPunch_},
                         {segments_, anchors_, atPlayrate(), events, captured,
                          static_cast<std::int64_t>(frames), punch},
                         sync);
    };
    for (auto& t : tracks_) {
        // Never publish progress whose complete audio bytes have not reached the OS.
        // A failed data checkpoint must not advance the trusted placement prefix.
        if (!t->writeError) continue;
        auto flushed = t->writer.flush();
        rememberError(*t, flushed);
        if (!flushed) continue;
        write(*t, {}, t->writer.frames());
        rememberError(*t, t->journal.status());
    }
    for (auto& t : midiTracks_) write(*t, t->drained, 0);
}

void Recorder::pushMidi(MidiTrack& track, const MidiEvent& event) SUPPLE_RT {
    if (!track.ring.push(event)) track.overflow.fetch_add(1, std::memory_order_relaxed);
}

void Recorder::captureRoutedMidi(model::Id track, std::span<const RoutedMidiEvent> events,
                                 std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed) || !started_.load(std::memory_order_relaxed))
        return;
    for (auto& t : midiTracks_) {
        if (t->target.track != track || !t->target.midi->routed) continue;
        for (const auto& event : events) {
            MidiEvent slot;
            slot.at = captured_ - frames + event.frame + midiClock(*t->target.midi, latency_) -
                      t->target.midi->shift;
            slot.route = event.route;
            slot.voice = event.voice;
            std::copy_n(event.bytes, 3, slot.bytes);
            pushMidi(*t, slot);
        }
    }
}

namespace {
// What the ring holds now: what arrives meanwhile waits for the next pass.
template <class T, std::size_t N>
void drainInto(std::vector<T>& out, SpscRing<T, N>& ring) {
    T item;
    for (std::size_t left = ring.size(); left && ring.pop(item); --left) out.push_back(item);
}
}  // namespace

void Recorder::drainMidi() {
    const auto endsNote = [](const MidiEvent& e) {
        const int kind = e.bytes[0] & 0xf0;
        return kind == 0x80 || (kind == 0x90 && e.bytes[2] == 0);
    };
    const auto controls = [](const MidiEvent& e) {
        const int kind = e.bytes[0] & 0xf0;
        return kind >= 0xa0 && kind < 0xf0;
    };
    std::uint64_t ended = 0, controlled = 0;
    {
        std::scoped_lock lock(drainMutex_);
        for (auto& t : midiTracks_) {
            const auto had = static_cast<std::ptrdiff_t>(t->drained.size());
            drainInto(t->drained, t->ring);
            const auto count = [&](const auto& which) {
                return static_cast<std::uint64_t>(
                    std::count_if(t->drained.begin() + had, t->drained.end(), which));
            };
            ended += count(endsNote);
            controlled += count(controls);
        }
        takeRuns();  // the callback notes a run before the events in it
    }
    if (ended == 0 && controlled == 0) return;
    notesEnded_.fetch_add(ended, std::memory_order_release);
    controlsHeard_.fetch_add(controlled, std::memory_order_release);
    if (mainWake_) mainWake_->notify();
}

void Recorder::drainRuns() {
    std::scoped_lock lock(drainMutex_);
    takeRuns();
}

void Recorder::takeRuns() {
    const auto had = segments_.size();
    drainInto(segments_, segmentRing_);
    drainInto(anchors_, anchorRing_);
    if (segments_.size() == had) return;
    runsAfterFirst_.store(segments_.size(), std::memory_order_release);
    if (mainWake_) mainWake_->notify();  // midiSoFar() and runsSoFar() have a new pass
}

void Recorder::lose(std::uint32_t frames) SUPPLE_RT {
    if (runsFull_.load(std::memory_order_relaxed)) return;
    if (frames == 0 || !started_.load(std::memory_order_relaxed)) return;
    for (auto& t : tracks_) t->overflow.fetch_add(frames, std::memory_order_relaxed);
}

void Recorder::padTo(Track& t, std::int64_t frame) {
    const std::array<float, 4096> silence{};
    while (t.writeError && t.writer.frames() < static_cast<std::uint64_t>(frame)) {
        const auto n =
            std::min<std::uint64_t>(silence.size() / t.ring.channels(),
                                    static_cast<std::uint64_t>(frame) - t.writer.frames());
        auto st = t.writer.append(silence.data(), static_cast<std::size_t>(n));
        rememberError(t, std::move(st));
    }
}

void Recorder::drain(Track& t, std::vector<float>& scratch) {
    const std::size_t chunk = scratch.size() / t.ring.channels();
    for (;;) {
        std::int64_t first = 0;
        const std::size_t n = t.ring.read(scratch.data(), chunk, &first);
        if (n == 0) break;
        padTo(t, first);
        const auto before = t.writer.frames();
        if (t.writeError) {
            auto st = t.writer.append(scratch.data(), n);
            rememberError(t, std::move(st));
        }
        if (!t.writeError) {
            const auto expected = before + n;
            const auto retained = t.writer.frames();
            if (expected > retained)
                t.overflow.fetch_add(expected - retained, std::memory_order_relaxed);
        }
    }
    if (t.writeError) {
        const auto before = t.writer.frames();
        auto st = t.writer.flush();  // a crash of the process keeps what the OS has
        rememberError(t, std::move(st));
        if (before > t.writer.frames())
            t.overflow.fetch_add(before - t.writer.frames(), std::memory_order_relaxed);
    }
}

void Recorder::writeSidecars() {
    if (sidecars_ || !started_.load(std::memory_order_acquire)) return;
    sidecars_ = true;
    if (mainWake_) mainWake_->notify();  // runsSoFar() has the first
    const std::int64_t start = start_.load(std::memory_order_relaxed);
    for (auto& t : tracks_) {
        // Without one the take is fine but a crash would leave it unplaced.
        RecordingInfo info{t->target.track, start, rate_, {}, 0, 0};
        info.in = t->target.in;
        info.punch = startPunch_;
        info.begins = audioBegins();
        auto st = writeSidecar(t->target.file, info);
        rememberError(*t, std::move(st), true);
    }
}

void Recorder::rememberError(Track& track, Status status, bool sidecar) {
    if (status) return;
    if (track.firstError) {
        track.firstError = status.error();
        track.errorPending.store(true, std::memory_order_release);
        track.errorPending.notify_all();
        if (mainWake_) mainWake_->notify();
    }
    Status& target = sidecar ? track.sidecarError : track.writeError;
    if (target) target = std::move(status);
    if (sidecar && track.writeError) track.writeError = track.sidecarError.error();
}

void Recorder::updateHeaders() {
    for (auto& t : tracks_)
        if (t->writeError) {
            rememberError(*t, t->writer.sync());
            if (t->writeError) rememberError(*t, syncParentDirectories(t->target.file));
        }
}

void Recorder::writerLoop() {
    nameThread("audio-recorder");
    (void)diagctx::registerThread(diagctx::ThreadRole::Recorder);
    std::vector<float> scratch(8192 * 16);
    auto now = [&] {
        return nowForTests_ ? nowForTests_(clockContext_) : std::chrono::steady_clock::now();
    };
    auto checkpoint = now() + std::chrono::seconds(5);
    while (!stop_.load(std::memory_order_acquire)) {
        if (writerStalled_.load(std::memory_order_acquire)) {
            writerStallAck_.store(true, std::memory_order_release);
            writerStallAck_.notify_all();
            while (writerStalled_.load(std::memory_order_acquire) && !stop_.load())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            writerStallAck_.store(false, std::memory_order_release);
        }
        writeSidecars();
        for (auto& t : tracks_) drain(*t, scratch);
        drainMidi();  // the MIDI rings too (bounded: a long performance must not overflow)
        drainRuns();
        const auto at = now();
        const bool due = at >= checkpoint;
        if (due) {
            updateHeaders();  // data/header before the journals that describe them
            checkpoint = at + std::chrono::seconds(5);
        }
        writeJournals(due);
        writerPasses_.fetch_add(1, std::memory_order_release);
        writerPasses_.notify_all();
        std::this_thread::sleep_for(std::min(
            checkpoint - now(), std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::milliseconds(20))));
    }
    if (!started_.load(std::memory_order_acquire)) return;
    writeSidecars();
    drainMidi();
    for (auto& t : tracks_) drain(*t, scratch);  // what arrived before the stop
    drainRuns();
    endAnchors();
    for (auto& t : tracks_) padTo(*t, captured_);  // a final dropped tail has no next timestamp
    updateHeaders();
    // Whatever kept a MIDI journal from being created may be gone. It would hold the whole take,
    // which has no other file if its track can no longer hold it.
    openMidiJournals();
    writeJournals(true);
    // Persist complete placement before finish returns, so recovery of a
    // stopped-but-unhashed loop take still has every pass. No main-thread I/O.
    const auto start = start_.load(std::memory_order_relaxed);
    for (auto& t : tracks_) {
        RecordingInfo info{t->target.track, start, rate_, {}, loop_.start, loop_.end};
        info.in = t->target.in;
        info.frames = static_cast<std::int64_t>(t->writer.frames());
        auto runs =
            fileRuns(start, latency_, *info.frames, rate_, segments_, anchors_, atPlayrate());
        info.segments = std::move(runs.segments);
        info.anchors = std::move(runs.anchors);
        info.atPlayrate = atPlayrate();
        info.punch = getPunch();
        info.begins = audioBegins();
        rememberError(*t, writeSidecar(t->target.file, info), true);
    }
}

MidiCapture Recorder::captureOf(const MidiTrack& t, std::int64_t captured,
                                const RecordedPunch& punch) {
    MidiCapture c;
    c.track = t.target.track;
    c.in = t.target.in;
    c.rate = rate_;
    c.start = started_.load(std::memory_order_acquire) ? start_.load(std::memory_order_relaxed) : 0;
    c.latency = latency_;
    c.stood = stood_;
    c.midi = *t.target.midi;
    c.runs = segments_;
    c.anchors = anchors_;
    c.atPlayrate = atPlayrate();
    c.captured = captured;
    c.loop = loop_;
    c.events = t.drained;
    c.overflow = t.overflow.load();
    c.runsFull = runsFull_.load(std::memory_order_acquire);
    c.punch = punch;
    return c;
}

std::vector<RecordedSegment> Recorder::runsSoFar() {
    if (!started()) return {};
    const std::int64_t begins = start_.load(std::memory_order_relaxed) + latency_;
    const auto before = static_cast<std::int64_t>(std::llround(double(latency_) * startSpeed_));
    FileRuns file;
    {
        std::scoped_lock lock(drainMutex_);
        file = fileRuns(begins, 0, INT64_MAX, rate_, segments_, anchors_, atPlayrate());
    }
    // Each as long as the song went, not as the recording.
    const auto& runs = file.segments;
    std::vector<RecordedSegment> out{runs.front()};
    for (std::size_t k = 0; k + 1 < runs.size(); ++k) {
        const double ends = songMap(runs, file.anchors, k, rate_)
                                .songAt(static_cast<double>(runs[k + 1].fileFrame));
        const auto went = std::llround(ends - static_cast<double>(runs[k].timeline));
        out.push_back(runs[k + 1]);
        out.back().fileFrame = out[k].fileFrame + std::max<std::int64_t>(1, went);
    }
    if (!stood_) {  // from what was heard as the first of it came in
        out.front().timeline -= before;
        for (std::size_t k = 1; k < out.size(); ++k) out[k].fileFrame += before;
    }
    return out;
}

std::vector<RecordedTake> Recorder::midiSoFar() {
    if (!started_.load(std::memory_order_acquire)) return {};
    const auto punch = getPunch();
    std::vector<MidiCapture> captures;
    {
        std::scoped_lock lock(drainMutex_);
        // After the events: what was drained was captured by now.
        const auto captured = published_.load(std::memory_order_acquire);
        for (const auto& t : midiTracks_) captures.push_back(captureOf(*t, captured, punch));
    }
    std::vector<RecordedTake> out;
    for (MidiCapture& c : captures) {
        c.goesOn = true;
        out.push_back(placeMidi(c));
    }
    return out;
}

std::vector<RecordedTake> Recorder::finish() {
    stop_.store(true, std::memory_order_release);
    if (writer_.joinable()) writer_.join();
    if (!started_.load(std::memory_order_acquire)) return {};
    drainMidi();
    drainRuns();
    std::vector<RecordedTake> out;
    const std::int64_t start = start_.load(std::memory_order_relaxed);
    const bool runsFull = runsFull_.load(std::memory_order_acquire);
    const auto punch = getPunch();
    // MIDI (ADR-0068): placed by the rule a journal's recovery uses too.
    for (auto& t : midiTracks_) {
        RecordedTake r = placeMidi(captureOf(*t, captured_, punch));
        // The journal, only if this recording created it: a file already at
        // its name (refused by the exclusive creation) is someone else's,
        // and the app deletes a take's journal once a save holds the take.
        if (t->journal.created()) r.file = t->target.file;
        if (!t->journal.status()) r.warnings.push_back(t->journal.status().error());
        out.push_back(std::move(r));
    }
    for (auto& t : tracks_) {
        RecordedTake r;
        r.track = t->target.track;
        r.in = t->target.in;
        r.file = t->target.file;
        r.punch = punch;
        if (t->journal.created()) r.journal = t->journal.file();
        r.startSample = start;
        r.begins = audioBegins();
        r.sampleRate = rate_;
        r.frames = static_cast<std::int64_t>(t->writer.frames());
        // A run captured at output position P from file frame F was heard a
        // round trip earlier: its first frame on the timeline is F + latency.
        auto runs = fileRuns(start, latency_, r.frames, rate_, segments_, anchors_, atPlayrate());
        r.segments = std::move(runs.segments);
        r.anchors = std::move(runs.anchors);
        r.atPlayrate = atPlayrate();
        r.loop = loop_;
        r.overflowFrames = t->overflow.load();
        if (!t->firstError) {
            r.failure = t->firstError.error();
            r.error = r.failure->toString();
        }
        if (runsFull) {
            const Error err = segmentOverflowError();
            if (!r.failure) {
                r.failure = err;
                r.error = err.toString();
            }
            r.warnings.push_back(err);
        }
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace supple::engine::detail
