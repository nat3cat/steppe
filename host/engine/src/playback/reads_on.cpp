// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/reads_on.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "launcher/clip_launch.h"
#include "playback/pan.h"

namespace supple::engine::detail {
namespace {

// Where in the song an item begins and ends, and where the first frame of its audio would lie.
std::int64_t startOf(const Clip& clip) SUPPLE_RT { return clip.start - clip.deviceShift; }
std::int64_t endOf(const Clip& clip) SUPPLE_RT { return startOf(clip) + clip.length; }
std::int64_t originOf(const Clip& clip) SUPPLE_RT { return startOf(clip) - clip.offset; }

// From where to where in the song an item has audio: one that doesn't loop may begin before that,
// and end after it.
struct Audible {
    std::int64_t from, to;
};
Audible audibleOf(const Clip& clip) SUPPLE_RT {
    const std::int64_t from = startOf(clip), to = std::max(from, endOf(clip));
    const std::int64_t frames = clip.data ? clip.data->frames() : 0;
    if (clip.loop && frames > 0) return {from, to};
    const std::int64_t origin = originOf(clip);
    return {std::clamp(origin, from, to),
            std::clamp(origin + std::min(frames, clip.end), from, to)};
}

// Whether an item has audio where the song is at `song`, and had some before: what begins or ends
// just there does so in any plan.
bool hasAudio(const Clip& clip, double song) SUPPLE_RT {
    const Audible audible = audibleOf(clip);
    return song - double(audible.from) >= 1 && song < double(audible.to);
}

// Whether the audio of two items is the same, and lies at the same place in the song, wherever each
// of them has it. (A split may round its own by a frame, and what loops begin with another pass.)
bool samePlace(const Clip& a, const Clip& b) SUPPLE_RT {
    if (!sameAudio(a.data, b.data)) return false;
    std::int64_t away = std::abs(originOf(a) - originOf(b));
    if (const std::int64_t frames = a.data->frames(); (a.loop || b.loop) && frames > 0) {
        away %= frames;
        away = std::min(away, frames - away);
    }
    return away <= 1;
}

// Where the song is as `p` plays its sample `at`, which may be behind the transport or ahead of it.
double songAt(const Plan& p, bool live, std::int64_t at) SUPPLE_RT {
    return p.rateEnabled ? p.timelines[live ? 1 : 0]->position(at) : double(p.fold(live).song(at));
}

const Clip* clipOf(const Node& n, const TakeChain& tc) SUPPLE_RT {
    return tc.clip < 0 ? nullptr : &n.clips[static_cast<std::size_t>(tc.clip)];
}

// Whether something else comes to an item's chain than did to that of the same take, whose input is
// at `song`.
bool moved(const Node& n, const TakeChain& tc, const Node& old, const TakeChain& otc,
           double song) SUPPLE_RT {
    const Clip *const now = clipOf(n, tc), *const was = clipOf(old, otc);
    if (!now || !was)
        return now || was || std::abs(tc.start - n.itemShift - (otc.start - old.itemShift)) > 1;
    const bool heard = hasAudio(*now, song);
    return heard != hasAudio(*was, song) ||
           (heard && (now->mode != was->mode || !samePlace(*now, *was)));
}

// The first of `in` that `is`, from the one at `at` on and round; null: none. `at` stays there: two
// plans have what an edit leaves alone in the same order, so that each is found behind the last.
template <class T, class Is>
T* findNext(std::span<T> in, std::size_t& at, Is&& is) SUPPLE_RT {
    for (std::size_t tried = 0; tried < in.size(); ++tried, ++at) {
        if (at >= in.size()) at = 0;
        if (is(in[at])) return &in[at];
    }
    return nullptr;
}

// --- converters ---------------------------------------------------------------------------

// The item of the row that `clip` is in which has audio at the song's frame `at`, null where none
// has, and up to where that holds.
struct RowPart {
    const Clip* clip;
    double until;
};
RowPart partAt(const Clip* clip, double at) SUPPLE_RT {
    while (at < double(startOf(*clip)) && clip->before) clip = clip->before;
    while (at >= double(endOf(*clip)) && clip->after) clip = clip->after;
    const Audible audible = audibleOf(*clip);
    if (at < double(audible.from)) return {nullptr, double(audible.from)};
    if (at < double(audible.to)) return {clip, double(audible.to)};
    if (at < double(endOf(*clip))) return {nullptr, double(endOf(*clip))};
    return {nullptr, std::numeric_limits<double>::infinity()};
}

// Whether the rows of two items have the same audio in this part of the song. (Where a file ends
// may be rounded by a frame, as samePlace.)
bool soundAlike(const Clip& a, const Clip& b, double from, double to) SUPPLE_RT {
    while (from < to) {
        const RowPart x = partAt(&a, from), y = partAt(&b, from);
        const double until = std::min(x.until, y.until);
        if (x.clip && y.clip ? !samePlace(*x.clip, *y.clip)
                             : (x.clip || y.clip) && std::min(until, to) - from > 1)
            return false;
        from = until;
    }
    return true;
}

// Whether the converter that plays `was` can go on with `clip` from the device's frame `device` on.
// One that keeps the pitch has read some way ahead, another has a quantum and heard a little around
// it, and what they have there has to be what `clip` and what lies against it have. (The place
// counts on through the passes of a loop.)
bool readsOn(const Clip& clip, const Clip& was, const PlayrateTimeline& clock,
             std::int64_t device) SUPPLE_RT {
    const RateClipState& state = *was.reader->rateState;
    const double now = clock.phase(device), read = state.preserve
                                                       ? state.stretch->inputPosition()
                                                       : clock.phase(device + 2 * kRateQuantum);
    const std::int64_t first = clock.cycle(now), last = clock.cycle(read);
    for (std::int64_t pass = first; pass <= last; ++pass) {
        const double begun = double(pass) * clock.cycleLength();
        if (!soundAlike(clip, was, pass == first ? now - begun : clock.loopStart(),
                        pass == last ? read - begun : clock.loopEnd()))
            return false;
    }
    return true;
}

std::size_t indexOf(const Node& n, const Clip* clip) SUPPLE_RT {
    return static_cast<std::size_t>(clip - n.clips.data());
}

// Whose converter goes on with which item, between two plans with a playrate.
void decideConverters(const Plan& from, const Plan& to, Node& old, Node& n,
                      std::int64_t pos) SUPPLE_RT {
    const PlayrateTimeline& clock = *from.timelines[old.live ? 1 : 0];
    auto& handedOn = old.reads.handedOn;
    std::fill(handedOn.begin(), handedOn.end(), false);
    std::size_t at = 0;
    // The last two rows, by reader, of which one can't go on with what the other's has heard: no
    // item of theirs can, and a row may have thousands.
    std::pair<const Clip*, const Clip*> apart;
    for (const Clip& clip : n.clips) {
        // (An edit may part a row of items that share a converter, or join two. It goes on with the
        // one that has what it has heard.)
        std::int32_t& converter = n.reads.converters[indexOf(n, clip.reader)];
        if (converter >= 0) continue;
        const Clip* const was = findNext(std::span<const Clip>(old.clips), at, [&](const Clip& x) {
            if (handedOn[indexOf(old, x.reader)] || !samePlace(clip, x) ||
                old.leadOf(x) != n.leadOf(clip) ||
                (to.rateControlsChanged ? !clip.reader->rateState->previous
                                        : clip.recorded != x.recorded))
                return false;
            const std::pair<const Clip*, const Clip*> rows{clip.reader, x.reader};
            if (rows == apart) return false;
            if (readsOn(clip, x, clock, pos + n.leadOf(clip))) return true;
            apart = rows;
            return false;
        });
        if (!was) continue;
        converter = static_cast<std::int32_t>(indexOf(old, was->reader));
        handedOn[indexOf(old, was->reader)] = true;
    }
}

// --- steps --------------------------------------------------------------------------------

bool sameLevel(double a, double b) SUPPLE_RT {
    return std::fabs(a - b) <= 1e-3 * std::max(std::fabs(a), std::fabs(b));
}

bool samePlugins(const std::vector<Stage>& a, const std::vector<Stage>& b) SUPPLE_RT {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Stage& x, const Stage& y) {
        return x.fx == y.fx && x.instance == y.instance && x.takenOut == y.takenOut &&
               x.latency == y.latency;
    });
}

