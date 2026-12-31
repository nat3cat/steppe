// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

#include "midi/track_midi.h"
#include "playback/plan_carry.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"

namespace supple::engine::detail {
namespace {
constexpr std::size_t kMaxMidiEvents = 1 << 20;
// The most that waits in a send's delay. Nothing real comes near it, and what doesn't fit counts as
// dropped: no latency is a reason not to play.
constexpr std::uint64_t kMaxMidiDelayed = 1 << 18;
constexpr std::int32_t kLiveKeys = 16 * 128;
// Item notes held at once beyond the compiled overlap: releases that land
// late at a loop wrap or on a compressed playrate frame.
constexpr std::size_t kTimelineVoiceMargin = 16;
constexpr std::size_t kRestingPlaces = 16 * RestingControllers::kCount;

bool note(const host::Event& e) SUPPLE_RT {
    return e.kind == host::Event::Kind::NoteOn || e.kind == host::Event::Kind::NoteOff ||
           e.kind == host::Event::Kind::NoteChoke;
}
// A channel message (a note, or MIDI below 0xF0): system messages have no
// channel, so a send's channel filter and remap leave them alone.
bool channelMessage(const host::Event& e) SUPPLE_RT {
    return note(e) || (e.kind == host::Event::Kind::Midi && e.midi[0] < 0xf0);
}
host::Event message(std::uint8_t status, int key, int velocity, int voice,
                    std::uint32_t frame = 0) SUPPLE_RT {
    host::Event e;
    e.time = frame;
    e.channel = static_cast<std::int16_t>(status & 15);
    e.key = static_cast<std::int16_t>(key);
    e.velocity = velocity / 127.;
    e.noteId = voice;
    if ((status & 0xf0) == 0x90 && velocity)
        e.kind = host::Event::Kind::NoteOn;
    else if ((status & 0xf0) == 0x80 || (status & 0xf0) == 0x90)
        e.kind = host::Event::Kind::NoteOff;
    else {
        e.kind = host::Event::Kind::Midi;
        e.key = -1;  // of no note that is written (pressHeld)
        e.midi[0] = status;
        e.midi[1] = static_cast<std::uint8_t>(key);
        e.midi[2] = static_cast<std::uint8_t>(velocity);
    }
    return e;
}
template <class T>
bool put(std::vector<T>& into, const T& value, std::uint64_t& dropped) SUPPLE_RT {
    if (into.size() == into.capacity()) {
        ++dropped;
        return false;
    }
    into.push_back(value);
    return true;
}

MidiSlot::Kind inputKind(const Node& node, std::int32_t input) SUPPLE_RT {
    return input < node.midiLiveBase     ? MidiSlot::Kind::Timeline
           : input < node.midiRoutedBase ? MidiSlot::Kind::Live
                                         : MidiSlot::Kind::Routed;
}
// The slot an adopted voice moved to (-1: it did not survive).
int remapSlot(const Node& node, int slot) SUPPLE_RT {
    for (const auto& [from, to] : node.midiRemap)
        if (from == slot) return to;
    return -1;
}
// A bus id's id in the new plan (ADR-0068): a pre-FX slot by the pool's
// remap, a note-output plug-in's voice by its instance (-1: gone).
int remapBus(const Node& node, int id) SUPPLE_RT {
    if (id < node.midiOldPool) return remapSlot(node, id);
    for (const auto& [from, to] : node.midiBusRemap)
        if (id >= from && id - from < static_cast<int>(kBusVoices)) return to + (id - from);
    return -1;
}
void freeSlot(Node& node, int slot) SUPPLE_RT {
    auto& v = node.midiHeld[static_cast<std::size_t>(slot)];
    if (v.input >= 0 && static_cast<std::size_t>(v.input) < node.midiInput.size() &&
        node.midiInput[static_cast<std::size_t>(v.input)] == slot)
        node.midiInput[static_cast<std::size_t>(v.input)] = -1;
    v = {};
    node.midiFree.push_back(slot);  // capacity: the pool
}
void refillFree(Node& node) SUPPLE_RT {
    node.midiFree.clear();
    for (std::size_t s = node.midiHeld.size(); s-- > 0;)
        if (!node.midiHeld[s].high) node.midiFree.push_back(static_cast<std::int32_t>(s));
}

// Delivered: into a Notes module's block, or a track's stream as a routed
// input. Recording hears what a track is delivered.
void deliver(Node& target, Edge& edge, host::Event e, int voice) SUPPLE_RT {
    const int address = voice < 0 ? -1 : edge.midiVoices[static_cast<std::size_t>(voice)].address;
    if (target.rack) {
        auto& feed = target.rack->notes[static_cast<std::size_t>(edge.midiNotes)];
        std::uint8_t m[3];
        if (shortMidiOf(e, m))
            put(feed.block,
                {e.time, m[0], m[1], m[2], false, routeNamespace(edge), address, chasedMark(e)},
                target.midiDropped);
        return;
    }
    e.noteId = voice == Edge::MidiPending::kSongs ? kSongsController : kPlayersController;
    if (note(e)) {
        if (voice < 0) return;
        e.noteId = edge.midiSourceBase + voice;
        if (e.kind == host::Event::Kind::NoteOn)
            target.midiRouted[static_cast<std::size_t>(e.noteId - target.midiRoutedBase)] = {
                *edge.route, address};
    }
    put(target.midiStage.blockEvents, e, target.midiDropped);
    RoutedMidiEvent midi;
    midi.frame = e.time;
    midi.route = *edge.route;
    midi.voice = voice < 0 ? 0 : address;  // all delivered events use the internal input clock
    if (shortMidiOf(e, midi.bytes)) put(target.routedMidi, midi, target.midiDropped);
}
// `mark`: a chased onset's.
void emit(Node& target, Edge& edge, int voice, std::uint32_t frame, bool on,
          std::uint32_t mark = 0) SUPPLE_RT {
    auto& v = edge.midiVoices[static_cast<std::size_t>(voice)];
    if (on) v.address = static_cast<int>(edge.midiNextVoice++ & 0x7fffffffu);
    auto e = message(static_cast<std::uint8_t>((on ? 0x90 : 0x80) | v.channel), v.key,
                     on ? v.velocity : 0, voice, frame);
    if (on) markChased(e, mark);
    deliver(target, edge, e, voice);
    v.delivered = on;
}
// `e` as a send passes it on: only its channel's, moved to its own. False: not at all.
bool throughSend(const Edge& edge, host::Event& e) SUPPLE_RT {
    if (!channelMessage(e)) return true;
    const bool midi = e.kind == host::Event::Kind::Midi;
    if (midi) e.key = -1;  // where it goes, no note is written for it (pressHeld)
    if (edge.midiFrom && (midi ? e.midi[0] & 15 : e.channel) != edge.midiFrom - 1) return false;
    if (edge.midiTo) {
        e.channel = static_cast<std::int16_t>(edge.midiTo - 1);
        if (midi) e.midi[0] = static_cast<std::uint8_t>((e.midi[0] & 0xf0) | (edge.midiTo - 1));
    }
    return true;
}
void queue(Node& target, Edge& edge, std::int64_t sample, host::Event e, int voice) SUPPLE_RT {
    if (note(e)) {
        if (voice < 0 || static_cast<std::size_t>(voice) >= edge.midiVoices.size())
            return;  // an untracked note stays with its own instrument
        if (e.kind == host::Event::Kind::NoteOn &&
            (!validNoteOnAddress(e.port, e.channel, e.key, voice) || !std::isfinite(e.velocity)))
            return;
    } else if (e.kind == host::Event::Kind::Midi) {
        if (!cleanShortMidi(e.midi)) return;
    }
    if (!throughSend(edge, e)) return;
    if (edge.midiCount == edge.midiQueue.size()) {  // sized for the worst case in prepareRackMidi
        ++target.midiDropped;
        return;
    }
    edge.midiQueue[(edge.midiHead + edge.midiCount++) % edge.midiQueue.size()] = {sample, e, voice};
}
void orderMidi(Node& node) SUPPLE_RT {
    node.midiOrder.sort(
        node.midiStage.blockEvents, node.midiSortScratch, [](const auto& e) { return e.time; },
        [](const auto& e) { return std::tuple{e.noteId, e.port, e.channel, e.key}; },
        [](const auto& e) {
            if (const auto mark = chasedMark(e)) return chasedRank(mark);
            return e.kind == host::Event::Kind::NoteOff || e.kind == host::Event::Kind::NoteChoke
                       ? kReleaseRank
                   : e.kind == host::Event::Kind::NoteOn ? kOnsetRank
                                                         : kControllerRank;
        },
        [](const auto& e) {
            return e.kind == host::Event::Kind::NoteOn ? onsetKey(0, e.channel, e.key)
                   : e.kind == host::Event::Kind::Midi ? messageKey(0, e.midi[0], e.midi[1])
                                                       : MidiKey{};
        });
}

// An item note's compiled id in the new plan, by its musical identity.
std::int32_t timelineInput(const Node& old, const Node& node, std::int32_t input) SUPPLE_RT {
    const auto* found = rebindStrike(old.midiStage, node.midiStage, input);
    return found ? found->id : -1;
}
}  // namespace

// Overlapping note-on/off pairs in compiled order (ties count high), plus a margin.
std::size_t timelineVoiceBound(const std::vector<TimedEvent>& events) {
    std::size_t held = 0, most = 0;
    for (const auto& timed : events) {
        if (timed.event.kind == host::Event::Kind::NoteOn)
            most = std::max(most, ++held);
        else if ((timed.event.kind == host::Event::Kind::NoteOff ||
                  timed.event.kind == host::Event::Kind::NoteChoke) &&
                 held)
            --held;
    }
    return most + kTimelineVoiceMargin;
}

std::size_t mostEventsWithin(const std::vector<TimedEvent>& events, std::int64_t frames) {
    std::size_t most = 0;
    for (std::size_t a = 0, b = 0; a < events.size(); ++a) {
        b = std::max(a, b);
        while (b < events.size() && events[b].sample < events[a].sample + frames) ++b;
        most = std::max(most, b - a);
    }
    return most;
}

namespace {

std::size_t mostPointsWithin(const Automation& curve, std::int64_t frames) {
    const auto points = curve.points();
    std::size_t most = 0;
    for (std::size_t a = 0, b = 0; a < points.size(); ++a) {
        while (b < points.size() && points[b].sample < points[a].sample + frames) ++b;
        most = std::max(most, b - a);
    }
    return most;
}

Status withinBudget(std::size_t count, const std::string& path) {
    if (count > kMaxMidiEvents)
        return Error("engine.midi_budget", "MIDI sends exceed the prepared event budget", path,
                     "reduce MIDI fan-in, simultaneous notes or plug-in latency");
    return {};
}

// What a node's MIDI can come to, added up as its sends are prepared.
struct MidiRoom {
    std::size_t pool = 0;      // voices that can sound at once
    std::size_t inputs = 0;    // what they come from: item notes, live keys, sends' voices
    std::size_t capacity = 0;  // events in a block
    std::size_t rate = 0;      // the song's events in a frame
    std::size_t burst = 0;     // events that come a block at a time
    std::size_t routedVoices = 0;
    std::size_t past = 0;  // events that tell what the stream holds (StreamPast)
};

// A track's own MIDI: item notes by their compiled overlap and every live key;
// in a block, the timeline's window, a release per held voice (stop, loop
// wrap, all-notes-off, adoption), what the starts in it send and live input.
Result<MidiRoom> ownRoom(const Plan& p, Node& node) {
    MidiRoom room;
    const auto liveKeys = static_cast<std::size_t>(node.midiIn ? kLiveKeys : 0);
    if (!node.rack) {
        const auto timeline = node.midiStage.noteSources.size();
        if (timeline >= static_cast<std::size_t>(kRoutedNoteBase))
            return Error("engine.midi_budget", "the track has too many MIDI notes",
                         "/tracks/" + node.id.str(), "split the track's MIDI items");
        node.midiLiveBase = static_cast<std::int32_t>(timeline);
        node.midiRoutedBase = node.midiLiveBase + static_cast<std::int32_t>(liveKeys);
        room.pool = timelineVoiceBound(node.events) + node.clipVoices + liveKeys;
        room.inputs = static_cast<std::size_t>(node.midiRoutedBase);
    }
    const std::int64_t rateFrames = p.rateEnabled ? 4 : 1;
    const std::size_t live = node.midiIn ? kMaxMidiInputEvents : 0;
    room.capacity = mostEventsWithin(node.events, static_cast<std::int64_t>(p.block) * rateFrames) +
                    node.clipWindow + room.pool + 1 + live +
                    reserveStarts(node.chasing, node.chase, node.players);
    room.rate = mostEventsWithin(node.events, rateFrames);
    room.burst = live;
    for (const ClipPlayer& pl : node.players) room.past = std::max(room.past, pl.chase.most());
    room.past = node.chase.most() + 2 * room.past;
    return room;
}

// A send into the node: its queue and voices, and the room they take.
Status prepareSend(const Plan& p, Node& node, Edge& edge, MidiRoom& room) {
    const auto& source = p.nodes[edge.from];
    const bool notesOut = edge.rackNotes >= 0;
    // A post-FX tap reads the bus after the chain: its ids reach past the
    // pre-FX pool to the note-output plug-ins' voices.
    const bool post = !notesOut && edge.tap != model::Tap::PreFx;
    const std::size_t voices = notesOut ? rack::kChannels
                               : post   ? static_cast<std::size_t>(source.midiBusVoices)
                                        : source.midiHeld.size();
    // What the source sends in `block` frames. A delay only shifts the
    // stream, so a block here takes one such window of a track's (its
    // midiWindow), whatever the PDC: a relay chain grows by each hop's own
    // events, never doubling per hop. A Note Out's bound is per frame; two of
    // its blocks keep a margin.
    const std::size_t perBlock = notesOut
                                     ? static_cast<std::size_t>(rack::kChannels) * (p.block + 2)
                                 : post ? source.midiPostWindow
                                        : source.midiWindow;
    const std::size_t perFrame = notesOut ? rack::kChannels : source.midiEventRate;
    const std::size_t burst = notesOut ? 0 : post ? source.midiPostBurst : source.midiBurst;
    // To tell what is held: the notes, and the pressure on a Note Out's.
    const std::size_t held = notesOut ? 2 * voices : voices;
    const auto waits = static_cast<std::uint64_t>(edge.delay.length + (post ? source.latChain : 0));
    const std::uint64_t delayed = waits * perFrame + (waits + p.block - 1) / p.block * burst;
    const std::uint64_t queued = 2 * static_cast<std::uint64_t>(perBlock) +
                                 std::min(delayed, kMaxMidiDelayed) + held + source.pastRoom;
    room.past += source.pastRoom;
    const auto path = "/routes/" + edge.route->str();
    SUPPLE_TRY(withinBudget(static_cast<std::size_t>(queued), path));
    edge.midiQueue.resize(static_cast<std::size_t>(queued));
    edge.midiVoices.assign(voices, {});
    edge.midiAddresses.clear();
    edge.midiAddresses.reserve(voices);
    if (node.rack) {
        node.rack->notes[static_cast<std::size_t>(edge.midiNotes)].routes.push_back(
            routeNamespace(edge));
    } else {
        edge.midiSourceBase = static_cast<int>(room.inputs);
        room.inputs += voices;
        room.pool += voices;
        room.routedVoices += voices;
    }
    // Where the mute can turn in a block: at its start, by a fader, and once between any two of a
    // curve's points.
    std::size_t turns = 1;
    bool curves = false;
    const auto turning = [&](const Automation& curve) {
        if (!curve.active()) return;
        curves = true;
        turns +=
            mostPointsWithin(curve, static_cast<std::int64_t>(p.block) * (p.rateEnabled ? 4 : 1)) +
            1;
    };
    turning(edge.autoMute);
    if (edge.tap == model::Tap::PostFader) {
        turning(edge.stripMute);
        for (const auto& vca : edge.vcas.values) turning(vca.gate);
    }
    turns = std::min<std::size_t>(turns, p.block);
    // Each ends or restarts at most every voice, and puts the controllers to rest or tells what the
    // source holds.
    const std::size_t told =
        notesOut ? 0 : source.pastRoom + std::min(perFrame + burst, kRestingPlaces);
    room.capacity +=
        (notesOut ? 2 : 1) * perBlock + (turns + 2) * held + turns * told + source.pastRoom;
    room.rate += (notesOut ? 2 : 1) * perFrame;
    room.burst += burst + (curves ? turns * held : 0);
    return withinBudget(room.capacity, path);
}

void reserveFeeds(RackNode& rack, std::size_t capacity, std::uint32_t block) {
    for (auto& feed : rack.notes) {
        feed.block.reserve(feed.block.capacity() + capacity + RestingControllers::kCount);
        feed.sortScratch.reserve(feed.block.capacity());
        feed.order.prepare(feed.block.capacity(), block);
    }
}

// A track's stream before its chain, and its note target's share of it.
void reserveStream(Node& node, const MidiRoom& room, std::uint32_t block) {
    node.midiHeld.assign(room.pool, {});
    node.midiBefore.assign(node.midiSends ? room.pool : 0, {});
    node.midiFree.reserve(room.pool);
    refillFree(node);
    node.midiInput.assign(room.inputs, -1);
    node.midiRouted.assign(room.inputs - static_cast<std::size_t>(node.midiRoutedBase), {});
    node.midiRemap.reserve(room.pool);
    node.midiPreFx.reserve(room.capacity);
    node.midiPreTimeline.reserve(room.capacity);
    node.midiInstrument.reserve(room.capacity);
    node.midiSortScratch.reserve(room.capacity);
    node.midiOrder.prepare(room.capacity, block);
    node.routedMidi.reserve(room.capacity);
    auto& stream = node.midiStage;
    stream.blockEvents.reserve(room.capacity);
    stream.voices.reserve(room.pool);
    stream.pendingVoices.reserve(room.pool);
    if (node.noteTarget < 0) return;
    auto& stage = node.chain[static_cast<std::size_t>(node.noteTarget)];
    stage.rackMidiBase = kRoutedNoteBase;
    stage.blockEvents.reserve(stage.blockEvents.capacity() + room.capacity);
    stage.voices.reserve(stage.voices.capacity() + room.routedVoices);
    stage.pendingVoices.reserve(stage.voices.capacity());
}

// The chain's MIDI bus: bus ids are the pre-FX slots, then kBusVoices for each
// note-output stage. A block's bus holds the pre-FX stream and each such
// stage's output; the post-FX stream adds a release per bus voice no longer
// reaching it.
Status reserveBus(Node& node, const MidiRoom& room) {
    const std::size_t parts = node.midiBusStages.size();
    const std::size_t busVoices = room.pool + parts * kBusVoices;
    const std::size_t bus = room.capacity + parts * kBusStageEvents;
    SUPPLE_TRY(withinBudget(bus + busVoices, "/tracks/" + node.id.str()));
    node.midiBusVoices = static_cast<std::int32_t>(busVoices);
    for (std::size_t k = 0; k < parts; ++k) {
        auto& stage = node.chain[static_cast<std::size_t>(node.midiBusStages[k])];
        stage.busBase = static_cast<std::int32_t>(room.pool + k * kBusVoices);
        stage.busHeld.assign(kBusVoices, {});
    }
    node.midiChain.reserve(room.capacity);
    node.midiBus.reserve(bus);
    node.midiBusNext.reserve(bus);
    node.midiBusGen.reserve(parts ? kBusStageEvents : 0);
    node.midiPostFx.reserve(bus + busVoices);
    node.midiPostTimeline.reserve(bus + busVoices);
    node.midiPostHeld.assign(busVoices, {});
    node.midiPostBefore.assign(node.midiSends ? busVoices : 0, {});
    node.midiBusRemap.reserve(parts);
    // Without note-output plug-ins post-FX is pre-FX. With them, a window of
    // `block` frames may hold two blocks of their output, and the releases of
    // what no longer reaches the end.
    node.midiPostWindow = node.midiWindow + (parts ? 2 * parts * kBusStageEvents + busVoices : 0);
    node.midiPostBurst = node.midiBurst + parts * kBusStageEvents;
    std::size_t ahead = 0;  // note-output stages before this one
    for (std::size_t k = 0; k < node.chain.size(); ++k) {
        auto& stage = node.chain[k];
        // What of the bus it can hear beyond the note target's own pre-FX
        // notes: pre-FX notes by bus id, and the output of the note-output
        // stages ahead; releases of each such voice.
        const bool target = static_cast<int>(k) == node.noteTarget;
        const std::size_t voices = (target ? 0 : room.pool) + ahead * kBusVoices;
        const std::size_t events = (target ? 0 : room.capacity) + ahead * kBusStageEvents;
        if (stage.instance && stage.instance->acceptsNotes() && voices + events > 0) {
            stage.blockEvents.reserve(stage.blockEvents.capacity() + events + voices);
            stage.voices.reserve(stage.voices.capacity() + voices);
            stage.pendingVoices.reserve(stage.voices.capacity());
        }
        if (stage.busPart >= 0) ++ahead;
    }
    return {};
}

}  // namespace

Status prepareRackMidi(Plan& p) {
    for (const auto& edge : p.edges)
        if (edge.midi) p.nodes[edge.from].midiSends = true;
    for (auto& node : p.nodes)
        std::copy_if(node.in.begin(), node.in.end(), std::back_inserter(node.sends),
                     [&](std::size_t index) { return p.edges[index].midi; });
    for (auto& node : p.nodes) {
        const std::string path = "/tracks/" + node.id.str();
        auto room = ownRoom(p, node);
        if (!room) return std::move(room).error();
        for (std::size_t index : node.sends)
            SUPPLE_TRY(prepareSend(p, node, p.edges[index], *room));
        node.pastRoom = room->past;
        node.past.reserve(room->past);
        node.midiEventRate = room->rate;
        node.midiBurst = room->burst;
        // A window of `block` frames may straddle two blocks of live input;
        // releases come once, at the block start it holds.
        node.midiWindow = room->capacity + (node.midiIn ? kMaxMidiInputEvents : 0);
        room->capacity += room->past + 2 * room->routedVoices;  // told to the plug-ins that join
        // Put back after a cut, or after sends that are gone.
        if (node.midiSends || node.noteTarget >= 0) room->capacity += kRestingPlaces;
        SUPPLE_TRY(withinBudget(room->capacity, path));
        if (node.rack) {
            reserveFeeds(*node.rack, room->capacity, p.block);
            continue;
        }
        SUPPLE_TRY(withinBudget(room->pool, path));
        reserveStream(node, *room, p.block);
        SUPPLE_TRY(reserveBus(node, *room));
    }
    return {};
}

void beginTrackMidi(Node& node, bool playing, bool hearDevice) SUPPLE_RT {
    auto& events = node.midiStage.blockEvents;
    events.clear();
    node.midiStage.voices.clear();
    if (node.midiSends) {
        std::copy(node.midiHeld.begin(), node.midiHeld.end(), node.midiBefore.begin());
        std::copy(node.midiPostHeld.begin(), node.midiPostHeld.end(), node.midiPostBefore.begin());
    }
    const bool endTimeline = !playing || node.midiReleaseTimeline;
    for (const auto& v : node.midiHeld) {
        if (!v.high || v.orphan) continue;
        const auto off = message(static_cast<std::uint8_t>(0x80 | v.channel), v.key, 0, v.input);
        if (v.kind == MidiSlot::Kind::Timeline) {
            if (endTimeline) {
                put(events, off, node.midiDropped);
            } else if (node.midiStage.voices.size() < node.midiStage.voices.capacity()) {
                // Held for rateEvents: a loop wrap ends it.
                HeldVoice voice;
                voice.sourceId = voice.noteId = v.input;
                voice.channel = v.channel;
                voice.key = v.key;
                node.midiStage.voices.push_back(voice);
            }
        } else if (v.kind == MidiSlot::Kind::Live && !hearDevice) {
            put(events, off, node.midiDropped);
        }
    }
    node.midiReleaseTimeline = false;
}

namespace {

// A track's block of MIDI, in time order, as its voices' slots: the pre-FX
// stream, with the note target's id for each event beside it.
class StreamWriter {
  public:
    explicit StreamWriter(Node& node) SUPPLE_RT : node_(node) {
        node_.midiPreFx.clear();
        node_.midiInstrument.clear();
        node_.midiChain.clear();
        node_.midiPreTimeline.clear();
    }

