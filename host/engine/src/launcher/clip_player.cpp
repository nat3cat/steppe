// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's players (ADR-0097, launcher.md): a channel's
// clips compiled into its node, and what it plays as transport state, the
// switch between them. A clip's phase is a pure function of the song
// position and its anchor, so both executors and the offline replay play
// the same samples. The players' audio, notes and carried readings are in
// clip_player_*.cpp.
#include <algorithm>
#include <cmath>
#include <tuple>

#include "launcher/clip_controls.h"
#include "launcher/clip_conversion.h"
#include "launcher/clip_launch.h"
#include "launcher/clip_player.h"
#include "midi/track_midi.h"
#include "playback/pan.h"
#include "playback/plan.h"
#include "playback/plan_internal.h"
#include "playback/plan_takes.h"
#include "project/spliced_takes.h"
#include "rack/rack_process.h"
#include "supple/model/active_take.h"
#include "supple/model/clip_window.h"
#include "supple/model/follow.h"
#include "supple/model/note_gain.h"
#include "supple/model/source_mapping.h"
#include "supple/model/struck_keys.h"
#include "supple/model/tempo_follow.h"

namespace supple::engine::detail {

namespace {

int rank(const ClipEvent& e) {
    return e.event.kind == host::Event::Kind::NoteOff  ? 0
           : e.event.kind == host::Event::Kind::NoteOn ? 2
           : e.withOnset                               ? 3
                                                       : 1;
}

// A MIDI clip's events over its period, as model::ClipWindow has them, sorted by
// beat with offs before controls before ons before their pressures. `gain` is on their
// strength (model::noteGain). A note lasts at least `sample` beats, as an item's lasts a
// sample, and those struck together keep an item's order, pass by pass.
void midiEvents(ClipPlayer& pl, const Session& s, const model::Clip& clip, Id clipId,
                const model::Take& take, const model::MidiSource& src, double gain, double sample,
                std::int32_t& nextId) {
    const midi::Sequence& seq = src.sequence;
    if (seq.ppq <= 0 || !(clip.length > 0)) return;
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0, 0};
    const auto content = [&](std::int64_t tick) {
        return mapping.itemBeat(static_cast<double>(tick) / seq.ppq);
    };
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    model::StruckKeys struck(seq.controls);
    for (const midi::Note& n : seq.notes) {
        if (gain == 0) break;
        window.eachNote(content(n.start), content(n.start + n.length),
                        [&](int pass, double at, double off, double begins) {
                            ClipEvent a;
                            a.beat = a.strike = at;
                            a.begins = begins;
                            a.context = model::wrappedBeat(begins, clip.length);
                            a.origin = {kClipOrigin | clipId.n,
                                        clip.activeTake->n,
                                        take.source->n,
                                        n.start,
                                        pass,
                                        false,
                                        static_cast<std::int16_t>(n.pitch)};
                            a.turned = !n.turns.empty();
                            a.sourceRow = static_cast<std::uint32_t>(&n - seq.notes.data()) + 1;
                            a.event.kind = host::Event::Kind::NoteOn;
                            a.event.channel = n.channel;
                            a.event.key = n.pitch;
                            a.event.noteId = nextId++;
                            a.event.velocity = model::noteStrength(n.velocity, gain);
                            // (A content that repeats as a whole is one item, all its passes.)
                            struck.add(n.channel, n.pitch, begins, pl.events.size(),
                                       window.begins ? 0 : pass);
                            pl.events.push_back(a);
                            ClipEvent b = a;
                            b.sourceRow = 0;
                            b.turned = false;
                            b.beat = std::max(off, at + sample);
                            b.event.kind = host::Event::Kind::NoteOff;
                            b.event.velocity = n.offVelocity / 127.0;
                            pl.events.push_back(b);
                        });
    }
    for (const ClipControl& c : clipControls(s, clip, take, seq)) {
        ClipEvent ev;
        ev.beat = c.beat;
        ev.event = controlEvent(c.control);
        ev.withOnset = c.moves == Moves::OnNotes;
        ev.firstPeriod = c.firstPeriod;
        if (c.control.kind == midi::ControlKind::PolyPressure) {
            if (const auto note = struck.at(c.control.channel, c.control.number, c.beat, c.pass)) {
                const ClipEvent& of = pl.events[*note];
                ev.begins = of.begins;
                ev.context = of.context;
                ev.withOnset = c.beat <= of.beat + 1e-9;
                if (ev.withOnset) ev.beat = of.beat;
            } else if (clip.follow != model::ClipFollow::None && c.control.channel != 9) {
                continue;  // as written it would press another note
            }
        }
        pl.events.push_back(ev);
    }
    const auto place = [](const ClipEvent& e) {
        return std::tuple{e.beat, rank(e), e.origin.pass};
    };
    std::stable_sort(pl.events.begin(), pl.events.end(),
                     [&](const ClipEvent& a, const ClipEvent& b) { return place(a) < place(b); });
}

// A sample at the project's fastest tempo, in beats.
double sampleBeats(const time::TimeMap& tm, double rate) {
    double fastest = 0;
    for (const auto& t : tm.tempo()) fastest = std::max(fastest, t.bpm);
    return fastest / 60.0 / rate;
}

// Sizing for prepareRackMidi: the most notes sounding at once, and the most
// events within `beats` of each other, the period repeating.
std::pair<std::size_t, std::size_t> midiSizing(const ClipPlayer& pl, double beats) {
    std::size_t held = 0, most = 0;
    for (const ClipEvent& e : pl.events) {
        if (e.event.kind == host::Event::Kind::NoteOn)
            most = std::max(most, ++held);
        else if (e.event.kind == host::Event::Kind::NoteOff && held)
            --held;
    }
    const std::size_t count = pl.events.size();
    if (count == 0 || !(pl.periodBeats > 0)) return {most, 0};
    if (beats >= pl.periodBeats)
        return {most, count * (static_cast<std::size_t>(beats / pl.periodBeats) + 2)};
    std::size_t window = 0;
    for (std::size_t a = 0, b = 0; a < count; ++a) {
        b = std::max(a, b);
        while (b < a + count && pl.events[b % count].beat + (b >= count ? pl.periodBeats : 0.0) <=
                                    pl.events[a].beat + beats)
            ++b;
        window = std::max(window, b - a);
    }
    return {most, window + 1};
}

}  // namespace

