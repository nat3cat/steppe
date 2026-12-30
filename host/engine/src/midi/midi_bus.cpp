// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// The FX chain as a MIDI bus (ADR-0068). The bus starts as a track's pre-FX
// MIDI stream. Each plug-in with an input note port hears the bus at its
// place in the chain; a plug-in with output note ports, while it runs and is
// not bypassed, replaces the bus with its output for the plug-ins after it,
// or merges its output in. The post-FX stream (midiPostFx) is the bus after
// the chain. Notes travel by bus id: a pre-FX slot, or a note-output stage's
// busBase + one of its kBusVoices slots. Whatever a stage, or the post-FX
// stream, holds of a part that no longer reaches it (a note-output plug-in
// bypassed, removed or switched to replace ahead of it) ends at the start of
// the block. A track whose chain_midi is instrument has no bus: only the note
// target hears its MIDI, as before 2.10, and post-FX equals pre-FX. Nothing
// here allocates: every buffer is sized in prepareRackMidi.
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

#include "midi/track_midi.h"
#include "playback/plan_stage_run.h"

namespace supple::engine::detail {
namespace {
// The part a bus id belongs to: -1 the pre-FX stream, else a note-output
// stage's ordinal (-2: invalid negative bus id).
int partOf(const Node& node, std::int32_t id) SUPPLE_RT {
    if (id < 0) return -2;
    const auto pool = static_cast<std::int32_t>(node.midiHeld.size());
    return id < pool ? -1 : static_cast<int>((id - pool) / static_cast<std::int32_t>(kBusVoices));
}

bool accepts(const Stage& st) SUPPLE_RT {
    return st.instance && st.instance->acceptsNotes() &&
           st.instance->processFault() == host::Instance::ProcessFault::None;
}

host::Event noteEvent(host::Event::Kind kind, std::uint32_t time, std::int16_t port,
                      std::int16_t channel, std::int16_t key, std::int32_t id,
                      double velocity) SUPPLE_RT {
    host::Event e;
    e.kind = kind;
    e.time = time;
    e.port = port;
    e.channel = channel;
    e.key = key;
    e.noteId = id;
    e.velocity = velocity;
    return e;
}
}  // namespace

bool midiBusReaches(const Node& node, int part, std::size_t at) SUPPLE_RT {
    // The last running, replacing note-output stage ahead of `at`.
    int from = -1;
    for (std::size_t q = 0; q < node.midiBusStages.size(); ++q) {
        const auto index = static_cast<std::size_t>(node.midiBusStages[q]);
        if (index >= at) break;
        const Stage& st = node.chain[index];
        if (st.busLive && !st.busMerge) from = static_cast<int>(q);
    }
    if (part == -1) return from < 0;
    if (part < -1 || static_cast<std::size_t>(part) >= node.midiBusStages.size()) return false;
    const auto index = static_cast<std::size_t>(node.midiBusStages[static_cast<std::size_t>(part)]);
    return index < at && node.chain[index].busLive && part >= from;
}

bool beginsToHear(Stage& st) SUPPLE_RT {
    if (st.told == st.instance && st.toldResets == st.instance->resets() &&
        st.toldActivations == st.instance->activations())
        return false;
    // From another chain it would keep that one's notes for good.
    if (st.told != st.instance && st.instance->mayHoldNotes()) st.instance->reset();
    st.instance->sendsNotes();
    st.told = st.instance;
    st.toldResets = st.instance->resets();
    st.toldActivations = st.instance->activations();
    st.voices.clear();
    st.sleeping = false;
    return true;
}

namespace {

// Which plug-ins begin to hear the stream here, and whether what follows the chain does.
void findJoined(Node& node, const void* self, bool plays) SUPPLE_RT {
    for (std::size_t k = 0; k < node.chain.size(); ++k) {
        Stage& st = node.chain[k];
        st.joins = false;
        if (!st.instance || !st.instance->acceptsNotes()) continue;
        if (stageUnavailable(st, self)) {
            if (!plays) st.told = nullptr;  // it misses the stream's start
            continue;
        }
        const bool knows = !beginsToHear(st);
        const bool reaches = midiBusReaches(node, -1, k);
        st.joins = plays && (!knows || (reaches && !st.reached));
        st.reached = reaches;
    }
    const bool reaches = midiBusReaches(node, -1, node.chain.size());
    node.postJoins = plays && reaches && !node.postReached;
    node.postReached = reaches;
}

// A note that a plug-in ahead of `st` made and still holds, for a stage that joins.
void tellMade(Node& node, Stage& st, std::size_t k) SUPPLE_RT {
    for (std::size_t q = 0; q < node.midiBusStages.size(); ++q) {
        if (!midiBusReaches(node, static_cast<int>(q), k)) continue;
        const Stage& from = node.chain[static_cast<std::size_t>(node.midiBusStages[q])];
        for (std::size_t slot = 0; slot < from.busHeld.size(); ++slot) {
            const BusVoice& v = from.busHeld[slot];
            const std::int32_t id = from.busBase + static_cast<std::int32_t>(slot);
            if (!v.high ||
                std::any_of(node.midiBus.begin(), node.midiBus.end(),
                            [&](const BusEvent& b) {
                                return b.event.kind == host::Event::Kind::NoteOn &&
                                       b.event.noteId == id;
                            }) ||
                std::any_of(st.voices.begin(), st.voices.end(), [&](const HeldVoice& h) {
                    return h.sourceId == kBusNoteBase + id && !h.release;
                }))
                continue;
            if (st.blockEvents.size() == st.blockEvents.capacity()) {
                ++st.voiceDropped;
                return;
            }
            st.blockEvents.push_back(noteEvent(host::Event::Kind::NoteOn, 0, v.port, v.channel,
                                               v.key, kBusNoteBase + id, v.velocity));
            if (!st.turns.notes.empty()) st.turns.bus.push_back(-1);
        }
    }
}

}  // namespace

bool beginMidiBus(Node& node, const void* self, bool plays) SUPPLE_RT {
    for (const int index : node.midiBusStages) {
        Stage& st = node.chain[static_cast<std::size_t>(index)];
        // On the bus: it will run (a bypassed or quarantined plug-in passes the
        // bus as it passes audio). A plug-in that fails mid-block outputs nothing.
        const bool live = !st.bypass && st.instance && st.instance->processing() &&
                          (!self || st.instance->owner() == self) &&
                          st.instance->processFault() == host::Instance::ProcessFault::None;
        if (!live)
            for (auto& v : st.busHeld) v.high = false;
        // Back on the bus, it makes the notes anew that it made for nobody.
        if (plays && live && !st.busLive && st.told == st.instance) st.instance->reset();
        st.busLive = live;
    }
    findJoined(node, self, plays);
    const bool target =
        node.noteTarget < 0 || midiBusReaches(node, -1, static_cast<std::size_t>(node.noteTarget));
    for (std::size_t k = 0; k < node.chain.size(); ++k) {
        Stage& st = node.chain[k];
        if (!accepts(st)) continue;
        const bool isTarget = static_cast<int>(k) == node.noteTarget;
        // A voice already flagged (a plan swap's carry could not follow it)
        // still needs its release.
        bool any = false;
        for (auto& voice : st.voices) {
            if (voice.release) {
                any = true;
                continue;
            }
            if (voice.origin.item == kBusNoteOrigin) {
                voice.release =
                    !node.midiBusOn ||
                    !midiBusReaches(node, partOf(node, voice.sourceId - kBusNoteBase), k);
            } else if (isTarget && !target) {
                // The pre-FX stream no longer reaches the note target: what it
                // played of it ends (a replacing plug-in now plays it).
                voice.release = true;
            }
            any |= voice.release;
        }
        // The note target's releases go out with its own (processNode step
        // 2); any other stage's lead its block.
        if (!any || isTarget) continue;
        for (const auto& voice : st.voices) {
            if (!voice.release) continue;
            if (st.blockEvents.size() == st.blockEvents.capacity()) {
                ++st.voiceDropped;
                break;
            }
            st.blockEvents.push_back(noteEvent(host::Event::Kind::NoteOff, 0, voice.port,
                                               voice.channel, voice.key, voice.noteId, 0.0));
        }
        st.releases = st.blockEvents.size();
    }
    return target;
}

void fillMidiBus(Node& node) SUPPLE_RT {
    node.midiBus.clear();
    for (std::size_t i = 0; i < node.midiPreFx.size(); ++i) {
        if (node.midiBus.size() == node.midiBus.capacity()) {
            ++node.midiDropped;
            break;
        }
        BusEvent b;
        b.event = node.midiPreFx[i];
        b.part = -1;
        b.stages = i < node.midiChain.size() && node.midiChain[i] != 0;
        b.timeline = i < node.midiPreTimeline.size() && node.midiPreTimeline[i] != 0;
        if (b.timeline && i < node.midiInstrument.size()) b.compiled = node.midiInstrument[i];
        node.midiBus.push_back(b);
    }
}

void feedMidiBus(Node& node, Stage& st, std::size_t k) SUPPLE_RT {
    st.turns.bus.clear();
    if (!node.midiBusOn || !accepts(st)) return;  // instrument mode: the target alone
    const bool isTarget = static_cast<int>(k) == node.noteTarget;
    const std::size_t before = st.blockEvents.size();
    if (st.joins) tellMade(node, st, k);
    for (const BusEvent& b : node.midiBus) {
        // A take's own note or controller is its instrument's; the note
        // target already hears the pre-FX stream under its own ids.
        if (!b.stages || (isTarget && b.part < 0)) continue;
        if (streamHolds(b.event) && !st.joins) continue;
        if (st.blockEvents.size() == st.blockEvents.capacity()) {
            ++st.voiceDropped;
            break;
        }
        host::Event e = b.event;
        const bool note = e.kind == host::Event::Kind::NoteOn ||
                          e.kind == host::Event::Kind::NoteOff ||
                          e.kind == host::Event::Kind::NoteChoke;
        if (note) {
            if (e.kind == host::Event::Kind::NoteOn) {
                if (!validNoteOnAddress(e.port, e.channel, e.key, e.noteId) ||
                    !std::isfinite(e.velocity))
                    continue;
                e.velocity = std::clamp(e.velocity, 0.0, 1.0);
            } else if (!validNoteEndAddress(e.port, e.channel, e.key, e.noteId)) {
                continue;
            }
            e.noteId =
                e.noteId >= 0 && e.noteId <= std::numeric_limits<std::int32_t>::max() - kBusNoteBase
                    ? kBusNoteBase + e.noteId
                    : -1;
            // Both the bus and the stage's stable time sort preserve the
            // arrival order of these onsets, even with automation in between.
            if (e.kind == host::Event::Kind::NoteOn && e.noteId >= kBusNoteBase &&
                !st.turns.notes.empty())
                st.turns.bus.push_back(b.compiled);
        } else if (e.kind == host::Event::Kind::Midi) {
            if (e.port < 0 || !cleanShortMidi(e.midi)) continue;
            e.noteId = kPlayersController;
        }
        st.blockEvents.push_back(e);
    }
    if (st.blockEvents.size() > before) sortEventsByTime(st.blockEvents, &node.midiSortScratch);
}

namespace {

// A note-output plug-in's block of output as bus events, in midiBusGen.
class StageOutput {
  public:
    StageOutput(Node& node, Stage& stage) SUPPLE_RT : node_(node), st_(stage) {
        node_.midiBusGen.clear();
    }