    // A plan swap left these no input: they end here.
    void endOrphans() SUPPLE_RT {
        for (std::size_t s = 0; s < node_.midiHeld.size(); ++s)
            if (node_.midiHeld[s].high && node_.midiHeld[s].orphan) release(static_cast<int>(s), 0);
    }

    void add(const host::Event& e) SUPPLE_RT {
        if (e.kind == host::Event::Kind::Midi)
            addMidi(e);
        else if (!note(e))
            emit(e, e.noteId);
        else if (e.noteId < 0 || static_cast<std::size_t>(e.noteId) >= node_.midiInput.size())
            addUntracked(e);
        else if (e.kind == host::Event::Kind::NoteOn)
            start(e);
        else
            end(e);
    }

  private:
    // `chain`: the track's plug-ins hear it, unlike a note or controller of a
    // take with its own instrument.
    void emit(const host::Event& e, std::int32_t instrument, std::optional<bool> chain = {},
              bool timeline = false) SUPPLE_RT {
        if (node_.midiPreFx.size() == node_.midiPreFx.capacity() ||
            node_.midiInstrument.size() == node_.midiInstrument.capacity() ||
            node_.midiChain.size() == node_.midiChain.capacity() ||
            node_.midiPreTimeline.size() == node_.midiPreTimeline.capacity()) {
            ++node_.midiDropped;
            return;
        }
        node_.midiPreFx.push_back(e);
        node_.midiPreTimeline.push_back(timeline ? 1 : 0);
        node_.midiInstrument.push_back(instrument);
        node_.midiChain.push_back(
            chain.value_or(instrument != kSendsController && instrument != kNotTargetNote) ? 1 : 0);
    }