// A reader on the playrate path (PlayerReader), by the tape converter, or with
// the pitch preserved by a stretch converter. The node's own read any of its
// clips as stereo (playerFrame's channels); a chain's reads all its clip's file has.
void makeReader(PlayerReader& r, const Plan& p, std::size_t channels) {
    if (!r.state) r.state = std::make_unique<RateClipState>(channels, p.rate, p.rateStretch);
    // Room for the previous plan's reading across a trajectory change; its
    // state comes from that plan at adoption.
    if (!r.previous) r.previous = std::make_unique<PlayerReader>();
}

namespace {

// A following clip's tables: what placement would follow, by tables within
// the budget, else by its key, else as written. Its player and a Notes
// feed's player of it share them.
ClipFollowBuild followPlayer(Plan& p, const ClipPlayer& pl, const model::Clip& clip,
                             const Session& s) {
    const bool pitched = std::any_of(pl.events.begin(), pl.events.end(), [](const ClipEvent& e) {
        return e.event.kind == host::Event::Kind::NoteOn && e.event.channel != 9;
    });
    if (!p.follow) p.follow = projectFollow(s);
    return buildClipFollow(clip, pitched, *p.follow);
}

void givePlayer(ClipPlayer& pl, ClipFollowBuild built) {
    pl.follow = std::move(built.tables);
    pl.followed = built.outcome;
    pl.followBudget = built.overBudget;
}

}  // namespace

std::vector<ClipEvent> clipEvents(const Session& s, Id clipId) {
    const model::Clip* clip = s.clips.find(clipId);
    if (!clip || clip->kind != model::ClipKind::Midi || !clip->activeTake) return {};
    const model::Take* take = s.takes.find(*clip->activeTake);
    const model::MidiSource* src = take && take->source && take->source->kind == model::Kind::Midi
                                       ? s.midi.find(*take->source)
                                       : nullptr;
    if (!src) return {};
    ClipPlayer pl;
    std::int32_t nextId = 0;
    midiEvents(pl, s, *clip, clipId, *take, *src, 1, 0, nextId);
    return std::move(pl.events);
}

bool clipPlaysPitched(const Session& s, Id clipId) {
    const std::vector<ClipEvent> events = clipEvents(s, clipId);
    return std::any_of(events.begin(), events.end(), [](const ClipEvent& e) {
        return e.event.kind == host::Event::Kind::NoteOn && e.event.channel != 9;
    });
}

