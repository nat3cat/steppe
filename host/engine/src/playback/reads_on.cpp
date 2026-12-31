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
#include <vector>

#include "launcher/clip_launch.h"
#include "playback/pan.h"
#include "playback/route_change.h"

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

std::size_t indexOf(const Node& n, const Clip* clip) SUPPLE_RT {
    return static_cast<std::size_t>(clip - n.clips.data());
}

// --- converters ---------------------------------------------------------------------------

// What a row of items has in the song, from one place on.
class RowReader {
  public:
    RowReader(const Clip& clip, double from) SUPPLE_RT
        : row_(clip.row),
          at_(static_cast<std::size_t>(std::upper_bound(row_.begin(), row_.end(), from, endsAfter) -
                                       row_.begin())) {}
    // The item that has audio at `song`, no earlier than where it was asked last; null where none
    // has. And up to where that holds.
    struct Part {
        const Clip* clip;
        double until;
    };
    Part at(double song) SUPPLE_RT {
        while (at_ < row_.size() && !endsAfter(song, row_[at_])) ++at_;
        if (at_ == row_.size()) return {nullptr, std::numeric_limits<double>::infinity()};
        const Clip& clip = *row_[at_];
        const Audible audible = audibleOf(clip);
        if (song < double(audible.from)) return {nullptr, double(audible.from)};
        if (song < double(audible.to)) return {&clip, double(audible.to)};
        return {nullptr, double(endOf(clip))};
    }

  private:
    static bool endsAfter(double song, const Clip* clip) SUPPLE_RT {
        return song < double(endOf(*clip));
    }
    std::span<Clip* const> row_;
    std::size_t at_;
};

// Whether the rows of two items have the same audio in this part of the song. (Where a file ends
// may be rounded by a frame, as samePlace.)
bool soundAlike(const Clip& a, const Clip& b, double from, double to) SUPPLE_RT {
    RowReader left(a, from), right(b, from);
    while (from < to) {
        const RowReader::Part x = left.at(from), y = right.at(from);
        const double until = std::min(x.until, y.until);
        if (x.clip && y.clip ? !samePlace(*x.clip, *y.clip)
                             : (x.clip || y.clip) && std::min(until, to) - from > 1)
            return false;
        from = until;
    }
    return true;
}

// Which converters go on, between two plans with a playrate. Each belongs to a row of items, by the
// one that has it (Clip::reader).
class Converters {
  public:
    Converters(const Plan& from, const Plan& to, Node& old, Node& n, std::int64_t pos) SUPPLE_RT
        : clock_(*from.timelines[old.live ? 1 : 0]),
          stretches_(from.rateStretch),
          changed_(to.rateControlsChanged),
          old_(old),
          n_(n),
          pos_(pos) {
        for (std::size_t i = 0; i < old.clips.size(); ++i)
            old.reads.handedOn[i] = old.clips[i].reader != &old.clips[i];
        std::fill(old.reads.refused.begin(), old.reads.refused.end(), -1);
        std::fill(n.reads.refused.begin(), n.reads.refused.end(), -1);
    }

    void decide() SUPPLE_RT {
        // An item keeps the one that it had, wherever that can go on. (An edit may part a row of
        // items, or join two.)
        auto was = old_.clips.begin();
        for (const Clip& clip : n_.clips) {
            while (was != old_.clips.end() && was->item < clip.item) ++was;
            if (was != old_.clips.end() && was->item == clip.item)
                offer(*was->reader, *clip.reader);
        }
        // What is left goes to an item that has the place of another in the song, from those that
        // sound to those that do. (No track has more of them than the machine can play.)
        auto& handedOn = old_.reads.handedOn;
        for (std::size_t i = 0; i < old_.clips.size(); ++i)
            if (!handedOn[i]) handedOn[i] = !sounds(old_, old_.clips[i]);
        for (const Clip& clip : n_.clips) {
            if (clip.reader != &clip || n_.reads.converters[indexOf(n_, &clip)] >= 0 ||
                !sounds(n_, clip))
                continue;
            for (auto free = handedOn.begin();
                 (free = std::find(free, handedOn.end(), false)) != handedOn.end(); ++free)
                if (offer(old_.clips[static_cast<std::size_t>(free - handedOn.begin())], clip))
                    break;
        }
    }

  private:
    // Up to where in the song it may have read, counted on through the passes of a loop. One that
    // keeps the pitch is well ahead. Another has a quantum, and heard a little around it.
    double readTo(const Clip& was) const SUPPLE_RT {
        return stretches_ && !was.recorded.audio
                   ? was.rateState->stretch->inputPosition()
                   : clock_.phase(pos_ + old_.leadOf(was) + 2 * kRateQuantum);
    }
    bool sounds(const Node& n, const Clip& reader) const SUPPLE_RT {
        const double song = clock_.wrapped(clock_.phase(pos_ + n.leadOf(reader)));
        return RowReader(reader, song).at(song).clip != nullptr;
    }

