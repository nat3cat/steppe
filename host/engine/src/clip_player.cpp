// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's players (ADR-0097, engine.md §1.4.2): a channel's
// clips compiled into its node, and what it plays as transport state, the
// switch between them. A clip's phase is a pure function of the song
// position and its anchor, so both executors and the offline replay play
// the same samples. The players' audio, notes and carried readings are in
// clip_player_*.cpp.
#include <algorithm>
#include <cmath>

#include "clip_conversion.h"
#include "clip_launch.h"
#include "clip_player.h"
#include "pan.h"
#include "plan.h"
#include "rack_runtime.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

namespace {

int rank(const host::Event& e) {
    return e.kind == host::Event::Kind::NoteOff ? 0 : e.kind == host::Event::Kind::NoteOn ? 2 : 1;
}

host::Event control(const midi::Control& c) {
    host::Event ev;
    ev.kind = host::Event::Kind::Midi;
    const auto ch = static_cast<std::uint8_t>(c.channel & 0x0f);
    const auto b7 = [](std::int32_t v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 127)); };
    switch (c.kind) {
        case midi::ControlKind::CC:
            ev.midi[0] = static_cast<std::uint8_t>(0xb0 | ch);
            ev.midi[1] = b7(c.number);
            ev.midi[2] = b7(c.value);
            break;
        case midi::ControlKind::ProgramChange:
            ev.midi[0] = static_cast<std::uint8_t>(0xc0 | ch);
            ev.midi[1] = b7(c.value);
            break;
        case midi::ControlKind::ChannelPressure:
            ev.midi[0] = static_cast<std::uint8_t>(0xd0 | ch);
            ev.midi[1] = b7(c.value);
            break;
        case midi::ControlKind::PolyPressure:
            ev.midi[0] = static_cast<std::uint8_t>(0xa0 | ch);
            ev.midi[1] = b7(c.number);
            ev.midi[2] = b7(c.value);
            break;
        case midi::ControlKind::PitchBend: {
            const std::int32_t v = std::clamp(c.value, -8192, 8191) + 8192;
            ev.midi[0] = static_cast<std::uint8_t>(0xe0 | ch);
            ev.midi[1] = static_cast<std::uint8_t>(v & 0x7f);
            ev.midi[2] = static_cast<std::uint8_t>((v >> 7) & 0x7f);
            break;
        }
    }
    return ev;
}

// A MIDI clip's events over its period: each pass of the loop window (or the
// content from the take's start), notes cut at the window's and the
// period's end, sorted by beat with offs before controls before ons.
void midiEvents(ClipPlayer& pl, const model::Clip& clip, Id clipId, const model::Take& take,
                const model::MidiSource& src, std::int32_t& nextId) {
    const midi::Sequence& seq = src.sequence;
    if (seq.ppq <= 0 || !(clip.length > 0)) return;
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0, 0};
    const double period = clip.length;
    const bool looping = clip.loop.on && clip.loop.length > 0;
    const double from = looping ? clip.loop.start : 0.0;
    const double window = looping ? clip.loop.length : period;
    const int passes = looping ? static_cast<int>(std::ceil(period / window - 1e-9)) : 1;
    for (int r = 0; r < passes; ++r) {
        const double base = r * window;
        for (const midi::Note& n : seq.notes) {
            const double on = mapping.itemBeat(static_cast<double>(n.start) / seq.ppq);
            if (on < from || on >= from + window) continue;
            const double at = base + on - from;
            if (at >= period) continue;
            const double offContent = std::min(
                mapping.itemBeat(static_cast<double>(n.start + n.length) / seq.ppq), from + window);
            const double off = std::min(base + offContent - from, period);
            if (!(off - at > 1e-9)) continue;
            ClipEvent a;
            a.beat = a.start = at;
            a.origin = {kClipOrigin | clipId.n,
                        clip.activeTake->n,
                        take.source->n,
                        n.start,
                        r,
                        false,
                        static_cast<std::int16_t>(n.pitch)};
            a.turned = !n.turns.empty();
            a.sourceRow = static_cast<std::uint32_t>(&n - seq.notes.data()) + 1;
            a.event.kind = host::Event::Kind::NoteOn;
            a.event.channel = n.channel;
            a.event.key = n.pitch;
            a.event.noteId = nextId++;
            a.event.velocity = n.velocity / 127.0;
            pl.events.push_back(a);
            ClipEvent b = a;
            b.sourceRow = 0;
            b.turned = false;
            b.beat = off;
            b.event.kind = host::Event::Kind::NoteOff;
            b.event.velocity = n.offVelocity / 127.0;
            pl.events.push_back(b);
        }
        for (const midi::Control& c : seq.controls) {
            const double t = mapping.itemBeat(static_cast<double>(c.tick) / seq.ppq);
            if (t < from || t >= from + window) continue;
            const double at = base + t - from;
            if (at >= period) continue;
            ClipEvent ev;
            ev.beat = ev.start = at;
            ev.event = control(c);
            pl.events.push_back(ev);
        }
    }
    std::stable_sort(
        pl.events.begin(), pl.events.end(), [](const ClipEvent& a, const ClipEvent& b) {
            return a.beat < b.beat || (a.beat == b.beat && rank(a.event) < rank(b.event));
        });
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

