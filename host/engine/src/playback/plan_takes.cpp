// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio items, and the items and launched clips that play through a take
// chain of their own (ADR-0096, ADR-0097).
#include "playback/plan_takes.h"

#include <algorithm>
#include <cmath>
#include <span>

#include "launcher/clip_launch.h"
#include "midi/track_midi.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"
#include "playback/plan_process.h"
#include "playback/plan_stage_run.h"
#include "playrate/rate_sources.h"

namespace supple::engine::detail {

ItemLevel levelOf(double gainDb, const model::Take& take, const model::Fade& fadeIn,
                  const model::Fade& fadeOut, double rate) {
    ItemLevel level;
    const double g = dbToGain(gainDb) * dbToGain(take.gainDb) * (take.phaseInvert ? -1.0 : 1.0);
    const auto [l, r] = balanceSides(take.pan / 100.0);
    level.gainL = g * l;
    level.gainR = g * r;
    level.fadeIn = time::samplesAt(fadeIn.length, rate);
    level.fadeOut = time::samplesAt(fadeOut.length, rate);
    level.fadeInShape = fadeIn.shape;
    level.fadeOutShape = fadeOut.shape;
    level.fadeInCurve = fadeIn.curve;
    level.fadeOutCurve = fadeOut.curve;
    return level;
}

namespace {

// Calls part(t, end, heard) for each part of the frames [from, to), the clip at t + shift, that is
// inside the clip and is played from one place on; it returns how far it got.
template <class Part>
void sourceParts(const Clip& c, std::int64_t from, std::int64_t to, std::int64_t shift,
                 Part&& part) SUPPLE_RT {
    const std::int64_t frames = c.data->frames();
    from = std::max(from, c.start - shift);
    to = std::min(to, c.start + c.length - shift);
    for (std::int64_t t = from; t < to;) {
        const std::int64_t k = t + shift - c.start;
        const Heard heard = c.heardAt(k);
        const std::int64_t end = heard.until - k < to - t ? t + (heard.until - k) : to;
        if (!heard.seam && heard.frame < 0)  // before its audio begins
            t = std::min(end, t - heard.frame);
        else if (!heard.seam && heard.frame >= frames)
            t = end;
        else
            t = part(t, end, heard);
    }
}
// The samples of `heard` that lie together in memory.
SourceAudio::Run runOf(const Clip& c, std::size_t channel, const Heard& heard,
                       Miss miss) SUPPLE_RT {
    if (!heard.seam) return c.data->run(channel, heard.frame, miss);
    return {heard.seam->channels[channel].data(), 0,
            static_cast<std::int64_t>(heard.seam->frames())};
}

// playClip's frames [from, to) of the block at `pos`, the clip at t + shift.
void playSpan(Clip& c, const ChainAudio& into, std::int64_t pos, std::int64_t from, std::int64_t to,
              std::int64_t shift, Miss miss) SUPPLE_RT {
    const std::size_t right = c.data->channels() > 1 ? 1 : 0;
    const auto pair = [&](std::int64_t t, std::int64_t stop, const Heard& heard) SUPPLE_RT {
        const std::int64_t f = heard.frame;
        const auto left = runOf(c, 0, heard, miss);
        const auto other = right ? runOf(c, right, heard, miss) : left;
        const std::int64_t end = std::min(stop, t + (left.to - f));
        if (!left.data || !other.data) return end;
        const float* const ls = left.data + (f - left.from);
        const float* const rs = other.data + (f - other.from);
        for (std::int64_t n = 0; t < end; ++t, ++n) {
            const std::int64_t k = t + shift - c.start;  // sample within the item
            float l = ls[n], r = rs[n];
            applyChannelMode(c.mode, l, r);
            const double fade = c.level.fadeAt(double(k), double(c.length));
            const auto i = static_cast<std::size_t>(t - pos);
            into.pair.l[i] += static_cast<float>(static_cast<double>(l) * c.level.gainL * fade);
            into.pair.r[i] += static_cast<float>(static_cast<double>(r) * c.level.gainR * fade);
        }
        return end;
    };
    sourceParts(c, from, to, shift, pair);
    for (std::size_t ch = 2; ch < std::min(c.data->channels(), into.more.size() + 2); ++ch) {
        float* const out = into.more[ch - 2].data();
        sourceParts(c, from, to, shift,
                    [&](std::int64_t t, std::int64_t stop, const Heard& heard) SUPPLE_RT {
                        const std::int64_t f = heard.frame;
                        const auto run = runOf(c, ch, heard, miss);
                        const std::int64_t end = std::min(stop, t + (run.to - f));
                        if (run.data)
                            for (std::int64_t i = t; i < end; ++i)
                                out[i - pos] += run.data[f - run.from + (i - t)];
                        return end;
                    });
    }
}

}  // namespace

// An audio item's samples for [pos, pos + n), added into `into`.
void playClip(Plan& p, Clip& c, const ChainAudio& into, std::int64_t pos, std::uint32_t n,
              std::int64_t shift, bool live) SUPPLE_RT {
    if (p.rateEnabled) {
        playRateClip(p, c, into, pos, n, shift, live);
        return;
    }
    // Timeline sample t plays the clip at t + shift (a take chain's input runs its latency
    // ahead), all of a block in one pass of the loop (untilPasses).
    if (c.data->empty()) return;
    const std::int64_t input = pos + shift - c.deviceShift;
    playSpan(c, into, pos, pos, pos + n, shift + p.fold(live).song(input) - input, p.diskMiss);
}

namespace {

// When an item's take chain runs: from the frame in which its input comes to the item until its
// output has left it. In a loop the input can be passes ahead of the output, and what comes in for
// the next pass before this one is over makes one run of the two. The frames asked for are of one
// block, in which no pass begins, neither at the input nor at the output (untilPasses, rateUntil).
class ItemRun {
  public:
    ItemRun(const Plan& p, const Node& node, const TakeChain& tc) SUPPLE_RT
        : clock_(p.rateEnabled ? p.timelines[node.live ? 1 : 0].get() : nullptr),
          fold_(p.fold(node.live)),
          output_(node.itemShift),
          input_(node.inputShift(tc)),
          start_(tc.start - node.itemShift),
          end_(tc.end - node.itemShift) {}
    // Whether it runs in the frame at `device`.
    bool at(std::int64_t device) const SUPPLE_RT {
        if (!clock_) return fold_.meets(device - output_, output_ - input_ + 1, start_, end_);
        const bool looped =
            double(start_) < clock_->loopEnd() && double(end_) > clock_->loopStart();
        const auto passes = clock_->cycle(clock_->phase(device - input_)) -
                            clock_->cycle(clock_->phase(device - output_));
        const bool before = !past(end_, device - output_), begun = past(start_, device - input_);
        return passes == 0 ? before && begun : looped && (passes > 1 || before || begun);
    }
    // The first of the `n` frames from `device` on in which it runs: `n` if it runs in none.
    std::uint32_t begins(std::int64_t device, std::uint32_t n) const SUPPLE_RT {
        if (at(device)) return 0;
        const std::uint32_t begun = reaches(start_, device - input_, n);
        return begun < n && at(device + begun) ? begun : n;
    }
    // The first of them in which its output has left the item: `n` if it does in none.
    std::uint32_t leaves(std::int64_t device, std::uint32_t n) const SUPPLE_RT {
        return reaches(end_, device - output_, n);
    }