    // The converter of `was` to `clip`, if neither has another and it can go on there. Two that
    // didn't fit are not compared again for each item of their rows, which may have thousands.
    bool offer(const Clip& was, const Clip& clip) SUPPLE_RT {
        const std::size_t before = indexOf(old_, &was), now = indexOf(n_, &clip);
        std::int32_t &refused = n_.reads.refused[now], &refusedBy = old_.reads.refused[before];
        const auto given = static_cast<std::int32_t>(before), to = static_cast<std::int32_t>(now);
        if (old_.reads.handedOn[before] || n_.reads.converters[now] >= 0 || refused == given ||
            refusedBy == to)
            return false;
        if (!goesOn(was, clip)) {
            refused = given;
            refusedBy = to;
            return false;
        }
        n_.reads.converters[now] = given;
        old_.reads.handedOn[before] = true;
        return true;
    }

    // Whether what it has read from here on is what the row of `clip` has there.
    bool goesOn(const Clip& was, const Clip& clip) const SUPPLE_RT {
        if (old_.leadOf(was) != n_.leadOf(clip) || was.data->channels() != clip.data->channels() ||
            (changed_ ? !clip.rateState->previous : clip.recorded != was.recorded))
            return false;
        const double now = clock_.phase(pos_ + n_.leadOf(clip)), read = readTo(was);
        const std::int64_t first = clock_.cycle(now), last = clock_.cycle(read);
        for (std::int64_t pass = first; pass <= last; ++pass) {
            const double begun = double(pass) * clock_.cycleLength();
            if (!soundAlike(clip, was, pass == first ? now - begun : clock_.loopStart(),
                            pass == last ? read - begun : clock_.loopEnd()))
                return false;
        }
        return true;
    }

    const PlayrateTimeline& clock_;
    const bool stretches_, changed_;
    Node &old_, &n_;
    const std::int64_t pos_;
};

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

// Whether `now` is played by the converter that played `was`. Of those that keep the pitch, every
// other one is elsewhere in the waves. One that doesn't is as good as another.
bool sameConverter(const Node& old, const Clip& was, const Node& n, const Clip& now) SUPPLE_RT {
    return !was.reader->rateState->preserve ||
           n.reads.converters[indexOf(n, now.reader)] ==
               static_cast<std::int32_t>(indexOf(old, was.reader));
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

// Whether what sounds in `old` (null: nothing did) is another thing in `n`. Notes with an
// instrument of their own that are new there are not: it starts them itself, as anywhere else.
bool differs(const Plan& from, Node* old, Node& n, bool live, std::int64_t pos) SUPPLE_RT {
    const Sounding before = old ? collect(*old, from, live, pos) : Sounding{},
                   after = collect(n, from, live, pos);
    std::size_t at = 0;
    for (const SoundingItem& item : before) {
        SoundingItem* const on = findNext(after, at, [&](const SoundingItem& x) SUPPLE_RT {
            return !x.taken && same(item, x) &&
                   (!item.audio || !n.reads.clock || sameConverter(*old, *item.audio, n, *x.audio));
        });
        if (!on) return true;
        on->taken = true;
    }
    return std::any_of(after.begin(), after.end(),
                       [](const SoundingItem& x) SUPPLE_RT { return x.audio && !x.taken; });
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
    static_cast<LaunchReads&>(*this) = {};
    clock = step = printStep = false;
    warmSwitch = INT64_MAX;
    std::fill(converters.begin(), converters.end(), -1);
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
            static_cast<LaunchReads&>(reads) = launchIn(from, *old, to, n);
            if (n.rack && old->rack) decideFeeds(*old->rack, *n.rack);
            // (While the song stands nothing is read. Where it plays on, all of this begins anew.)
            const bool reading = pos != INT64_MIN;
            for (TakeChain& tc : n.takeChains)
                if (tc.was && tc.was->active && !tc.clipChain)
                    enterTakeChain(tc, reading && moved(n, tc, *old, *tc.was,
                                                        songAt(from, old->live,
                                                               pos - old->inputShift(*tc.was))));
            reads.clock = clock;
            if (clock) decideLaunchReaders(to, n);
            if (clock && reading) Converters(from, to, *old, n, pos).decide();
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
        reads.step = (old && launchedChanges(*old, n)) ||
                     (arranged(reads.launch) && differs(from, old, n, live, pos));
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