    // A block whose output never arrived (a late or skipped bridged block, or
    // a failed bridge), or a plug-in that faulted or was reset mid-block
    // (runStage marks those lost too), lost whatever ends the plug-in sent.
    // What its output holds ends now, at the block's start, and each channel
    // it moved a controller on is reset, so nothing downstream stays held; the
    // plug-in's own later ends of those notes match nothing and pass no
    // further.
    void endLost() SUPPLE_RT {
        for (std::size_t s = 0; s < st_.busHeld.size(); ++s)
            if (st_.busHeld[s].high) end(s, host::Event::Kind::NoteOff, 0);
        for (std::size_t port = 0; port < st_.busControllers.size(); ++port)
            for (auto mask = std::exchange(st_.busControllers[port], std::uint16_t{0}); mask != 0;
                 mask = static_cast<std::uint16_t>(mask & (mask - 1))) {
                const int channel = std::countr_zero(mask);
                constexpr std::uint8_t kResetAllControllers = 121;
                emitMidi(0, static_cast<std::int16_t>(port), static_cast<std::int16_t>(channel),
                         static_cast<std::uint8_t>(0xb0 | channel), kResetAllControllers, 0);
            }
    }

    void add(const host::OutputEvent& o) SUPPLE_RT {
        using Kind = host::OutputEvent::Kind;
        if (!o.midiOutput()) return;
        if (o.kind == Kind::NoteOn)
            start(o.time, o.port, o.channel, o.key, o.noteId, o.value);
        else if (o.kind == Kind::NoteOff)
            endMatching(host::Event::Kind::NoteOff, o.time, o.port, o.channel, o.key, o.noteId);
        else if (o.kind == Kind::NoteChoke)
            endMatching(host::Event::Kind::NoteChoke, o.time, o.port, o.channel, o.key, o.noteId);
        else if (o.kind == Kind::Midi)
            addMidi(o);
    }