  private:
    bool past(std::int64_t place, std::int64_t device) const SUPPLE_RT {
        return clock_->absolutePosition(device) >= double(place) + clock_->origin();
    }
    std::uint32_t reaches(std::int64_t place, std::int64_t device,
                          std::uint32_t n) const SUPPLE_RT {
        if (!clock_)
            return static_cast<std::uint32_t>(
                std::clamp<std::int64_t>(place - fold_.song(device), 0, n));
        std::uint32_t frame = past(place, device + n - 1) ? 0 : n;
        while (frame < n && !past(place, device + frame)) ++frame;
        return frame;
    }
    const PlayrateTimeline* clock_;  // on a playrate plan
    const LoopFold& fold_;
    std::int64_t output_, input_;  // how far behind the transport they are
    std::int64_t start_, end_;     // of the item in the song
};

// Whether a take chain's instrument begins to hear its notes here: it is new, or was reset,
// while the chain plays on.
bool takeJoins(TakeChain& tc, const void* self) SUPPLE_RT {
    if (tc.noteTarget < 0) return false;
    Stage& st = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
    if (stageUnavailable(st, self) || !beginsToHear(st)) return false;
    tc.held.fill(0);
    return true;
}

// What an edit has changed of the notes and the controllers that a take chain's instrument holds.
void mendTake(const Plan& p, const Node& node, TakeChain& tc, std::int64_t pos) SUPPLE_RT {
    Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
    InputNotes held(target, tc.chasing);
    tc.past.mend(
        tc.chasing,
        [&](StreamPast& past) SUPPLE_RT {
            takePast(p, node, tc, pos, past);
            if (!tc.clipChain) return;
            // An item's note is over by its place in the song (releaseVoices). A clip's has none:
            // what the clip doesn't hold there now ends.
            for (auto* voices : {&target.voices, &target.pendingVoices})
                for (HeldVoice& v : *voices)
                    if (!v.live && v.sourceId >= 0 && !past.plays(v.sourceId)) v.release = true;
            releaseVoices(target, true, true);
        },
        [&](const host::Event& e) SUPPLE_RT { held.add(e); });
}

// What a plug-in still holds of the notes that another hears now ends, and its controllers go back
// to rest: as many as the block has room for, the others in the next.
void letGo(Stage& st, const void* self) SUPPLE_RT {
    if (!st.letsGo || stageUnavailable(st, self)) return;
    const auto room = [&]() SUPPLE_RT { return st.blockEvents.size() < st.blockEvents.capacity(); };
    for (; !st.voices.empty() && room(); st.voices.pop_back()) {
        const HeldVoice& voice = st.voices.back();
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.port = voice.port;
        off.channel = voice.channel;
        off.key = voice.key;
        off.noteId = voice.noteId;
        st.blockEvents.push_back(off);
    }
    st.releases = st.blockEvents.size();
    st.letsGo = !st.voices.empty();
    for (std::size_t at = 0; at < Resting::kPlaces; ++at) {
        std::uint16_t& moved = st.leaves[at / Resting::kKinds];
        const auto bit = static_cast<std::uint16_t>(1u << (at % Resting::kKinds));
        if (!(moved & bit)) continue;
        if (!room()) {
            st.letsGo = true;
            return;
        }
        moved = static_cast<std::uint16_t>(moved & ~bit);
        st.blockEvents.push_back(Resting::event(at));
    }
}

// A take chain entered (again): its stages start fresh, as if they had never run, and are sent
// what their envelopes and their modulation have there.
void restartTakeChain(TakeChain& tc, const void* self) SUPPLE_RT {
    tc.active = true;
    tc.past.edited = false;
    for (Stage& st : tc.chain) {
        st.voices.clear();
        st.sleeping = st.letsGo = false;
        st.songNext = std::numeric_limits<double>::quiet_NaN();
        st.levels.restart();
        clearStageDelays(st);
        for (ChainStep& step : st.steps) step = {};
        st.modRunStart = true;
        for (ParamLane& ln : st.lanes) ln.forget(false);
        if (!stageUnavailable(st, self)) st.instance->reset();
    }
    tc.held.fill(0);
    tc.chasing.moved.fill(0);
}

// Its first `count` stages in place on its channels, with what its note target holds.
bool runTakeChain(Plan& p, TakeChain& tc, std::size_t count, const SongClock& song, std::uint32_t n,
                  const host::Transport& transport, const void* self) SUPPLE_RT {
    for (std::size_t k = 0; k < count; ++k) {
        Stage& st = tc.chain[k];
        const ReportsOfPart reports(st, 0);
        smoothBefore(tc.chain, st, tc.audio(), n);
        enterGroup(tc.chain, st, tc.audio(), n);
        if (st.keyed) {
            clearKey(st, n);
            addKeyPins(st, tc.audio(), n);
        }
        if (!runChainStage(p, tc.chain, st, tc.audio(), n, transport, song, self)) return false;
        if (static_cast<int>(k) == tc.noteTarget) trackVoices(st, &tc.held);
    }
    return true;
}

// The frames of the block at `pos` in which a chain's item is over in the loop's pass, while its
// input goes on into the next one.
SongClock::Between betweenPasses(const Plan& p, const Node& node, const TakeChain& tc,
                                 std::int64_t pos, std::uint32_t n) SUPPLE_RT {
    SongClock::Between between;
    between.end = tc.end - node.itemShift;
    if (!p.rateEnabled) {
        const LoopFold& fold = p.fold(node.live);
        const std::int64_t here = pos - node.itemShift;
        const std::optional<std::int64_t> start = fold.next(here);
        if (!start) return between;
        between.start = *start;
        between.over = pos + between.end - fold.song(here);  // (the block is in one pass)
        return between;
    }
    const PlayrateTimeline& clock = *p.timelines[node.live ? 1 : 0];
    if (!clock.looping()) return between;
    const auto over = [&](std::int64_t device) SUPPLE_RT {
        return clock.position(device - node.itemShift) >= double(between.end);
    };
    between.start = static_cast<std::int64_t>(std::ceil(clock.loopStart()));
    std::int64_t at = pos;
    while (at < pos + n && !over(at)) ++at;
    between.over = at;
    while (at < pos + n && over(at)) ++at;
    between.again = at;
    return between;
}

// A take chain's block: its source (the clip, or its MIDI for its instrument)
// runs `latency` ahead through its stages; the output, cut to the item's span
// with the item and take gain, pan, fades and the take's envelopes, is added
// to the track's sum. Outside its span it does not run (ItemRun); it starts
// fresh (plugins reset) each time it is entered, at that very frame, so that
// an oscillator in it plays the same in blocks of every size.
//
// A clip launcher clip's chain: its input, the node's launch lead ahead, reads
// the player as the launch state stands on that side (prelaunch); its output,
// delayed back to the switch, is weighed as launchAudio weighs a player's, with
// the clip's and take's gain and pan and the take's envelopes at the clip
// position heard. It runs while its clip is coming in, plays or fades out,
// fresh each time it starts.
bool processClipChain(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                      const host::Transport& transport, const void* self) SUPPLE_RT {
    for (Stage& st : tc.chain) {
        st.blockEvents.clear();
        st.outEvents.clear();
    }
    const double clock0 = launchClock(p, node, pos);
    const ClipChainInput in =
        transport.playing ? clipChainInput(node, tc.player) : ClipChainInput{};
    if (!transport.playing || (!in.on && !clipChainHeard(node, tc.player, clock0))) {
        skipModulation(tc.chain, n);
        tc.active = false;
        tc.inputPlayer = -1;
        tc.inputAnchor = INT64_MIN;
        return true;
    }
    const bool starting = !tc.active;
    if (!tc.active) {
        restartTakeChain(tc, self);
        tc.delay.clear(static_cast<std::uint32_t>(tc.delay.l.size()));
        tc.delayAt = 0;
        tc.inputPlayer = -1;
        tc.inputAnchor = INT64_MIN;
        std::fill(tc.inputSteps.begin(), tc.inputSteps.end(), RestartTail{});
    }
    for (Stage& st : tc.chain) letGo(st, self);
    const bool joins = takeJoins(tc, self) && !starting;
    if (joins) tc.chasing.restart();
    const ClipPlayer& pl = node.players[static_cast<std::size_t>(tc.player)];
    const std::int64_t lead = node.launchLead;
    const int inputPlayer = in.on ? tc.player : -1;
    const std::int64_t inputAnchor = in.on ? in.anchorSample : INT64_MIN;
    const bool switched = inputPlayer != tc.inputPlayer || inputAnchor != tc.inputAnchor;
    tc.audio().clear(n);
    if (!pl.midi) {
        clipChainAudio(p, node, tc, in, pos, lead, n);
        const bool glides = switched && in.again && tc.inputPlayer >= 0;
        const int steps = std::min(static_cast<int>(tc.inputSteps.size()), tc.audio().channels());
        for (int c = 0; c < steps; ++c) {
            RestartTail& step = tc.inputSteps[static_cast<std::size_t>(c)];
            if (glides) step.restart(p.rate, true);
            step.run(tc.audio().channel(c), n);
        }
    }
    // (Launched again in a later pass of the loop, a clip may have the anchor it had. Its audio
    // goes on there, but of its notes none is held over a launch.)
    const bool launched = switched || (tc.inputUnanchored && in.on && !in.unanchored);
    if (tc.noteTarget >= 0 && pl.midi) {
        Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
        if (!stageQuarantined(target)) {
            // What it held ends where its input switched (heard at the switch).
            if (launched && tc.inputPlayer >= 0) {
                releaseVoices(target, true);
                tc.held.fill(0);
            }
            // On a playrate plan its first frame reaches back to a new anchor.
            const ClipWindow from = launched            ? ClipWindow::Anchor
                                    : starting || joins ? ClipWindow::Here
                                                        : ClipWindow::After;
            // (One that only fades out has no input to be told by.)
            if (from == ClipWindow::After && in.on) mendTake(p, node, tc, pos);
            clipChainMidi(p, node, tc, in, pos, lead - target.before, n, target, from);
        }
    }
    tc.inputPlayer = inputPlayer;
    tc.inputAnchor = inputAnchor;
    tc.inputUnanchored = in.on && in.unanchored;
    // Its plug-ins' envelopes, in clip time, on each stage's input side, then
    // their modulation on the node's grid.
    const SongClock clock = p.songAt(pos, true, node.live);
    for (Stage& st : tc.chain) {
        const ClipLaneSource source{&p, &node, tc.player, in, pos, lead - st.before};
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), &p, &source,
                      &node.midiSortScratch);
        modulateStage(p, st, clock, n, time::samplesAt(p.startSeconds, p.rate), self,
                      &node.midiSortScratch);
    }
    if (!runTakeChain(p, tc, tc.chain.size(), clock, n, transport, self)) return false;
    const bool enveloped = tc.volume.active() || tc.pan.active() || tc.mute.active();
    const std::size_t d = tc.delay.l.size();
    Stereo& into = node.postItems ? node.items : node.sum;
    for (std::uint32_t i = 0; i < n; ++i) {
        float l = tc.buf.l[i], r = tc.buf.r[i];
        if (d > 0) {  // back to the switch: the lead less its own latency
            std::swap(l, tc.delay.l[tc.delayAt]);
            std::swap(r, tc.delay.r[tc.delayAt]);
            tc.delayAt = tc.delayAt + 1 == d ? 0 : tc.delayAt + 1;
        }
        // The song position heard at this frame (fractional under a rate).
        const double song = launchClock(p, node, pos + i);
        double g = launchWeight(node, tc.player, song);
        if (g == 0.0) continue;
        g *= clipChainFade(node, tc.player, song);  // its own fades, after the chain
        double gl = tc.level.gainL, gr = tc.level.gainR;
        std::int64_t ticks = 0;
        if (enveloped && clipChainTicks(p, node, tc.player, song, ticks)) {
            if (tc.volume.active()) g *= dbToGain(tc.volume.at(ticks));
            if (tc.mute.active() && tc.mute.at(ticks) >= .5) g = 0.0;
            if (tc.pan.active()) {
                const auto [sl, sr] = balanceSides(tc.pan.at(ticks) / 100.0);
                gl *= sl;
                gr *= sr;
            }
        }
        into.l[i] += static_cast<float>(static_cast<double>(l) * gl * g);
        into.r[i] += static_cast<float>(static_cast<double>(r) * gr * g);
    }
    return true;
}