    // The note target's id: an item note's compiled id (unless a take with its
    // own instrument plays it), tuple addressing for a key, a routed voice's
    // slot past kRoutedNoteBase.
    std::int32_t instrumentId(MidiSlot::Kind kind, std::int32_t input, int slot) const SUPPLE_RT {
        if (kind == MidiSlot::Kind::Live) return -1;
        if (kind == MidiSlot::Kind::Routed) return kRoutedNoteBase + slot;
        const auto i = static_cast<std::size_t>(input);
        const bool ownInstrument =
            input < 0 || (i < node_.midiTakeSources.size() && node_.midiTakeSources[i]);
        return ownInstrument ? kNotTargetNote : input;
    }

    // A slot's note ends here: a release the stream did not get as an event
    // (an orphan, all-notes-off, an onset on an input still held).
    void release(int slot, std::uint32_t time) SUPPLE_RT {
        const auto v = node_.midiHeld[static_cast<std::size_t>(slot)];
        const auto off = message(static_cast<std::uint8_t>(0x80 | v.channel), v.key, 0, slot, time);
        // An orphan item note or key is the note target's own to end (its
        // carry, releaseLive); a routed one it hears end here.
        emit(off,
             v.orphan && v.kind != MidiSlot::Kind::Routed ? kNotTargetNote
                                                          : instrumentId(v.kind, v.input, slot),
             v.orphan ? std::optional<bool>(true) : std::nullopt,
             v.kind == MidiSlot::Kind::Timeline);
        if (v.orphan && v.kind == MidiSlot::Kind::Routed) {
            RoutedMidiEvent midi;  // what recording heard begin ends with it
            midi.frame = time;
            midi.route = v.route;
            midi.voice = v.address;
            (void)shortMidiOf(off, midi.bytes);
            put(node_.routedMidi, midi, node_.midiDropped);
        }
        freeSlot(node_, slot);
    }

