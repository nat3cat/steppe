// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/item_change.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <tuple>
#include <vector>

#include "playback/pan.h"
#include "playback/plan_carry.h"

namespace supple::engine::detail {
namespace {

// What an item adds to its track at one frame of the song.
struct Heard {
    const Clip* audio = nullptr;  // null: a take of notes, with an instrument of its own
    const std::vector<Stage>* chain = nullptr;  // the take's plug-ins, if it has any
    double frame = 0;                           // of its audio
    double left = 0, right = 0;                 // its gains
};

bool sameLevel(double a, double b) SUPPLE_RT {
    return std::fabs(a - b) <= 1e-3 * std::max(std::fabs(a), std::fabs(b));
}

bool samePlugins(const std::vector<Stage>& a, const std::vector<Stage>& b) SUPPLE_RT {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Stage& x, const Stage& y) {
        return x.fx == y.fx && x.instance == y.instance;
    });
}

// Whether one plays on as the other. A split may round its place by a frame.
bool same(const Heard& a, const Heard& b) SUPPLE_RT {
    if (!a.audio != !b.audio || !a.chain != !b.chain) return false;
    if (a.audio && (std::fabs(a.frame - b.frame) > 1.5 || a.audio->mode != b.audio->mode ||
                    !sameAudio(a.audio->data, b.audio->data)))
        return false;
    return sameLevel(a.left, b.left) && sameLevel(a.right, b.right) &&
           (!a.chain || samePlugins(*a.chain, *b.chain));
}

// The items of a track that sound at a frame and did before it: what begins or ends just there
// does so in any plan.
struct Sounding {
    static constexpr std::size_t kMost = 32;
    std::array<Heard, kMost> items;
    std::size_t count = 0;
    bool full = false;

    void add(const Heard& heard) SUPPLE_RT {
        if (heard.left == 0 && heard.right == 0) return;
        if (count == kMost)
            full = true;
        else
            items[count++] = heard;
    }
    std::size_t like(const Heard& heard) const SUPPLE_RT {
        return static_cast<std::size_t>(
            std::count_if(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(count),
                          [&](const Heard& x) { return same(x, heard); }));
    }
    // Whether what sounds here is another thing in `next`. Notes with an instrument of their own
    // that are new there are not: it starts them itself, as anywhere else.
    bool differs(const Sounding& next) const SUPPLE_RT {
        if (full || next.full) return false;  // more than can be told apart here: as it comes
        for (std::size_t i = 0; i < count; ++i)
            if (like(items[i]) > next.like(items[i])) return true;
        for (std::size_t i = 0; i < next.count; ++i)
            if (next.items[i].audio && like(next.items[i]) < next.like(next.items[i])) return true;
        return false;
    }
};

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

// `clock`: the song's, which both plans share as one takes over from the other; null without a
// playrate.
void collect(Node& n, const PlayrateTimeline* clock, std::int64_t pos, Sounding& out) SUPPLE_RT {
    // How far the song is into what starts at `start`, heard `shift` later than it is drawn.
    const auto into = [&](std::int64_t start, std::int64_t shift) SUPPLE_RT {
        return clock ? clock->absolutePosition(pos - shift) - clock->origin() -
                           static_cast<double>(start - shift)
                     : static_cast<double>(pos - start);
    };
    const auto sounds = [](double at, std::int64_t length)
                            SUPPLE_RT { return at >= 1 && at < static_cast<double>(length); };
    for (const Clip& c : n.clips) {
        if (c.takeChain >= 0 || c.data->empty()) continue;
        const double at = into(c.start, c.deviceShift);
        if (!sounds(at, c.length)) continue;
        const double frame = frameAt(c, at);
        const double fade = c.level.fadeAt(at, static_cast<double>(c.length));
        if (frame >= 0) out.add({&c, nullptr, frame, c.level.gainL * fade, c.level.gainR * fade});
    }
    for (TakeChain& tc : n.takeChains) {
        if (tc.clipChain) continue;
        const double at = into(tc.start, n.itemShift);
        if (!sounds(at, tc.end - tc.start)) continue;
        double gain = tc.level.fadeAt(at, static_cast<double>(tc.end - tc.start));
        if (tc.volume.active()) gain *= dbToGain(tc.volume.at(pos));
        if (tc.mute.active() && tc.mute.at(pos) >= .5) gain = 0;
        const auto [left, right] = balanceSides(tc.pan.active() ? tc.pan.at(pos) / 100 : 0);
        Heard heard{nullptr, tc.chain.empty() ? nullptr : &tc.chain, 0,
                    tc.level.gainL * gain * left, tc.level.gainR * gain * right};
        if (tc.clip >= 0) {
            heard.audio = &n.clips[static_cast<std::size_t>(tc.clip)];
            // (Past its audio its plug-ins may ring on.)
            heard.frame = heard.audio->data->empty() ? -1 : frameAt(*heard.audio, at);
        }
        out.add(heard);
    }
}

// The launched clip that both plans play, if one of them plays it otherwise. (carryLaunch fades
// one that is gone.)
bool launchedChanges(const Node& old, const Node& n) SUPPLE_RT {
    const LaunchState &was = old.launch.now, &now = n.launch.now;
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
        return std::tuple(p.midi, p.muted, p.periodFrames, p.loopOn, p.loopsWhole,
                          p.loopStartFrames, p.loopFrames, p.audio.offset, p.audio.mode);
    };
    return played(a) != played(b) || !sameAudio(a.audio.data, b.audio.data) ||
           a.audio.level != b.audio.level;
}

bool arranged(const Node& n) SUPPLE_RT {
    const LaunchState& now = n.launch.now;
    return now.kind == LaunchState::Kind::Arrangement || now.fade == LaunchState::Fade::Arrangement;
}

}  // namespace

void smoothItemChanges(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                       std::int64_t pos) SUPPLE_RT {
    // Between plans with a playrate and without one, and to one that comes with a seek, the song
    // is placed anew. One that waits for its audio plays nothing: the output fades there.
    if (from.rateEnabled != to.rateEnabled || (to.rateEnabled && to.rateSeekSequence != 0) ||
        from.awaitsMedia || to.awaitsMedia)
        return;
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live) || n.rack || n.frozenAudio) continue;
        Node* const old = findNode(from, n.id);
        // A print ends where its track's items begin, and has them in it.
        if (old && (!inClass(fromClass, old->live) || old->frozenAudio)) continue;
        if (n.clips.empty() && n.takeChains.empty() &&
            (!old || (old->clips.empty() && old->takeChains.empty() && old->players.empty())))
            continue;
        bool changes = old && launchedChanges(*old, n);
        if (!changes && arranged(n)) {
            const auto* clock = from.rateEnabled
                                    ? from.timelines[(old ? old->live : n.live) ? 1 : 0].get()
                                    : nullptr;
            Sounding before, after;
            if (old) collect(*old, clock, pos, before);
            collect(n, clock, pos, after);
            changes = before.differs(after);
        }
        if (changes)
            for (RestartTail& tail : n.itemSteps) tail.restart(to.rate, true);
    }
}

}  // namespace supple::engine::detail
