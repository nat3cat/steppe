// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/plan_streams.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "launcher/clip_launch.h"
#include "launcher/clip_player.h"
#include "playback/plan.h"
#include "playrate/rate_sources.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {
namespace {

// How far ahead of the playhead audio is asked for, and how often: a stalled
// disk has that long to come back.
constexpr double kAheadSeconds = 3.0;
constexpr std::int64_t kAskEveryFrames = 4096;
constexpr std::int64_t kAskEveryMs = 250;
// What a launched clip's start covers beyond its first block, until what
// follows has been asked for and read.
constexpr double kEntrySeconds = 0.75;

// Song samples [from, to) that are read, the first of them `ahead` samples after
// the playhead. `later`: in a later pass of the transport's loop than the one
// that plays, where a clip launched in this one has played before its anchor.
struct Window {
    std::int64_t from, to, ahead;
    bool later;
};
struct Windows {
    std::array<Window, 8> all{};
    std::size_t count = 0;
    const Window* begin() const SUPPLE_RT { return all.data(); }
    const Window* end() const SUPPLE_RT { return all.data() + count; }
};

// [from, to) on a line that runs on past the loop's end, as the song hears it;
// `here` is the playhead's place on that line.
Windows folded(std::int64_t from, std::int64_t to, std::int64_t here,
               const LoopRange& loop) SUPPLE_RT {
    Windows out;
    if (from >= to) return out;
    if (!loop.active() || to <= loop.end) {
        out.all[out.count++] = {from, to, from - here, false};
        return out;
    }
    const std::int64_t length = loop.end - loop.start;
    const auto passAt = [&](std::int64_t at)
                            SUPPLE_RT { return at < loop.end ? 0 : (at - loop.start) / length; };
    for (std::int64_t at = from; at < to && out.count < out.all.size();) {
        const std::int64_t pass = passAt(at), by = pass * length;
        const std::int64_t stop = std::min(to, loop.end + by);
        const bool later = pass > passAt(here);
        out.all[out.count++] = {at - by, stop - by, at - here, later};
        if (later && stop - at == length) break;  // every pass after it is the same
        at = stop;
    }
    return out;
}

// What the playhead and the loop are for a block of the plan.
struct Place {
    // On a playrate plan, for every reader.
    Windows near, far;          // what the block may read, and what comes after it
    Windows prints, printsFar;  // a frozen track's, which has a clock of its own
    double perMs = 48;          // song samples per millisecond
    // On a unity plan, from which the windows of a reader follow (windowsOf).
    std::int64_t pos = 0;
    std::uint32_t frames = 0;
};

// The windows of what reads the song `shift` samples behind the transport.
struct Reach {
    Windows near, far;
};
Reach windowsOf(const Plan& p, const Place& at, std::int64_t shift, bool print,
                bool live) SUPPLE_RT {
    if (p.rateEnabled) return print ? Reach{at.prints, at.printsFar} : Reach{at.near, at.far};
    const std::int64_t here = at.pos - shift, near = at.frames + p.streams.after;
    const auto windows = [&](std::int64_t from, std::int64_t n) SUPPLE_RT {
        Windows out;
        const bool later = !p.fold(live).together(here, here + from);
        p.fold(live).eachPass(
            here + from, n, [&](std::int64_t song, std::int64_t to, std::int64_t after) SUPPLE_RT {
                const Window* const last = out.end() - 1;
                // (A short loop is played over and over.)
                if (out.count == 0 || last->from != song || last->to != to)
                    out.all[out.count++] = {song, to, from + after, later || after > 0};
                return out.count == out.all.size();
            });
        return out;
    };
    return {windows(0, near), windows(near, static_cast<std::int64_t>(kAheadSeconds * p.rate))};
}

Place placeOf(Plan& p, std::int64_t pos, std::uint32_t n, NodeClass cls,
              const LoopRange* loop) SUPPLE_RT {
    const PlanStreams& streams = p.streams;
    const LoopRange none;
    const std::int64_t end = pos + n;
    const auto seconds = static_cast<std::int64_t>(kAheadSeconds * p.rate);
    Place at;
    at.perMs = p.rate / 1000;
    prepareRateWindow(p, pos, n, cls, loop);
    if (!p.rateEnabled) {
        at.pos = pos;
        at.frames = n;
        return at;
    }
    const PlayrateTimeline& timeline = *p.timelines[cls == NodeClass::Live ? 1 : 0];
    LoopRange over;
    if (timeline.looping())
        over = {std::llround(timeline.loopStart()), std::llround(timeline.loopEnd()), true};
    const double here = timeline.phase(pos);
    const double rate = std::max(timeline.rate(pos), model::kMinPlayrate);
    at.perMs *= rate;
    const auto first = static_cast<std::int64_t>(std::floor(here));
    const auto last =
        static_cast<std::int64_t>(std::ceil(timeline.phase(end + rateReserve(p, pos) - 1))) +
        streams.after;
    const auto beyond = last + static_cast<std::int64_t>(static_cast<double>(seconds) * rate);
    at.near = folded(first - streams.before, last, first, over);
    at.far = folded(last, beyond, first, over);
    at.prints = folded(pos, end, pos, none);
    at.printsFar = folded(end, end + seconds, pos, none);
    return at;
}

std::int64_t modulo(std::int64_t x, std::int64_t length) SUPPLE_RT {
    const std::int64_t rest = x % length;
    return rest < 0 ? rest + length : rest;
}

// Frames [first, first + count) of something `length` long that repeats, as runs
// of it: visit(from, count, how far into `count` they come).
template <class Visit>
void eachPass(std::int64_t first, std::int64_t count, std::int64_t length,
              Visit&& visit) SUPPLE_RT {
    if (count >= length) return visit(std::int64_t{0}, length, std::int64_t{0});
    const std::int64_t from = modulo(first, length);
    const std::int64_t whole = std::min(count, length - from);
    visit(from, whole, std::int64_t{0});
    if (whole < count) visit(std::int64_t{0}, count - whole, whole);
}

const std::shared_ptr<const SourceAudio>& itemAudio(const Clip& clip) SUPPLE_RT {
    return clip.recorded.audio ? clip.recorded.audio : clip.data;
}

template <class Visit>
void itemRuns(const Clip& clip, const Window& w, Visit&& visit) SUPPLE_RT {
    const std::int64_t start = clip.start - clip.deviceShift;
    const std::int64_t from = std::max<std::int64_t>(w.from - start, 0);
    const std::int64_t to = std::min(w.to - start, clip.length);
    if (from >= to) return;
    const std::int64_t ahead = w.ahead + from - (w.from - start);
    if (const RecordedReading& own = clip.recorded; own.audio) {
        // A frame more on either side for the rounding.
        const auto first = static_cast<std::int64_t>(std::floor(own.offset + from * own.speed)) - 1;
        const auto count = static_cast<std::int64_t>(std::ceil((to - from) * own.speed)) + 3;
        if (!clip.loop) return visit(first, count, ahead);
        return eachPass(first, count, own.audio->frames(),
                        [&](std::int64_t at, std::int64_t run, std::int64_t in) SUPPLE_RT {
                            visit(at, run, ahead + static_cast<std::int64_t>(in / own.speed));
                        });
    }
    if (!clip.loop) return visit(clip.offset + from, to - from, ahead);
    eachPass(clip.offset + from, to - from, clip.data->frames(),
             [&](std::int64_t first, std::int64_t count, std::int64_t in)
                 SUPPLE_RT { visit(first, count, ahead + in); });
}

// Samples [from, to) since a launched clip's anchor.
template <class Visit>
void playerRuns(const ClipPlayer& pl, std::int64_t pad, std::int64_t from, std::int64_t to,
                std::int64_t ahead, Visit&& visit) SUPPLE_RT {
    if (from >= to) return;
    const auto phases = [&](std::int64_t phase, std::int64_t count, std::int64_t in) SUPPLE_RT {
        // One read by period plays on past its end while it fades out (heldPass).
        if (pl.periodItems && phase + count == pl.periodFrames) count += pad;
        if (!pl.loopOn) return visit(pl.audio.offset + phase, count, ahead + in);
        const std::int64_t base = pl.loopsWhole ? 0 : pl.audio.offset + pl.loopStartFrames;
        eachPass(pl.loopsWhole ? pl.audio.offset + phase : phase, count, pl.loopFrames,
                 [&](std::int64_t first, std::int64_t run, std::int64_t into)
                     SUPPLE_RT { visit(base + first, run, ahead + in + into); });
    };
    eachPass(from, to - from, pl.periodFrames, phases);
}

bool streamed(const ClipPlayer& pl) SUPPLE_RT {
    return !pl.midi && pl.audio.data && pl.audio.data->stream() && pl.periodFrames > 0 &&
           (!pl.loopOn || pl.loopFrames > 0);
}

// What a node's launches have it read: the clip it plays, what goes out, and
// the launches that have reached it early.
template <class Visit>
void launchedRuns(const Plan& p, const Node& n, const Window& w, Visit&& visit) SUPPLE_RT {
    // On a unity plan what fades into a print is its chain's latency more behind
    // (retiringIntoPrint).
    const std::int64_t behind = p.rateEnabled ? 0 : n.latChain;
    // One going out is read until the block after its end, by a chain that far
    // ahead: unheard, but in its effects.
    const std::int64_t past = p.streams.after + p.block;
    const auto play = [&](const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                          std::int64_t until) SUPPLE_RT {
        if (!streamed(pl) || pl.muted) return;
        const std::int64_t first = w.from - behind - anchor;
        std::int64_t from = first, to = w.to - anchor;
        if (until != INT64_MAX) to = std::min(to, until + past - anchor);
        if (pl.once || !(unanchored || w.later)) from = std::max<std::int64_t>(from, 0);
        if (pl.once) to = std::min(to, pl.periodFrames);
        playerRuns(pl, n.launchFadeFrames + past, from, to, w.ahead + from - first,
                   [&](std::int64_t frame, std::int64_t count, std::int64_t ahead)
                       SUPPLE_RT { visit(*pl.audio.data->stream(), frame, count, ahead); });
    };
    const LaunchState& L = n.launch.now;
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0)
        play(n.players[static_cast<std::size_t>(L.player)], L.anchorSample, L.unanchored,
             INT64_MAX);
    if (L.fade == LaunchState::Fade::Player && L.fadePlayer >= 0)
        play(n.players[static_cast<std::size_t>(L.fadePlayer)], L.fadeAnchorSample,
             L.fadeUnanchored,
             L.fadeStart == kFadeAtNext
                 ? INT64_MAX
                 : outgoingEnd(n, L.fadePlayer, L.fadeAnchorSample, L.fadeStart));
    if (L.fade == LaunchState::Fade::Retiring && L.fadePlayer >= 0 &&
        static_cast<std::size_t>(L.fadePlayer) < n.retiring.size())
        play(n.retiring[static_cast<std::size_t>(L.fadePlayer)], L.fadeAnchorSample,
             L.fadeUnanchored,
             L.fadeStart == kFadeAtNext ? INT64_MAX : L.fadeStart + n.launchFadeFrames);
    for (const PendingSwitch* early : {&n.launch.next, &n.launch.entry, &n.launch.warm})
        if (early->on && early->action.kind == LaunchState::Kind::Clip && early->action.player >= 0)
            play(n.players[static_cast<std::size_t>(early->action.player)],
                 early->action.anchorSample, false, INT64_MAX);
}