    void addMidi(host::Event e) SUPPLE_RT {
        if (!cleanShortMidi(e.midi)) return;
        const int channel = e.midi[0] & 15;
        const bool allOff = (e.midi[0] & 0xf0) == 0xb0 && (e.midi[1] == 120 || e.midi[1] == 123);
        // All notes off: release at the controller, before a same-frame reattack.
        if (allOff && !(swept_ & (1u << channel))) {
            for (std::size_t s = 0; s < node_.midiHeld.size(); ++s)
                if (node_.midiHeld[s].high && node_.midiHeld[s].channel == channel)
                    release(static_cast<int>(s), e.time);
            swept_ |= 1u << channel;
        }
        const bool chains = e.noteId == kChainsController;
        const bool song = chains || e.noteId == kSongsController || e.noteId == kSendsController;
        if (song)
            pressHeld(node_.midiStage.noteSources, e, [&](auto&& held) SUPPLE_RT {
                for (const auto& v : node_.midiHeld)
                    if (v.high && !v.orphan && v.kind == MidiSlot::Kind::Timeline)
                        held(v.input, v.channel, v.key);
            });
        if (isKeyPressure(e))
            for (auto& v : node_.midiHeld)
                if (v.high && v.channel == channel && v.key == e.midi[1]) v.pressure = e.midi[2];
        if (e.noteId == kSongsController) e.noteId = kPlayersController;  // its origin says it now
        emit(e, chains ? kPlayersController : e.noteId, {}, song);
    }

    // A key without a stream input: the note target's alone.
    void addUntracked(host::Event e) SUPPLE_RT {
        const bool on = e.kind == host::Event::Kind::NoteOn;
        if (on ? !validNoteOnAddress(e.port, e.channel, e.key, -1) || !std::isfinite(e.velocity)
               : !validNoteEndAddress(e.port, e.channel, e.key, -1))
            return;
        e.noteId = -1;
        if (on) e.velocity = std::clamp(e.velocity, 0.0, 1.0);
        emit(e, -1);
    }

    void start(host::Event e) SUPPLE_RT {
        const auto input = e.noteId;
        if (!validNoteOnAddress(e.port, e.channel, e.key, input) || !std::isfinite(e.velocity))
            return;
        std::int32_t& held = node_.midiInput[static_cast<std::size_t>(input)];
        if (streamHolds(e)) {
            if (held < 0) return;  // it ended as the block began
            const auto kind = inputKind(node_, input);
            e.noteId = held;
            return emit(e, instrumentId(kind, input, held), {}, kind == MidiSlot::Kind::Timeline);
        }
        // Safety net: an onset on an input still held ends the old note first.
        if (held >= 0) release(held, e.time);
        if (node_.midiFree.empty()) {
            ++node_.midiDropped;
            return;
        }
        const int slot = node_.midiFree.back();
        node_.midiFree.pop_back();
        swept_ &= ~(1u << e.channel);
        const auto kind = inputKind(node_, input);
        auto& v = node_.midiHeld[static_cast<std::size_t>(slot)];
        v.high = true;
        v.kind = kind;
        v.channel = e.channel;
        v.key = e.key;
        v.velocity = velocityTo7Bit(e.velocity);
        v.input = input;
        if (kind == MidiSlot::Kind::Routed) {
            const auto& routed =
                node_.midiRouted[static_cast<std::size_t>(input - node_.midiRoutedBase)];
            v.route = routed.route;
            v.address = routed.address;
        }
        held = slot;
        e.noteId = slot;
        e.velocity = std::clamp(e.velocity, 0.0, 1.0);
        emit(e, instrumentId(kind, input, slot), {}, kind == MidiSlot::Kind::Timeline);
    }

    void end(host::Event e) SUPPLE_RT {
        const auto input = e.noteId;
        const auto kind = inputKind(node_, input);
        const bool timeline = kind == MidiSlot::Kind::Timeline;
        const int slot = node_.midiInput[static_cast<std::size_t>(input)];
        if (slot < 0) {
            // Nothing held: an item note's or a key's release may still end a
            // voice the note target holds, a routed one has nothing to end. A
            // timeline release without an onset (for example, after a seek)
            // still has its compiled id at the note target; on the bus a
            // slotless release would end every unison.
            if (kind == MidiSlot::Kind::Routed) return;
            e.noteId = -1;
            emit(e, instrumentId(kind, input, -1), !timeline, timeline);
            return;
        }
        // The tracked input identifies the voice even if its release has a
        // wildcard or an invalid address. Downstream needs the original key.
        const auto& held = node_.midiHeld[static_cast<std::size_t>(slot)];
        e.channel = held.channel;
        e.key = held.key;
        e.noteId = slot;
        emit(e, instrumentId(kind, input, slot), {}, timeline);
        freeSlot(node_, slot);
    }

    Node& node_;
    // Channels all notes off has emptied: it can repeat in a burst, and only a
    // new onset refills one.
    unsigned swept_ = 0;
};

}  // namespace

void finishTrackMidi(Node& node) SUPPLE_RT {
    auto& events = node.midiStage.blockEvents;
    for (auto& e : events)
        if (note(e) && e.noteId < 0 && node.midiIn && e.channel >= 0 && e.channel <= 15 &&
            e.key >= 0 && e.key <= 127)
            e.noteId = node.midiLiveBase + e.channel * 128 + e.key;
    orderMidi(node);
    StreamWriter writer(node);
    writer.endOrphans();
    for (const auto& e : events) writer.add(e);
}

namespace {

// Whether `edge` is muted at its target's frame `at`. A const one is read for others than its
// target, whose place in the curves stays as it is.
template <class E>
bool sendMuted(const Node& source, E& edge, std::int64_t at) SUPPLE_RT {
    const auto mutes = [&](auto& curve, bool otherwise) SUPPLE_RT {
        if (!curve.active()) return otherwise;
        if constexpr (std::is_const_v<E>)
            return curve.peek(at) >= .5;
        else
            return curve.at(at) >= .5;
    };
    bool muted = mutes(edge.autoMute, edge.muted);
    if (!source.rack && edge.tap == model::Tap::PostFader) {
        muted = muted || mutes(edge.stripMute, source.mute);
        for (auto& vca : edge.vcas.values) muted = muted || mutes(vca.gate, vca.mute);
    }
    return muted;
}

// Whether what a send from `tap` of `source` plays can be looked up in the song: a rack's notes
// have no past, and behind the effects only what no note-making plug-in replaces is the song's.
bool sendsPast(const Node& source, model::Tap tap) SUPPLE_RT {
    return !source.rack &&
           (tap == model::Tap::PreFx || midiBusReaches(source, -1, source.chain.size()));
}

// What `node`'s stream holds as its frame `at` begins, into `past`: what is its own, then what the
// tracks that send to it held when it left them, each through its send's channels. `sent`: as its
// own sends hear it, and not its plug-ins.
void gatherPast(const Plan& p, const Node& node, std::int64_t at, StreamPast& past,
                bool sent) SUPPLE_RT {
    const std::size_t own = past.held.size();
    ownPast(p, node, at, past);
    if (sent)
        past.held.erase(
            std::remove_if(past.held.begin() + static_cast<std::ptrdiff_t>(own), past.held.end(),
                           [](const StreamPast::Held& h)
                               SUPPLE_RT { return h.event.noteId == kChainsController; }),
            past.held.end());
    for (const std::size_t ei : node.in) {
        const Edge& e = p.edges[ei];
        if (!e.midi) continue;
        const Node& source = p.nodes[e.from];
        if (!sendsPast(source, e.tap) || sendMuted(source, e, at)) continue;
        const bool post = e.tap != model::Tap::PreFx;
        const std::size_t first = past.held.size();
        gatherPast(p, source, at - e.delay.length - (post ? source.latChain : 0), past, true);
        std::size_t kept = first;
        for (std::size_t i = first; i < past.held.size(); ++i) {
            StreamPast::Held h = past.held[i];
            if (!throughSend(e, h.event)) continue;
            h.route = *e.route;
            if (h.event.kind == host::Event::Kind::Midi) h.event.noteId = kSongsController;
            past.held[kept++] = h;
        }
        past.held.resize(kept);
    }
}

// Gives each note of `past` the slot that holds it, by the state of the stream's slots before the
// block. One that no slot holds is left out: the stream doesn't play it.
template <class Sounds>
void bindPast(StreamPast& past, const std::vector<MidiSlot>& slots, Sounds&& sounds) SUPPLE_RT {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < past.held.size(); ++i) {
        StreamPast::Held h = past.held[i];
        if (h.event.kind == host::Event::Kind::NoteOn) {
            const auto holds = [&](const MidiSlot& v) SUPPLE_RT {
                if (!v.high || v.orphan) return false;
                return h.route == Id{}
                           ? v.kind == MidiSlot::Kind::Timeline && v.input == h.event.noteId
                           : v.kind == MidiSlot::Kind::Routed && v.route == h.route &&
                                 v.channel == h.event.channel && v.key == h.event.key;
            };
            for (std::size_t s = 0; s < slots.size() && h.slot < 0; ++s) {
                const auto slot = static_cast<std::int32_t>(s);
                if (holds(slots[s]) && sounds(s) &&
                    std::none_of(past.held.begin(),
                                 past.held.begin() + static_cast<std::ptrdiff_t>(kept),
                                 [&](const auto& x) { return x.slot == slot; }))
                    h.slot = slot;
            }
            if (h.slot < 0) continue;
        }
        past.held[kept++] = h;
    }
    past.held.resize(kept);
    past.sort();
}

}  // namespace

