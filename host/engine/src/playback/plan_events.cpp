// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The notes a stage is sent and holds: a plan's compiled events in a block
// of the song, on a playrate plan by the rate timeline, and their ids.
#include "playback/plan_events.h"

#include <algorithm>
#include <limits>

#include "launcher/clip_launch.h"
#include "midi/track_midi.h"
#include "playback/plan_internal.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"

namespace supple::engine::detail {

InputNotes::InputNotes(Stage& stage, ChaseState& chasing) SUPPLE_RT : stage_(stage),
                                                                      chasing_(chasing) {
    auto& held = stage.pendingVoices;
    held.clear();
    for (const HeldVoice& v : stage.voices)
        if (!v.live && v.sourceId >= 0 && held.size() < held.capacity()) held.push_back(v);
}

bool InputNotes::push(const host::Event& e) SUPPLE_RT {
    if (stage_.blockEvents.size() == stage_.blockEvents.capacity()) {
        ++stage_.voiceDropped;
        return false;
    }
    stage_.blockEvents.push_back(e);
    return true;
}

void InputNotes::add(host::Event e) SUPPLE_RT {
    pressHeld(stage_.noteSources, e, [&](auto&& held) SUPPLE_RT {
        for (const HeldVoice& v : stage_.pendingVoices)
            if (!v.release) held(v.sourceId, v.channel, v.key);
    });
    if (!push(e)) return;
    follow(e);
    chasing_.hear(e);
}

void InputNotes::follow(const host::Event& e) SUPPLE_RT {
    auto& held = stage_.pendingVoices;
    if (e.kind == host::Event::Kind::NoteOn) {
        if (held.size() == held.capacity()) return;
        HeldVoice v;
        v.sourceId = e.noteId;
        v.port = e.port;
        v.channel = e.channel;
        v.key = e.key;
        held.push_back(v);
    } else if (e.kind == host::Event::Kind::NoteOff || e.kind == host::Event::Kind::NoteChoke) {
        std::erase_if(held, [&](const HeldVoice& v) { return v.sourceId == e.noteId; });
    }
}

void InputNotes::endAll(std::uint32_t at) SUPPLE_RT {
    for (const HeldVoice& v : stage_.pendingVoices) {
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.time = at;
        off.noteId = v.sourceId;
        off.port = v.port;
        off.channel = v.channel;
        off.key = v.key;
        push(off);
    }
    stage_.pendingVoices.clear();
}

// Note ids must not be reused at a loop wrap until the old voice has ended.
// Assign running ids and resolve compiled note-offs against held voices or
// earlier note-ons in this block. Live MIDI retains its -1 tuple addressing.
void prepareNoteIds(Stage& st) SUPPLE_RT {
    st.sourceIds.resize(st.blockEvents.size(), -1);  // capacity reserved by prepare
    st.pendingVoices.clear();
    for (const auto& voice : st.voices) st.pendingVoices.push_back(voice);
    std::size_t kept = 0, extra = 0, busRead = 0, busKept = 0;
    const auto limit =
        std::min<std::size_t>(host::Instance::kBridgeBlockEvents, st.blockEvents.capacity());
    for (std::size_t i = 0; i < st.blockEvents.size(); ++i) {
        auto event = st.blockEvents[i];
        const auto source = event.noteId;
        if (st.ownNoteIds) {
            // A plugin module's notes keep its ids; it has no turns, and its
            // expressions and amounts name the ids it gave.
            if (event.kind == host::Event::Kind::NoteOn) {
                if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId) ||
                    !std::isfinite(event.velocity))
                    continue;
                event.velocity = std::clamp(event.velocity, 0.0, 1.0);
            } else if (event.kind == host::Event::Kind::NoteOff ||
                       event.kind == host::Event::Kind::NoteChoke) {
                if (!validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                event.velocity =
                    event.kind == host::Event::Kind::NoteChoke || !std::isfinite(event.velocity)
                        ? 0.0
                        : std::clamp(event.velocity, 0.0, 1.0);
            }
            st.blockEvents[kept] = event;
            st.sourceIds[kept++] = -1;
            continue;
        }
        if (event.kind == host::Event::Kind::NoteOn) {
            const bool bus = source >= kBusNoteBase && busRead < st.turns.bus.size();
            const auto strike = bus ? st.turns.bus[busRead++] : source;
            if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId) ||
                !std::isfinite(event.velocity))
                continue;
            event.velocity = std::clamp(event.velocity, 0.0, 1.0);
            // Budget a strike as a whole and keep room for every later event
            // (especially releases). Use the same threshold on both hosts.
            const auto count = st.turns.at(strike).size();
            const bool overBudget =
                count && kept + extra + (st.blockEvents.size() - i) + count > limit;
            if (st.pendingVoices.size() == st.pendingVoices.capacity() || overBudget) {
                if (overBudget) ++st.turns.dropped;
                ++st.voiceDropped;
                continue;
            }
            if (event.noteId >= 0)
                event.noteId = static_cast<std::int32_t>(st.nextNoteId++ & 0x7fffffffu);
            if (bus) st.turns.bus[busKept++] = strike;
            extra += count;
            HeldVoice pending{event.noteId, event.port, event.channel, event.key,
                              event.noteId == -1};
            pending.sourceId = source;
            st.pendingVoices.push_back(pending);
        } else if (event.kind == host::Event::Kind::NoteOff ||
                   event.kind == host::Event::Kind::NoteChoke) {
            if (i >= st.releases) {
                if (!validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                if (event.kind == host::Event::Kind::NoteChoke || !std::isfinite(event.velocity))
                    event.velocity = 0.0;
                else
                    event.velocity = std::clamp(event.velocity, 0.0, 1.0);
                if (event.noteId >= 0) {
                    // A launched clip's note, or a following take's, ends the
                    // key its note-on sounded, whatever the context now says
                    // (ADR-0098). So does a voice that sounded keyless and
                    // was carried to a source that is not (its take stopped
                    // following): a carried voice keeps the origin it started
                    // with. Its source id names the note either way; a voice
                    // the carry releases is not paired.
                    const bool clip =
                        static_cast<std::size_t>(source) < st.noteSources.size() &&
                        st.noteSources[static_cast<std::size_t>(source)].origin.keyless();
                    const auto voice = std::find_if(
                        st.pendingVoices.begin(), st.pendingVoices.end(), [&](const HeldVoice& v) {
                            const bool keyless = clip || v.origin.keyless();
                            return v.sourceId == source && !v.release &&
                                   matchesVoice(v, event.port, event.channel,
                                                keyless ? -1 : event.key, -1);
                        });
                    // Its onset was dropped or NoteEnd already finished it.
                    if (voice == st.pendingVoices.end()) continue;
                    event.noteId = voice->noteId;
                    event.key = voice->key;
                }
            } else if (!std::isfinite(event.velocity)) {
                event.velocity = 0.0;
            }
            std::erase_if(st.pendingVoices, [&](const HeldVoice& v) {
                return matchesVoice(v, event.port, event.channel, event.key, event.noteId);
            });
        } else if (event.kind == host::Event::Kind::Midi) {
            const std::uint8_t msgSize = shortMidiLength(event.midi[0]);
            if (event.port < 0 || msgSize == 0 || (msgSize > 1 && event.midi[1] >= 0x80) ||
                (msgSize > 2 && event.midi[2] >= 0x80))
                continue;
            if (msgSize < 2) event.midi[1] = 0;
            if (msgSize < 3) event.midi[2] = 0;
        }
        st.blockEvents[kept] = event;
        st.sourceIds[kept++] = source;
    }
    // Expand backwards. Each new voice first clears its offsets, so address
    // the changes to its running id immediately after its note-on (ADR-0133).
    st.blockEvents.resize(kept + extra);
    st.sourceIds.resize(kept + extra);
    while (extra) {
        --kept;
        const auto event = st.blockEvents[kept];
        const auto source = st.sourceIds[kept];
        if (event.kind == host::Event::Kind::NoteOn) {
            const auto strike =
                source >= kBusNoteBase && busKept ? st.turns.bus[--busKept] : source;
            const auto turns = st.turns.at(strike);
            extra -= turns.size();
            auto out = kept + extra;
            for (const auto& turn : turns) {
                host::Event mod;
                mod.kind = host::Event::Kind::ParamMod;
                mod.time = event.time;
                mod.noteId = event.noteId;
                mod.paramId = turn.param;
                mod.value = turn.value;
                st.blockEvents[++out] = mod;
                st.sourceIds[out] = -1;
            }
        }
        st.blockEvents[kept + extra] = event;
        st.sourceIds[kept + extra] = source;
    }
}