// Whether one plays on as the other.
bool same(const SoundingItem& a, const SoundingItem& b) SUPPLE_RT {
    if (!a.audio != !b.audio || !a.chain != !b.chain) return false;
    // (Where the song waits for another latency, each is heard from another place.)
    if (a.audio && (!samePlace(*a.audio, *b.audio) || a.audio->mode != b.audio->mode ||
                    a.audio->deviceShift != b.audio->deviceShift))
        return false;
    return sameLevel(a.left, b.left) && sameLevel(a.right, b.right) &&
           (!a.chain || samePlugins(*a.chain, *b.chain));
}

using Sounding = std::span<SoundingItem>;

// The items of a track that sound where `from`, which plays, has the song at `pos` for that class,
// and did before.
Sounding collect(Node& n, const Plan& from, bool live, std::int64_t pos) SUPPLE_RT {
    const std::int64_t shift = n.itemShift;
    const double song = songAt(from, live, pos - shift);
    std::size_t count = 0;
    const auto add = [&](const SoundingItem& item, double gain) SUPPLE_RT {
        if (gain == 0 || (item.left == 0 && item.right == 0) || (!item.audio && !item.chain))
            return;
        SoundingItem& to = n.reads.sounding[count++] = item;
        to.left *= gain;
        to.right *= gain;
    };
    const double silenced = n.silent.gainAt(song);
    for (const Clip& c : n.clips) {
        if (c.takeChain >= 0 || !hasAudio(c, song)) continue;
        add({&c, nullptr, c.level.gainL, c.level.gainR},
            silenced * c.level.fadeAt(song - double(startOf(c)), double(c.length)));
    }
    for (const TakeChain& tc : n.takeChains) {
        const double at = song - double(tc.start - shift), length = double(tc.end - tc.start);
        if (tc.clipChain || at < 1 || at >= length) continue;
        double gain = silenced * tc.level.fadeAt(at, length);
        if (tc.volume.active()) gain *= dbToGain(tc.volume.atSong(song));
        if (tc.mute.active() && tc.mute.atSong(song) >= .5) gain = 0;
        const auto [left, right] = balanceSides(tc.pan.active() ? tc.pan.atSong(song) / 100 : 0);
        // (Where it has no audio, its plug-ins may ring on.)
        const Clip* const clip = clipOf(n, tc);
        add({clip && hasAudio(*clip, song) ? clip : nullptr, tc.chain.empty() ? nullptr : &tc.chain,
             tc.level.gainL * left, tc.level.gainR * right},
            gain);
    }
    return Sounding(n.reads.sounding).first(count);
}