// A reader on the playrate path (PlayerReader): its sources are read as
// stereo (playerFrame's channels), by the tape converter, or with the pitch
// preserved by a stretch converter (S3 step D).
void makeReader(PlayerReader& r, const Plan& p) {
    if (!r.state) r.state = std::make_unique<RateClipState>(2, p.rate, p.rateStretch);
    // Room for the previous plan's reading across a trajectory change (S3
    // step D4); its state comes from that plan at adoption.
    if (!r.previous) r.previous = std::make_unique<PlayerReader>();
}

namespace {

// A following clip's tables (ADR-0098 X4): what placement would follow, by
// tables within the budget, else by its key, else as written. Its player and a
// Notes feed's player of it share them.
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

bool clipPlaysPitched(const Session& s, Id clipId) {
    const model::Clip* clip = s.clips.find(clipId);
    if (!clip || clip->kind != model::ClipKind::Midi || !clip->activeTake) return false;
    const model::Take* take = s.takes.find(*clip->activeTake);
    const model::MidiSource* src = take && take->source && take->source->kind == model::Kind::Midi
                                       ? s.midi.find(*take->source)
                                       : nullptr;
    if (!src) return false;
    ClipPlayer pl;
    std::int32_t nextId = 0;
    midiEvents(pl, *clip, clipId, *take, *src, nextId);
    return std::any_of(pl.events.begin(), pl.events.end(), [](const ClipEvent& e) {
        return e.event.kind == host::Event::Kind::NoteOn && e.event.channel != 9;
    });
}

void compileClipPlayers(Plan& p, Node& n, const Session& s) {
    n.players.clear();
    n.clipVoices = n.clipWindow = 0;
    const model::Track* track = s.tracks.find(n.id);
    if (n.rack || !track || track->type != model::StripType::Channel) return;
    std::vector<Id> clips;
    for (const auto& e : s.clips)
        if (e.value->track == n.id) clips.push_back(e.id);
    if (clips.empty() || track->freeze) return;  // a frozen track plays its print
    std::int32_t nextId = 0;
    for (const TimedEvent& e : n.events) nextId = std::max(nextId, e.event.noteId + 1);
    const time::TimeMap& tm = *s.timeMap;
    double fastest = 0;
    for (const auto& t : tm.tempo()) fastest = std::max(fastest, t.bpm);
    // A playrate plan's block covers up to four times the song.
    const double blockBeats =
        double(p.block) / p.rate * fastest / 60.0 * (p.rateEnabled ? model::kMaxPlayrate : 1.0);
    const auto& prepared = p.preparedSources;
    for (const Id id : clips) {
        const model::Clip& clip = *s.clips.find(id);
        ClipPlayer pl;
        pl.clip = id;
        pl.midi = clip.kind == model::ClipKind::Midi;
        pl.once = clip.mode == model::ClipMode::Once;
        pl.muted = clip.mute;
        const model::Take* take = clip.activeTake ? s.takes.find(*clip.activeTake) : nullptr;
        if (pl.midi) {
            pl.periodBeats = clip.length;
            const model::MidiSource* src =
                take && take->source && take->source->kind == model::Kind::Midi
                    ? s.midi.find(*take->source)
                    : nullptr;
            if (src) midiEvents(pl, clip, id, *take, *src, nextId);
            // Following live (ADR-0098 X4): what placement would follow, by
            // tables within the budget, else by its key, else as written.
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
            pl.periodItems = take && !clipLaysAsOneItem(s, clip, *take);
            pl.loopStartFrames = time::samplesAt(clip.loop.start, p.rate);
            pl.loopFrames = time::samplesAt(clip.loop.length, p.rate);
            if (pl.loopOn && pl.loopFrames <= 0) pl.loopOn = false;
            const bool skipped =
                prepared && std::find(prepared->clipsSkipped.begin(), prepared->clipsSkipped.end(),
                                      id) != prepared->clipsSkipped.end();
            // Past the memory budget: no player, so it cannot be launched,
            // and a track playing it returns to the arrangement (carryLaunch).
            if (skipped) continue;
            const auto found = prepared && clip.activeTake
                                   ? prepared->takes.find(*clip.activeTake)
                                   : std::map<Id, PreparedSource>::const_iterator{};
            if (take && take->source) {
                if (!prepared || found == prepared->takes.end() || !found->second.data) {
                    p.warnings.push_back(
                        id.str() + ": " +
                        (prepared && found != prepared->takes.end() && found->second.error
                             ? found->second.error->message
                             : "source audio is not prepared"));
                } else {
                    MediaVariant variant;
                    variant.playrate = take->playrate > 0.0 ? take->playrate : 1.0;
                    variant.pitch = take->pitch;
                    variant.preservePitch = take->preservePitch;
                    variant.pitchMode = take->pitchMode;
                    Clip& c = pl.audio;
                    c.item = id;
                    c.take = *clip.activeTake;
                    c.data = found->second.data;
                    c.offset = time::samplesAt(take->startOffset, p.rate / variant.speed());
                    c.mode = take->channelMode;
                    const double g = dbToGain(clip.gainDb) * dbToGain(take->gainDb) *
                                     (take->phaseInvert ? -1.0 : 1.0);
                    const auto [pl_, pr] = balanceSides(take->pan / 100.0);
                    c.gainL = g * pl_;
                    c.gainR = g * pr;
                    // Its own fades, shaping each pass (S3 step C).
                    c.fadeIn = time::samplesAt(clip.fadeIn.length, p.rate);
                    c.fadeOut = time::samplesAt(clip.fadeOut.length, p.rate);
                    c.fadeInShape = clip.fadeIn.shape;
                    c.fadeOutShape = clip.fadeOut.shape;
                    c.fadeInCurve = clip.fadeIn.curve;
                    c.fadeOutCurve = clip.fadeOut.curve;
                }
            }
            // A period that is not whole beats drifts from the bar grid.
            const double beats = clip.length * tm.bpmAt(0) / 60.0;
            if (std::abs(beats - std::round(beats)) > 0.01)
                p.warnings.push_back(id.str() + ": launch.tempo: its " +
                                     json::formatDouble(clip.length) + " s are " +
                                     json::formatDouble(std::round(beats * 100) / 100) +
                                     " beats at the project's tempo, so it drifts from the bars");
        }
        n.players.push_back(std::move(pl));
    }
    // Their take chains (compiled with the timeline's): the clip's and the
    // take's gain and pan apply after the chain, as an item's do (ADR-0097,
    // amended 2026-11-20). A chain without a player never plays.
    for (std::size_t k = 0; k < n.takeChains.size(); ++k) {
        TakeChain& tc = n.takeChains[k];
        if (!tc.clipChain) continue;
        tc.player = playerOf(n, tc.item);
        if (tc.player < 0) continue;
        n.players[static_cast<std::size_t>(tc.player)].chain = static_cast<int>(k);
        const model::Clip& clip = *s.clips.find(tc.item);
        const model::Take& take = *s.takes.find(tc.take);
        const double g =
            dbToGain(clip.gainDb) * dbToGain(take.gainDb) * (take.phaseInvert ? -1.0 : 1.0);
        const auto [l, r] = balanceSides(take.pan / 100.0);
        tc.gainL = g * l;
        tc.gainR = g * r;
    }
    n.launchFadeFrames = std::max<std::int64_t>(1, time::samplesAt(kLaunchFadeSeconds, p.rate));
    n.arrangementGains.assign(p.block, 1.0f);
    n.launchBuf.init(p.block);
    n.launchUndos = std::make_unique<LaunchUndos>();
    // On a playrate plan, the readers its audio is played through (S3).
    if (!p.rateEnabled) return;
    if (std::any_of(n.players.begin(), n.players.end(),
                    [](const ClipPlayer& pl) { return !pl.midi; })) {
        for (PlayerReader& r : n.launchReaders) makeReader(r, p);
        // A launch reaches it early enough to warm its converter up: one
        // prime per quantum played, over the converter's output lookahead,
        // and a quantum to spare (S3 step D's measure).
        if (p.rateStretch) {
            const int lookahead = n.launchReaders[0].state->stretch->lookahead();
            n.launchWarm =
                (std::int64_t(lookahead + kRateQuantum - 1) / kRateQuantum + 1) * kRateQuantum;
        }
    }
    // A clip with take FX or envelopes reads through its chain's input,
    // from the source through the stretch converter into the take FX, and
    // with the pitch kept warms its launch up on a second reader, its input
    // the chain's lead ahead (ADR-0097, revised 2026-11-29).
    for (TakeChain& tc : n.takeChains)
        if (tc.clipChain && tc.player >= 0 &&
            !n.players[static_cast<std::size_t>(tc.player)].midi) {
            makeReader(tc.clipReader, p);
            if (p.rateStretch) makeReader(tc.clipWarm, p);
        }
}

// --- A rack's Notes feed (rack_runtime.h): its source track's launches ----------

void compileFeedClips(Plan& p, NotesFeed& feed, const Session& s) {
    feed.players.clear();
    feed.launch = {};
    feed.follows = false;
    if (!p.clipPlayers || !feed.source) return;
    const model::Track* track = s.tracks.find(*feed.source);
    if (!track || track->type != model::StripType::Channel || track->freeze) return;
    // The same tracks as compileClipPlayers: a channel with clips, not frozen.
    feed.follows = std::any_of(s.clips.begin(), s.clips.end(),
                               [&](const auto& e) { return e.value->track == *feed.source; });
    if (!feed.follows) return;
    std::int32_t nextId = 0;
    for (const TimedEvent& e : feed.events) nextId = std::max(nextId, e.event.noteId + 1);
    std::size_t voices = 0, window = 0;
    const time::TimeMap& tm = *s.timeMap;
    double fastest = 0;
    for (const auto& t : tm.tempo()) fastest = std::max(fastest, t.bpm);
    const double blockBeats =
        double(p.block) / p.rate * fastest / 60.0 * (p.rateEnabled ? model::kMaxPlayrate : 1.0);
    for (const auto& e : s.clips) {
        const model::Clip& clip = *e.value;
        if (clip.track != *feed.source || clip.kind != model::ClipKind::Midi) continue;
        ClipPlayer pl;
        pl.clip = e.id;
        pl.once = clip.mode == model::ClipMode::Once;
        pl.muted = clip.mute;
        pl.periodBeats = clip.length;
        const model::Take* take = clip.activeTake ? s.takes.find(*clip.activeTake) : nullptr;
        const model::MidiSource* src =
            take && take->source && take->source->kind == model::Kind::Midi
                ? s.midi.find(*take->source)
                : nullptr;
        if (src) midiEvents(pl, clip, e.id, *take, *src, nextId);
        // The feed takes the notes as the track sounds them (review round 86
        // H2): the same tables as its player (compileClipPlayers, which warns
        // of the budget).
        if (clip.follow != model::ClipFollow::None) givePlayer(pl, followPlayer(p, pl, clip, s));
        const auto [v, w] = midiSizing(pl, blockBeats);
        voices = std::max(voices, v);
        window = std::max(window, w);
        feed.players.push_back(std::move(pl));
    }
    feed.clipEvents.reserve(window + 1);
    feed.block.reserve(feed.block.capacity() + window + 1);
    if (p.rateEnabled) {  // the playrate path plays them through its stage (feedRateMidi)
        Stage& st = feed.midiStage;
        st.blockEvents.reserve(st.blockEvents.capacity() + window + voices + 1);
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

void addRetiring(Plan& to, const Plan& from) {
    for (Node& n : to.nodes) {
        const Node* old = findNode(from, n.id);
        if (!old) continue;
        for (const ClipPlayer& pl : old->players) {
            if (pl.midi || pl.chain >= 0 || !pl.audio.data || playerOf(n, pl.clip) >= 0) continue;
            ClipPlayer r;
            r.clip = pl.clip;
            r.midi = false;
            r.once = pl.once;
            r.muted = pl.muted;
            r.audio.data = pl.audio.data;
            r.audio.offset = pl.audio.offset;
            r.audio.mode = pl.audio.mode;
            r.audio.gainL = pl.audio.gainL;
            r.audio.gainR = pl.audio.gainR;
            r.audio.fadeIn = pl.audio.fadeIn;  // its own fades (S3 step C)
            r.audio.fadeOut = pl.audio.fadeOut;
            r.audio.fadeInShape = pl.audio.fadeInShape;
            r.audio.fadeOutShape = pl.audio.fadeOutShape;
            r.audio.fadeInCurve = pl.audio.fadeInCurve;
            r.audio.fadeOutCurve = pl.audio.fadeOutCurve;
            r.periodFrames = pl.periodFrames;
            r.loopStartFrames = pl.loopStartFrames;
            r.loopFrames = pl.loopFrames;
            r.loopOn = pl.loopOn;
            n.retiring.push_back(std::move(r));
        }
        // A node left without players has no launch buffers of its own.
        if (!n.retiring.empty() && n.players.empty()) {
            n.launchFadeFrames =
                std::max<std::int64_t>(1, time::samplesAt(kLaunchFadeSeconds, to.rate));
            n.arrangementGains.assign(to.block, 1.0f);
            n.launchBuf.init(to.block);
        }
        if (!n.retiring.empty() && to.rateEnabled)
            for (PlayerReader& r : n.launchReaders) makeReader(r, to);
    }
}

void applyLaunch(Node& n, const LaunchAction& a, bool* warmSwapped) SUPPLE_RT {
    // Its readers rotate: what played goes out on reader 1, and a launch warmed
    // up on reader 2 comes in on reader 0 with its converter's history; else
    // reader 0 takes the one that was going out (a tape reader keeps no
    // history, so this changes nothing there).
    auto& r = n.launchReaders;
    std::swap(r[0], r[1]);
    if (a.kind == LaunchState::Kind::Clip && a.player >= 0 && r[2].state &&
        r[2].player == &n.players[static_cast<std::size_t>(a.player)] &&
        r[2].anchor == a.anchorSample && r[2].startQuantum != INT64_MIN) {
        std::swap(r[0], r[2]);
        if (warmSwapped) *warmSwapped = true;
        // What went out before is over (switches are a warm-up apart): reader 2
        // starts the next warm-up with no previous reading.
        r[2].previousLive = false;
    } else {
        r[0].previousLive = false;  // a reading of its own from here
    }
    // Its early halves are done; a later launch's may already be waiting,
    // launches closer together than the lead.
    n.launch.warm.taken(a);
    n.launch.next.taken(a);
    n.launch.entry.taken(a);
    LaunchState& L = n.launch.now;
    using Kind = LaunchState::Kind;
    using Fade = LaunchState::Fade;
    L.fade = L.kind == Kind::Arrangement ? Fade::Arrangement
             : L.kind == Kind::Clip      ? Fade::Player
                                         : Fade::None;
    L.fadePlayer = L.player;
    L.fadeAnchorSample = L.anchorSample;
    L.fadeAnchorBeat = L.anchorBeat;
    L.fadeStart = a.anchorSample;
    L.kind = a.kind;
    L.player = a.kind == Kind::Clip ? a.player : -1;
    L.anchorSample = a.anchorSample;
    L.anchorBeat = a.anchorBeat;
    L.unanchored = false;
    n.releaseHeld = true;  // what was left's notes end at this block's start
    n.launch.fresh = true;
    n.launch.switchPending = true;
}

void applyFeedLaunch(NotesFeed& feed, LaunchState::Kind kind, Id clip, std::int64_t anchorSample,
                     double anchorBeat) SUPPLE_RT {
    LaunchState& L = feed.launch;
    L.kind = kind;
    L.player = kind == LaunchState::Kind::Clip ? playerOf(feed, clip) : -1;  // -1: audio
    L.anchorSample = anchorSample;
    L.anchorBeat = anchorBeat;
    L.unanchored = false;
    feed.releaseHeld = true;  // what the track source holds ends at the switch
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
// plan lacks the clip it plays: then it is the arrangement. A retiring player
// belongs to the plan that kept it.
template <class From, class To>
bool remapState(const From& from, const To& to, LaunchState& L) SUPPLE_RT {
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0) {  // (a feed's audio clip has none)
        L.player = remapPlayer(from, to, L.player);
        if (L.player < 0) {
            L = LaunchState{};
            return true;
        }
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
    remapPending(from, to, launch.next);
    remapPending(from, to, launch.entry);
    remapPending(from, to, launch.warm);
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

void carryLaunch(const Node& old, Node& n) SUPPLE_RT {
    n.launch = old.launch;
    LaunchState& L = n.launch.now;
    const bool lost =
        remapState(old, n, L) || (n.players.empty() && L.kind != LaunchState::Kind::Arrangement);
    n.launchReturned = lost;
    if (lost) {
        L = LaunchState{};
        n.releaseHeld = true;  // the clip's notes end
        // The playing audio clip, if the new plan keeps it only to fade out,
        // crossfades into the arrangement.
        const LaunchState& was = old.launch.now;
        if (was.kind == LaunchState::Kind::Clip && was.player >= 0)
            for (std::size_t k = 0; k < n.retiring.size(); ++k)
                if (n.retiring[k].clip == old.players[static_cast<std::size_t>(was.player)].clip) {
                    L.fade = LaunchState::Fade::Retiring;
                    L.fadePlayer = static_cast<int>(k);
                    L.fadeStart = kFadeAtNext;
                    L.fadeAnchorSample = was.anchorSample;
                    L.fadeUnanchored = was.unanchored;
                }
    }
    // The launches on their way to it, while the new plan still takes them
    // early.
    n.launch.next.on &= !n.players.empty();
    n.launch.entry.on &= n.modClipChain && !n.players.empty();
    n.launch.warm.on &= n.launchWarm > 0 && !n.players.empty();
    remapPending(old, n, n.launch);
    carryLaunchUndos(old, n);
    // A rack's Notes feeds, by module and clip: one whose source changed, or
    // whose clip the new plan lacks, follows the arrangement again.
    if (!n.rack || !old.rack) return;
    for (NotesFeed& feed : n.rack->notes)
        for (const NotesFeed& was : old.rack->notes) {
            if (was.id != feed.id) continue;
            if (was.source != feed.source || feed.players.empty()) break;
            feed.launch = was.launch;
            if (remapState(was, feed, feed.launch)) feed.releaseHeld = true;
            break;
        }
}

void launchWrapped(Node& n) SUPPLE_RT {
    LaunchState& L = n.launch.now;
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0 &&
        n.players[static_cast<std::size_t>(L.player)].once) {
        L.kind = LaunchState::Kind::Held;
        L.player = -1;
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
    n.launch.fresh = false;
    if (n.rack)
        for (NotesFeed& feed : n.rack->notes) {
            feed.launch.unanchored = true;
            feed.launchFresh = false;
        }
}

// --- Clip chains (ADR-0097, amended 2026-11-20) ---------------------------------

void prelaunch(Node& n, const LaunchAction& a, std::int64_t key) SUPPLE_RT {
    n.launch.next = {a, key, true};
    n.launch.entry.taken(a);  // its input takes it from here
}

void preenter(Node& n, const LaunchAction& a, std::int64_t key) SUPPLE_RT {
    n.launch.entry = {a, key, true};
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
            L.entry = u.before.entry;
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
        for (PendingSwitch* s : {&L.next, &L.entry, &L.warm})
            if (s->key < heardEnd) s->on = false;
        if (inexact && undos.lostEpoch == epoch && undos.lostKey >= heardEnd) *inexact = true;
        launchRelocated(n);
    }
    undos.clear();
    return any;
}

}  // namespace supple::engine::detail