bool sentPast(const Plan& p, const Node& source, model::Tap tap, std::int64_t at,
              StreamPast& past) SUPPLE_RT {
    past.held.clear();
    if (!sendsPast(source, tap)) return false;
    gatherPast(p, source, at, past, true);
    past.sort();
    return true;
}

void tellJoined(const Plan& p, Node& node, std::int64_t pos) SUPPLE_RT {
    const bool joins =
        std::any_of(node.chain.begin(), node.chain.end(), [](const Stage& st) { return st.joins; });
    if ((!joins && !node.postJoins) || node.chasing.began) return;
    StreamPast& past = node.past;
    past.held.clear();
    gatherPast(p, node, pos, past, false);
    bindPast(past, node.midiHeld, [](std::size_t) { return true; });
    std::uint32_t order = kFirstChased;
    const auto tell = [&](host::Event e, std::int32_t slot) SUPPLE_RT {
        e.time = 0;
        if (slot >= 0)
            e.noteId = node.midiHeld[static_cast<std::size_t>(slot)].input;
        else if (e.noteId == kPlayersController)
            e.noteId = kSongsController;
        markChased(e, ++order);
        leaveToPlayer(e, node.controls);
        markHeld(e);
        put(node.midiStage.blockEvents, e, node.midiDropped);
    };
    for (const auto& h : past.held) tell(h.event, h.slot);
    // A rack's notes have no past to look up.
    for (std::size_t s = 0; s < node.midiHeld.size(); ++s) {
        const MidiSlot& v = node.midiHeld[s];
        const auto slot = static_cast<std::int32_t>(s);
        if (!v.high || v.orphan || v.kind != MidiSlot::Kind::Routed || past.holds(slot)) continue;
        tell(message(static_cast<std::uint8_t>(0x90 | v.channel), v.key, v.velocity, slot), slot);
        if (v.pressure)
            tell(message(static_cast<std::uint8_t>(0xa0 | v.channel), v.key, v.pressure, -1), -1);
    }
}

void resetTrackMidi(Node& node) SUPPLE_RT {
    ++node.midiEpoch;
    node.midiStage.voices.clear();
    for (auto& v : node.midiHeld) {
        if (v.input >= 0 && static_cast<std::size_t>(v.input) < node.midiInput.size())
            node.midiInput[static_cast<std::size_t>(v.input)] = -1;
        v = {};
    }
    refillFree(node);
    // The pre-FX part of the bus ends with it: its post-FX notes (sends see
    // the new epoch) and what other plug-ins than the note target (whose own
    // releases follow the seek) hold of it.
    const auto pool = node.midiHeld.size();
    for (std::size_t id = 0; id < pool && id < node.midiPostHeld.size(); ++id)
        node.midiPostHeld[id].high = false;
    for (Stage& st : node.chain)
        for (auto& voice : st.voices)
            if (voice.origin.item == kBusNoteOrigin &&
                static_cast<std::size_t>(voice.sourceId - kBusNoteBase) < pool)
                voice.release = true;
}