// Merge input-note and output-end clocks before updating the held counters.
// The plug-in may finish one overlapping voice while another remains held.
void trackVoices(Stage& st, std::array<std::uint8_t, 16 * 128>* held,
                 std::array<std::uint8_t, 16 * 128>* liveHeld) SUPPLE_RT {
    if (!st.processed) return;  // input events not delivered during a compensated bypass
    auto remove = [&](std::int16_t port, std::int16_t channel, std::int16_t key, std::int32_t id) {
        std::erase_if(st.voices,
                      [&](const HeldVoice& v) { return matchesVoice(v, port, channel, key, id); });
    };
    std::size_t input = 0;
    const std::size_t outCount = std::min(st.outEvents.count, st.outEvents.storage.size());
    for (std::size_t output = 0; output <= outCount; ++output) {
        const bool end = output < outCount &&
                         st.outEvents.storage[output].kind == host::OutputEvent::Kind::NoteEnd;
        if (output < outCount && !end) continue;
        const auto at = end ? st.outEvents.storage[output].time : UINT32_MAX;
        while (input < st.blockEvents.size() && st.blockEvents[input].time <= at) {
            const auto sourceIndex = input;
            const auto& event = st.blockEvents[input++];
            if (event.kind == host::Event::Kind::NoteOn) {
                if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                if (st.voices.size() < st.voices.capacity()) {
                    HeldVoice voice{event.noteId, event.port, event.channel, event.key,
                                    liveHeld && event.noteId == -1};
                    voice.sourceId = sourceIndex < st.sourceIds.size() ? st.sourceIds[sourceIndex]
                                                                       : event.noteId;
                    if (voice.sourceId >= kBusNoteBase) {
                        // A bus note (ADR-0068): its bus id is its identity.
                        voice.live = true;
                        voice.origin = {kBusNoteOrigin, 0, 0, 0, 0, false, 0};
                    } else if (st.rackMidiBase >= 0 && voice.sourceId >= st.rackMidiBase) {
                        // A routed note: its slot is its identity (carryRackMidi).
                        voice.live = true;
                        voice.origin = {kRackNoteOrigin, 0, 0, 0, 0, false, 0};
                    } else if (voice.sourceId >= 0 &&
                               static_cast<std::size_t>(voice.sourceId) < st.noteSources.size()) {
                        const auto& source =
                            st.noteSources[static_cast<std::size_t>(voice.sourceId)];
                        voice.origin = source.origin;
                    }
                    st.voices.push_back(voice);
                } else
                    ++st.voiceDropped;
            } else if (event.kind == host::Event::Kind::NoteOff ||
                       event.kind == host::Event::Kind::NoteChoke) {
                remove(event.port, event.channel, event.key, event.noteId);
            }
        }
        if (end) {
            const auto& event = st.outEvents.storage[output];
            if (validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                remove(event.port, event.channel, event.key, event.noteId);
        }
    }
    if (!held) return;
    held->fill(0);
    if (liveHeld) liveHeld->fill(0);
    for (const auto& voice : st.voices) {
        if (voice.channel < 0 || voice.channel > 15 || voice.key < 0 || voice.key > 127) continue;
        auto& counts = voice.live && liveHeld ? *liveHeld : *held;
        auto& count = counts[static_cast<std::size_t>(voice.channel * 128 + voice.key)];
        if (count < 255) ++count;
    }
}

// Releases preserve note ids so an end for an old loop does not terminate
// its newly retriggered overlapping voice. Live notes survive a transport wrap.
void releaseVoices(Stage& st, bool includeLive, bool onlyPending, std::int64_t pos,
                   bool endDevice) SUPPLE_RT {
    for (const auto& voice : st.voices) {
        // `endDevice`: the device input is no longer heard (carryLiveNotes);
        // its voices end, the timeline's and the racks' play on.
        const bool device = endDevice && voice.live && voice.origin.item != kRackNoteOrigin &&
                            voice.origin.item != kBusNoteOrigin;
        bool pending = voice.release || device;
        if (onlyPending && voice.sourceId >= 0 &&
            static_cast<std::size_t>(voice.sourceId) < st.noteSources.size()) {
            const auto& source = st.noteSources[static_cast<std::size_t>(voice.sourceId)];
            pending |= source.end < pos || source.start > pos;
        }
        if (!device && ((voice.live && !includeLive) || (onlyPending && !pending))) continue;
        if (st.blockEvents.size() == st.blockEvents.capacity()) break;
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.port = voice.port;
        off.channel = voice.channel;
        off.key = voice.key;
        off.noteId = voice.noteId;
        st.blockEvents.push_back(off);
    }
    st.releases = st.blockEvents.size();
}

double mappedAt(const Plan& p, bool live, std::int64_t device, std::int64_t shift) SUPPLE_RT {
    return p.songSample(device - shift, live) + double(shift);
}

// Emit timeline events at their first device boundary. Unwrapped phase
// permits a compensated instrument to cross a loop before the output does.
// Where the stream starts, and where the song enters a new loop pass, what
// began before that place comes first.
void rateEvents(Plan& p, bool live, const TimelineStream& stream, Stage& stage, std::int64_t pos,
                std::uint32_t frames, std::int64_t shift) SUPPLE_RT {
    auto& clock = *p.timelines[live ? 1 : 0];
    const auto& events = stream.events;
    InputNotes held(stage, stream.chasing);
    const auto send = [&](const host::Event& e) SUPPLE_RT { held.add(e); };
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double here = clock.phase(pos + i - shift);
        double before = clock.phase(pos + i - 1 - shift);
        // After a locate the window is inclusive at its start (not
        // nextafter(here, -inf): at the song's start that is a subnormal,
        // which the audio threads' DAZ reads as zero, so a note at sample 0
        // fell outside the window; ADR-0012). A chain running ahead (shift < 0, a
        // compensated take) starts it at the locate itself: its notes between
        // there and its look-ahead are due, and play at once, late (unless its
        // instrument alone is new: what it missed is told by its start).
        const bool inclusive = stream.chasing.due;
        if (inclusive)
            before =
                shift < 0 && !stream.chasing.joins ? std::min(here, clock.phase(pos + i)) : here;
        const auto firstCycle = clock.cycle(before), lastCycle = clock.cycle(here);
        for (auto cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            const double offset = double(cycle) * (clock.looping() ? clock.cycleLength() : 0.);
            const double lower = before + double(shift) - offset;
            const double upper = here + double(shift) - offset;
            if (cycle != firstCycle) {
                held.endAll(i);
                stream.start(stream.cursorAt(clock.loopStart() + double(shift)), upper, i, send);
            } else if (inclusive) {
                stream.start(stream.cursorAt(lower), upper, i, send);
            }
            auto event = inclusive && cycle == firstCycle
                             ? std::lower_bound(events.begin(), events.end(), lower,
                                                [](const TimedEvent& e, double sample) {
                                                    return double(e.sample) < sample;
                                                })
                             : std::upper_bound(events.begin(), events.end(), lower,
                                                [](double sample, const TimedEvent& e) {
                                                    return sample < double(e.sample);
                                                });
            for (; event != events.end() && double(event->sample) <= upper; ++event) {
                const double original = double(event->sample - shift);
                if (clock.looping() &&
                    (original >= clock.loopEnd() || (cycle > 0 && original < clock.loopStart())))
                    continue;
                auto e = event->event;
                e.time = i;
                held.add(e);
            }
        }
    }
}