    // The bus for the stages after this one. Replace: its output alone. Merge:
    // both, by time, the bus first at a frame.
    void send() SUPPLE_RT {
        auto& out = node_.midiBusNext;
        // Usually in order already. midiBusNext is free until it is filled below.
        stableTimeSortWithScratch(node_.midiBusGen, &out, [](const BusEvent& b) noexcept SUPPLE_RT {
            return b.event.time;
        });
        out.clear();
        auto put = [&](const BusEvent& b) {
            if (out.size() < out.capacity())
                out.push_back(b);
            else
                ++node_.midiDropped;
        };
        const auto& in = node_.midiBus;
        std::size_t next = st_.busMerge ? 0 : in.size();
        for (const BusEvent& made : node_.midiBusGen) {
            while (next < in.size() && in[next].event.time <= made.event.time) put(in[next++]);
            put(made);
        }
        while (next < in.size()) put(in[next++]);
        std::swap(node_.midiBus, node_.midiBusNext);
    }

  private:
    void emit(const host::Event& e) SUPPLE_RT {
        if (node_.midiBusGen.size() == node_.midiBusGen.capacity()) {
            ++st_.voiceDropped;
            return;
        }
        BusEvent b;
        b.event = e;
        b.part = static_cast<std::int16_t>(st_.busPart);
        node_.midiBusGen.push_back(b);
    }
    void emitMidi(std::uint32_t time, std::int16_t port, std::int16_t channel, std::uint8_t status,
                  std::uint8_t data1, std::uint8_t data2) SUPPLE_RT {
        host::Event e;
        e.kind = host::Event::Kind::Midi;
        e.time = time;
        e.port = port;
        e.channel = channel;
        e.midi[0] = status;
        e.midi[1] = data1;
        e.midi[2] = data2;
        emit(e);
    }