// Whether a frozen node's print also holds what went into its effects.
bool printsBeforeFx(const Node& n) SUPPLE_RT {
    return n.frozenAudio->channels() > 2 + static_cast<std::size_t>(n.auxCount);
}

// Every run of a stream the nodes of `cls` read in the `part` of their windows.
template <class Visit>
void eachRun(const Plan& p, NodeClass cls, const Place& at, Windows Reach::* part,
             Visit&& visit) SUPPLE_RT {
    const PlanStreams& streams = p.streams;
    for (const PlanStreams::Item& item : streams.items) {
        const bool live = p.nodes[item.node].live;
        if (!inClass(cls, live)) continue;
        const Reach reach = windowsOf(p, at, item.clip->deviceShift, false, live);
        for (const Window& w : reach.*part)
            itemRuns(*item.clip, w,
                     [&](std::int64_t first, std::int64_t count, std::int64_t ahead) SUPPLE_RT {
                         visit(*itemAudio(*item.clip)->stream(), first, count, ahead);
                     });
    }
    for (const std::size_t i : streams.launched) {
        const Node& n = p.nodes[i];
        if (!inClass(cls, n.live)) continue;
        const Reach reach = windowsOf(p, at, n.timelineShift, false, n.live);
        for (const Window& w : reach.*part) launchedRuns(p, n, w, visit);
    }
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    for (const std::size_t i : streams.prints) {
        const Node& n = p.nodes[i];
        if (!inClass(cls, n.live)) continue;
        const auto print = [&](std::int64_t shift) SUPPLE_RT {
            // (A playrate plan's windows for prints are the device's.)
            const Reach reach = windowsOf(p, at, shift, true, n.live);
            for (const Window& w : reach.*part)
                visit(*n.frozenAudio->stream(), origin + w.from - (p.rateEnabled ? shift : 0),
                      w.to - w.from, w.ahead);
        };
        print(n.timelineShift + n.latChain);
        if (n.latChain > 0 && printsBeforeFx(n)) print(n.timelineShift);
    }
}