void compileClipPlayers(Plan& p, Node& n, const Session& s, std::span<const Id> clips) {
    n.players.clear();
    n.clipVoices = n.clipWindow = 0;
    const model::Track* track = s.tracks.find(n.id);
    if (n.rack || !track || track->type != model::StripType::Channel) return;
    if (clips.empty() || track->freeze) return;  // a frozen track plays its print
    std::int32_t nextId = 0;
    for (const TimedEvent& e : n.events) nextId = std::max(nextId, e.event.noteId + 1);
    const time::TimeMap& tm = *s.timeMap;
    const double sample = sampleBeats(tm, p.rate);
    // A playrate plan's block covers up to four times the song.
    const double blockBeats =
        double(p.block) * sample * (p.rateEnabled ? model::kMaxPlayrate : 1.0);
    const auto& prepared = p.preparedSources;
    for (const Id id : clips) {
        const model::Clip& clip = *s.clips.find(id);
        ClipPlayer pl;
        pl.clip = id;
        pl.midi = clip.kind == model::ClipKind::Midi;
        pl.once = clip.mode == model::ClipMode::Once;
        pl.muted = clip.mute;
        const model::Take* take = model::activeTake(s, &clip);
        if (pl.midi) {
            pl.periodBeats = clip.length;
            const model::MidiSource* src =
                take && take->source && take->source->kind == model::Kind::Midi
                    ? s.midi.find(*take->source)
                    : nullptr;
            pl.ownInstrument =
                std::any_of(n.takeChains.begin(), n.takeChains.end(), [&](const TakeChain& tc) {
                    return tc.clipChain && tc.item == id && tc.noteTarget >= 0;
                });
            if (src) {
                const double gain = model::noteGain(clip.gainDb, *take);
                if (pl.ownInstrument) pl.sentGain = gain;
                midiEvents(pl, s, clip, id, *take, *src, pl.ownInstrument ? 1 : gain, sample,
                           nextId);
            }
            if (pl.ownInstrument) {
                n.midiTakeSources.resize(static_cast<std::size_t>(nextId));
                for (ClipEvent& e : pl.events)
                    if (e.event.noteId < 0)
                        e.event.noteId = kSendsController;
                    else
                        n.midiTakeSources[static_cast<std::size_t>(e.event.noteId)] = true;
            }
            pl.chase = chaseIndexOf(pl.events);
            // Following live: what placement would follow, by tables within the
            // budget, else by its key, else as written.
            if (clip.follow != model::ClipFollow::None) {
                ClipFollowBuild built = followPlayer(p, pl, clip, s);
                if (built.overBudget)
                    p.warnings.push_back(
                        id.str() + ": launch.follow_budget: its context and the project's make " +
                        "too many pairs of places to follow " +
                        (built.outcome == FollowOutcome::Key ? "the chords; it follows the key"
                                                             : "live; it plays as written"));
                givePlayer(pl, std::move(built));
            }
            const auto [voices, window] = midiSizing(pl, blockBeats);
            n.clipVoices = std::max(n.clipVoices, voices);
            n.clipWindow = std::max(n.clipWindow, window);
        } else {
            pl.periodFrames = time::samplesAt(clip.length, p.rate);
            pl.loopOn = clip.loop.on && clip.loop.length > 0;
            pl.periodItems = take && !clipLaysAsOneItem(s, clip, *take, p.rate);
            pl.loopStartFrames = time::samplesAt(clip.loop.start, p.rate);
            pl.loopFrames = time::samplesAt(clip.loop.length, p.rate);
            pl.loopsWhole = take && model::clipWindow(s, clip, *take).begins;
            if (take) pl.playsOut = playsOutBefore(s, clip, *take, p.rate);
            const auto found = prepared && clip.activeTake
                                   ? prepared->takes.find(*clip.activeTake)
                                   : std::map<Id, PreparedSource>::const_iterator{};
            if (take && take->source) {
                if (!prepared || found == prepared->takes.end() || !found->second.data) {
                    if (!prepared || !prepared->pending)
                        p.warnings.push_back(
                            id.str() + ": " +
                            (prepared && found != prepared->takes.end() && found->second.error
                                 ? found->second.error->message
                                 : "its audio is not ready"));
                } else {
                    Clip& c = pl.audio;
                    c.item = id;
                    c.take = *clip.activeTake;
                    c.data = found->second.data;
                    c.seams = found->second.seams;
                    c.offset = detail::firstFrame(*take, 0, p.rate);
                    // (What is left of a stretched loop goes round in its item, whether the clip
                    // is told to or not.)
                    if (SplicedTakes::loops(s, clip, p.rate)) pl.loopOn = pl.loopsWhole = true;
                    if (pl.loopsWhole) pl.loopFrames = c.data->frames();
                    if (found->second.itemLocal) {  // a period as it plays, its loops in it
                        c.offset = found->second.first;
                        pl.loopOn = pl.loopsWhole = false;
                        if (!pl.once) {  // it goes round without a seam
                            pl.periodItems = false;
                            pl.playsOut = 0;
                        }
                    } else if (!take->stretchMarkers.empty()) {
                        p.warnings.push_back(
                            id.str() + ": unsupported or invalid warp; scalar playback is active");
                    }
                    c.mode = take->channelMode;
                    c.level = levelOf(clip.gainDb, *take, clip.fadeIn, clip.fadeOut, p.rate);
                    pl.loopGoesOn = !pl.once && pl.loopsWhole && pl.loopFrames > 0 &&
                                    !clipFades(pl) && pl.periodFrames % pl.loopFrames == 0;
                    if (pl.loopGoesOn) pl.periodItems = false;
                }
            }
            if (pl.loopOn && pl.loopFrames <= 0) pl.loopOn = false;
            // A period that is not whole beats drifts from the bar grid.
            if (!model::clipWholeBeats(s, clip))
                p.warnings.push_back(
                    id.str() + ": launch.tempo: its " + json::formatDouble(clip.length) +
                    " s are " +
                    json::formatDouble(std::round(clip.length * tm.bpmAt(0) / 60 * 100) / 100) +
                    " beats at the project's tempo, so it drifts from the bars");
        }
        n.players.push_back(std::move(pl));
    }
    // Their take chains (compiled with the timeline's): the clip's and the
    // take's gain and pan apply after the chain, as an item's do. A chain
    // without a player never plays.
    for (std::size_t k = 0; k < n.takeChains.size(); ++k) {
        TakeChain& tc = n.takeChains[k];
        if (!tc.clipChain) continue;
        tc.player = playerOf(n, tc.item);
        if (tc.player < 0) continue;
        ClipPlayer& pl = n.players[static_cast<std::size_t>(tc.player)];
        pl.chain = static_cast<int>(k);
        if (!pl.midi) tc.inputSteps.resize(chainChannels(pl));
        const model::Clip& clip = *s.clips.find(tc.item);
        const model::Take& take = *s.takes.find(tc.take);
        // Its fades are the player's (clipChainFade).
        const ItemLevel level = levelOf(clip.gainDb, take, {}, {}, p.rate);
        tc.level.gainL = level.gainL;
        tc.level.gainR = level.gainR;
    }
    n.launchFadeFrames = std::max<std::int64_t>(1, time::samplesAt(kLaunchFadeSeconds, p.rate));
    n.arrangementGains.assign(p.block, 1.0f);
    n.launchBuf.init(p.block);
    n.launchUndos = std::make_unique<LaunchUndos>();
    // On a playrate plan, the readers its audio is played through.
    if (!p.rateEnabled) return;
    if (std::any_of(n.players.begin(), n.players.end(),
                    [](const ClipPlayer& pl) { return !pl.midi; })) {
        for (PlayerReader& r : n.launchReaders) makeReader(r, p, 2);
        // A launch reaches it early enough to warm its converter up: one
        // prime per quantum played, over the converter's output lookahead,
        // and a quantum to spare.
        if (p.rateStretch) {
            const int lookahead = n.launchReaders[0].state->stretch->lookahead();
            n.launchWarm =
                (std::int64_t(lookahead + kRateQuantum - 1) / kRateQuantum + 1) * kRateQuantum;
        }
    }
    // A clip with take FX or envelopes reads through its chain's input, from
    // the source through the stretch converter into the take FX, and with the
    // pitch kept warms its launch up on a second reader, its input the
    // chain's lead ahead.
    for (TakeChain& tc : n.takeChains)
        if (tc.clipChain && tc.player >= 0 &&
            !n.players[static_cast<std::size_t>(tc.player)].midi) {
            const std::size_t channels =
                chainChannels(n.players[static_cast<std::size_t>(tc.player)]);
            makeReader(tc.clipReader, p, channels);
            if (p.rateStretch) makeReader(tc.clipWarm, p, channels);
        }
}