// It doesn't run, for `n` frames of the block that are not heard otherwise.
void restTakeChain(TakeChain& tc, std::uint32_t n) SUPPLE_RT {
    skipModulation(tc.chain, n);
    tc.active = false;
}

std::uint32_t untilLeft(const ItemRun& run, std::int64_t pos, std::uint32_t n) SUPPLE_RT {
    const std::uint32_t left = run.leaves(pos, n);
    return left > 0 && left < n && !run.at(pos + left) &&
                   run.begins(pos + left, n - left) < n - left
               ? left
               : n;
}

// What a take's chain hears in `n` frames of the device from `pos` on, in which it runs: its input
// that comes there, through its first `count` stages into its buffers.
struct TakeBlock {
    Plan& p;
    Node& node;
    TakeChain& tc;
    const ItemRun& run;
    const host::Transport& transport;
    const void* self;
    // Of a time before the block (catchUp), and where the song starts then (SongClock).
    bool before = false;
    std::int64_t starts = SongClock(0).starts;

    void play(std::int64_t pos, std::uint32_t n) const SUPPLE_RT {
        tc.audio().clear(n);
        if (tc.clip >= 0)
            playClip(p, node.clips[static_cast<std::size_t>(tc.clip)], tc.audio(), pos, n,
                     tc.latency, node.live);
    }
    void notes(std::int64_t pos, std::uint32_t n, bool starting) const SUPPLE_RT;
    // `from`: how far behind the start of its node's block it begins.
    bool hear(std::int64_t pos, std::uint32_t n, std::size_t count,
              std::uint32_t from = 0) const SUPPLE_RT;
};

