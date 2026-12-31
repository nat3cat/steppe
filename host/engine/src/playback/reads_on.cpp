// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/reads_on.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <tuple>
#include <vector>

#include "launcher/clip_launch.h"
#include "playback/pan.h"

namespace supple::engine::detail {
namespace {

bool sameLevel(double a, double b) SUPPLE_RT {
    return std::fabs(a - b) <= 1e-3 * std::max(std::fabs(a), std::fabs(b));
}

bool samePlugins(const std::vector<Stage>& a, const std::vector<Stage>& b) SUPPLE_RT {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Stage& x, const Stage& y) {
        return x.fx == y.fx && x.instance == y.instance && x.takenOut == y.takenOut &&
               x.latency == y.latency;
    });
}

// Whether one plays on as the other. A split may round its place by a frame.
bool same(const SoundingItem& a, const SoundingItem& b) SUPPLE_RT {
    if (!a.audio != !b.audio || !a.chain != !b.chain) return false;
    if (a.audio && (std::fabs(a.frame - b.frame) > 1.5 || a.audio->mode != b.audio->mode ||
                    !sameAudio(a.audio->data, b.audio->data)))
        return false;
    return sameLevel(a.left, b.left) && sameLevel(a.right, b.right) &&
           (!a.chain || samePlugins(*a.chain, *b.chain));
}

using Sounding = std::span<SoundingItem>;

// Whether what sounds in `before` is another thing in `after`. Notes with an instrument of their
// own that are new there are not: it starts them itself, as anywhere else.
bool differs(Sounding before, Sounding after) SUPPLE_RT {
    // Both have what an edit leaves alone in the same order, so each is looked for behind the last.
    std::size_t at = 0;
    for (const SoundingItem& item : before) {
        std::size_t tried = 0;
        for (; tried < after.size() && (after[at].taken || !same(item, after[at])); ++tried)
            at = at + 1 < after.size() ? at + 1 : 0;
        if (tried == after.size()) return true;
        after[at].taken = true;
    }
    return std::any_of(after.begin(), after.end(),
                       [](const SoundingItem& x) SUPPLE_RT { return x.audio && !x.taken; });
}

// The frame of its audio that `clip` plays `at` samples into its item; below 0 where it has none.
double frameAt(const Clip& clip, double at) SUPPLE_RT {
    const auto frames = static_cast<double>(clip.data->frames());
    double frame = static_cast<double>(clip.offset) + at;
    if (clip.loop && frames > 0) {
        frame = std::fmod(frame, frames);
        return frame < 0 ? frame + frames : frame;
    }
    return frame >= 1 && frame < frames ? frame : -1;
}