// The start of a launched clip, from its anchor on, as runs of its stream: across
// the end of its period, and of its loop in each.
struct Entry {
    struct Run {
        std::int64_t first = 0, count = 0;
    };
    std::array<Run, 4> all{};
    std::size_t count = 0;
    const Run* begin() const { return all.data(); }
    const Run* end() const { return all.data() + count; }
};

Entry entryOf(const Plan& p, const ClipPlayer& pl, std::int64_t after) {
    const std::int64_t reserve = p.rateEnabled ? rateReserve(p, INT64_MIN) : 0;
    const auto first = static_cast<std::int64_t>(std::ceil(
        static_cast<double>(p.block + reserve) * (p.rateEnabled ? model::kMaxPlayrate : 1.)));
    const std::int64_t count = first + after + static_cast<std::int64_t>(kEntrySeconds * p.rate);
    Entry entry;
    playerRuns(pl, 0, 0, pl.once ? std::min(count, pl.periodFrames) : count, 0,
               [&](std::int64_t from, std::int64_t frames, std::int64_t)
                   SUPPLE_RT { entry.all[entry.count++] = {from, frames}; });
    return entry;
}

}  // namespace

void prepareStreams(Plan& p) {
    PlanStreams streams;
    std::set<const DiskStream*> known;
    const auto add = [&](const std::shared_ptr<const SourceAudio>& audio) {
        if (!audio || !audio->stream()) return false;
        if (known.insert(audio->stream().get()).second) streams.all.push_back(audio->stream());
        return true;
    };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Node& n = p.nodes[i];
        for (const Clip& clip : n.clips)
            if (add(itemAudio(clip))) streams.items.push_back({i, &clip});
        bool launched = false;
        for (const std::vector<ClipPlayer>* players : {&n.players, &n.retiring})
            for (const ClipPlayer& pl : *players)
                if (!pl.midi && add(pl.audio.data)) launched = true;
        if (launched) streams.launched.push_back(i);
        if (add(n.frozenAudio)) streams.prints.push_back(i);
        for (const TakeChain& tc : n.takeChains)
            streams.after = std::max(streams.after, tc.latency);
        streams.after = std::max(streams.after, n.launchLead);
    }
    if (streams.all.empty()) {
        p.streams = {};
        return;
    }
    streams.reader = streams.all.front()->reader();
    if (p.rateEnabled) {
        // Half a second holds a stretch's analysis and what it catches up on; a
        // tape's sinc is far shorter. The latencies are device frames, at the
        // fastest rate at most.
        streams.reach =
            8192 +
            (p.rateStretch || p.rateCrossHorizon > 0 ? static_cast<std::int64_t>(p.rate / 2) : 0);
        streams.after = streams.reach;
        streams.before =
            streams.reach +
            static_cast<std::int64_t>(model::kMaxPlayrate *
                                      static_cast<double>(p.rateSourceBehind + p.rateDeviceMargin));
    }
    // (A render that waits for what is missing starts none without warning.)
    DiskPins entries;
    if (p.diskMiss == Miss::Silence)
        for (const std::size_t i : streams.launched)
            for (const ClipPlayer& pl : p.nodes[i].players)
                if (streamed(pl))
                    for (const Entry::Run& run : entryOf(p, pl, streams.after))
                        entries.hold(pl.audio.data->stream(), run.first, run.count);
    streams.entries = std::move(entries);
    p.streams = std::move(streams);  // the pins of an earlier call go after these came
}