void TakeBlock::notes(std::int64_t pos, std::uint32_t n, bool starting) const SUPPLE_RT {
    Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
    const std::int64_t shift = node.notesShift(tc);
    const double at = mappedAt(p, node.live, pos, shift);
    // A note is over when its input side has left the note's span.
    releaseVoices(target, true, true, static_cast<std::int64_t>(at));
    bool again = false;
    if (p.rateEnabled) {
        tc.inputNext = INT64_MIN;
    } else {
        const std::int64_t song = static_cast<std::int64_t>(at) - shift;
        again = !starting && song < tc.inputNext;
        tc.inputNext = song + n;
        if (starting || again) tc.chasing.due = true;
    }
    // What it catches up with comes in its turn: nothing is due late.
    if (before && tc.chasing.due) tc.chasing.joins = true;
    mendTake(p, node, tc, pos);
    if (p.rateEnabled)
        rateEvents(p, node.live, streamOf(tc), target, pos, n, shift);
    else
        unityTakeEvents(p, node.live, tc, target, shift, pos, n, again);
}

bool TakeBlock::hear(std::int64_t pos, std::uint32_t n, std::size_t count,
                     std::uint32_t from) const SUPPLE_RT {
    const bool starting = !tc.active;
    if (starting) restartTakeChain(tc, self);
    for (Stage& st : std::span(tc.chain).first(count)) letGo(st, self);
    if (tc.noteTarget >= 0 && static_cast<std::size_t>(tc.noteTarget) < count) {
        if (takeJoins(tc, self) && !starting) {
            tc.chasing.joins = !tc.chasing.due;
            tc.chasing.restart();
        }
        notes(pos, n, starting);
    }
    // What its curves are read at, on the way into the loop's next pass.
    SongClock song = p.songAt(pos - from, true, node.live).after(from);
    song.between = betweenPasses(p, node, tc, pos, n);
    song.before = before;
    song.starts = starts;
    for (Stage& st : std::span(tc.chain).first(count)) {  // then their modulation
        automateStage(st, song, n, time::samplesAt(p.startSeconds, p.rate), &p, nullptr,
                      &node.midiSortScratch);
        modulateStage(p, st, song, n, time::samplesAt(p.startSeconds, p.rate), self,
                      &node.midiSortScratch);
    }
    if (!runTakeChain(p, tc, count, song, n, transport, self)) return false;
    if (!run.at(pos + n - 1)) restTakeChain(tc, 0);
    return true;
}