// --- A rack's Notes feed (rack_node.h): its source track's launches ----------

void compileFeedClips(Plan& p, NotesFeed& feed, const Session& s) {
    feed.players.clear();
    feed.launch = {};
    feed.follows = feed.joins = false;
    feed.heardEpoch = 0;
    feed.heardStream = INT64_MIN;
    if (!p.clipPlayers || !feed.source) return;
    const model::Track* track = s.tracks.find(*feed.source);
    if (!track || track->type != model::StripType::Channel || track->freeze) return;
    // The same tracks as compileClipPlayers: a channel with clips, not frozen.
    feed.follows = std::any_of(s.clips.begin(), s.clips.end(),
                               [&](const auto& e) { return e.value->track == *feed.source; });
    if (!feed.follows) return;
    feed.joins = true;
    std::int32_t nextId = 0;
    std::size_t voices = 0, window = 0;
    const double sample = sampleBeats(*s.timeMap, p.rate);
    const double blockBeats =
        double(p.block) * sample * (p.rateEnabled ? model::kMaxPlayrate : 1.0);
    for (const auto& e : s.clips) {
        const model::Clip& clip = *e.value;
        if (clip.track != *feed.source) continue;
        // (An audio clip has no notes. While it plays, the feed is silent.)
        ClipPlayer pl;
        pl.clip = e.id;
        pl.once = clip.mode == model::ClipMode::Once;
        pl.muted = clip.mute;
        pl.periodBeats = clip.length;
        const model::Take* take = model::activeTake(s, &clip);
        const model::MidiSource* src = clip.kind == model::ClipKind::Midi && take && take->source &&
                                               take->source->kind == model::Kind::Midi
                                           ? s.midi.find(*take->source)
                                           : nullptr;
        if (src)
            midiEvents(pl, s, clip, e.id, *take, *src, model::noteGain(clip.gainDb, *take), sample,
                       nextId);
        NoteNames names;
        for (ClipEvent& ev : pl.events) names.name(ev.event, ev.origin);
        pl.chase = chaseIndexOf(pl.events);
        // The feed takes the notes as the track sounds them: the same tables
        // as its player (compileClipPlayers, which warns of the budget).
        if (src && clip.follow != model::ClipFollow::None)
            givePlayer(pl, followPlayer(p, pl, clip, s));
        const auto [v, w] = midiSizing(pl, blockBeats);
        voices = std::max(voices, v);
        window = std::max(window, w);
        feed.players.push_back(std::move(pl));
    }
    const std::size_t starts = reserveStarts(feed.chasing, feed.chase, feed.players);
    std::size_t most = 0;
    for (const ClipPlayer& pl : feed.players) most = std::max(most, pl.chase.most());
    feed.past.reserve(feed.chase.most() + 2 * most);
    feed.heldNotes.reserve(feed.chase.most() + 2 * most);
    feed.clipEvents.reserve(window + 1 + starts);
    feed.block.reserve(feed.block.capacity() + window + 1 + starts);
    if (p.rateEnabled) {  // the playrate path plays them through its stage (feedRateMidi)
        Stage& st = feed.midiStage;
        st.blockEvents.reserve(st.blockEvents.capacity() + window + voices + 1 + starts);
        st.voices.reserve(st.voices.capacity() + voices);
        st.pendingVoices.reserve(st.pendingVoices.capacity() + voices);
    }
}