bool streamsReady(Plan& p, std::int64_t pos, std::uint32_t n, NodeClass cls,
                  const LoopRange* loop) SUPPLE_RT {
    if (p.awaitsMedia) return false;
    PlanStreams& streams = p.streams;
    if (!streams.reader) return true;
    DiskReader& reader = *streams.reader;
    const Place at = placeOf(p, pos, n, cls, loop);
    const std::int64_t now = reader.now();
    // An executor's pages stay while it goes on asking; a render that waits for
    // what is missing keeps none from making room.
    const bool keep = p.diskMiss == Miss::Silence;
    bool asked = false;
    const auto near = [&]() SUPPLE_RT {
        bool ready = true;
        eachRun(p, cls, at, &Reach::near,
                [&](const DiskStream& stream, std::int64_t first, std::int64_t count, std::int64_t)
                    SUPPLE_RT {
                        asked |= stream.want(first, count, {now, now, 0, keep});
                        ready = ready && stream.ready(first, count);
                    });
        return ready;
    };
    bool ready = near();
    PlanStreams::Ahead& last = streams.ahead[cls == NodeClass::Live ? 1 : 0];
    if (pos < last.pos || pos - last.pos >= kAskEveryFrames || now - last.at >= kAskEveryMs) {
        last = {pos, now};
        eachRun(p, cls, at, &Reach::far,
                [&](const DiskStream& stream, std::int64_t first, std::int64_t count,
                    std::int64_t ahead) SUPPLE_RT {
                    const auto due =
                        now + static_cast<std::int64_t>(
                                  static_cast<double>(std::max<std::int64_t>(ahead, 0)) / at.perMs);
                    asked |= stream.want(first, count, {now, due, at.perMs, keep});
                });
    }
    if (asked) reader.wake();
    if (!ready && keep && reader.patient()) {  // tests
        const rt::ScopedSanctionedSyscall waits;
        ready = reader.waitFor(
            [&] {
                asked = false;
                const bool there = near();
                if (asked) reader.wake();
                return there;
            },
            std::chrono::hours(1));
    }
    return ready;
}