// Whether what sounds in `before` is another thing in `after`, of `n`. Notes with an instrument of
// their own that are new there are not: it starts them itself, as anywhere else. And what plays on
// is another through another converter that keeps the pitch, which is elsewhere in its waves.
bool differs(Sounding before, Sounding after, const Node& n) SUPPLE_RT {
    std::size_t at = 0;
    for (const SoundingItem& item : before) {
        SoundingItem* const on = findNext(
            after, at, [&](const SoundingItem& x) SUPPLE_RT { return !x.taken && same(item, x); });
        if (!on) return true;
        on->taken = true;
    }
    return std::any_of(after.begin(), after.end(), [&](const SoundingItem& x) SUPPLE_RT {
        if (!x.audio || !x.taken) return x.audio != nullptr;
        if (!n.reads.clock) return false;
        const Clip& reader = *x.audio->reader;
        return reader.rateState->preserve && n.reads.converters[indexOf(n, &reader)] < 0;
    });
}

// Whether the launched clip that plays does so otherwise in the new plan, or is gone. (Without
// plug-ins of its own that one fades.)
bool launchedChanges(const Node& old, const Node& n) SUPPLE_RT {
    const LaunchState &was = old.launch.now, &now = n.reads.launch;
    if (n.reads.returned && now.fade == LaunchState::Fade::None) return true;
    // What still went out is gone.
    if (old.launch.crossfades && was.fade != now.fade) return true;
    if (!was.plays(was.player) || !now.plays(now.player) || was.player < 0 || now.player < 0)
        return false;
    const ClipPlayer& a = old.players[static_cast<std::size_t>(was.player)];
    const ClipPlayer& b = n.players[static_cast<std::size_t>(now.player)];
    if (a.clip != b.clip) return false;
    const auto stages = [](const Node& node, const ClipPlayer& player) SUPPLE_RT {
        return player.chain < 0 ? nullptr
                                : &node.takeChains[static_cast<std::size_t>(player.chain)].chain;
    };
    const auto *ours = stages(old, a), *theirs = stages(n, b);
    if (!ours != !theirs || (ours && !samePlugins(*ours, *theirs))) return true;
    if (a.midi && b.midi) return false;
    const auto played = [](const ClipPlayer& p) SUPPLE_RT {
        return std::tuple(p.midi, p.once, p.muted, p.periodFrames, p.loopOn, p.loopsWhole,
                          p.loopStartFrames, p.loopFrames, p.audio.offset, p.audio.mode);
    };
    return played(a) != played(b) || !sameAudio(a.audio.data, b.audio.data) ||
           a.audio.level != b.audio.level;
}