// The frames of its input that a chain, not at rest, still has to hear before the block at `pos`.
// One that is entered there though its item came to it before begins amid it: where the song
// starts, or where an edit has brought it.
std::int64_t lacksAt(const ItemRun& run, const TakeChain& tc, std::int64_t pos) SUPPLE_RT {
    if (tc.chain.empty() || (tc.active && tc.chain.front().lacks == 0)) return 0;
    if (!run.at(pos)) return 0;
    return tc.active ? tc.chain.front().lacks : run.at(pos - 1) ? tc.latency : 0;
}

// Whether it can hear frames before the device's next: not through a stretch converter, which runs
// forward only.
bool goesBack(const Plan& p, const Node& node, const TakeChain& tc) SUPPLE_RT {
    if (!p.rateEnabled || tc.clip < 0) return true;
    // (Clips that lie against each other share a reader, and its state.)
    const RateClipState& s = *node.clips[static_cast<std::size_t>(tc.clip)].reader->rateState;
    return !s.preserve && !(s.previous && s.previous->preserve);
}

// The effects of a take hold its sound back, so their input runs ahead of what they play. A chain
// that begins amid its item, or that a new plan has moved, hears here, before the block at `pos`,
// the `lacks` frames of it that it would have heard by now: the item sounds from this block's first
// frame on. What it plays meanwhile is not heard. What its plug-ins say of their parameters is the
// block's, at its start. In a chain that plays on, each stage comes in where it lacks something:
// the first one first, the others with it or later (carryTakeChain).
bool catchUp(TakeBlock block, std::int64_t pos, std::int64_t lacks) SUPPLE_RT {
    Plan& p = block.p;
    TakeChain& tc = block.tc;
    const bool live = block.node.live;
    block.before = true;
    if (!tc.active) {
        block.starts = pos - block.node.itemShift;
        tc.chasing.restart();
    }
    // Where its notes go back, that is not another pass.
    if (tc.noteTarget >= 0 &&
        tc.chain[static_cast<std::size_t>(tc.noteTarget)].enters != Stage::Enters::GoesOn)
        tc.inputNext = INT64_MIN;
    for (std::int64_t at = pos - lacks; at < pos;) {
        std::size_t count = 0;
        while (count < tc.chain.size() && tc.chain[count].lacks >= pos - at) ++count;
        const std::int64_t next = count < tc.chain.size() ? tc.chain[count].lacks : 0;
        auto k = static_cast<std::uint32_t>(std::min<std::int64_t>(pos - next - at, p.block));
        if (p.rateEnabled)
            k = std::min(k, 64 - static_cast<std::uint32_t>(
                                     static_cast<std::uint64_t>(at - p.rateOrigin) & 63));
        k = untilLeft(block.run, at, inOnePass(p, at, k, live));
        const std::uint32_t from = block.run.begins(at, k);
        if (from > 0) restTakeChain(tc, 0);  // (before the block)
        if (from < k) {
            if (!tc.active && at + from > pos - lacks) {  // its item begins there: all of it starts
                for (Stage& st : tc.chain) st.lacks = lacks;
                count = tc.chain.size();
            }
            block.play(at + from, k - from);
            if (!block.hear(at + from, k - from, count)) return false;
        }
        for (Stage& st : tc.chain) {
            st.blockEvents.clear();
            for (host::OutputEvent& e : st.outEvents.storage.first(st.outEvents.count)) e.time = 0;
        }
        at += k;
        beginPasses(p, std::span(tc.chain).first(count), at - k, at, live);
    }
    return true;
}