void askAgain(Plan& p, NodeClass cls) SUPPLE_RT {
    p.streams.ahead[cls == NodeClass::Live ? 1 : 0] = {};
}

void awaitStreams(Plan& p, std::int64_t pos, std::uint32_t n, const LoopRange* loop,
                  std::chrono::milliseconds most) {
    if (!p.streams.reader || p.awaitsMedia) return;
    if (streamsReady(p, pos, n, NodeClass::All, loop)) return;
    p.streams.reader->waitFor([&] { return streamsReady(p, pos, n, NodeClass::All, loop); }, most);
}

void awaitEntry(const Plan& p, const Node& node, int player, std::chrono::milliseconds most) {
    if (player < 0 || !p.streams.reader) return;
    const ClipPlayer& pl = node.players[static_cast<std::size_t>(player)];
    if (!streamed(pl)) return;
    const Entry entry = entryOf(p, pl, p.streams.after);
    p.streams.reader->waitFor(
        [&] {
            return std::all_of(entry.begin(), entry.end(), [&](const Entry::Run& run) {
                return pl.audio.data->stream()->ready(run.first, run.count);
            });
        },
        most);
}

const DiskStream* failedStream(const Plan& p) SUPPLE_RT {
    for (const auto& stream : p.streams.all)
        if (stream->failed()) return stream.get();
    return nullptr;
}

}  // namespace supple::engine::detail