int playerOf(const Node& n, Id clip) SUPPLE_RT {
    for (std::size_t i = 0; i < n.players.size(); ++i)
        if (n.players[i].clip == clip) return static_cast<int>(i);
    return -1;
}

int playerOf(const NotesFeed& feed, Id clip) SUPPLE_RT {
    for (std::size_t i = 0; i < feed.players.size(); ++i)
        if (feed.players[i].clip == clip) return static_cast<int>(i);
    return -1;
}

namespace {
// What is needed of an audio player that only fades out.
ClipPlayer kept(const ClipPlayer& pl) {
    ClipPlayer r;
    r.clip = pl.clip;
    r.midi = false;
    r.once = pl.once;
    r.muted = pl.muted;
    r.audio.data = pl.audio.data;
    r.audio.offset = pl.audio.offset;
    r.audio.mode = pl.audio.mode;
    r.audio.level = pl.audio.level;
    r.audio.seams = pl.audio.seams;
    r.periodFrames = pl.periodFrames;
    r.loopStartFrames = pl.loopStartFrames;
    r.loopFrames = pl.loopFrames;
    r.loopOn = pl.loopOn;
    r.loopsWhole = pl.loopsWhole;
    r.loopGoesOn = pl.loopGoesOn;
    return r;
}
int retiringOf(const Node& n, Id clip) SUPPLE_RT {
    for (std::size_t i = 0; i < n.retiring.size(); ++i)
        if (n.retiring[i].clip == clip) return static_cast<int>(i);
    return -1;
}
}  // namespace

void addRetiring(Plan& to, const Plan& from) {
    // Through how many plans one goes on. No plan knows whether it still plays: it is over within
    // the fade's 5 ms once an executor is there, by when fewer have come.
    constexpr int kPlans = 64;
    for (Node& n : to.nodes) {
        const Node* old = findNode(from, n.id);
        if (!old) continue;
        for (const ClipPlayer& pl : old->players) {
            if (pl.midi || pl.chain >= 0 || !pl.audio.data || playerOf(n, pl.clip) >= 0) continue;
            n.retiring.push_back(kept(pl));
        }
        for (const ClipPlayer& pl : old->retiring) {
            if (pl.retired >= kPlans || playerOf(n, pl.clip) >= 0 || retiringOf(n, pl.clip) >= 0)
                continue;
            n.retiring.push_back(kept(pl));
            n.retiring.back().retired = pl.retired + 1;
        }
        // A node left without players has no launch buffers of its own.
        if (!n.retiring.empty() && n.players.empty()) {
            n.launchFadeFrames =
                std::max<std::int64_t>(1, time::samplesAt(kLaunchFadeSeconds, to.rate));
            n.arrangementGains.assign(to.block, 1.0f);
            n.launchBuf.init(to.block);
        }
        if (!n.retiring.empty() && to.rateEnabled)
            for (PlayerReader& r : n.launchReaders) makeReader(r, to, 2);
    }
}

namespace {

// What the items and the clips of `n` add to its track goes on from where it is, over 3 ms: the
// next frame does not follow on the last one. (Every other switch is a crossfade.)
void glideItems(Node& n) SUPPLE_RT {
    for (RestartTail& tail : n.itemSteps)
        tail.restart(double(n.launchFadeFrames) / kLaunchFadeSeconds, true);
}

// Whether `player` plays through a take chain with another level where it begins again: it has the
// one chain for both, whose input alone goes from one place to the other (TakeChain::inputSteps).
bool restartsLevel(const Node& n, const LaunchAction& a) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (a.kind != LaunchState::Kind::Clip || a.player < 0 || !L.plays(a.player)) return false;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(a.player)];
    if (pl.midi || pl.chain < 0) return false;
    const TakeChain& tc = n.takeChains[static_cast<std::size_t>(pl.chain)];
    return clipFades(pl) || tc.volume.active() || tc.pan.active() || tc.mute.active();
}

}  // namespace

