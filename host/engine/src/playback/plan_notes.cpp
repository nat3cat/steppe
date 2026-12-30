// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's notes on the main thread (plan_notes.h): the session's compiled into
// events, given the origins a swap knows them by, and their turns bound to the
// instruments that play them.
#include "playback/plan_notes.h"

#include <algorithm>
#include <map>
#include <set>

#include "launcher/clip_launch.h"
#include "midi/item_controls.h"
#include "midi/midi_turns.h"
#include "playback/plan_compile.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"
#include "rack/rack_compile.h"
#include "supple/clap/semantic_params.h"
#include "supple/engine/music.h"
#include "supple/model/follow.h"
#include "supple/model/note_gain.h"
#include "supple/model/source_mapping.h"
#include "supple/model/struck_keys.h"

namespace supple::engine::detail {

host::Event controlEvent(const midi::Control& c) {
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
            ev.key = c.number;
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

void NoteNames::name(host::Event& e, const NoteOrigin& origin) {
    if (isKeyPressure(e)) {
        if (const auto note = last_.find({e.midi[0] & 15, e.key}); note != last_.end())
            e.noteId = note->second;
        return;
    }
    if (e.kind == host::Event::Kind::Midi || e.noteId < 0) return;
    const int written = origin.addressKey(e.key);
    const auto [at, unnamed] = names_.try_emplace(e.noteId, 0);
    if (unnamed) {
        std::uint64_t hash = 0xcbf29ce484222325u;
        for (const std::uint64_t part :
             {origin.item, origin.take, origin.source, static_cast<std::uint64_t>(origin.tick),
              static_cast<std::uint64_t>(origin.pass), static_cast<std::uint64_t>(e.channel),
              static_cast<std::uint64_t>(written)}) {
            hash = (hash ^ part) * 0x9e3779b97f4a7c15u;
            hash ^= hash >> 32;
        }
        // (Equal strikes count up: they are told apart by their order alone.)
        auto id = static_cast<std::int32_t>(hash % static_cast<std::uint64_t>(kRoutedNoteBase));
        while (!taken_.insert(id).second) id = (id + 1) % kRoutedNoteBase;
        at->second = id;
    }
    e.noteId = at->second;
    if (e.kind == host::Event::Kind::NoteOn) last_[{e.channel, written}] = e.noteId;
}

midi::Control controlOf(const std::uint8_t (&bytes)[3]) {
    midi::Control c;
    c.channel = static_cast<std::uint8_t>(bytes[0] & 0x0f);
    switch (bytes[0] & 0xf0) {
        case 0xb0:
            c.kind = midi::ControlKind::CC;
            c.number = bytes[1];
            c.value = bytes[2];
            break;
        case 0xc0:
            c.kind = midi::ControlKind::ProgramChange;
            c.value = bytes[1];
            break;
        case 0xd0:
            c.kind = midi::ControlKind::ChannelPressure;
            c.value = bytes[1];
            break;
        case 0xa0:
            c.kind = midi::ControlKind::PolyPressure;
            c.number = bytes[1];
            c.value = bytes[2];
            break;
        default:  // 0xe0
            c.kind = midi::ControlKind::PitchBend;
            c.value = (bytes[2] << 7 | bytes[1]) - 8192;
            break;
    }
    return c;
}

std::vector<TimedEvent> itemEvents(const Session& s, std::span<const Id> from, double startSeconds,
                                   double rate, const Silenced& silenced, bool ownInstrument,
                                   std::span<const Id> elsewhere) {
    std::vector<TimedEvent> out;
    std::vector<PlayedControl> controls;
    const time::TimeMap& tm = *s.timeMap;
    const std::int64_t origin = time::samplesAt(startSeconds, rate);
    std::int32_t noteId = 0;
    for (const Id id : from) {
        const model::Item& it = *s.items.find(id);
        if (it.mute || !it.activeTake) continue;
        const model::Take* take = s.takes.find(*it.activeTake);
        if (!take || !take->source || take->source->kind != Kind::Midi) continue;
        const model::MidiSource* src = s.midi.find(*take->source);
        if (!src) continue;
        const midi::Sequence& seq = src->sequence;
        const model::ItemSpan span = model::itemSpan(s, it);
        const double startBeat = span.startBeat, endSec = span.endSec;
        const double rateScale = take->playrate > 0 ? take->playrate : 1.0;
        const double loopBeats = seq.ppq > 0 ? static_cast<double>(seq.length) / seq.ppq : 0.0;
        const bool looping = it.loop && loopBeats > 0;
        const model::SourceBeatMapping mapping{take->startOffset, rateScale, loopBeats};
        const double sourceOffset = mapping.sourceOffset(looping);
        // A following take (ADR-0098): each note-on sounds as
        // model::soundingKey says at the place of its start, which
        // model::notePlace gives from its unwrapped source beat, as
        // model::soundingNotes walks the same passes; its note-off ends that
        // key.
        const bool follows = take->follow != model::ClipFollow::None;
        const double wholeCycles = take->startOffset - sourceOffset;
        const double gain = ownInstrument ? 1 : model::noteGain(it.gainDb, *take);
        const std::int64_t endSample = time::samplesAt(endSec, rate) - origin;
        const double lengthBeats = tm.beatAt(endSec) - startBeat;
        const auto sampleAt = [&](double itemBeat) {
            // Well past the end, the tempo map isn't asked: each piece of a long
            // recording that was cut up still has all of its events.
            if (itemBeat > lengthBeats + 1) return endSample;
            const double sec = tm.secondsAt(startBeat + itemBeat);
            return time::samplesAt(std::min(sec, endSec), rate) - origin;
        };
        auto toSample = [&](double contentBeat, double pass) -> std::optional<std::int64_t> {
            const double itemBeat = mapping.itemBeat(contentBeat, pass, looping);
            if (itemBeat < 0) return std::nullopt;
            return sampleAt(itemBeat);
        };
        const bool cut = silenced.cuts(id);
        // Within what is silenced, in the item's beats.
        const double silence =
            cut ? tm.beatAt((double(origin) + (double(silenced.from) + double(silenced.to)) / 2) /
                            rate) -
                      startBeat
                : 0;
        const int reps = looping ? 1 + static_cast<int>(std::floor(
                                           (lengthBeats * rateScale + sourceOffset) / loopBeats))
                                 : 1;
        model::StruckKeys struck(seq.controls);
        // Include the previous cycle so a note-off that spans the source
        // boundary can end the voice retriggered at the item's start.
        for (int k = looping ? -1 : 0; k < reps; ++k) {
            const double offset = k * loopBeats;
            for (const midi::Note& n : seq.notes) {
                if (gain == 0) break;
                if (looping && n.start >= seq.length) continue;
                const double b0 = static_cast<double>(n.start) / seq.ppq;
                auto on = toSample(b0, k);
                // A take can start in the middle of a note (for example after
                // item.split). Retrigger the held note at the item's boundary.
                if (!on) {
                    if (static_cast<double>(n.start + n.length) / seq.ppq + offset <= sourceOffset)
                        continue;
                    on = time::samplesAt(tm.secondsAt(startBeat), rate) - origin;
                }
                if (*on >= endSample) continue;
                auto off = toSample(static_cast<double>(n.start + n.length) / seq.ppq, k);
                const std::int64_t offS = std::max(*on + 1, off ? *off : *on + 1);
                TimedEvent a;
                a.origin = {id.n,
                            it.activeTake->n,
                            take->source->n,
                            n.start,
                            k,
                            false,
                            static_cast<std::int16_t>(n.pitch)};
                a.turned = !n.turns.empty();
                a.sourceRow = static_cast<std::uint32_t>(&n - seq.notes.data()) + 1;
                a.event.kind = host::Event::Kind::NoteOn;
                a.event.channel = n.channel;
                a.event.key = n.pitch;
                if (follows) {
                    const model::NotePlace place = model::notePlace(
                        *take, startBeat, b0 + static_cast<double>(k) * loopBeats + wholeCycles);
                    a.event.key = static_cast<std::int16_t>(
                        model::soundingKey(take->context, take->follow, *s.contextView,
                                           place.contextBeat, place.songBeat, n.channel, n.pitch)
                            .pitch);
                    a.origin.followed = true;
                }
                a.event.velocity = model::noteStrength(n.velocity, gain);
                const double begins = mapping.itemBeat(b0, k, looping);
                const auto strike = [&](std::int64_t first, std::int64_t last, double beat) {
                    a.sample = first;
                    a.event.noteId = noteId++;
                    struck.add(n.channel, n.pitch, beat, out.size());
                    out.push_back(a);
                    TimedEvent b = a;
                    b.sourceRow = 0;
                    b.turned = false;
                    b.sample = last;
                    b.event.kind = host::Event::Kind::NoteOff;
                    b.event.velocity = n.offVelocity / 127.0;
                    out.push_back(b);
                };
                if (!cut) {
                    strike(*on, offS, begins);
                    continue;
                }
                // As the two parts of the item that are left would play it.
                if (*on < silenced.from) strike(*on, std::min(offS, silenced.from), begins);
                if (offS > silenced.to)
                    strike(std::max(*on, silenced.to), offS, std::max(begins, silence));
            }
        }
        // Where a recording silences part of the item, the part before leaves its controllers at
        // rest, since what plays there now would go on under its pedal, and the part after finds
        // them as they would be.
        HeardControls before, all;
        placeControls(seq, mapping, looping, lengthBeats,
                      [&](double beat, const midi::Control& c, Moves moves) {
                          const std::int64_t at = sampleAt(beat);
                          if (at >= endSample && moves != Moves::End) return Placed::Past;
                          if (cut) {
                              if (at < silenced.from) before.hear(c);
                              if (at <= silenced.to) all.hear(c);
                              if (at >= silenced.from && at < silenced.to) return Placed::Within;
                          }
                          PlayedControl played{at, c, id.n, moves, moves == Moves::OnNotes};
                          if (c.kind == midi::ControlKind::PolyPressure) {
                              played.key = c.number;
                              if (const auto note = struck.at(c.channel, c.number, beat)) {
                                  played.control.number =
                                      static_cast<std::uint8_t>(out[*note].event.key);
                                  played.withOnset = at == out[*note].sample;
                              } else if (follows && c.channel != 9) {
                                  return Placed::Within;  // as written it would press another note
                              }
                          }
                          controls.push_back(played);
                          return Placed::Within;
                      });
        if (cut) {
            for (const midi::Control& c : letGo(before.held()))
                controls.push_back({silenced.from, c, id.n, Moves::End});
            if (silenced.to < endSample)
                for (const midi::Control& c : all.held())
                    controls.push_back({silenced.to, c, id.n, Moves::Held});
        }
    }
    const auto play = [&](std::vector<PlayedControl>& of, std::int32_t whose) {
        joinEdges(of);
        for (const PlayedControl& c : of) {
            TimedEvent ev;
            ev.sample = c.at;
            ev.event = controlEvent(c.control);
            ev.event.noteId = whose;
            if (c.key >= 0) ev.event.key = c.key;
            ev.origin.item = c.item;
            ev.withOnset = c.withOnset;
            out.push_back(ev);
        }
    };
    if (!elsewhere.empty()) {
        std::vector<PlayedControl> chains = controls;
        std::erase_if(chains, [&](const PlayedControl& c) {
            return std::any_of(elsewhere.begin(), elsewhere.end(),
                               [&](Id id) { return id.n == c.item; });
        });
        play(chains, kChainsController);
    }
    play(controls, elsewhere.empty() ? kPlayersController : kSendsController);
    // At one sample, releases come first and strikes last, but for the pressures of their notes.
    const auto rank = [](const TimedEvent& ev) {
        return ev.event.kind == host::Event::Kind::NoteOff  ? 0
               : ev.event.kind == host::Event::Kind::NoteOn ? 2
               : ev.withOnset                               ? 3
                                                            : 1;
    };
    std::stable_sort(out.begin(), out.end(), [&](const TimedEvent& a, const TimedEvent& b) {
        if (a.sample != b.sample) return a.sample < b.sample;
        return rank(a) < rank(b);
    });
    return out;
}

std::vector<TimedEvent> compileTrackEvents(const Session& s, Id track, double startSeconds,
                                           double rate, const Silenced& silenced) {
    return itemEvents(s, SessionIndex(s, silenced).items(track), startSeconds, rate, silenced);
}

std::size_t laneEventRoom(const Plan& p, const ParamLane& lane, std::size_t frames) {
    const auto pts = lane.curve.points();
    std::size_t most = pts.size();
    if (!lane.clipTime) {  // a clip's points pass again at its loop, and may be in beats
        const auto reach = static_cast<std::int64_t>(frames) * (p.rateEnabled ? 4 : 1);
        most = 0;
        for (std::size_t a = 0, b = 0; a < pts.size(); ++a) {
            while (b < pts.size() && pts[b].sample < pts[a].sample + reach) ++b;
            most = std::max(most, b - a);
        }
    }
    // Its grid, a run's first frame, and where that run's modulation arrives.
    return frames / kAutomationStep + 3 + std::min(most, frames);
}

std::size_t reserveStarts(ChaseState& chasing, const ChaseIndex& timeline,
                          std::span<const ClipPlayer> players) {
    std::size_t most = timeline.most(), start = most, all = most;
    for (const ClipPlayer& pl : players) {
        most = std::max(most, pl.chase.most());
        start = std::max(start, 2 * pl.chase.most());
        all += pl.chase.most();
    }
    chasing.found.reserve(most);
    return 2 * (start + std::min(all, Resting::kPlaces));
}

// Events, shifted by each track's solved timeline shift so its own notes stay
// aligned with what arrives from upstream.
void prepareEvents(Plan& p, const Session& s, const SessionIndex& index) {
    const std::size_t block = p.block;
    for (Node& n : p.nodes) {
        if (n.rack) {
            prepareRack(p, n, s);
            continue;
        }
        // A MIDI take whose chain holds an instrument plays it there, not on the track's.
        std::vector<Id> ownInstrument;
        for (TakeChain& tc : n.takeChains) {
            if (tc.noteTarget >= 0) {
                // A clip's chain takes its player's notes (compileClipPlayers).
                if (!tc.clipChain) {
                    ownInstrument.push_back(tc.item);
                    tc.events =
                        itemEvents(s, {&tc.item, 1}, p.startSeconds, p.rate, p.silenced, true);
                }
                // Its input runs ahead of the song. (Notes before the
                // song's start are due at once at the first frame: the locate
                // there takes them, locateTakes and rateEvents.)
                const std::int64_t ahead = n.notesShift(tc);
                for (auto& ev : tc.events) ev.sample += ahead;
                tc.chase = chaseIndexOf(tc.events);
                tc.past.reserve(tc.chase.most());
            }
            // Reserve every block's events (processing never allocates): notes
            // and their releases for its instrument, parameter automation.
            for (std::size_t k = 0; k < tc.chain.size(); ++k) {
                Stage& st = tc.chain[k];
                std::size_t need = 1;
                if (static_cast<int>(k) == tc.noteTarget)
                    need += std::min<std::size_t>(tc.events.size(), 4 * block) +
                            st.voices.capacity() + reserveStarts(tc.chasing, tc.chase);
                else if (st.instance && st.instance->acceptsNotes())
                    need += 256;  // what it lets go of, should it have been the one (letGo)
                for (const ParamLane& ln : st.lanes) need += laneEventRoom(p, ln, block);
                need += st.modEvents;  // its modulation (ADR-0096)
                st.blockEvents.reserve(need);
            }
        }
        n.events = itemEvents(s, index.items(n.id), p.startSeconds, p.rate, p.silenced, false,
                              ownInstrument);
        // Sends hear every MIDI item, including takes with instruments. Those
        // takes still play only their own instruments on this strip.
        for (auto& timed : n.events) {
            const bool own = std::any_of(ownInstrument.begin(), ownInstrument.end(),
                                         [&](Id id) { return id.n == timed.origin.item; });
            if (!own || timed.event.noteId < 0) continue;
            const auto id = static_cast<std::size_t>(timed.event.noteId);
            if (n.midiTakeSources.size() <= id) n.midiTakeSources.resize(id + 1);
            n.midiTakeSources[id] = true;
            timed.turned = false;  // its own take instrument binds the changes
        }
        for (auto& ev : n.events) ev.sample += n.timelineShift;
        n.chase = chaseIndexOf(n.events);
        n.nextEvent = streamOf(n).cursorAt(0);
        if (p.clipPlayers)
            compileClipPlayers(p, n, s, index.clips(n.id));  // the clip launcher (ADR-0097)
        // A clip chain's instrument takes the clip's notes (clipChainMidi):
        // a block's window on each side of a loop fold, and what it held.
        for (TakeChain& tc : n.takeChains)
            if (tc.clipChain && tc.player >= 0 && tc.noteTarget >= 0) {
                Stage& st = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
                const ClipPlayer& pl = n.players[static_cast<std::size_t>(tc.player)];
                tc.past.reserve(2 * pl.chase.most());
                st.blockEvents.reserve(st.blockEvents.capacity() + 2 * n.clipWindow +
                                       st.voices.capacity() + 2 +
                                       reserveStarts(tc.chasing, tc.chase, {&pl, 1}));
            }
        // Reserve the most events any block-long window holds (events are
        // sorted; after a seek, blocks start anywhere), so processBlock never
        // allocates.
        std::size_t windowMax = 0;
        for (std::size_t a = 0, b = 0; a < n.events.size(); ++a) {
            if (b < a) b = a;
            while (b < n.events.size() &&
                   n.events[b].sample < n.events[a].sample + static_cast<std::int64_t>(block) *
                                                                 (p.rateEnabled ? 4 : 1))
                ++b;
            windowMax = std::max(windowMax, b - a);
        }
        const auto laneEvents = [&](const Stage& st) {
            std::size_t lanes = 0;
            for (const ParamLane& ln : st.lanes) lanes += laneEventRoom(p, ln, block);
            return lanes;
        };
        // Input FX take automation and modulation only (they hear no notes).
        for (Stage& st : n.inputChain) st.blockEvents.reserve(laneEvents(st) + st.modEvents);
        for (Stage& st : n.chain) {
            const std::size_t lanes = laneEvents(st) + st.modEvents;
            const bool noteTarget =
                n.noteTarget >= 0 && &st == &n.chain[static_cast<std::size_t>(n.noteTarget)];
            const std::size_t notes =
                noteTarget ? st.voices.capacity() : 0;  // releases at a wrap or route edit
            const std::size_t live = noteTarget && n.midiIn ? kMaxMidiInputEvents : 0;
            st.blockEvents.reserve(windowMax + n.clipWindow + 1 + lanes + notes + live);
        }
    }
}

namespace {

// Only the matching generated instrument understands these offsets. A
// parameter with the same key can have a different name, range or meaning.
TurnParams polyKnobs(const Session& s, Stage* target) {
    if (!target || !target->instance) return {};
    const auto* fx = s.fx.find(target->fx);
    auto& in = *target->instance;
    if (!fx || !isMusicInstrument(fx->plugin) || in.info().id != fx->plugin.id ||
        !in.info().semantic)
        return {};
    const auto schema = in.semanticSchema();
    return schema ? turnParams(*schema, in.params()) : TurnParams{};
}

// Bind once per source row per target. Loop passes may share amounts but
// have distinct compiled note ids, then distinct running ids on the player.
void bindTurns(Plan& p, const Session& s, std::vector<Stage>& chain, int first, bool bus, Id owner,
               const std::vector<TimedEvent>& events, std::size_t count) {
    struct Strike {
        const midi::Note* note;
        std::size_t id;
    };
    std::vector<Strike> strikes;
    std::set<midi::Knob> missing;
    for (const auto& timed : events) {
        if (!timed.turned) continue;
        const auto* source =
            s.midi.find({Kind::Midi, static_cast<std::uint32_t>(timed.origin.source)});
        const auto& note = source->sequence.notes[timed.sourceRow - 1];
        strikes.push_back({&note, static_cast<std::size_t>(timed.event.noteId)});
        for (const auto& t : note.turns) missing.insert(*t.knob);
    }
    if (strikes.empty()) return;
    // A layer on the bus can still hear the original strike, including
    // when the first instrument is bypassed. A MIDI effect's newly
    // generated notes are independent and carry no such reference.
    bool original = true;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (!bus && static_cast<int>(i) != first) continue;
        auto& stage = chain[i];
        const auto knobs = polyKnobs(s, &stage);
        if ((!stage.bypass || stage.levels.bypass.active()) && original) {
            for (const auto& [knob, param] : knobs) missing.erase(knob);
            if (bus && stage.busPart >= 0 && !stage.busMerge) original = false;
        }
        if (knobs.empty()) continue;
        std::map<const midi::Note*, NoteTurns::Span> rows;
        auto& turns = stage.turns;
        for (const auto& strike : strikes) {
            auto [row, newRow] = rows.try_emplace(strike.note);
            auto& span = row->second;
            if (newRow) {
                for (const auto& turn : strike.note->turns) {
                    auto match = knobs.find(*turn.knob);
                    if (match == knobs.end()) continue;
                    if (turns.notes.empty()) turns.notes.resize(count);
                    if (!span.count) span.first = static_cast<std::uint32_t>(turns.values.size());
                    ++span.count;
                    turns.values.push_back({match->second.id, turn.amount / (turn.knob->maximum -
                                                                             turn.knob->minimum)});
                }
            }
            if (span.count) turns.notes[strike.id] = span;
        }
        if (!turns.values.empty()) stage.blockEvents.reserve(host::Instance::kBridgeBlockEvents);
    }
    if (!missing.empty())
        p.warnings.push_back(owner.str() +
                             ": some note turns have no matching active instrument on the original "
                             "notes. Those turns stay on the notes but won't sound.");
}

}  // namespace

// Immutable musical origins let adoption rebind compiled ids after a
// MIDI edit or time-map change. Build the lookup here, never scan a model on audio.
// A note's ordinal counts the earlier note-ons with its origin, port,
// channel and key (a keyless note's written key, so a mapping that sends
// two written keys to one renumbers nothing): the note-ons, sorted by that
// address and then by arrival, are numbered along each run. The work lists
// are reused.
void prepareNoteSources(Plan& p, const Session& s) {
    p.sourceNotes = s.midi;
    using Address = decltype(NoteSource{}.addressWithoutOrdinal());
    std::vector<std::pair<Address, std::uint32_t>> arrivals;  // address, index in `ons`
    std::vector<std::uint32_t> ons, ordinals;                 // note-on events, their ordinals
    auto sources = [&](Stage& st, const std::vector<TimedEvent>& events) {
        ons.clear();
        arrivals.clear();
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i].event;
            if (event.noteId < 0) continue;
            if (st.noteSources.size() <= static_cast<std::size_t>(event.noteId))
                st.noteSources.resize(static_cast<std::size_t>(event.noteId) + 1);
            if (event.kind != host::Event::Kind::NoteOn) continue;
            arrivals.push_back({std::tuple_cat(events[i].origin.address(),
                                               std::tuple{event.port, event.channel,
                                                          events[i].origin.addressKey(event.key)}),
                                static_cast<std::uint32_t>(ons.size())});
            ons.push_back(static_cast<std::uint32_t>(i));
        }
        std::sort(arrivals.begin(), arrivals.end());
        ordinals.assign(ons.size(), 0);
        for (std::size_t k = 1; k < arrivals.size(); ++k)
            if (arrivals[k].first == arrivals[k - 1].first)
                ordinals[arrivals[k].second] = ordinals[arrivals[k - 1].second] + 1;
        std::uint64_t lastId = 0;
        const model::MidiSource* last = nullptr;
        for (std::size_t k = 0; k < ons.size(); ++k) {
            const auto& timed = events[ons[k]];
            const auto& event = timed.event;
            NoteSource source;
            source.origin = timed.origin;
            source.start = timed.sample;
            source.port = event.port;
            source.channel = event.channel;
            source.key = event.key;
            source.ordinal = ordinals[k];
            if (timed.sourceRow) {
                if (lastId != timed.origin.source) {
                    lastId = timed.origin.source;
                    last = s.midi.find({Kind::Midi, static_cast<std::uint32_t>(lastId)});
                }
                if (last) source.written = &last->sequence.notes[timed.sourceRow - 1];
            }
            source.id = event.noteId;
            st.noteSources[static_cast<std::size_t>(event.noteId)] = source;
        }
        for (const auto& timed : events)
            if (timed.event.kind == host::Event::Kind::NoteOff && timed.event.noteId >= 0 &&
                static_cast<std::size_t>(timed.event.noteId) < st.noteSources.size())
                st.noteSources[static_cast<std::size_t>(timed.event.noteId)].end = timed.sample;
        for (const auto& source : st.noteSources)
            if (source.id >= 0) st.noteSourceIndex.push_back(source);
        std::sort(st.noteSourceIndex.begin(), st.noteSourceIndex.end(),
                  [](const NoteSource& a, const NoteSource& b) {
                      if (a.addressWithoutOrdinal() != b.addressWithoutOrdinal())
                          return a.addressWithoutOrdinal() < b.addressWithoutOrdinal();
                      if (a.written && b.written && *a.written != *b.written)
                          return midi::NoteLess{}(*a.written, *b.written);
                      if (!a.written != !b.written) return !a.written;
                      return a.ordinal < b.ordinal;
                  });
        // Precompute the second order needed for gate-only edits. On a
        // swap both orders can be merged linearly without a sort on audio.
        auto& sorted = st.noteSourceIndex;
        for (std::size_t first = 0, end = 0; first < sorted.size(); first = end) {
            end = first + 1;
            while (end < sorted.size() &&
                   sorted[first].addressWithoutOrdinal() == sorted[end].addressWithoutOrdinal())
                ++end;
            const auto n = end - first;
            if (n == 1) continue;
            for (auto k = first; k < end; ++k)
                st.noteSources[static_cast<std::size_t>(sorted[k].id)].unison = true;
            if (n > NoteSource::kUnisonLimit) continue;
            std::array<std::uint8_t, NoteSource::kUnisonLimit> order;
            for (std::size_t i = 0; i < n; ++i) order[i] = static_cast<std::uint8_t>(i);
            std::sort(
                order.begin(), order.begin() + static_cast<std::ptrdiff_t>(n), [&](auto i, auto j) {
                    const auto &a = sorted[first + i], &b = sorted[first + j];
                    return NoteSource::touchLess(a, b) || (i < j && !NoteSource::touchLess(b, a));
                });
            for (std::size_t i = 0; i < n; ++i) sorted[first + i].touchOrder = order[i];
        }
    };
    std::vector<TimedEvent> withClips;
    // A clip's notes continue the timeline's ids (compileClipPlayers). They
    // have no place in the song, so their sources span all of it:
    // releaseVoices never ends one as outside its span.
    auto addClip = [&](const ClipPlayer& pl, bool bind) {
        for (const ClipEvent& e : pl.events)
            if (e.event.noteId >= 0)
                withClips.push_back({e.event.kind == host::Event::Kind::NoteOn
                                         ? std::numeric_limits<std::int64_t>::min()
                                         : std::numeric_limits<std::int64_t>::max(),
                                     e.event, e.origin, e.sourceRow, bind && e.turned});
    };
    for (Node& node : p.nodes) {
        withClips = node.events;
        for (const ClipPlayer& pl : node.players)
            addClip(pl, pl.chain < 0 ||
                            node.takeChains[static_cast<std::size_t>(pl.chain)].noteTarget < 0);
        sources(node.midiStage, withClips);
        if (node.noteTarget >= 0) {  // the same events: the same sources
            Stage& target = node.chain[static_cast<std::size_t>(node.noteTarget)];
            target.noteSources = node.midiStage.noteSources;
            target.noteSourceIndex = node.midiStage.noteSourceIndex;
        }
        bindTurns(p, s, node.chain, node.noteTarget, node.midiBusOn, node.id, withClips,
                  node.midiStage.noteSources.size());
        for (TakeChain& tc : node.takeChains) {
            if (tc.noteTarget < 0) continue;
            Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
            if (tc.clipChain && tc.player >= 0) {
                // A clip's chain plays its player's notes: their sources too,
                // so a plan swap carries them.
                withClips = tc.events;
                addClip(node.players[static_cast<std::size_t>(tc.player)], true);
                sources(target, withClips);
                bindTurns(p, s, tc.chain, tc.noteTarget, false, tc.item, withClips,
                          target.noteSources.size());
            } else {
                sources(target, tc.events);
                bindTurns(p, s, tc.chain, tc.noteTarget, false, tc.item, tc.events,
                          target.noteSources.size());
            }
        }
    }
}

}  // namespace supple::engine::detail