// The items of a track that sound at a frame and did before it: what begins or ends just there
// does so in any plan. The song is where `p` has it for that class.
Sounding collect(Node& n, const Plan& p, bool live, std::int64_t pos) SUPPLE_RT {
    const PlayrateTimeline* const clock = p.rateEnabled ? p.timelines[live ? 1 : 0].get() : nullptr;
    std::size_t count = 0;
    const auto add = [&](const SoundingItem& item) SUPPLE_RT {
        if (item.left != 0 || item.right != 0) n.reads.sounding[count++] = item;
    };
    // How far the song is into what starts at `start`, heard `shift` later than it is drawn.
    const auto into = [&](std::int64_t start, std::int64_t shift) SUPPLE_RT {
        return clock ? clock->absolutePosition(pos - shift) - clock->origin() -
                           static_cast<double>(start - shift)
                     : static_cast<double>(p.clockAt(pos, shift, live) - start);
    };
    const auto sounds = [](double at, std::int64_t length)
                            SUPPLE_RT { return at >= 1 && at < static_cast<double>(length); };
    const double silenced = n.silent.gainAt(into(n.itemShift, n.itemShift));
    for (const Clip& c : n.clips) {
        if (c.takeChain >= 0 || c.data->empty()) continue;
        const double at = into(c.start, c.deviceShift);
        if (!sounds(at, c.length)) continue;
        const double frame = frameAt(c, at);
        const double fade = silenced * c.level.fadeAt(at, static_cast<double>(c.length));
        if (frame >= 0) add({&c, nullptr, frame, c.level.gainL * fade, c.level.gainR * fade});
    }
    for (const TakeChain& tc : n.takeChains) {
        if (tc.clipChain) continue;
        const double at = into(tc.start, n.itemShift);
        if (!sounds(at, tc.end - tc.start)) continue;
        double gain = silenced * tc.level.fadeAt(at, static_cast<double>(tc.end - tc.start));
        const double song = at + static_cast<double>(tc.start - n.itemShift);
        if (tc.volume.active()) gain *= dbToGain(tc.volume.atSong(song));
        if (tc.mute.active() && tc.mute.atSong(song) >= .5) gain = 0;
        const auto [left, right] = balanceSides(tc.pan.active() ? tc.pan.atSong(song) / 100 : 0);
        SoundingItem heard{nullptr, tc.chain.empty() ? nullptr : &tc.chain, 0,
                           tc.level.gainL * gain * left, tc.level.gainR * gain * right};
        if (tc.clip >= 0) {
            heard.audio = &n.clips[static_cast<std::size_t>(tc.clip)];
            // (Past its audio its plug-ins may ring on.)
            heard.frame = heard.audio->data->empty() ? -1 : frameAt(*heard.audio, at);
        }
        add(heard);
    }
    return Sounding(n.reads.sounding).first(count);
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

// Whether a frozen track plays another print from here on, or its print from another place: when
// the song waits for another latency.
bool printMoves(const Node& old, const Plan& from, std::int64_t pos, const Node& n, const Plan& to,
                std::int64_t at) SUPPLE_RT {
    const auto moves = [&](std::int64_t before, std::int64_t behind) SUPPLE_RT {
        // (Nearer than a frame it plays the same one, or the next.)
        return std::fabs(from.printFrame(pos, before, old.live) -
                         to.printFrame(at, behind, old.live)) > 1.5;
    };
    return !sameAudio(old.frozenAudio, n.frozenAudio) ||
           moves(old.timelineShift, n.timelineShift) ||
           moves(old.timelineShift + old.latChain, n.timelineShift + n.latChain);
}

// Whether an item with a chain of its own plays something else at the same place in the song. (A
// split may round its own by a frame.)
bool moved(const Node& n, const TakeChain& tc, const Node& old, const TakeChain& otc) SUPPLE_RT {
    const auto clip = [](const Node& node, const TakeChain& chain) SUPPLE_RT {
        return chain.clip < 0 ? nullptr : &node.clips[static_cast<std::size_t>(chain.clip)];
    };
    const Clip *now = clip(n, tc), *was = clip(old, otc);
    if (!now != !was || (now && (now->mode != was->mode || !sameAudio(now->data, was->data))))
        return true;
    const auto begins = [](const Node& node, const TakeChain& chain, const Clip* audio) SUPPLE_RT {
        return chain.start - node.itemShift - (audio ? audio->offset : 0);
    };
    return std::abs(begins(n, tc, now) - begins(old, otc, was)) > 1;
}

// Whether `clip` is what `old` was.
bool goesOnWith(const Clip& clip, const Clip& old) SUPPLE_RT {
    return old.item == clip.item && old.take == clip.take && sameAudio(old.data, clip.data) &&
           old.offset == clip.offset &&
           old.start - old.deviceShift == clip.start - clip.deviceShift && old.loop == clip.loop;
}

// Where in the song the audio of `clip` is over, with what lies against it of the same.
std::int64_t audioUntil(const Clip& clip) SUPPLE_RT {
    const Clip* last = &clip;
    while (last->after && sameAudio(last->after->data, clip.data)) last = last->after;
    return last->start - last->deviceShift + last->length;
}

// Whether `clip` ends elsewhere than `old`, whose converter has already read on from there, where
// the song is at `now`: it has heard silence that `clip` fills, or what is silent now. (The
// converter's place, too, counts on through the passes of a loop.)
bool readTooFar(const Clip& clip, const Clip& old, const PlayrateTimeline& clock,
                double now) SUPPLE_RT {
    const RateClipState& state = *old.reader->rateState;
    if (!state.preserve || !state.primed) return false;  // (tape reads nothing ahead)
    const auto [first, last] = std::minmax({audioUntil(clip), audioUntil(old)});
    if (first == last || (clock.looping() && double(first) >= clock.loopEnd())) return false;
    const double read = state.stretch->inputPosition();
    for (auto pass = clock.cycle(now); pass <= clock.cycle(read); ++pass) {
        const double begun = double(pass) * clock.cycleLength();
        if (begun + double(first) < read && begun + double(last) > now) return true;
    }
    return false;
}

// Whose converter goes on with which item, between two plans with a playrate. Whether one that
// keeps the pitch plays at the playhead and gets another: that is elsewhere in its waves, though it
// plays the same.
bool decideConverters(const Plan& from, const Plan& to, Node& old, Node& n,
                      std::int64_t pos) SUPPLE_RT {
    const PlayrateTimeline& clock = *from.timelines[old.live ? 1 : 0];
    const auto into = [&](const Clip& clip) SUPPLE_RT {
        return clock.absolutePosition(pos + n.leadOf(clip)) - clock.origin() -
               double(clip.start - clip.deviceShift);
    };
    const auto plays = [&](const Clip& clip) SUPPLE_RT {
        const double k = pos == INT64_MIN ? -1 : into(clip);
        return k >= 0 && k < double(clip.length);
    };
    const auto at = [](const Node& node, const Clip* clip)
                        SUPPLE_RT { return static_cast<std::size_t>(clip - node.clips.data()); };
    auto& handedOn = old.reads.handedOn;
    std::fill(handedOn.begin(), handedOn.end(), false);
    // An edit may part a row of items that share a converter, or join two. The one that is heard
    // goes on with the item that plays.
    for (const bool heard : {true, false})
        for (const Clip& clip : n.clips) {
            std::int32_t& converter = n.reads.converters[at(n, clip.reader)];
            if (converter >= 0 || (heard && !plays(clip))) continue;
            for (const Clip& was : old.clips) {
                if (!goesOnWith(clip, was) || handedOn[at(old, was.reader)]) continue;
                if (!to.rateControlsChanged && was.recorded != clip.recorded) continue;
                if (old.leadOf(was) != n.leadOf(clip)) continue;
                if (to.rateControlsChanged && !clip.reader->rateState->previous) continue;
                if (pos != INT64_MIN &&
                    readTooFar(clip, was, clock, clock.phase(pos + n.leadOf(clip))))
                    continue;
                converter = static_cast<std::int32_t>(at(old, was.reader));
                handedOn[at(old, was.reader)] = true;
                break;
            }
        }
    return std::any_of(n.clips.begin(), n.clips.end(), [&](const Clip& clip) SUPPLE_RT {
        return clip.reader->rateState && clip.reader->rateState->preserve &&
               n.reads.converters[at(n, clip.reader)] < 0 && plays(clip) && into(clip) >= 1;
    });
}

}  // namespace