void applyLaunch(Node& n, const LaunchAction& a, LaunchUndo* undo) SUPPLE_RT {
    using Kind = LaunchState::Kind;
    using Fade = LaunchState::Fade;
    LaunchState& L = n.launch.now;
    // Its early halves are done; a later launch's may already be waiting,
    // launches closer together than the lead.
    n.launch.taken(a);
    // Nothing changes, and what still goes out or comes in isn't cut off.
    if (a.kind != Kind::Clip && L.kind == a.kind) return;
    // In the place of one at the same sample, of which nothing was heard: what that one left goes
    // out for this one. (What was carried there plays on from before.)
    const bool instead = n.launch.switchPending && !L.unanchored && L.fadeStart == a.anchorSample;
    if (!instead && (n.launch.crossfades || restartsLevel(n, a))) glideItems(n);
    // Its readers rotate: what played goes out on reader 1, and a launch warmed
    // up on reader 2 comes in on reader 0 with its converter's history; else
    // reader 0 takes the one that was going out (a tape reader keeps no
    // history, so this changes nothing there).
    auto& r = n.launchReaders;
    if (!instead) std::swap(r[0], r[1]);
    if (undo) undo->rotated = !instead;
    if (a.kind == LaunchState::Kind::Clip && a.player >= 0 && r[2].state &&
        r[2].player == &n.players[static_cast<std::size_t>(a.player)] &&
        r[2].anchor == a.anchorSample && r[2].startQuantum != INT64_MIN) {
        std::swap(r[0], r[2]);
        if (undo) undo->warmSwapped = true;
        // What went out before is over (switches are a warm-up apart): reader 2
        // starts the next warm-up with no previous reading.
        r[2].previousLive = false;
    } else {
        r[0].previousLive = false;  // a reading of its own from here
    }
    if (!instead) {
        L.fade = L.kind == Kind::Arrangement ? Fade::Arrangement
                 : L.kind == Kind::Clip      ? Fade::Player
                                             : Fade::None;
        L.fadePlayer = L.player;
        L.fadeAnchorSample = L.anchorSample;
        L.fadeAnchorBeat = L.anchorBeat;
        L.fadeUnanchored = L.unanchored;
        L.fadeStart = a.anchorSample;
    }
    L.comesIn = a.kind == Kind::Arrangement;
    L.kind = a.kind;
    L.player = a.kind == Kind::Clip ? a.player : -1;
    L.anchorSample = a.anchorSample;
    L.anchorBeat = a.anchorBeat;
    L.unanchored = false;
    n.releaseHeld = true;  // what was left's notes end at this block's start
    n.chasing.due = true;  // and what it comes to starts where the song stands
    n.launch.fresh = true;
    n.launch.switchPending = true;
}

void applyFeedLaunch(NotesFeed& feed, LaunchState::Kind kind, Id clip, std::int64_t anchorSample,
                     double anchorBeat) SUPPLE_RT {
    LaunchState& L = feed.launch;
    L.kind = kind;
    L.player = kind == LaunchState::Kind::Clip ? playerOf(feed, clip) : -1;
    L.anchorSample = anchorSample;
    L.anchorBeat = anchorBeat;
    L.unanchored = false;
    feed.releaseHeld = true;  // what the track source holds ends at the switch
    feed.chasing.due = true;
    feed.launchFresh = true;
}

namespace {

// `player` of `from`'s players (or of a feed's), as `to`'s index by clip.
template <class From, class To>
int remapPlayer(const From& from, const To& to, int player) SUPPLE_RT {
    if (player < 0 || static_cast<std::size_t>(player) >= from.players.size()) return player;
    return playerOf(to, from.players[static_cast<std::size_t>(player)].clip);
}

// What a node or a feed plays, as the new plan has it, by clip. Whether the
// plan lacks the clip it plays, or has no clips there at all: then it is the
// arrangement. A retiring player belongs to the plan that kept it (launchIn).
template <class From, class To>
bool remapState(const From& from, const To& to, LaunchState& L) SUPPLE_RT {
    const bool plays = L.kind == LaunchState::Kind::Clip && L.player >= 0;
    if (plays) L.player = remapPlayer(from, to, L.player);
    if ((plays && L.player < 0) ||
        (to.players.empty() && L.kind != LaunchState::Kind::Arrangement)) {
        L = LaunchState{};
        return true;
    }
    if (L.fade == LaunchState::Fade::Player) {
        L.fadePlayer = remapPlayer(from, to, L.fadePlayer);
        if (L.fadePlayer < 0) L.fade = LaunchState::Fade::None;
    } else if (L.fade == LaunchState::Fade::Retiring) {
        L.fade = LaunchState::Fade::None;
    }
    return false;
}

template <class From, class To>
void remapPending(const From& from, const To& to, PendingSwitch& s) SUPPLE_RT {
    if (!s.on || s.action.kind != LaunchState::Kind::Clip) return;
    s.action.player = remapPlayer(from, to, s.action.player);
    s.on = s.action.player >= 0;
}

template <class From, class To>
void remapPending(const From& from, const To& to, NodeLaunch& launch) SUPPLE_RT {
    launch.eachEarly([&](PendingSwitch& s) SUPPLE_RT { remapPending(from, to, s); });
    launch.closeUp();
}

// The records of `old` carried to `n` (carryLaunch): a feed's by its module.
void carryLaunchUndos(const Node& old, Node& n) SUPPLE_RT {
    if (!n.launchUndos) return;
    LaunchUndos& to = *n.launchUndos;
    to.clear();
    if (!old.launchUndos) return;
    const LaunchUndos& from = *old.launchUndos;
    to.lostKey = from.lostKey;
    to.lostEpoch = from.lostEpoch;
    for (std::size_t i = 0; i < from.count; ++i) {
        LaunchUndo u = from.records[i];
        if (u.feed < 0) {
            remapState(old, n, u.before.now);
            remapPending(old, n, u.before);
        } else {
            const NotesFeed* was =
                old.rack && static_cast<std::size_t>(u.feed) < old.rack->notes.size()
                    ? &old.rack->notes[static_cast<std::size_t>(u.feed)]
                    : nullptr;
            int index = -1;
            if (was && n.rack)
                for (std::size_t f = 0; f < n.rack->notes.size(); ++f)
                    if (n.rack->notes[f].id == u.feedId && n.rack->notes[f].source == was->source)
                        index = static_cast<int>(f);
            if (index < 0) {  // the feed is gone, or follows another track now
                to.lose(u);
                continue;
            }
            u.feed = index;
            remapState(*was, n.rack->notes[static_cast<std::size_t>(index)], u.before.now);
        }
        to.records[to.count++] = u;
    }
}

}  // namespace