    void end(std::size_t slot, host::Event::Kind kind, std::uint32_t time) SUPPLE_RT {
        auto& v = st_.busHeld[slot];
        emit(noteEvent(kind, time, v.port, v.channel, v.key,
                       st_.busBase + static_cast<std::int32_t>(slot), 0.0));
        v.high = false;
    }
    void endMatching(host::Event::Kind kind, std::uint32_t time, std::int16_t port,
                     std::int16_t channel, std::int16_t key, std::int32_t noteId) SUPPLE_RT {
        if (!validNoteEndAddress(port, channel, key, noteId)) return;
        for (std::size_t s = 0; s < st_.busHeld.size(); ++s) {
            const auto& v = st_.busHeld[s];
            if (v.high && (port == -1 || v.port == port) &&
                (channel == -1 || v.channel == channel) && (key == -1 || v.key == key) &&
                (noteId == -1 || v.noteId == noteId))
                end(s, kind, time);
        }
    }
    void start(std::uint32_t time, std::int16_t port, std::int16_t channel, std::int16_t key,
               std::int32_t noteId, double velocity) SUPPLE_RT {
        if (!validNoteOnAddress(port, channel, key, noteId) || !std::isfinite(velocity)) return;
        // Safety net: the same note again ends the one held first.
        for (std::size_t s = 0; s < st_.busHeld.size(); ++s) {
            const auto& v = st_.busHeld[s];
            if (v.high && v.port == port && v.channel == channel && v.key == key &&
                v.noteId == noteId)
                end(s, host::Event::Kind::NoteOff, time);
        }
        const auto free = std::find_if(st_.busHeld.begin(), st_.busHeld.end(),
                                       [](const BusVoice& v) { return !v.high; });
        if (node_.midiBusGen.size() == node_.midiBusGen.capacity() || free == st_.busHeld.end()) {
            ++st_.voiceDropped;
            return;
        }
        *free = {true, port, channel, key, noteId, std::clamp(velocity, 0.0, 1.0)};
        emit(noteEvent(host::Event::Kind::NoteOn, time, port, channel, key,
                       st_.busBase + static_cast<std::int32_t>(free - st_.busHeld.begin()),
                       std::clamp(velocity, 0.0, 1.0)));
    }