namespace {

// Of what a send plays into: the track, or a Notes module of the rack.
PlayerControls& controlsOf(Node& target, const Edge& edge) SUPPLE_RT {
    return target.rack ? target.rack->notes[static_cast<std::size_t>(edge.midiNotes)].controls
                       : target.controls;
}

// The own controllers of `own`'s strip, those of its block before `frame`: what the song leaves
// away from rest, and what `controls` has to know for a cut. `eventAt(i)`: the block's.
template <class EventAt>
void hearOwn(OwnControllers& own, PlayerControls& controls, std::uint32_t frame,
             EventAt&& eventAt) SUPPLE_RT {
    for (; own.next < own.end; ++own.next) {
        const host::Event e = eventAt(own.next);
        if (e.time >= frame) return;
        if (e.kind != host::Event::Kind::Midi) continue;
        if (e.noteId != kPlayersController)
            ChaseState::hear(own.moved, e);
        else
            controls.played(e.midi);
        if ((e.noteId == kSongsController || e.noteId == kChainsController) && !putsBack(e))
            controls.sung(e.midi);
    }
}
// The same of the target's of a send, a track or the Notes modules of a rack.
void hearOwn(Node& target, std::uint32_t frame) SUPPLE_RT {
    if (!target.rack) {
        const auto& events = target.midiStage.blockEvents;
        return hearOwn(target.ownControls, target.controls, frame,
                       [&](std::size_t i) SUPPLE_RT -> const host::Event& { return events[i]; });
    }
    for (NotesFeed& feed : target.rack->notes) {
        if (feed.ownControls.next == feed.ownControls.end ||
            feed.block[feed.ownControls.next].frame >= frame)
            continue;
        hearOwn(feed.ownControls, feed.controls, frame, [&](std::size_t i) SUPPLE_RT {
            const rack::host::MidiEvent& m = feed.block[i];
            // (Of the song's, a take's own say so.)
            host::Event e = message(m.status, m.data1, m.data2, m.noteId, m.frame);
            if (m.source != 0)
                e.noteId = kPlayersController;
            else if (e.noteId != kSendsController)
                e.noteId = kSongsController;
            markChased(e, m.chased);
            return e;
        });
    }
}

// The controllers `away`, which a send that isn't heard at `target` any more (its Notes module
// `notes`, or the track) has moved there. One that the target's own song holds stays where it is.
// Else it goes to where another send has it, to where the target's player has it, or to rest, each
// as it stands at the frame that is played: send(status, data1, data2, song).
template <class Send>
void letGo(const Plan& p, Node& target, int notes, RestingControllers::Marks& away,
           Send&& send) SUPPLE_RT {
    NotesFeed* const feed =
        target.rack ? &target.rack->notes[static_cast<std::size_t>(notes)] : nullptr;
    PlayerControls& controls = feed ? feed->controls : target.controls;
    const auto& own = feed ? feed->ownControls.moved : target.ownControls.moved;
    const auto holds = [&](std::size_t c, std::size_t k) SUPPLE_RT {
        // (A Notes module hears a controller alike on every channel.)
        const auto on = [&](std::size_t channel) SUPPLE_RT {
            return ((own[channel] | own[channel + 32]) >> k & 1) != 0;
        };
        for (std::size_t channel = 0; feed && channel < 16; ++channel)
            if (on(channel)) return true;
        return !feed && on(c);
    };
    const auto tell = [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool song)
                          SUPPLE_RT {
                              const std::uint8_t midi[3] = {status, data1, data2};
                              song ? controls.sung(midi) : controls.played(midi);
                              send(status, data1, data2, song);
                          };
    RestingControllers::take(away, [&](std::size_t c, std::size_t k) SUPPLE_RT {
        if (holds(c, k)) return;
        for (const std::size_t index : target.sends) {
            const Edge& e = p.edges[index];
            if ((!feed || e.midiNotes == notes) && (e.midiMoved[c] >> k & 1))
                return e.midiValues.tell(c, k, tell);
        }
        controls.putBack(c, k, send);
    });
}
// The message of a controller that is let go of, before any other of its frame.
host::Event backAt(std::uint32_t frame, std::uint8_t status, std::uint8_t data1,
                   std::uint8_t data2) SUPPLE_RT {
    host::Event e = message(status, data1, data2, -1, frame);
    markChased(e, kBeforeStart);
    return e;
}
// The same for all that `edge` has moved, whose send is muted from `frame` on, or over.
void letGo(const Plan& p, Node& target, Edge& edge, std::uint32_t frame) SUPPLE_RT {
    controlsOf(target, edge).leave(edge.midiPlayed);
    auto away = std::exchange(edge.midiMoved, {});
    letGo(p, target, edge.midiNotes, away,
          [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool song) SUPPLE_RT {
              deliver(target, edge, backAt(frame, status, data1, data2),
                      song ? Edge::MidiPending::kSongs : -1);
          });
}

// Ends what the send delivered, and forgets what it holds. `restarts`: its source begins afresh, or
// stands.
void endSend(const Plan& p, Node& target, Edge& edge, std::uint64_t epoch,
             bool restarts) SUPPLE_RT {
    for (std::size_t c = 0; c < edge.midiVoices.size(); ++c) {
        auto& v = edge.midiVoices[c];
        if (v.delivered) emit(target, edge, static_cast<int>(c), 0, false);
        v = {};
    }
    if (target.rack)
        target.rack->notes[static_cast<std::size_t>(edge.midiNotes)].notes->endSource(
            routeNamespace(edge));
    edge.midiCount = edge.midiHead = 0;
    if (restarts) {
        letGo(p, target, edge, 0);
        edge.midiValues = {};
        edge.midiMuted = false;
    }
    edge.midiEpoch = epoch;
    edge.midiRelease = false;
    edge.midiStarted = edge.midiCame = false;
}

// A new send: what its source held before the block starts now, unless the
// block starts it anyway (`starts(voice)`).
template <class Voices, class Starts>
void queueHeld(Node& target, Edge& edge, const Voices& before, std::int64_t at,
               Starts&& starts) SUPPLE_RT {
    for (std::size_t c = 0; c < before.size(); ++c) {
        const auto& v = before[c];
        const int voice = static_cast<int>(c);
        if (v.high && !starts(voice))
            queue(target, edge, at,
                  message(static_cast<std::uint8_t>(0x90 | v.channel), v.key, v.velocity, voice),
                  voice);
    }
}

void queueNotesOut(Node& target, Edge& edge, const NotesOutBinding& output, bool heard,
                   std::int64_t at) SUPPLE_RT {
    const std::span events(output.events.data(), output.count);
    const auto send = [&](std::uint32_t frame, std::uint8_t status, int key, int value, int voice)
                          SUPPLE_RT {
                              const auto e = message(status, key, value, voice, frame);
                              // Where nobody is heard, what a rack makes of the song is the song's
                              // too.
                              const int whose = heard ? -1 : Edge::MidiPending::kSongs;
                              queue(target, edge, at + frame, e, note(e) ? voice : whose);
                          };
    if (!std::exchange(edge.midiStarted, true)) {
        const auto starts = [&](int voice) {
            return std::any_of(events.begin(), events.end(), [&](const auto& e) {
                return e.voice == voice && e.midi.frame == 0;
            });
        };
        queueHeld(target, edge, output.before, at, starts);
        for (std::size_t c = 0; c < output.before.size(); ++c)
            if (const auto& v = output.before[c]; v.high && v.pressure && !starts(int(c)))
                send(0, static_cast<std::uint8_t>(0xa0 | v.channel), v.key, v.pressure, int(c));
    }
    for (const auto& e : events)
        send(e.midi.frame, e.midi.status, e.midi.data1, e.midi.data2, e.voice);
}

void queueTrack(const Plan& p, Node& target, Edge& edge, const Node& source, std::int64_t pos,
                std::int64_t at) SUPPLE_RT {
    const bool pre = edge.tap == model::Tap::PreFx;
    const auto& stream = pre ? source.midiPreFx : source.midiPostFx;
    const auto& origins = pre ? source.midiPreTimeline : source.midiPostTimeline;
    if (!pre) at += source.latChain;
    if (!std::exchange(edge.midiStarted, true)) {
        const auto starts = [&](int voice) {
            return std::any_of(stream.begin(), stream.end(), [&](const auto& e) {
                return e.noteId == voice && e.time == 0 && !streamHolds(e);
            });
        };
        // What the source's stream holds here, unless it starts here itself.
        StreamPast& past = target.past;
        past.held.clear();
        if (!source.chasing.began && sendsPast(source, edge.tap))
            gatherPast(p, source, pos, past, true);
        bindPast(past, source.midiBefore,
                 [&](std::size_t s) SUPPLE_RT { return pre || source.midiPostBefore[s].high; });
        std::uint32_t order = kFirstChased;
        for (const auto& h : past.held) {
            if (h.slot >= 0 && starts(h.slot)) continue;
            host::Event e = h.event;
            markChased(e, ++order);
            queue(target, edge, at, e, h.slot < 0 ? Edge::MidiPending::kSongs : h.slot);
        }
        // Post-FX: the bus after the chain, its own held notes.
        if (pre)
            queueHeld(target, edge, source.midiBefore, at, [&](int voice) {
                return source.midiBefore[static_cast<std::size_t>(voice)].orphan || starts(voice) ||
                       past.holds(voice);
            });
        else
            queueHeld(target, edge, source.midiPostBefore, at,
                      [&](int voice) { return starts(voice) || past.holds(voice); });
    }
    for (std::size_t i = 0; i < stream.size(); ++i) {
        const auto& e = stream[i];
        if (streamHolds(e) || e.noteId == kChainsController) continue;
        // Where nobody is heard, what plug-ins make of the song is the song's too.
        const bool song = !source.heard || (i < origins.size() && origins[i] != 0);
        const int whose = song ? Edge::MidiPending::kSongs : -1;
        queue(target, edge, at + e.time, e, note(e) ? e.noteId : whose);
    }
}

// A controller that comes through `edge`, which its target files as the song's or the player's. One
// that is put back goes to where the target's own player has it, and not at all where the song
// hasn't moved it since.
void sendController(Node& target, Edge& edge, host::Event e, bool song) SUPPLE_RT {
    if (e.kind == host::Event::Kind::Midi) {
        PlayerControls& controls = controlsOf(target, edge);
        controls.note(edge.midiMoved, e.midi);
        if (song) leaveToPlayer(e, controls);
        if (song && putsBack(e)) {
            if (!controls.back(e.midi)) return;
        } else {
            if (song) {
                controls.sung(e.midi);
            } else {
                controls.played(e.midi);
                controls.note(edge.midiPlayed, e.midi);
            }
        }
    }
    deliver(target, edge, e, song ? Edge::MidiPending::kSongs : -1);
}

// A send is heard again at `frame`, in the middle of what it sends: what of it the song holds
// there, at the source's frame `at`, controllers and notes in their order. `told` hears the
// controllers.
void unmuteSend(const Plan& p, Node& target, Edge& edge, const Node& source, std::int64_t at,
                std::uint32_t frame, RestingValues& told) SUPPLE_RT {
    StreamPast& past = target.past;
    if (!sentPast(p, source, edge.tap, at, past)) return;
    std::uint32_t order = kFirstChased;
    for (const auto& h : past.held) {
        host::Event e = h.event;
        if (!throughSend(edge, e)) continue;
        e.time = frame;
        ++order;
        if (!note(e)) {
            markChased(e, order);
            controlsOf(target, edge).note(told, e.midi, true);
            sendController(target, edge, e, true);
            continue;
        }
        const auto held = std::find_if(
            edge.midiVoices.begin(), edge.midiVoices.end(), [&](const auto& v) SUPPLE_RT {
                return v.high && !v.delivered && v.channel == e.channel && v.key == e.key;
            });
        if (held != edge.midiVoices.end())
            emit(target, edge, static_cast<int>(held - edge.midiVoices.begin()), frame, true,
                 order);
    }
}

// A send falls silent at `frame`: its voices end with it, and its controllers go back.
void muteSend(const Plan& p, Node& target, Edge& edge, std::uint32_t frame) SUPPLE_RT {
    edge.midiMuted = true;
    letGo(p, target, edge, frame);
    for (std::size_t c = 0; c < edge.midiVoices.size(); ++c)
        if (edge.midiVoices[c].delivered) emit(target, edge, static_cast<int>(c), frame, false);
}

// What waits in the queue for `frame`, where the song stands at `at`. A muted send delivers no
// onset. One that is heard again starts its voices, and its controllers come again, also those that
// somebody moved by hand.
void playQueue(const Plan& p, Node& target, Edge& edge, const Node& source, bool playing,
               std::int64_t at, std::uint32_t frame) SUPPLE_RT {
    const PlayerControls& controls = controlsOf(target, edge);
    const bool muted = edge.midiSilent, returns = edge.midiMuted && !muted;
    std::optional<RestingValues> told;  // what the target has where it hears the send again
    if (returns) told.emplace();
    bool starts = !edge.midiCame;  // what it sends starts here itself, or later
    while (edge.midiCount && edge.midiQueue[edge.midiHead].sample <= edge.midiClock + frame) {
        const auto pending = edge.midiQueue[edge.midiHead];
        edge.midiHead = (edge.midiHead + 1) % edge.midiQueue.size();
        --edge.midiCount;
        auto e = pending.event;
        e.time = frame;
        edge.midiCame = true;
        starts = starts || chasedMark(e) != 0;
        if (pending.voice < 0) {
            const bool songs = pending.voice == Edge::MidiPending::kSongs;
            if (e.kind == host::Event::Kind::Midi) {
                // (One that is put back is where the source's player has it.)
                const bool whose = songs && !putsBack(e);
                controls.note(edge.midiValues, e.midi, whose);
                if (told) controls.note(*told, e.midi, whose);
                // (A track's is looked up in the song.)
                if (source.rack && isKeyPressure(e))
                    for (auto& v : edge.midiVoices)
                        if (v.high && v.channel == (e.midi[0] & 15) && v.key == e.midi[1])
                            v.pressure = e.midi[2];
            }
            if (!muted) sendController(target, edge, e, songs);
            continue;
        }
        auto& v = edge.midiVoices[static_cast<std::size_t>(pending.voice)];
        if (v.delivered) emit(target, edge, pending.voice, frame, false);
        v.high = e.kind == host::Event::Kind::NoteOn;
        v.key = e.key;
        v.channel = e.channel;
        v.velocity = velocityTo7Bit(e.velocity);
        v.pressure = 0;
        if (v.high && !muted)
            emit(target, edge, pending.voice, frame, true, chasedMark(pending.event));
    }
    if (!returns) return;
    edge.midiMuted = false;
    const std::int64_t late =
        edge.delay.length + (edge.tap == model::Tap::PreFx ? 0 : source.latChain);
    if (playing && !starts) unmuteSend(p, target, edge, source, at - late, frame, *told);
    edge.midiValues.since(*told, [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2,
                                     bool songs) SUPPLE_RT {
        sendController(target, edge, message(status, data1, data2, -1, frame), songs);
    });
    for (std::size_t c = 0; c < edge.midiVoices.size(); ++c) {
        const auto& v = edge.midiVoices[c];
        if (!v.high || v.delivered) continue;
        emit(target, edge, static_cast<int>(c), frame, true);
        if (v.pressure)
            sendController(
                target, edge,
                message(static_cast<std::uint8_t>(0xa0 | v.channel), v.key, v.pressure, -1, frame),
                !source.heard);
    }
}

// What sends that are gone had moved, before anything else of the block.
void letGoOfLeft(const Plan& p, Node& target) SUPPLE_RT {
    if (target.rack) {
        for (std::size_t k = 0; k < target.rack->notes.size(); ++k) {
            NotesFeed& feed = target.rack->notes[k];
            letGo(p, target, static_cast<int>(k), feed.left,
                  [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool) SUPPLE_RT {
                      put(feed.block, {0, status, data1, data2, false, 0, -1, kBeforeStart},
                          target.midiDropped);
                  });
        }
        return;
    }
    letGo(p, target, -1, target.midiLeft,
          [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2, bool song) SUPPLE_RT {
              host::Event e = backAt(0, status, data1, data2);
              e.noteId = song ? kSongsController : kPlayersController;
              put(target.midiStage.blockEvents, e, target.midiDropped);
          });
}

}  // namespace

