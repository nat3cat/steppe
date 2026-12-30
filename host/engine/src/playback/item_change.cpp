// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/item_change.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <tuple>
#include <vector>

#include "playback/pan.h"
#include "playback/plan_carry.h"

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
        if (item.left != 0 || item.right != 0) n.sounding[count++] = item;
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
    for (TakeChain& tc : n.takeChains) {
        if (tc.clipChain) continue;
        const double at = into(tc.start, n.itemShift);
        if (!sounds(at, tc.end - tc.start)) continue;
        double gain = silenced * tc.level.fadeAt(at, static_cast<double>(tc.end - tc.start));
        if (tc.volume.active()) gain *= dbToGain(tc.volume.at(pos));
        if (tc.mute.active() && tc.mute.at(pos) >= .5) gain = 0;
        const auto [left, right] = balanceSides(tc.pan.active() ? tc.pan.at(pos) / 100 : 0);
        SoundingItem heard{nullptr, tc.chain.empty() ? nullptr : &tc.chain, 0,
                           tc.level.gainL * gain * left, tc.level.gainR * gain * right};
        if (tc.clip >= 0) {
            heard.audio = &n.clips[static_cast<std::size_t>(tc.clip)];
            // (Past its audio its plug-ins may ring on.)
            heard.frame = heard.audio->data->empty() ? -1 : frameAt(*heard.audio, at);
        }
        add(heard);
    }
    return Sounding(n.sounding).first(count);
}

// Whether the launched clip that plays does so otherwise in the new plan, or is gone. (Without
// plug-ins of its own carryLaunch fades that one.)
bool launchedChanges(const Node& old, const Node& n) SUPPLE_RT {
    const LaunchState &was = old.launch.now, &now = n.launch.now;
    if (n.launchReturned && now.fade == LaunchState::Fade::None) return true;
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

bool arranged(const Node& n) SUPPLE_RT {
    const LaunchState& now = n.launch.now;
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

}  // namespace

void smoothItemChanges(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                       std::int64_t pos) SUPPLE_RT {
    // One that comes with a seek places the song anew. One that waits for its audio plays nothing:
    // the output fades there.
    if ((from.rateEnabled && !to.rateEnabled) || (to.rateEnabled && to.rateSeekSequence != 0) ||
        from.awaitsMedia || to.awaitsMedia)
        return;
    // The song goes on where the old plan had it. The first playrate begins a clock, at a frame of
    // its own.
    const bool begins = to.rateEnabled && !from.rateEnabled;
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live) || n.rack) continue;
        Node* const old = findNode(from, n.id);
        if (n.frozenAudio) {
            if (old && inClass(fromClass, old->live) && old->frozenAudio &&
                printMoves(*old, from, pos, n, begins ? to : from,
                           begins ? to.rateHandDevice : pos))
                for (RestartTail& tail : n.printSteps) tail.restart(to.rate, true);
            continue;
        }
        // A print ends where its track's items begin, and has them in it.
        if (old && (!inClass(fromClass, old->live) || old->frozenAudio)) continue;
        if (n.clips.empty() && n.takeChains.empty() &&
            (!old || (old->clips.empty() && old->takeChains.empty() && old->players.empty() &&
                      old->retiring.empty())))
            continue;
        bool changes = old && (n.readsAnew || launchedChanges(*old, n));
        if (!changes && arranged(n)) {
            const bool live = old                           ? old->live
                              : fromClass == NodeClass::All ? n.live
                                                            : fromClass == NodeClass::Live;
            changes = differs(
                old ? collect(*old, from, live, pos) : Sounding{},
                begins ? collect(n, to, n.live, to.rateHandDevice) : collect(n, from, live, pos));
        }
        if (changes)
            for (RestartTail& tail : n.itemSteps) tail.restart(to.rate, true);
    }
}

}  // namespace supple::engine::detail