bool arranged(const LaunchState& now) SUPPLE_RT {
    return now.kind == LaunchState::Kind::Arrangement || now.fade == LaunchState::Fade::Arrangement;
}

// Whether a frozen track plays another print, or its print from another place: when the song waits
// for another latency.
bool printMoves(const Node& old, const Node& n) SUPPLE_RT {
    return !sameAudio(old.frozenAudio, n.frozenAudio) || old.timelineShift != n.timelineShift ||
           old.latChain != n.latChain;
}

}  // namespace

void ReadsOn::clear() SUPPLE_RT {
    launch = {};
    returned = clock = step = printStep = false;
    std::fill(converters.begin(), converters.end(), -1);
    std::fill(chainMoved.begin(), chainMoved.end(), false);
}

void decideReads(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                 std::int64_t pos) SUPPLE_RT {
    // One that comes with a seek places the song anew.
    const bool seeks = to.rateEnabled && to.rateSeekSequence != 0;
    const bool clock = from.rateEnabled && to.rateEnabled && !seeks;
    // One that waits for its audio plays nothing: the output fades there.
    const bool steps = pos != INT64_MIN && from.rateEnabled <= to.rateEnabled && !seeks &&
                       !from.awaitsMedia && !to.awaitsMedia;
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live)) continue;
        ReadsOn& reads = n.reads;
        reads.clear();
        if (n.changesHands) continue;  // another executor ran it
        Node* const old = n.was;
        if (old) {
            reads.launch = launchIn(from, *old, to, n, reads.returned);
            reads.clock = clock;
        }
        // (While the song stands nothing is read. Where it plays on, all of this begins anew.)
        if (old && pos != INT64_MIN) {
            for (std::size_t i = 0; i < n.takeChains.size(); ++i)
                if (const TakeChain& tc = n.takeChains[i]; tc.was)
                    reads.chainMoved[i] =
                        moved(n, tc, *old, *tc.was,
                              songAt(from, old->live, pos - old->inputShift(*tc.was)));
            if (clock) decideConverters(from, to, *old, n, pos);
        }
        if (!steps || n.rack) continue;
        if (n.frozenAudio) {
            reads.printStep = old && old->frozenAudio && printMoves(*old, n);
            continue;
        }
        // A print ends where its track's items begin, and has them in it.
        if (old && old->frozenAudio) continue;
        const bool live = old                           ? old->live
                          : fromClass == NodeClass::All ? n.live
                                                        : fromClass == NodeClass::Live;
        reads.step =
            (old && launchedChanges(*old, n)) ||
            (arranged(reads.launch) && differs(old ? collect(*old, from, live, pos) : Sounding{},
                                               collect(n, from, live, pos), n));
    }
}

void smoothItemChanges(Plan& to, NodeClass cls) SUPPLE_RT {
    for (Node& n : to.nodes) {
        if (!inClass(cls, n.live)) continue;
        if (n.reads.step)
            for (RestartTail& tail : n.itemSteps) tail.restart(to.rate, true);
        if (n.reads.printStep)
            for (RestartTail& tail : n.printSteps) tail.restart(to.rate, true);
    }
}

}  // namespace supple::engine::detail