void decideFeeds(const RackNode& old, RackNode& rack) SUPPLE_RT {
    for (NotesFeed& feed : rack.notes) {
        feed.reads.reset();
        for (const NotesFeed& was : old.notes) {
            if (was.id != feed.id) continue;
            if (was.source != feed.source) break;
            LaunchReads& reads = feed.reads.emplace();
            reads.launch = was.launch;
            reads.returned = remapState(was, feed, reads.launch);
            break;
        }
    }
}

LaunchReads launchIn(const Plan& from, const Node& old, const Plan& to, const Node& n) SUPPLE_RT {
    const LaunchState& was = old.launch.now;
    LaunchReads reads{was};
    LaunchState& L = reads.launch;
    reads.returned = remapState(old, n, L);
    if (reads.returned) {
        // The playing audio clip, if the new plan keeps it only to fade out,
        // crossfades into the arrangement.
        const int left = was.kind == LaunchState::Kind::Clip && was.player >= 0
                             ? retiringOf(n, old.players[static_cast<std::size_t>(was.player)].clip)
                             : -1;
        if (left >= 0) {
            L.fade = LaunchState::Fade::Retiring;
            L.fadePlayer = left;
            L.fadeStart = kFadeAtNext;
            L.fadeAnchorSample = was.anchorSample;
            L.fadeUnanchored = was.unanchored;
        }
    } else if (was.fade == LaunchState::Fade::Retiring) {
        // One that a plan before this one took away goes on fading out.
        const int left = retiringOf(n, old.retiring[static_cast<std::size_t>(was.fadePlayer)].clip);
        if (left >= 0) {
            L.fade = was.fade;
            L.fadePlayer = left;
        }
    }
    // A switch's crossfade runs on whole song samples or the rate timeline's position
    // (launchClock): across a change of path it is over.
    if (from.rateEnabled != to.rateEnabled && L.fadeStart != kFadeAtNext)
        L.fade = LaunchState::Fade::None;
    return reads;
}

void carryLaunch(const Node& old, Node& n) SUPPLE_RT {
    n.launch = old.launch;
    n.launch.now = n.reads.launch;
    if (n.reads.returned) {
        n.releaseHeld = n.chasing.due = true;  // the clip's notes end, the arrangement's start
        n.launch.crossfades |= n.launch.now.fade != LaunchState::Fade::None;
    }
    // The launches on their way to it, while the new plan still takes them
    // early.
    n.launch.eachEarly([&](PendingSwitch& s) SUPPLE_RT { s.on &= !n.players.empty(); });
    n.launch.warm.on &= n.launchWarm > 0;
    remapPending(old, n, n.launch);
    carryLaunchUndos(old, n);
    // A rack's Notes feeds, by module. One whose source changed joins that track
    // (LaunchQueue::joinFeeds).
    if (!n.rack || !old.rack) return;
    for (NotesFeed& feed : n.rack->notes)
        for (const NotesFeed& was : old.rack->notes) {
            if (was.id != feed.id) continue;
            feed.controls = was.controls;
            // A new device: the module has let go of what the last one held.
            if (feed.liveGeneration != was.liveGeneration) feed.controls.hear(false, feed.left);
            if (!feed.reads) break;
            feed.chasing.carry(was.chasing);
            feed.launch = feed.reads->launch;
            feed.joins = false;
            if (feed.reads->returned) feed.releaseHeld = feed.chasing.due = true;
            break;
        }
}

namespace {
void followSong(Node& n, const Plan& p, std::uint64_t epoch) SUPPLE_RT {
    const LaunchRetimes retimes(p.retimes);
    const auto follow = [&](LaunchState& L, const std::vector<ClipPlayer>& players) SUPPLE_RT {
        const Id clip = L.player >= 0 ? players[static_cast<std::size_t>(L.player)].clip : Id{};
        followTempos(retimes, std::max(epoch, L.tempo.epoch), clip, L.anchorSample, L.anchorBeat,
                     L.tempo);
    };
    // A launch on its way switches at the sample it was placed at. (In another epoch it isn't.)
    if (retimes.back()->before && n.launch.now.tempo.retimes < retimes.size())
        n.launch.eachEarly([&](PendingSwitch& s) SUPPLE_RT {
            s.action.anchorBeat = retimes.back()->beatOf(s.action.anchorSample);
        });
    follow(n.launch.now, n.players);
    if (n.launchUndos)
        for (std::size_t i = 0; i < n.launchUndos->count; ++i) {
            LaunchUndo& undo = n.launchUndos->records[i];
            if (undo.feed < 0)
                follow(undo.before.now, n.players);
            else if (n.rack)
                follow(undo.before.now, n.rack->notes[static_cast<std::size_t>(undo.feed)].players);
        }
    if (n.rack)
        for (NotesFeed& feed : n.rack->notes) follow(feed.launch, feed.players);
}
}  // namespace