    // A MIDI message: a note becomes one of the bus's, the rest passes.
    void addMidi(const host::OutputEvent& o) SUPPLE_RT {
        // Checked before a note becomes a held bus voice, or a controller's
        // number an index.
        std::uint8_t midi[3];
        std::copy_n(o.midi, 3, midi);
        if (o.port < 0 || !cleanShortMidi(midi)) return;
        const int status = midi[0] & 0xf0;
        const auto channel = static_cast<std::int16_t>(midi[0] & 0x0f);
        const auto key = static_cast<std::int16_t>(midi[1]);
        if (status == 0x90 && midi[2] > 0)
            return start(o.time, o.port, channel, key, -1, midi[2] / 127.0);
        if (status == 0x80 || status == 0x90)
            return endMatching(host::Event::Kind::NoteOff, o.time, o.port, channel, key, -1);
        if (status == 0xb0 && (midi[1] == 120 || midi[1] == 123))  // all sound, all notes off
            endMatching(host::Event::Kind::NoteOff, o.time, o.port, channel, -1, -1);
        if (midi[0] < 0xf0) noteController(o.port, channel, status, midi[1]);
        emitMidi(o.time, o.port, midi[0] < 0xf0 ? channel : std::int16_t{-1}, midi[0], midi[1],
                 midi[2]);
    }

    // The channels endLost resets: any controller (bar the channel mode
    // messages), pitch bend and pressure set one; resetting them all clears it.
    void noteController(std::int16_t port, std::int16_t channel, int status,
                        std::uint8_t number) SUPPLE_RT {
        if (static_cast<std::size_t>(port) >= st_.busControllers.size()) return;
        auto& moved = st_.busControllers[static_cast<std::size_t>(port)];
        const auto bit = static_cast<std::uint16_t>(1u << channel);
        if (status == 0xb0 && number == 121)
            moved = static_cast<std::uint16_t>(moved & ~bit);
        else if ((status == 0xb0 && number < 120) || status == 0xa0 || status == 0xd0 ||
                 status == 0xe0)
            moved = static_cast<std::uint16_t>(moved | bit);
    }

    Node& node_;
    Stage& st_;
};

}  // namespace

void stageMidiBus(Node& node, Stage& st) SUPPLE_RT {
    if (st.busPart < 0 || !st.busLive) return;  // not on the bus: it passes
    StageOutput output(node, st);
    if (st.outEvents.lost) output.endLost();
    if (st.processed) {
        const std::size_t count = std::min(st.outEvents.count, st.outEvents.storage.size());
        for (std::size_t i = 0; i < count; ++i) output.add(st.outEvents.storage[i]);
    }
    output.send();
}

void finishMidiBus(Node& node) SUPPLE_RT {
    auto& post = node.midiPostFx;
    post.clear();
    node.midiPostTimeline.clear();
    const std::size_t end = node.chain.size();
    auto put = [&](const host::Event& e, bool timeline = false) {
        if (post.size() < post.capacity() &&
            node.midiPostTimeline.size() < node.midiPostTimeline.capacity()) {
            post.push_back(e);
            node.midiPostTimeline.push_back(timeline ? 1 : 0);
        } else
            ++node.midiDropped;
    };
    // What it held of a part that no longer reaches it ends first.
    for (std::size_t id = 0; id < node.midiPostHeld.size(); ++id) {
        auto& v = node.midiPostHeld[id];
        if (!v.high || midiBusReaches(node, partOf(node, static_cast<std::int32_t>(id)), end))
            continue;
        put(noteEvent(host::Event::Kind::NoteOff, 0, 0, v.channel, v.key,
                      static_cast<std::int32_t>(id), 0.0));
        v.high = false;
    }
    for (const BusEvent& b : node.midiBus) {
        auto e = b.event;
        if (e.noteId == kChainsController) continue;  // what goes on gets the sends' in its place
        if (streamHolds(e)) {
            if (!node.postJoins) continue;
            markChased(e, chasedMark(e));
        }
        if (e.kind == host::Event::Kind::NoteOn &&
            (!validNoteOnAddress(e.port, e.channel, e.key, e.noteId) || !std::isfinite(e.velocity)))
            continue;
        put(e, b.timeline);
        if (e.noteId < 0 || static_cast<std::size_t>(e.noteId) >= node.midiPostHeld.size())
            continue;
        auto& v = node.midiPostHeld[static_cast<std::size_t>(e.noteId)];
        if (e.kind == host::Event::Kind::NoteOn) {
            v.high = true;
            v.channel = e.channel;
            v.key = e.key;
            v.velocity = velocityTo7Bit(e.velocity);
        } else if (e.kind == host::Event::Kind::NoteOff || e.kind == host::Event::Kind::NoteChoke) {
            v.high = false;
        }
    }
}
}  // namespace supple::engine::detail