// It plays on without: what comes to it from now on has to get through what is new in it first.
// That is silence, and what follows it rises.
void goWithout(TakeChain& tc, double rate) SUPPLE_RT {
    std::int64_t silent = 0;
    for (std::size_t first = 0, end = 0; first < tc.chain.size(); first = end) {
        end = unitEnd(tc.chain, first);
        const auto unit = std::span(tc.chain).subspan(first, end - first);
        if (std::ranges::all_of(unit, [](const Stage& st) SUPPLE_RT {
                return st.enters == Stage::Enters::First;
            })) {
            silent += unitLatency(tc.chain, first, end);
            continue;
        }
        if (silent > 0 || unit.front().lacks > 0)
            for (ChainStep& step : unit.front().steps) step.tail.restart(rate, true, silent);
        silent = 0;
    }
    for (RestartTail& tail : tc.ends) tail.restart(rate, true, silent);
}

}  // namespace

std::uint32_t untilLeft(const Plan& p, const Node& node, std::int64_t pos,
                        std::uint32_t n) SUPPLE_RT {
    for (const TakeChain& tc : node.takeChains)
        if (!tc.clipChain) n = untilLeft(ItemRun(p, node, tc), pos, n);
    return n;
}

void shareCatchUp(Plan& p, NodeClass cls, std::int64_t pos, std::int64_t& left) SUPPLE_RT {
    const auto each = [&](auto&& chain) SUPPLE_RT {
        for (Node& n : p.nodes)
            if (inClass(cls, n.live))
                for (TakeChain& tc : n.takeChains)
                    if (!tc.clipChain) chain(n, tc);
    };
    // The longest wait of those that have not been asked yet and that there is room for.
    std::int64_t most = 0;
    each([&](const Node& n, TakeChain& tc) SUPPLE_RT {
        tc.asks = goesBack(p, n, tc) ? lacksAt(ItemRun(p, n, tc), tc, pos) : 0;
        tc.refused = tc.asks > 0;
        if (tc.asks <= left) most = std::max(most, tc.asks);
    });
    while (most > 0) {
        std::int64_t next = 0;
        each([&](const Node&, TakeChain& tc) SUPPLE_RT {
            if (tc.asks == most && most <= left) {
                tc.refused = false;
                left -= most;
            } else if (tc.asks < most && tc.asks <= left) {
                next = std::max(next, tc.asks);
            }
        });
        most = next;
    }
}