void retimeLaunch(Node& n, const Plan& p) SUPPLE_RT {
    if (!p.retimes.empty()) followSong(n, p, p.retimes.back()->epoch);
}

void takeTempos(const Plan& p, std::int64_t sample) SUPPLE_RT {
    for (const auto& retime : p.retimes)
        if (retime->before) retime->take(sample);
}

void launchesEnter(Plan& p, NodeClass cls, std::uint64_t epoch) SUPPLE_RT {
    if (p.retimes.empty()) return;
    for (Node& n : p.nodes)
        if (inClass(cls, n.live)) followSong(n, p, epoch);
}

void launchWrapped(Node& n) SUPPLE_RT {
    LaunchState& L = n.launch.now;
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0 &&
        n.players[static_cast<std::size_t>(L.player)].once) {
        L.kind = LaunchState::Kind::Held;
        L.player = -1;
        glideItems(n);
    } else if (n.launch.crossfades) {
        glideItems(n);
    }
    if (n.rack)
        for (NotesFeed& feed : n.rack->notes) {
            LaunchState& F = feed.launch;
            if (F.kind == LaunchState::Kind::Clip && F.player >= 0 &&
                feed.players[static_cast<std::size_t>(F.player)].once) {
                F.kind = LaunchState::Kind::Held;
                F.player = -1;
            }
        }
    launchRelocated(n);
}

void launchRelocated(Node& n) SUPPLE_RT {
    // The song jumped: a switch's crossfade, measured in song samples from
    // where it began, is over.
    n.launch.now.unanchored = true;
    n.launch.now.fade = LaunchState::Fade::None;
    n.launch.now.comesIn = false;
    n.launch.crossfades = false;
    n.launch.fresh = false;
    if (n.rack)
        for (NotesFeed& feed : n.rack->notes) {
            feed.launch.unanchored = true;
            feed.launchFresh = false;
        }
}

void prelaunch(Node& n, const LaunchAction& a, std::int64_t key) SUPPLE_RT {
    n.launch.reach(a, key);
}

void prewarm(Node& n, const LaunchAction& a, std::int64_t at, std::int64_t key) SUPPLE_RT {
    n.launch.warm = {a, key, true};
    n.launch.warmAt = at;
}

LaunchUndo* noteLaunchUndo(Node& n, int feed, std::int64_t key, std::uint64_t epoch,
                           int slot) SUPPLE_RT {
    if (!n.launchUndos) return nullptr;
    LaunchUndos& undos = *n.launchUndos;
    if (undos.count == LaunchUndos::kMost) {  // drop the oldest (most likely heard)
        if (undos.records[0].epoch == epoch) undos.lose(undos.records[0]);
        for (std::size_t i = 1; i < undos.count; ++i) undos.records[i - 1] = undos.records[i];
        --undos.count;
    }
    LaunchUndo& u = undos.records[undos.count++];
    u = LaunchUndo{};
    u.epoch = epoch;
    u.key = key;
    u.feed = feed;
    u.slot = slot;
    if (feed >= 0) {
        const NotesFeed& f = n.rack->notes[static_cast<std::size_t>(feed)];
        u.feedId = f.id;
        u.before.now = f.launch;
        u.before.fresh = f.launchFresh;
        u.releaseHeld = f.releaseHeld;
    } else {
        u.before = n.launch;
        u.releaseHeld = n.releaseHeld;
    }
    return &u;
}

bool takeBackLaunches(Node& n, std::uint64_t epoch, std::int64_t heardEnd,
                      bool* inexact) SUPPLE_RT {
    if (!n.launchUndos) return false;
    LaunchUndos& undos = *n.launchUndos;
    NodeLaunch& L = n.launch;
    bool any = false;
    for (std::size_t i = undos.count; i-- > 0;) {
        const LaunchUndo& u = undos.records[i];
        if (u.epoch != epoch || !u.undo) continue;  // heard: it stays
        any = true;
        if (u.feed >= 0) {
            if (!n.rack || static_cast<std::size_t>(u.feed) >= n.rack->notes.size()) continue;
            NotesFeed& f = n.rack->notes[static_cast<std::size_t>(u.feed)];
            f.launch = u.before.now;
            f.launchFresh = u.before.fresh;
            f.releaseHeld = u.releaseHeld;
        } else if (u.early) {
            L.next = u.before.next;
            L.later = u.before.later;
            L.warm = u.before.warm;
            L.warmAt = u.before.warmAt;
        } else {
            if (u.rotated) {  // applyLaunch's rotation, backwards
                auto& r = n.launchReaders;
                if (u.warmSwapped) std::swap(r[0], r[2]);
                std::swap(r[0], r[1]);
            }
            L = u.before;
            n.releaseHeld = u.releaseHeld;
        }
    }
    if (any) {
        // A launch that reached the node early and whose switch was heard is no
        // longer coming: its early half, restored with an older record, goes
        // (launches closer together than their lead).
        L.eachEarly([&](PendingSwitch& s) SUPPLE_RT { s.on &= s.key >= heardEnd; });
        L.closeUp();
        if (inexact && undos.lostEpoch == epoch && undos.lostKey >= heardEnd) *inexact = true;
        launchRelocated(n);
    }
    undos.clear();
    return any;
}

}  // namespace supple::engine::detail
