// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher inside a plan (ADR-0097; clip_player.cpp): compiling a
// track's clips, switching between them and playing them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>

#include "playback/plan.h"

namespace supple::engine::detail {

struct NotesFeed;

// --- The clip launcher (clip_player.cpp) ---
// A channel's `clips` as players, after its timeline events (whose ids its
// clip notes continue from). Main thread, at compile.
void compileClipPlayers(Plan& p, Node& n, const Session& s, std::span<const Id> clips);
// Applies a launch at the start of the block where the channel's song
// position is `a.anchorSample`: notes sounding end there, audio crossfades
// from that song sample (LaunchState::fadeStart, launchClock).
// `warmSwapped`, when given: set when reader 2's warm-up came in.
void applyLaunch(Node& n, const LaunchAction& a, bool* warmSwapped = nullptr) SUPPLE_RT;
// The node's player for `clip`, or -1.
int playerOf(const Node& n, Id clip) SUPPLE_RT;
// This block's arrangement gain (Node::arrangementGain; null when the
// arrangement plays throughout) and the clips' audio, added into `into`.
void launchAudio(Plan& p, Node& n, Stereo& into, std::int64_t pos, std::uint32_t frames) SUPPLE_RT;
// The playing MIDI clip's events in this block, into the track's MIDI stage.
void launchMidi(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT;
// Where a playrate plan's clip notes start in a block's first frame: after
// the previous frame's song position, at its own (a relocation, a chain
// starting), or at the anchor (a switch).
enum class ClipWindow : std::uint8_t { After, Here, Anchor };
// launchMidi on a playrate plan, while anything but the arrangement holds
// the track: the clip's notes by the song positions of the block's frames,
// and what the track holds ends where the song enters a new loop pass (as
// rateEvents does for the timeline's).
void rateLaunchMidi(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT;
// What the playing MIDI clip's stream holds at song sample `song`, into `past`.
void clipPast(const Plan& p, const Node& n, double song, StreamPast& past) SUPPLE_RT;
// The same for a Notes module of the rack `n` that follows the clip's track, and for the instrument
// of the clip's own chain `tc` as its frame `device` begins.
void clipPast(const Plan& p, const Node& n, const NotesFeed& feed, double song,
              StreamPast& past) SUPPLE_RT;
void clipChainPast(const Plan& p, const Node& n, const TakeChain& tc, std::int64_t device,
                   StreamPast& past) SUPPLE_RT;
// A transport wrap: a `once` clip falls silent until launched again.
void launchWrapped(Node& n) SUPPLE_RT;
// A relocation (a seek, a play start, a wrap) reached the node: the song may
// now be before its clip's anchor, and a switch's crossfade is over
// (launcher.md).
void launchRelocated(Node& n) SUPPLE_RT;
// A plan swap: what the channel plays carries by clip id; a clip the new
// plan lacks (or a node with no players) returns it to the arrangement.
void carryLaunch(const Node& old, Node& n) SUPPLE_RT;
// Each tempo of `p` that came after what `n` plays, or would again, was launched moves its anchor
// (Plan::retimes): after a plan swap, and after a launch of an epoch before.
void retimeLaunch(Node& n, const Plan& p) SUPPLE_RT;
// The first executor to take `p` does so with the song at `sample`: where its tempos come in.
void takeTempos(const Plan& p, std::int64_t sample) SUPPLE_RT;
// The nodes of `cls` enter `epoch`: there the song may have jumped (followTempos).
void launchesEnter(Plan& p, NodeClass cls, std::uint64_t epoch) SUPPLE_RT;
// --- Launches applied ahead of the listener ---

// Notes what a launch is about to do to the node (`feed` < 0) or to its rack's Notes feed
// `feed`, before the executor does it: its switch frame `key`, in `epoch`.
// The record, to complete with the reader rotation; null where the plan holds
// none for the node.
LaunchUndo* noteLaunchUndo(Node& n, int feed, std::int64_t key, std::uint64_t epoch,
                           int slot = -1) SUPPLE_RT;
// The executor left `epoch`, whose hearing ended at `heardEnd` (the frames
// [0, heardEnd) reached the device callback): every record it marked to
// undo (LaunchUndo::undo, from its slot's verdict) is undone, newest first,
// an early half whose switch was heard (its key below `heardEnd`) dropped,
// and the node (and its feeds) relocated again; the records are cleared.
// Whether anything was undone; `inexact` set when a dropped record was
// needed.
bool takeBackLaunches(Node& n, std::uint64_t epoch, std::int64_t heardEnd,
                      bool* inexact = nullptr) SUPPLE_RT;
// --- Launches reaching a node early (NodeLaunch) ---
// `key`: the launch's switch frame, for a take-back (a replay has none).
// Node::launchLead before it applies: its clip chains' input (that much
// ahead) takes it from here.
void prelaunch(Node& n, const LaunchAction& a, std::int64_t key = INT64_MIN) SUPPLE_RT;
// launchEntryLead before it applies, on a node with a modulated clip chain:
// the incoming clip's chain is entered from here; its input still switches at
// prelaunch.
void preenter(Node& n, const LaunchAction& a, std::int64_t key = INT64_MIN) SUPPLE_RT;
inline std::int64_t launchEntryLead(const Node& n) SUPPLE_RT {
    return n.launchLead + std::int64_t{kAutomationStep};
}
// launchWarmLead before it applies, switching at stream frame `at`
// (NodeLaunch::warmAt): its converter warms up from here.
void prewarm(Node& n, const LaunchAction& a, std::int64_t at,
             std::int64_t key = INT64_MIN) SUPPLE_RT;
// Whether a launch of `player` warms a converter up first: an audio clip on a
// pitch-keeping plan.
inline bool launchWarms(const Node& n, LaunchState::Kind kind, int player) SUPPLE_RT {
    return n.launchWarm > 0 && kind == LaunchState::Kind::Clip && player >= 0 &&
           static_cast<std::size_t>(player) < n.players.size() &&
           !n.players[static_cast<std::size_t>(player)].midi;
}
// How long before its switch that warm-up starts (prewarm): launchWarm, and
// for a clip played through its take chain the chain's lead before that, its
// input reading the lead ahead. 0: none.
inline std::int64_t launchWarmLead(const Node& n, LaunchState::Kind kind, int player) SUPPLE_RT {
    if (!launchWarms(n, kind, player)) return 0;
    return n.launchWarm +
           (n.players[static_cast<std::size_t>(player)].chain >= 0 ? n.launchLead : 0);
}
// How early that launch reaches the node: its clip chains' lead, or its
// warm-up when it has one. MIDI, stops and returns keep the lead alone. A
// modulated clip chain's entry adds one grid interval to the lead for a clip
// launch.
inline std::int64_t launchEarly(const Node& n, LaunchState::Kind kind, int player) SUPPLE_RT {
    const std::int64_t warm = launchWarmLead(n, kind, player);
    const std::int64_t lead =
        n.modClipChain && kind == LaunchState::Kind::Clip ? launchEntryLead(n) : n.launchLead;
    return lead > warm ? lead : warm;
}
// The frame a target takes a launch at `at` with lead `lead`. One before the
// epoch's first frame (a launch placed while stopped targets the play start) is
// that first frame, where the offline replay applies it too: the chain warms up
// through its first frames. Else it would count as passed, and the launch would
// be placed again a bar later.
constexpr std::int64_t earlyFrame(std::int64_t at, std::int64_t lead) {
    return at - lead > 0 ? at - lead : 0;
}
// The frames of one launch on a node's timeline: its switch, and before it, on a
// node that takes it early (NodeLaunch), its clip chains' input, the entry of a
// modulated one and its converter's warm-up (kNone: no such half).
struct SwitchFrames {
    static constexpr std::int64_t kNone = INT64_MAX;
    std::int64_t at = kNone, chain = kNone, entry = kNone, warm = kNone;
    std::int64_t first() const SUPPLE_RT { return std::min({at, chain, entry, warm}); }
    bool dueAt(std::int64_t frame) const SUPPLE_RT {
        return at == frame || chain == frame || entry == frame || warm == frame;
    }
    // The first of them past `frame`; kNone: none.
    std::int64_t after(std::int64_t frame) const SUPPLE_RT {
        std::int64_t next = kNone;
        for (const std::int64_t f : {at, chain, entry, warm})
            if (f > frame) next = std::min(next, f);
        return next;
    }
};
inline SwitchFrames switchFrames(const Node& n, LaunchState::Kind kind, int player,
                                 std::int64_t at) SUPPLE_RT {
    SwitchFrames f{at};
    if (n.launchLead > 0) f.chain = earlyFrame(at, n.launchLead);
    if (n.modClipChain && kind == LaunchState::Kind::Clip)
        f.entry = earlyFrame(at, launchEntryLead(n));
    if (launchWarms(n, kind, player)) f.warm = earlyFrame(at, launchWarmLead(n, kind, player));
    return f;
}
// Its readers' converters carried to the new plan's node by clip, when the
// rate controls did not change (carryRateSources).
void carryLaunchReaders(Node& old, Node& n) SUPPLE_RT;
// The same across a plan that changes the trajectory: each reading goes on as
// the new reader's previous, on the old trajectory, and the new reader takes
// the reading the node has at the switch on the new one; a warm-up switching
// later starts again there (carryRateSources). `loop`: the executor's loop
// for n's timeline, or null (no spare taken).
void carryLaunchAcross(const Plan& p, Node& old, Node& n, const LoopRange* loop) SUPPLE_RT;
// Control thread, after configureRateTransition on an unpublished stretch plan:
// the node's spare for the reading at the switch, predicted from the track's
// newest launch. `relocated`: the transport has moved since that launch.
void primeLaunchSpare(const Plan& p, Node& n, const LaunchLogEntry& playing, bool relocated);
// Control thread, after prepareRateSources on an unpublished stretch plan that
// starts at device frame `device`: the node's spare for `clip`, launched there,
// or playing since before with that anchor, on or until a launch there ends it.
enum class StartsAs { Launched, Going, Ending };
void primeStartSpare(const Plan& p, Node& n, Id clip, std::int64_t anchor, StartsAs as,
                     std::int64_t device);
// The loop cycle of the node's last switch on `timeline`.
std::int64_t switchCycle(const Node& n, const PlayrateTimeline& timeline) SUPPLE_RT;
// Test counters enabled on the first baseline read. stretchPrimeFrame(n)
// records the start quantum of prime n among the last 256.
std::uint64_t stretchPrimes() noexcept;
std::int64_t stretchPrimeFrame(std::uint64_t n) noexcept;
std::uint64_t stretchQuanta() noexcept;
std::uint64_t launchSparesTaken() noexcept;
// What a clip chain's input reads in this block: the player's anchor on the
// input side, or nothing (`on` false).
struct ClipChainInput {
    bool on = false;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
    bool unanchored = false;
    // Going out: the switch's crossfade end, from which its audio is not heard
    // (clipChainAudio).
    std::int64_t until = INT64_MAX;
    // Going out: the switch's song sample, from which a periodItems clip
    // reads on in the pass it was in, not wrapping mid-fade (playerFrame).
    std::int64_t hold = INT64_MAX;
};
ClipChainInput clipChainInput(const Node& n, int player) SUPPLE_RT;
// The clock a switch's crossfade runs on (LaunchState::fadeStart) at the
// node's frame `pos`: its song position, whole samples on a unity plan and
// the rate timeline's (fractional) on a playrate plan. The crossfade is
// launchFadeFrames song samples, heard as 5 ms divided by the rate, as a
// committed item's fade is.
inline double launchClock(const Plan& p, const Node& n, std::int64_t pos) SUPPLE_RT {
    return p.songSample(pos - n.timelineShift, n.live);
}
// The same on a unity plan, where a block has whole samples of one loop pass.
inline std::int64_t songFrame(const Plan& p, const Node& n, std::int64_t pos) SUPPLE_RT {
    return p.fold(n.live).song(pos - n.timelineShift);
}
// Whether `player`'s output is heard anywhere from `clock` (launchClock) on
// in this block (it plays, or fades out).
bool clipChainHeard(const Node& n, int player, double clock) SUPPLE_RT;
// `player`'s share of the output at `clock` (launchClock): 1 while it plays,
// the switch's crossfade at its edges, 0 otherwise (as launchAudio weighs it);
// a MIDI clip comes in without one.
double launchWeight(const Node& n, int player, double clock) SUPPLE_RT;
// A clip chain's input audio for the block at timeline `pos` (song `pos -
// timelineShift`), added on the chain's channels, read `lead` ahead and folded
// over the transport loop as the output will be: the raw clip, its gain and
// pan applied after the chain.
void clipChainAudio(const Plan& p, const Node& n, TakeChain& tc, const ClipChainInput& in,
                    std::int64_t pos, std::int64_t lead, std::uint32_t frames) SUPPLE_RT;
// Its notes for the block, into `target` (the chain's instrument): the
// input-side window (where it folds over the transport loop, what is held
// ends, and what the clip holds where the song goes on starts).
void clipChainMidi(const Plan& p, const Node& n, TakeChain& tc, const ClipChainInput& in,
                   std::int64_t pos, std::int64_t lead, std::uint32_t frames, Stage& target,
                   ClipWindow from = ClipWindow::After) SUPPLE_RT;
// Where in its clip `player` is heard at song position `song` (fractional
// on a playrate plan), its take envelopes' position: beats (kClipBeatTicks)
// on a MIDI clip, samples on an audio clip, from the start of the pass;
// false where it is not heard.
bool clipChainTicks(const Plan& p, const Node& n, int player, double song,
                    std::int64_t& ticks) SUPPLE_RT;
// Whether a note `pl` plays from its anchor (`anchorSample`, `anchorBeat`)
// is sounding at song sample `song`: begun before it, not yet ended, or
// ended while the clip's sustain pedal (CC 64) was down and not let up since
// (`unanchored`: a loop clip playing by its phase before its anchor). A
// replay beginning there never starts it (began_in_note, render.md).
// Control thread: reads only the compiled player.
bool clipNoteSounding(const Plan& p, const ClipPlayer& pl, std::int64_t anchorSample,
                      double anchorBeat, bool unanchored, std::int64_t song);
// Whether a note of node `n`'s arrangement is sounding at song sample `song`,
// held by its sustain pedal (CC 64) included.
bool arrangementNoteSounding(const Node& n, std::int64_t song);
// An audio clip's own fades where `player` is heard at song position `song`
// (fractional on a playrate plan), by its phase in the pass (clipFade); 1
// where it has none or is not heard.
double clipChainFade(const Node& n, int player, double song) SUPPLE_RT;
// Where a clip chain stage's clip-time lanes read (ParamLane::clipTime): the
// player its input reads (`in`), the block at timeline `pos`, the chain's
// lead less the stage's `before`.
struct ClipLaneSource {
    const Plan* plan = nullptr;
    const Node* node = nullptr;
    int player = -1;
    ClipChainInput in;
    std::int64_t pos = 0, ahead = 0;
};
// The clip position (clipChainTicks' domain) that frame `frame` of the
// stage's input will be heard at, or false where its input reads nothing.
bool clipLanePosition(const ClipLaneSource& c, std::uint32_t frame, std::int64_t& at) SUPPLE_RT;
// A render without launches plays the arrangement only: its plan keeps no
// clip chain (plan.cpp; before prepare).
void dropClipChains(Plan& p);
// Main thread, before `to` is published: each channel's audio players in
// `from` whose clip `to` lacks, kept in `to` to fade out (Node::retiring).
void addRetiring(Plan& to, const Plan& from);
// A frozen node's print, written over its sum: crossfaded in from a
// retiring player while the switch fade runs (`pos`: the block's sample).
void retiringIntoPrint(const Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT;

// What a launch's action does to a channel.
constexpr LaunchState::Kind launchKind(LaunchLogEntry::Action action) {
    return action == LaunchLogEntry::Action::Clip   ? LaunchState::Kind::Clip
           : action == LaunchLogEntry::Action::Stop ? LaunchState::Kind::Stopped
                                                    : LaunchState::Kind::Arrangement;
}

}  // namespace supple::engine::detail