namespace {
// What events hold at `at` on their own clock.
void timelinePast(std::span<const TimedEvent> events, const ChaseIndex& chase, double at,
                  StreamPast& past) SUPPLE_RT {
    const std::size_t cursor = TimelineStream{events, chase, past.chasing}.cursorAt(at);
    past.chasing.controllers(chase, cursor,
                             [&](std::size_t i) SUPPLE_RT { past.add(events[i].event, false); });
    past.chasing.notes(
        chase, cursor, [&](std::size_t end) SUPPLE_RT { return double(events[end].sample) <= at; },
        [&](std::size_t i) SUPPLE_RT { past.add(events[i].event, true); });
}
}  // namespace

void ownPast(const Plan& p, const Node& node, std::int64_t device, StreamPast& past) SUPPLE_RT {
    const double at = mappedAt(p, node.live, device, node.timelineShift);
    if (node.launch.now.kind != LaunchState::Kind::Arrangement)
        return clipPast(p, node, at - double(node.timelineShift), past);
    timelinePast(node.events, node.chase, at, past);
}

void takePast(const Plan& p, const Node& node, const TakeChain& tc, std::int64_t device,
              StreamPast& past) SUPPLE_RT {
    if (tc.clipChain) return clipChainPast(p, node, tc, device, past);
    timelinePast(tc.events, tc.chase, mappedAt(p, node.live, device, node.itemShift - tc.latency),
                 past);
}