void leaveSends(Plan& p, Node& target, bool cut) SUPPLE_RT {
    for (std::size_t index : target.in) {
        auto& edge = p.edges[index];
        if (!edge.midi) continue;
        const auto& source = p.nodes[edge.from];
        if (!source.heard) controlsOf(target, edge).leave(edge.midiPlayed);
        if (!cut) continue;
        if (!source.heard) {
            // Also before its source is reset, which waits for the renderer. Its
            // notes don't start again until then, and its controllers go back with
            // the target's others.
            edge.midiMoved.fill(0);
            endSend(p, target, edge, edge.midiEpoch, true);
            edge.midiStarted = true;
            continue;
        }
        // The player's go on, and the notes end as they do in the source.
        const std::size_t size = edge.midiQueue.size();
        std::size_t kept = 0;
        for (std::size_t i = 0; i < edge.midiCount; ++i) {
            const auto& pending = edge.midiQueue[(edge.midiHead + i) % size];
            if (pending.voice != Edge::MidiPending::kSongs)
                edge.midiQueue[(edge.midiHead + kept++) % size] = pending;
        }
        edge.midiCount = kept;
    }
}

void addRackMidi(Plan& p, Node& target, std::int64_t pos, std::uint32_t frames,
                 bool playing) SUPPLE_RT {
    target.routedMidi.clear();
    if (target.rack)
        for (NotesFeed& feed : target.rack->notes) feed.ownControls.end = feed.block.size();
    else
        target.ownControls.end = target.midiStage.blockEvents.size();
    letGoOfLeft(p, target);
    // A stopped rack sends nothing, unless someone plays into it.
    const auto idle = [&](const Edge& edge) SUPPLE_RT {
        const Node& source = p.nodes[edge.from];
        return source.rack && !playing && !source.heard;
    };
    for (std::size_t index : target.sends) {
        auto& edge = p.edges[index];
        if (edge.midiReconcile && target.rack) {
            target.rack->notes[static_cast<std::size_t>(edge.midiNotes)].notes->retainSource(
                routeNamespace(edge), edge.midiAddresses);
            edge.midiReconcile = false;
        }
        const auto& source = p.nodes[edge.from];
        const auto epoch = source.rack ? source.rack->midiEpoch : source.midiEpoch;
        const bool restarts = edge.midiEpoch != epoch || idle(edge);
        if (edge.midiRelease || restarts) endSend(p, target, edge, epoch, restarts);
        if (idle(edge) || p.waitsForPlace(source)) continue;
        const std::int64_t at = edge.midiClock + edge.delay.length;
        if (source.rack)
            queueNotesOut(target, edge,
                          source.rack->notesOut[static_cast<std::size_t>(edge.rackNotes)],
                          source.heard, at);
        else
            queueTrack(p, target, edge, source, pos, at);
    }
    // All sends together, frame by frame: one that falls silent leaves its controllers to what the
    // others and the target's own have by then. It does so ahead of all that comes at its frame.
    const SongClock song(pos, playing);
    for (std::uint32_t frame = 0; frame < frames && !target.sends.empty(); ++frame) {
        const std::int64_t at = song.at(frame);
        hearOwn(target, frame);
        for (std::size_t index : target.sends) {
            auto& edge = p.edges[index];
            if (idle(edge)) continue;
            edge.midiSilent = sendMuted(p.nodes[edge.from], edge, at);
            if (edge.midiSilent && !edge.midiMuted) muteSend(p, target, edge, frame);
        }
        hearOwn(target, frame + 1);
        for (std::size_t index : target.sends) {
            auto& edge = p.edges[index];
            if (!idle(edge)) playQueue(p, target, edge, p.nodes[edge.from], playing, at, frame);
        }
    }
    hearOwn(target, frames);
    for (std::size_t index : target.sends)
        if (auto& edge = p.edges[index]; !idle(edge)) edge.midiClock += frames;
}

namespace {
// The old node a carried node continues (null: none).
// A track's pool: held voices keep their slots where they still fit. Item
// notes follow their musical identity, keys their key; routed voices wait
// for the send that delivered them (carryEdge), else end as orphans.
void carryPool(Node& node, const Node& old) SUPPLE_RT {
    node.midiEpoch = old.midiEpoch;
    auto& pool = node.midiHeld;
    auto place = [&](std::size_t from, std::size_t to) {
        auto v = old.midiHeld[from];
        std::int32_t input = -1;
        if (!v.orphan && v.kind == MidiSlot::Kind::Timeline)
            input = timelineInput(old, node, v.input);
        else if (!v.orphan && v.kind == MidiSlot::Kind::Live && node.midiIn)
            input = node.midiLiveBase + (v.input - old.midiLiveBase);
        v.orphan = input < 0;
        v.input = input;
        pool[to] = v;
        if (input >= 0)
            node.midiInput[static_cast<std::size_t>(input)] = static_cast<std::int32_t>(to);
        node.midiRemap.emplace_back(static_cast<std::int32_t>(from), static_cast<std::int32_t>(to));
    };
    for (std::size_t s = 0; s < old.midiHeld.size() && s < pool.size(); ++s)
        if (old.midiHeld[s].high) place(s, s);
    refillFree(node);
    for (std::size_t s = pool.size(); s < old.midiHeld.size(); ++s) {
        if (!old.midiHeld[s].high) continue;
        if (node.midiFree.empty()) {
            ++node.midiDropped;
            continue;
        }
        const auto to = static_cast<std::size_t>(node.midiFree.back());
        node.midiFree.pop_back();
        place(s, to);
    }
    // The note target's routed voices follow their slots.
    if (node.noteTarget >= 0) {
        auto& stage = node.chain[static_cast<std::size_t>(node.noteTarget)];
        for (auto& voice : stage.voices) {
            if (voice.origin.item != kRackNoteOrigin || voice.sourceId < kRoutedNoteBase) continue;
            const int slot = remapSlot(node, voice.sourceId - kRoutedNoteBase);
            if (slot < 0) {
                voice.release = true;
                voice.live = false;
            } else {
                voice.sourceId = kRoutedNoteBase + slot;
            }
        }
    }
}

// The chain's MIDI bus: a note-output plug-in that continues (the same
// instance) keeps its held notes and their ids; the post-FX held state and
// every stage's bus notes follow their ids. A bus note whose id is gone (its
// plug-in removed or re-created) ends at the next block's start.
void carryBus(Node& node, const Node& old) SUPPLE_RT {
    node.midiOldPool = static_cast<std::int32_t>(old.midiHeld.size());
    for (const int index : node.midiBusStages) {
        Stage& st = node.chain[static_cast<std::size_t>(index)];
        for (const int was : old.midiBusStages) {
            const Stage& os = old.chain[static_cast<std::size_t>(was)];
            if (!st.instance || os.instance != st.instance || os.fx != st.fx ||
                os.busHeld.size() != st.busHeld.size())
                continue;
            st.busControllers = os.busControllers;
            std::copy(os.busHeld.begin(), os.busHeld.end(), st.busHeld.begin());
            if (node.midiBusRemap.size() < node.midiBusRemap.capacity())
                node.midiBusRemap.emplace_back(os.busBase, st.busBase);
            break;
        }
    }
    for (std::size_t id = 0; id < old.midiPostHeld.size(); ++id) {
        if (!old.midiPostHeld[id].high) continue;
        const int to = remapBus(node, static_cast<int>(id));
        if (to >= 0 && static_cast<std::size_t>(to) < node.midiPostHeld.size())
            node.midiPostHeld[static_cast<std::size_t>(to)] = old.midiPostHeld[id];
    }
    for (Stage& st : node.chain)
        for (auto& voice : st.voices) {
            if (voice.origin.item != kBusNoteOrigin || voice.release) continue;
            const int to = remapBus(node, voice.sourceId - kBusNoteBase);
            if (to < 0)
                voice.release = true;
            else
                voice.sourceId = kBusNoteBase + to;
        }
}

// Whether a send goes from where `old` went to where that went, so that what that left its target's
// controllers at is its own.
bool sameEnds(const Plan& to, const Edge& edge, const Plan& from, const Edge& old) SUPPLE_RT {
    if (!edge.midi || !old.midi || edge.midiFrom != old.midiFrom || edge.midiTo != old.midiTo)
        return false;
    const auto& source = to.nodes[edge.from];
    const auto& before = from.nodes[old.from];
    const auto& target = to.nodes[edge.to];
    const auto& oldTarget = from.nodes[old.to];
    if (source.id != before.id || target.id != oldTarget.id ||
        bool(source.rack) != bool(before.rack))
        return false;
    if (source.rack && (edge.rackNotes < 0 || old.rackNotes < 0 ||
                        source.rack->notesOut[static_cast<std::size_t>(edge.rackNotes)].id !=
                            before.rack->notesOut[static_cast<std::size_t>(old.rackNotes)].id))
        return false;
    if (target.rack && (edge.midiNotes < 0 || old.midiNotes < 0 ||
                        target.rack->notes[static_cast<std::size_t>(edge.midiNotes)].id !=
                            oldTarget.rack->notes[static_cast<std::size_t>(old.midiNotes)].id))
        return false;
    return true;
}
}  // namespace