void ReadsOn::clear() SUPPLE_RT {
    launch = {};
    returned = step = printStep = false;
    std::fill(converters.begin(), converters.end(), -1);
    std::fill(chainMoved.begin(), chainMoved.end(), false);
}

void decideReads(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                 std::int64_t pos) SUPPLE_RT {
    // One that comes with a seek places the song anew.
    const bool seeks = to.rateEnabled && to.rateSeekSequence != 0;
    const bool converters = from.rateEnabled && to.rateEnabled && !seeks;
    // One that waits for its audio plays nothing: the output fades there.
    const bool steps = pos != INT64_MIN && from.rateEnabled <= to.rateEnabled && !seeks &&
                       !from.awaitsMedia && !to.awaitsMedia;
    // The song goes on where the old plan had it. The first playrate begins a clock, at a frame of
    // its own.
    const bool begins = to.rateEnabled && !from.rateEnabled;
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live)) continue;
        ReadsOn& reads = n.reads;
        reads.clear();
        Node* const old = findNode(from, n.id);
        if (old && !inClass(fromClass, old->live)) continue;  // another executor ran it
        bool anew = false;
        if (old) {
            reads.launch = launchIn(from, *old, to, n, reads.returned);
            for (std::size_t i = 0; i < n.takeChains.size(); ++i)
                for (const TakeChain& was : old->takeChains)
                    if (was.take == n.takeChains[i].take) {
                        reads.chainMoved[i] = moved(n, n.takeChains[i], *old, was);
                        break;
                    }
            if (converters)
                anew = decideConverters(from, to, *old, n,
                                        fromClass == NodeClass::Live ? INT64_MIN : pos);
        }
        if (!steps || n.rack) continue;
        if (n.frozenAudio) {
            reads.printStep = old && old->frozenAudio &&
                              printMoves(*old, from, pos, n, begins ? to : from,
                                         begins ? to.rateHandDevice : pos);
            continue;
        }
        // A print ends where its track's items begin, and has them in it.
        if (old && old->frozenAudio) continue;
        reads.step = old && (anew || launchedChanges(*old, n));
        if (reads.step || !arranged(reads.launch)) continue;
        const bool live = old                           ? old->live
                          : fromClass == NodeClass::All ? n.live
                                                        : fromClass == NodeClass::Live;
        reads.step = differs(
            old ? collect(*old, from, live, pos) : Sounding{},
            begins ? collect(n, to, n.live, to.rateHandDevice) : collect(n, from, live, pos));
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