void feedPast(const Plan& p, const Node& node, const NotesFeed& feed, std::int64_t device,
              StreamPast& past) SUPPLE_RT {
    const double at = mappedAt(p, node.live, device, node.timelineShift);
    if (feed.launch.kind != LaunchState::Kind::Arrangement)
        return clipPast(p, node, feed, at - double(node.timelineShift), past);
    timelinePast(feed.events, feed.chase, at, past);
}

// The unity path's notes for a take chain's instrument (`stage`) this
// block, input side at `shift`. A chain running ahead (shift < 0) reaches a
// loop's end that much early, at `wrap`: there it ends the timeline notes it
// holds and takes the loop start's notes, so they sound on time after the
// output wraps, as the playrate path's look-ahead does (rateEvents), with
// what the song holds there from before; the output's wrap then leaves them
// playing (locateTakes).
void unityTakeEvents(const Plan& p, bool live, TakeChain& tc, Stage& stage, std::int64_t shift,
                     std::int64_t pos, std::uint32_t n, const LoopRange* loop) SUPPLE_RT {
    const std::int64_t length = loop ? loop->end - loop->start : 0;
    const bool looping = loop && loop->active() && shift < 0 && -shift < length && pos < loop->end;
    const std::int64_t wrap =
        looping ? loop->end + shift : std::numeric_limits<std::int64_t>::max();
    InputNotes held(stage, tc.chasing);
    const auto send = [&](const host::Event& e) SUPPLE_RT { held.add(e); };
    const TimelineStream stream = streamOf(tc);
    const std::int64_t here = p.clockAt(pos, std::max<std::int64_t>(shift, 0), live);
    if (tc.chasing.due) {
        const bool wrapped = tc.aheadFrom != std::numeric_limits<std::int64_t>::min();
        stream.start(wrapped ? stream.cursorAt(double(tc.aheadFrom)) : tc.nextEvent,
                     double(wrapped ? pos - length : here), 0, send);
    }
    const std::int64_t stop = std::min<std::int64_t>(here + n, wrap);
    while (tc.nextEvent < tc.events.size() && tc.events[tc.nextEvent].sample < stop) {
        const TimedEvent& te = tc.events[tc.nextEvent++];
        host::Event e = te.event;
        e.time = static_cast<std::uint32_t>(std::max<std::int64_t>(0, te.sample - here));
        held.add(e);
    }
    if (!looping || pos + n <= wrap) return;
    const auto at = static_cast<std::uint32_t>(std::max<std::int64_t>(0, wrap - pos));
    if (tc.aheadFrom == std::numeric_limits<std::int64_t>::min()) {
        held.endAll(at);  // the look-ahead wraps
        tc.aheadFrom = loop->start + shift;
        tc.aheadLoop = {loop->start, loop->end};
        stream.start(stream.cursorAt(double(tc.aheadFrom)), double(pos + at - length), at, send);
    }
    // The loop start's notes, taken `length` later than their own time.
    const std::int64_t upto = pos + n - length;
    auto it = std::lower_bound(tc.events.begin(), tc.events.end(), tc.aheadFrom,
                               [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
    for (; it != tc.events.end() && it->sample < upto; ++it) {
        host::Event e = it->event;
        e.time = static_cast<std::uint32_t>(std::max<std::int64_t>(at, it->sample + length - pos));
        held.add(e);
    }
    tc.aheadFrom = std::max(tc.aheadFrom, upto);
}

void rackTimelineEvents(Plan& p, Node& node, NotesFeed& feed, std::int64_t pos,
                        std::uint32_t frames) SUPPLE_RT {
    auto& stage = feed.midiStage;
    stage.blockEvents.clear();
    // While a launch holds its source track, the clip's notes.
    if (feed.follows && feed.launch.kind != LaunchState::Kind::Arrangement)
        feedRateMidi(p, node, feed, pos, frames);
    else
        rateEvents(p, node.live, streamOf(feed), stage, pos, frames, node.timelineShift);
    for (const auto& event : stage.blockEvents) {
        if (event.kind == host::Event::Kind::NoteOn &&
            stage.voices.size() < stage.voices.capacity()) {
            HeldVoice voice;
            voice.sourceId = event.noteId;
            voice.channel = event.channel;
            voice.key = event.key;
            stage.voices.push_back(voice);
        } else if (event.kind == host::Event::Kind::NoteOff ||
                   event.kind == host::Event::Kind::NoteChoke) {
            std::erase_if(stage.voices, [&](const auto& v) { return v.sourceId == event.noteId; });
        }
    }
}

}  // namespace supple::engine::detail