bool processTake(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self) SUPPLE_RT {
    if (tc.clipChain) return processClipChain(p, node, tc, pos, n, transport, self);
    for (Stage& st : tc.chain) {
        st.blockEvents.clear();
        st.outEvents.clear();
    }
    const ItemRun run(p, node, tc);
    const std::uint32_t from = transport.playing ? run.begins(pos, n) : n;
    if (from > 0) restTakeChain(tc, from);
    if (!transport.playing) tc.chasing.due = true;
    const TakeBlock block{p, node, tc, run, transport, self};
    const bool refused = std::exchange(tc.refused, false);
    if (from < n) {
        const std::int64_t lacks = lacksAt(run, tc, pos);
        if (!tc.active) {
            tc.ends = {};
            for (Stage& st : tc.chain) {
                st.enters = Stage::Enters::First;
                st.lacks = std::max<std::int64_t>(0, lacks - st.before);
            }
        }
        if (lacks > 0) {
            if (refused || !goesBack(p, node, tc))
                goWithout(tc, p.rate);
            else if (!catchUp(block, pos, lacks))
                return false;
        }
        for (Stage& st : tc.chain) {
            st.enters = Stage::Enters::GoesOn;
            st.lacks = 0;
        }
    }
    // The converters of a playrate plan are to read each of the device's frames.
    if (p.rateEnabled && transport.playing) block.play(pos, n);
    if (from == n) return true;
    // From here on the block is the part in which it runs.
    pos += from;
    n -= from;
    if (p.rateEnabled)
        tc.audio().skip(from, n);
    else
        block.play(pos, n);
    if (!block.hear(pos, n, tc.chain.size(), from)) return false;
    for (Stage& st : tc.chain)  // what is read of them once the block is over is by its frames
        for (std::size_t k = 0; k < st.outEvents.count; ++k) st.outEvents.storage[k].time += from;
    tc.ends[0].run(tc.buf.l.data(), n);
    tc.ends[1].run(tc.buf.r.data(), n);
    const std::int64_t length = tc.end - tc.start;
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::int64_t t = pos + i;
        const auto* clock = p.rateEnabled ? p.timelines[node.live ? 1 : 0].get() : nullptr;
        const double origin = clock ? clock->origin() : 0;
        const double mapped =
            clock ? clock->absolutePosition(t - node.itemShift) + double(node.itemShift)
                  : double(p.clockAt(t, node.itemShift, node.live));
        const double start = double(tc.start) + origin, end = double(tc.end) + origin;
        if (mapped < start || mapped >= end) continue;
        const double k = mapped - start;
        double g = tc.level.fadeAt(k, double(length));
        if (tc.volume.active()) g *= dbToGain(tc.volume.at(t));
        if (tc.mute.active() && tc.mute.at(t) >= .5) g = 0.0;
        if (node.arrangementGain) g *= double(node.arrangementGain[from + i]);  // the launcher's
        double l = tc.level.gainL * g, r = tc.level.gainR * g;
        if (tc.pan.active()) {
            const auto [pl, pr] = balanceSides(tc.pan.at(t) / 100.0);
            l *= pl;
            r *= pr;
        }
        Stereo& into = node.postItems ? node.items : node.sum;
        into.l[from + i] += static_cast<float>(static_cast<double>(tc.buf.l[i]) * l);
        into.r[from + i] += static_cast<float>(static_cast<double>(tc.buf.r[i]) * r);
    }
    return true;
}

}  // namespace supple::engine::detail