// A send that continues unchanged (same route, tap, channels, delay and
// ends): its voices, queue and the target slots they hold.
bool sameSend(const Plan& to, const Edge& edge, const Plan& from, const Edge& old) SUPPLE_RT {
    return edge.route == old.route && edge.tap == old.tap &&
           edge.delay.length == old.delay.length && sameEnds(to, edge, from, old);
}

std::size_t matchSend(const Plan& to, const Edge& edge, const Plan& from,
                      const Node& old) SUPPLE_RT {
    for (const std::uint32_t oi : inEdgesFrom(from, old, edge.fromId))
        if (sameSend(to, edge, from, from.edges[oi])) return oi;
    return kNoEdge;
}

namespace {

void carryEdge(Plan& to, Edge& edge, const Plan& from, const Edge& old) SUPPLE_RT {
    const auto& source = to.nodes[edge.from];
    auto& target = to.nodes[edge.to];
    const auto& oldTarget = from.nodes[old.to];
    const bool post = !source.rack && edge.tap != model::Tap::PreFx;
    const auto& oldPool = from.nodes[old.from].midiHeld;
    // A note that has ended at the source while its end still waits here keeps its slot's number,
    // where the source has not given that to another.
    const auto waits = [&](int v) SUPPLE_RT {
        const auto s = static_cast<std::size_t>(v);
        return s < oldPool.size() && !oldPool[s].high && s < source.midiHeld.size() &&
               !source.midiHeld[s].high;
    };
    const auto voice = [&](int v) SUPPLE_RT {
        if (v < 0 || source.rack) return v;
        const int now = post ? remapBus(source, v) : remapSlot(source, v);
        return now < 0 && waits(v) ? v : now;
    };
    edge.midiNextVoice = old.midiNextVoice;
    edge.midiClock = old.midiClock;
    edge.midiAddresses.clear();
    for (std::size_t i = 0; i < old.midiVoices.size(); ++i) {
        const auto& v = old.midiVoices[i];
        if (!v.high && !v.delivered) continue;
        const int at = voice(static_cast<int>(i));
        // The source lost it: what it delivered ends as an orphan.
        if (at < 0 || static_cast<std::size_t>(at) >= edge.midiVoices.size()) continue;
        auto& carried = edge.midiVoices[static_cast<std::size_t>(at)];
        carried = v;
        if (!v.delivered) continue;
        if (target.rack) {
            if (edge.midiAddresses.size() < edge.midiAddresses.capacity())
                edge.midiAddresses.push_back(v.address);
            continue;
        }
        const auto oldInput = static_cast<std::size_t>(old.midiSourceBase) + i;
        const int oldSlot =
            oldInput < oldTarget.midiInput.size() ? oldTarget.midiInput[oldInput] : -1;
        const int slot = oldSlot < 0 ? -1 : remapSlot(target, oldSlot);
        if (slot < 0) {
            carried.delivered = false;  // the target lost it: unmuting delivers it again
            continue;
        }
        const auto input = edge.midiSourceBase + at;
        auto& held = target.midiHeld[static_cast<std::size_t>(slot)];
        held.orphan = false;
        held.input = input;
        target.midiInput[static_cast<std::size_t>(input)] = slot;
        target.midiRouted[static_cast<std::size_t>(input - target.midiRoutedBase)] = {held.route,
                                                                                      held.address};
    }
    bool compatible = true;
    for (std::size_t i = 0; i < old.midiCount; ++i) {
        auto pending = old.midiQueue[(old.midiHead + i) % old.midiQueue.size()];
        if (pending.voice >= 0) {
            pending.voice = voice(pending.voice);
            if (pending.voice < 0 ||
                static_cast<std::size_t>(pending.voice) >= edge.midiVoices.size())
                continue;
        }
        if (edge.midiCount == edge.midiQueue.size()) {
            compatible = false;
            break;
        }
        edge.midiQueue[edge.midiCount++] = pending;
    }
    edge.midiReconcile = bool(target.rack);
    edge.midiStarted = old.midiStarted;
    edge.midiCame = old.midiCame;
    edge.midiRelease = !compatible;
}

// What the old plan's sends left away from rest at their target goes on with those that are still
// there, changed or not, or with a new one in the place of an old. Else it is let go of, as is what
// waits for that already.
void carryMoved(Plan& to, Node& node, const Plan& from, const Node& old) SUPPLE_RT {
    const auto feedOf = [&](const Id& id) SUPPLE_RT -> NotesFeed* {
        if (node.rack)
            for (NotesFeed& feed : node.rack->notes)
                if (feed.id == id) return &feed;
        return nullptr;
    };
    node.midiLeft = old.midiLeft;
    if (old.rack)
        for (const NotesFeed& was : old.rack->notes)
            if (NotesFeed* const feed = feedOf(was.id)) feed->left = was.left;
    const auto isNew = [&](const Edge& edge) SUPPLE_RT {
        return std::none_of(old.in.begin(), old.in.end(), [&](std::size_t oi) SUPPLE_RT {
            return from.edges[oi].midi && from.edges[oi].route == edge.route;
        });
    };
    for (const std::size_t oi : old.in) {
        const Edge& was = from.edges[oi];
        if (!was.midi) continue;
        const auto on = std::find_if(node.in.begin(), node.in.end(), [&](std::size_t ei) SUPPLE_RT {
            const Edge& edge = to.edges[ei];
            return sameEnds(to, edge, from, was) && (edge.route == was.route || isNew(edge));
        });
        if (on != node.in.end()) {
            Edge& edge = to.edges[*on];
            const auto epochOf = [](const Node& source) SUPPLE_RT {
                return source.rack ? source.rack->midiEpoch : source.midiEpoch;
            };
            const std::uint64_t epoch = epochOf(to.nodes[edge.from]);
            edge.midiValues = was.midiValues;
            edge.midiMoved = was.midiMoved;
            edge.midiPlayed = was.midiPlayed;
            edge.midiMuted = was.midiMuted;
            // (Where the source has begun afresh since, the send still has to end what it had.)
            edge.midiEpoch = was.midiEpoch == epochOf(from.nodes[was.from]) ? epoch : epoch - 1;
            edge.midiRelease = edge.midiRelease || !sameSend(to, edge, from, was);
            continue;
        }
        NotesFeed* const feed =
            old.rack ? feedOf(old.rack->notes[static_cast<std::size_t>(was.midiNotes)].id)
                     : nullptr;
        if (bool(node.rack) != bool(old.rack) || (node.rack && !feed)) continue;
        auto played = was.midiPlayed;
        (feed ? feed->controls : node.controls).leave(played);
        auto& left = feed ? feed->left : node.midiLeft;
        for (std::size_t c = 0; c < left.size(); ++c)
            left[c] = static_cast<std::uint16_t>(left[c] | was.midiMoved[c]);
    }
}
}  // namespace

// Adoption, on the audio thread: bounded by the voices held (the pools and
// send voices), never by the notes in the timeline. A send that changed
// (route, tap, channels, delay, ends) starts afresh; what the old one
// delivered ends as orphans downstream, then restarts: release and retrigger.
void carryRackMidi(Plan& to, Plan& from, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    for (auto& node : to.nodes) {
        if (!inClass(toClass, node.live)) continue;
        node.midiRemap.clear();
        node.midiBusRemap.clear();
        node.midiOldPool = 0;
        // A rack's notes are its modules' (pooled, kept across the swap);
        // its plug-in stages are carried with chain stages (carryMix).
        if (node.rack) continue;
        if (const Node* old = carriedNode(from, node, fromClass)) {
            carryPool(node, *old);
            carryBus(node, *old);
        }
    }
    for (auto& node : to.nodes) {
        if (!inClass(toClass, node.live)) continue;
        const Node* old = carriedNode(from, node, fromClass);
        if (!old) continue;
        for (std::size_t ei : node.in) {
            auto& edge = to.edges[ei];
            if (!edge.midi) continue;
            if (const std::size_t oi = matchSend(to, edge, from, *old); oi != kNoEdge)
                carryEdge(to, edge, from, from.edges[oi]);
        }
        carryMoved(to, node, from, *old);
    }
}
}  // namespace supple::engine::detail
