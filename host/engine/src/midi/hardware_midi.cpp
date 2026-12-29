// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/hardware_midi.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include "midi/midi_message.h"
#include "midi/midi_output.h"
#include "midi/track_midi.h"
#include "playback/chase.h"
#include "rack/rack_node.h"
namespace supple::engine::detail {
namespace {
enum class ConvertedKind : std::uint8_t { Valid, Ignored, Malformed };
struct ConvertedMidi {
    ConvertedKind kind = ConvertedKind::Ignored;
    MidiOutputEvent event{};
};
bool filteredOut(int channel, int fromChannel) SUPPLE_RT {
    return fromChannel && channel >= 0 && channel <= 15 && channel != fromChannel - 1;
}
ConvertedMidi convert(std::uint32_t frame, const std::uint8_t (&midi)[3],
                      int fromChannel) SUPPLE_RT {
    if (midi[0] >= 0x80 && midi[0] < 0xf0 && filteredOut(midi[0] & 15, fromChannel))
        return {ConvertedKind::Ignored, {}};
    MidiOutputEvent result;
    result.frame = frame;
    result.size = shortMidiLength(midi[0]);
    std::copy_n(midi, 3, result.bytes);
    if (!cleanShortMidi(result.bytes)) return {ConvertedKind::Malformed, {}};
    return {ConvertedKind::Valid, result};
}
ConvertedMidi convert(const host::Event& event, int fromChannel) SUPPLE_RT {
    using Kind = host::Event::Kind;
    if (event.kind == Kind::Midi) return convert(event.time, event.midi, fromChannel);
    if (event.kind != Kind::NoteOn && event.kind != Kind::NoteOff && event.kind != Kind::NoteChoke)
        return {ConvertedKind::Ignored, {}};
    if (filteredOut(event.channel, fromChannel)) return {ConvertedKind::Ignored, {}};
    std::uint8_t midi[3];
    if (!shortMidiOf(event, midi)) return {ConvertedKind::Malformed, {}};
    return convert(event.time, midi, fromChannel);
}
}  // namespace

// --- preparing a plan -----------------------------------------------------------------------

std::int64_t hardwareMidiLead(const Plan& plan, std::size_t port, double offsetMs) {
    std::int64_t lead = 0;
    for (std::size_t p = 0; p < plan.hardwareLeadBase.size(); ++p)
        if (const auto& base = plan.hardwareLeadBase[p])
            lead = std::max(
                lead,
                -(*base + time::samplesAt(
                              (p == port ? offsetMs : plan.midiOutputsSettings[p].offsetMs) / 1000.,
                              plan.rate)));
    return lead;
}

namespace {

std::int64_t offsetFrames(const Plan& plan, std::size_t port) {
    return time::samplesAt(plan.midiOutputsSettings[port].offsetMs / 1000., plan.rate);
}

// A port whose events leave `delay` after they are played, its offset included. The lead comes from
// the earliest port, and hardwareMidiLead can ask about another offset.
void needsLead(Plan& plan, std::size_t port, std::int64_t delay) {
    const auto base = delay - offsetFrames(plan, port);
    auto& earliest = plan.hardwareLeadBase[port];
    earliest = earliest ? std::min(*earliest, base) : base;
}

// Finds the routes' ports. One to a name that several share becomes a route to each of them.
void findPorts(Plan& plan, const std::vector<std::string>& ports,
               const std::vector<std::string>& named) {
    static_assert(BackendMidi::kMaxPorts < 64);
    constexpr std::uint64_t kOurs = (std::uint64_t{1} << BackendMidi::kMaxPorts) - 1;
    for (std::size_t i = 0; i < plan.hardwareMidi.size(); ++i) {
        auto mask = midiOutputPorts(ports, plan.hardwareMidi[i]->device, named) & kOurs;
        if (!mask) continue;
        plan.hardwareMidi[i]->port = std::countr_zero(mask);
        while (mask &= mask - 1) {
            auto copy = std::make_shared<HardwareRoute>(*plan.hardwareMidi[i]);
            copy->port = std::countr_zero(mask);
            const auto after = static_cast<std::ptrdiff_t>(++i);
            plan.hardwareMidi.insert(plan.hardwareMidi.begin() + after, std::move(copy));
            for (auto& bank : plan.mix->banks) {
                const auto same = bank.hardware[i - 1];
                bank.hardware.insert(bank.hardware.begin() + after, same);
            }
        }
    }
}

// The route's delay, and its mutes on the clock of what it taps. `latency`: its port's.
void placeRoute(Plan& plan, HardwareRoute& route, std::int64_t latency) {
    const auto& node = plan.nodes[route.source];
    // The channel's post-FX bus keeps the chain's input clock (ADR-0068): its latency is added at
    // delivery, which cancels its subtraction here. A rack's Note Out includes its latency.
    const auto eventLatency =
        route.rackNotes >= 0
            ? node.rack->notesOut[static_cast<std::size_t>(route.rackNotes)].latency
            : 0;
    const auto port = static_cast<std::size_t>(route.port);
    route.delay =
        plan.outputLatency - node.timelineShift - eventLatency + latency + offsetFrames(plan, port);
    needsLead(plan, port, route.delay);
    // A node's curves carry the fader's shift already; channel streams come before it.
    route.muteCurve.shift(node.timelineShift + eventLatency);
    route.muteCurve.timeline = plan.rateEnabled ? plan.timelines[node.live ? 1 : 0].get() : nullptr;
    route.muteCurve.fold = plan.rateEnabled ? nullptr : &plan.fold(node.live);
    route.sourceMute = node.autoMute;
    route.sourceMute.shift(eventLatency - node.latChain);
    route.vcas = node.vcas;
    route.vcas.shift(eventLatency - node.latChain);
    route.vcas.dropLevels();
}

}  // namespace

Status prepareHardwareMidi(Plan& plan, const model::Session& session, const Backend& backend,
                           const MidiPortPreferences& inputs, const MidiPortPreferences& outputs) {
    const auto& sources = backend.midi().inputs().names;
    const auto& ports = backend.midi().outputs().names;
    const auto latencies = backend.midiOutputLatency();
    const auto latency = [&](std::size_t p) { return p < latencies.size() ? latencies[p] : 0; };
    for (std::size_t p = 0; p < BackendMidi::kMaxPorts; ++p) {
        plan.midiInputsSettings[p] = midiPortSettings(inputs, p < sources.size() ? sources[p] : "");
        plan.midiOutputsSettings[p] = midiPortSettings(outputs, p < ports.size() ? ports[p] : "");
    }
    findPorts(plan, ports, midiPortNames(session, true));
    if (plan.hardwareMidi.size() > kHardwareMidiRoutes)
        return Error("engine.midi_budget", "too many hardware MIDI routes", "/routes",
                     "use at most 256 hardware MIDI routes");
    plan.hardwareLeadBase.fill(std::nullopt);
    for (auto& pointer : plan.hardwareMidi) {
        auto& route = *pointer;
        const auto& node = plan.nodes[route.source];
        route.sourceId = node.id;
        if (route.rackNotes >= 0)
            route.noteOutId = node.rack->notesOut[static_cast<std::size_t>(route.rackNotes)].id;
        if (route.port < 0) {
            plan.warnings.push_back(route.id.str() + ": MIDI output " + route.device +
                                    " is absent; connect it and restart the engine");
            continue;
        }
        const auto p = static_cast<std::size_t>(route.port);
        if (plan.midiOutputsSettings[p].enabled)
            placeRoute(plan, route, latency(p));
        else
            route.port = -1;
    }
    // Clock, Song Position and MTC leave after the plan's latency, the port's and its offset
    // (ADR-0070), so they can need a lead as a route does.
    for (std::size_t p = 0; p < std::min(ports.size(), BackendMidi::kMaxPorts); ++p) {
        const auto& s = plan.midiOutputsSettings[p];
        if (s.enabled && (s.clock || s.transport || s.spp || s.mtc))
            needsLead(plan, p, plan.outputLatency + latency(p) + offsetFrames(plan, p));
    }
    const std::int64_t lead = hardwareMidiLead(plan);
    if (lead > static_cast<std::int64_t>(plan.rate * AudioLead::kMaxSeconds))
        return Error("engine.midi_lead", "MIDI advance exceeds one second of prepared audio lead",
                     "/midi_outputs",
                     "increase the MIDI output timing offset or reduce the port's advance/latency");
    plan.hardwareLead = static_cast<std::uint32_t>(lead);
    for (auto& route : plan.hardwareMidi) {
        route->delay += lead;
        if (route->delay > static_cast<std::int64_t>(plan.rate * 10))
            return Error("engine.midi_delay", "hardware MIDI delay exceeds ten seconds", "/routes",
                         "reduce plugin delay or the output timing offset");
    }
    if (lead)
        plan.warnings.push_back("Hardware MIDI alignment adds " + std::to_string(lead) +
                                " frames of prepared audio lead");
    return {};
}

// --- the runtime ----------------------------------------------------------------------------

namespace {
constexpr int kPorts = static_cast<int>(BackendMidi::kMaxPorts);

std::size_t keyIndex(const MidiOutputEvent& e) SUPPLE_RT {
    return std::size_t(e.bytes[0] & 15) * 128 + e.bytes[1];
}
bool noteOn(const MidiOutputEvent& e) SUPPLE_RT {
    return e.size == 3 && (e.bytes[0] & 0xf0) == 0x90 && e.bytes[2];
}
bool noteOff(const MidiOutputEvent& e) SUPPLE_RT {
    return e.size == 3 &&
           ((e.bytes[0] & 0xf0) == 0x80 || ((e.bytes[0] & 0xf0) == 0x90 && !e.bytes[2]));
}
MidiOutputEvent message(std::uint32_t frame, int status, int channel, int data1,
                        int data2) SUPPLE_RT {
    return {frame,
            0,
            3,
            {static_cast<std::uint8_t>(status | channel), static_cast<std::uint8_t>(data1),
             static_cast<std::uint8_t>(data2)}};
}
// On the route's channel; without bytes when its filter leaves it out.
MidiOutputEvent routed(MidiOutputEvent event, int from, int to) SUPPLE_RT {
    if (!event.size || event.bytes[0] >= 0xf0) return event;
    if (from && (event.bytes[0] & 15) != from - 1) event.size = 0;
    if (to) event.bytes[0] = static_cast<std::uint8_t>((event.bytes[0] & 0xf0) | ((to - 1) & 15));
    return event;
}
// `event` at `frame` as a route passes it on; without bytes when it doesn't.
MidiOutputEvent routedAt(std::uint32_t frame, host::Event event, int from, int to) SUPPLE_RT {
    event.time = frame;
    const auto converted = convert(event, from);
    return converted.kind == ConvertedKind::Valid ? routed(converted.event, from, to)
                                                  : MidiOutputEvent{};
}
MidiOutputEvent controller(std::uint32_t frame, std::uint8_t status, std::uint8_t data1,
                           std::uint8_t data2) SUPPLE_RT {
    return {frame, 0, shortMidiLength(status), {status, data1, data2}};
}
// The controllers of who is heard through a route of `key` from `source`, where they have them away
// from rest: each(channel, place, value), on the route's channels. False: nobody is.
template <class F>
bool playersThrough(const Node& source, model::Tap tap, int fromChannel, int toChannel,
                    F&& each) SUPPLE_RT {
    if (source.rack || !source.heard ||
        (tap != model::Tap::PreFx && !midiBusReaches(source, -1, source.chain.size())))
        return false;
    for (int from = 0; from < 16; ++from) {
        if (filteredOut(from, fromChannel)) continue;
        const auto to = static_cast<std::size_t>(toChannel ? toChannel - 1 : from);
        for (std::size_t k = 0; k < RestingControllers::kCount; ++k)
            if (const auto value = source.controls.player(static_cast<std::size_t>(from), k);
                value != RestingControllers::kRest[k])
                each(to, k, value);
    }
    return true;
}
}  // namespace

HardwareMidiRuntime::HardwareMidiRuntime() {
    for (std::uint16_t i = 0; i < kHardwareMidiRoutes; ++i) slots_[i] = i;
}
std::uint64_t HardwareMidiRuntime::dropped(bool output, std::size_t port) const {
    if (port >= BackendMidi::kMaxPorts) return 0;
    return (output ? outputDrops_ : inputDrops_)[port].load(std::memory_order_relaxed);
}
HardwareMidiRuntime::RouteKey HardwareMidiRuntime::keyOf(const HardwareRoute& r) SUPPLE_RT {
    return {r.id.n, r.sourceId, r.noteOutId, r.port, r.fromChannel, r.toChannel, r.delay, r.tap};
}
bool HardwareMidiRuntime::enabled(int port) const SUPPLE_RT {
    return port >= 0 && port < kPorts && outputs_[static_cast<std::size_t>(port)].enabled;
}
void HardwareMidiRuntime::dropOutput(int port) SUPPLE_RT {
    outputDrops_[static_cast<std::size_t>(port)].fetch_add(1, std::memory_order_relaxed);
}

void HardwareMidiRuntime::begin(BackendMidi& device, std::uint32_t frames) SUPPLE_RT {
    device_ = &device;
    frames_ = frames;
}

// --- the routes that play ---

void HardwareMidiRuntime::end(RouteState& state) SUPPLE_RT {
    if (state.ending) return;
    state.ending = true;
    ++state.generation;
}

void HardwareMidiRuntime::freeSlotAt(std::size_t index) SUPPLE_RT {
    auto& state = routes_[slots_[index]];
    state.active = false;
    state.ending = false;
    std::swap(slots_[index], slots_[--activeCount_]);
    routesDirty_ = true;
}

void HardwareMidiRuntime::adopt(Plan& plan, std::uint64_t epoch, bool playing) SUPPLE_RT {
    const bool boundary = epoch != epoch_ || (playing_ && !playing);
    // Generation 0 has not been published: such a plan may change at the same address.
    const bool changed =
        plan.generation == 0 || plan_ != &plan || planGeneration_ != plan.generation;
    epoch_ = epoch;
    playing_ = playing;
    if (!changed && !boundary && !routesDirty_) return;
    // A stop or a seek takes back what waits of the song, not of a player. Ports that do not reset
    // still get their note-offs and mutes; the others end their routes below.
    if (boundary) takeBack();
    if (changed) {
        lead_.follow(plan.hardwareLead);
        endRoutesNotIn(plan);
        plan_ = &plan;
        planGeneration_ = plan.generation;
    }
    const bool unfinished = endRoutes(boundary);
    const bool complete = placeRoutes(plan, boundary);
    routesDirty_ = unfinished || !complete;
    oweControllers(plan, boundary);
    scheduled_.keepIf([this](const Scheduled& s) {
        const auto& state = routes_[s.slot];
        return state.active && !state.ending && state.generation == s.generation;
    });
}

// Onsets, and controllers that go back to rest: they would arrive after what puts them back.
void HardwareMidiRuntime::takeBack() SUPPLE_RT {
    scheduled_.keepIf([this](const Scheduled& s) SUPPLE_RT {
        const bool onset = noteOn(s.event);
        if (!s.timeline || !(onset || Controllers::moves(s.event.bytes))) return true;
        if (onset) lostOnset(s);
        return false;
    });
}

// An onset of the timeline that was counted and won't reach the port.
void HardwareMidiRuntime::lostOnset(const Scheduled& s) SUPPLE_RT {
    auto& state = routes_[s.slot];
    if (!s.timeline || state.generation != s.generation) return;
    if (auto& ringing = state.ringing[keyIndex(s.event)]) --ringing;
}

// At a stop or a seek, on a port that does not reset: the song's notes there are those that ring.
void HardwareMidiRuntime::keepRinging(RouteState& state) SUPPLE_RT {
    for (std::size_t key = 0; key < kKeys; ++key) {
        auto& timeline = state.soundingTimeline[key];
        const auto kept = state.muted ? std::uint16_t{0} : std::min(timeline, state.ringing[key]);
        state.sounding[key] = static_cast<std::uint16_t>(state.sounding[key] - (timeline - kept));
        timeline = state.left[key] = kept;
    }
    state.settled = false;
}

void HardwareMidiRuntime::endRoutesNotIn(const Plan& plan) SUPPLE_RT {
    for (std::size_t i = 0; i < activeCount_; ++i) {
        auto& state = routes_[slots_[i]];
        if (state.ending) continue;
        if (state.key.port < 0 ||
            std::none_of(
                plan.hardwareMidi.begin(), plan.hardwareMidi.end(),
                [&](const auto& route) { return keyOf(*route) == state.key; })) {
            state.gone = !staysIn(plan, state.key);
            end(state);
        }
    }
}

// Whether `plan` has the route of `key`, if on another delay or tap.
bool HardwareMidiRuntime::staysIn(const Plan& plan, const RouteKey& key) SUPPLE_RT {
    return std::any_of(plan.hardwareMidi.begin(), plan.hardwareMidi.end(),
                       [&](const auto& route) SUPPLE_RT {
                           auto other = keyOf(*route);
                           other.delay = key.delay;
                           other.tap = key.tap;
                           return other == key;
                       });
}

// Ends the notes of routes that are over, on a port switched off, or on one that resets at a
// `boundary`. True while some do not fit in the period.
bool HardwareMidiRuntime::endRoutes(bool boundary) SUPPLE_RT {
    Channels resets{};
    bool unfinished = false;
    for (std::size_t i = 0; i < activeCount_;) {
        auto& state = routes_[slots_[i]];
        const auto p = static_cast<std::size_t>(state.key.port);
        const bool off = !enabled(state.key.port);
        state.reset = outputs_[p].resetOnStop;
        if (off || (boundary && state.reset)) {
            resets[p] |= state.channels;
            end(state);
        }
        if (boundary && state.reset) state.started = false;
        if (boundary && !state.reset && !state.ending) keepRinging(state);
        if (state.ending && release(state, state.gone)) {
            freeSlotAt(i);
            continue;
        }
        unfinished |= state.ending;
        ++i;
    }
    resetChannels(resets);
    return unfinished;
}

// Gives each of the plan's routes its state: the one it had, or a new one. False when there are
// more than fit.
bool HardwareMidiRuntime::placeRoutes(const Plan& plan, bool boundary) SUPPLE_RT {
    bool complete = true;
    placedCount_ = 0;
    const std::size_t count = std::min(plan.hardwareMidi.size(), kHardwareMidiRoutes);
    for (std::size_t index = 0; index < count; ++index) {
        const HardwareRoute& route = *plan.hardwareMidi[index];
        if (!enabled(route.port)) continue;
        const bool reset = outputs_[static_cast<std::size_t>(route.port)].resetOnStop;
        const auto active = slots_.begin() + static_cast<std::ptrdiff_t>(activeCount_);
        const auto found = std::find_if(slots_.begin(), active, [&](std::uint16_t slot) SUPPLE_RT {
            return !routes_[slot].ending && routes_[slot].key.id == route.id.n &&
                   routes_[slot].key.port == route.port;
        });
        if (found == active) {
            if (activeCount_ == kHardwareMidiRoutes) {
                dropOutput(route.port);
                complete = false;
                continue;
            }
            auto& state = routes_[slots_[activeCount_++]];
            const auto generation = state.generation + 1;
            state = {};
            state.generation = generation;
            state.active = true;
            state.key = keyOf(route);
            state.started = boundary && reset;  // nothing sounds after a reset
        }
        RouteState& state = routes_[*found];
        state.reset = reset;
        // What the song had moved goes back at the port, where the player's stay.
        if (found == active || boundary) {
            state.values = {};
            playersThrough(plan.nodes[route.source], route.tap, route.fromChannel, route.toChannel,
                           [&](std::size_t c, std::size_t k, Controllers::Value value) SUPPLE_RT {
                               const std::uint8_t midi[3] = {Controllers::status(c, k), value[0],
                                                             value[1]};
                               state.values.hear(midi, false);
                           });
        }
        placed_[placedCount_++] = {static_cast<std::uint16_t>(index), *found};
    }
    return complete;
}

// --- the controllers that go back to rest ---
//
// A stop or a seek leaves a device where a plug-in on the track would be: at rest, or where someone
// who is heard through the port has it. A loop's wrap, which resets no plug-in, puts them back with
// events in the track's stream (ChaseState::rest).

const HardwareMidiRuntime::PortPlayers& HardwareMidiRuntime::playersOf(const Plan& plan,
                                                                       std::size_t port) SUPPLE_RT {
    if (std::exchange(playersKnown_, true)) return players_[port];
    for (auto& players : players_) {
        players.channels = 0;
        for (auto& channel : players.at) channel = Controllers::kRest;
    }
    for (std::size_t i = 0; i < placedCount_; ++i) {
        const auto& state = routes_[placed_[i].slot];
        if (placed_[i].planIndex >= plan.hardwareMidi.size() || state.muted) continue;
        const auto& key = state.key;
        auto& players = players_[static_cast<std::size_t>(key.port)];
        const bool plays = playersThrough(
            plan.nodes[plan.hardwareMidi[placed_[i].planIndex]->source], key.tap, key.from, key.to,
            [&](std::size_t c, std::size_t k, Controllers::Value value)
                SUPPLE_RT { players.at[c][k] = value; });
        if (plays)
            players.channels |=
                key.to || key.from
                    ? static_cast<std::uint16_t>(1u << ((key.to ? key.to : key.from) - 1))
                    : std::uint16_t{0xffff};
    }
    return players_[port];
}

// Marks what goes back now: everything on a port that is off or resets at a `boundary`. One that
// does not reset still sounds the song's notes, so there it is the next start that does it
// (oweAtStart), but for the channels someone plays on and what no route answers for any more.
void HardwareMidiRuntime::oweControllers(const Plan& plan, bool boundary) SUPPLE_RT {
    startOwes_ |= boundary;
    const auto placed = [&](std::uint32_t route, std::size_t port) SUPPLE_RT {
        for (std::size_t i = 0; i < placedCount_; ++i)
            if (const auto& key = routes_[placed_[i].slot].key;
                key.id == route && key.port == static_cast<int>(port))
                return true;
        return false;
    };
    for (std::size_t p = 0; p < controls_.size(); ++p) {
        auto& port = controls_[p];
        const bool all = !outputs_[p].enabled || (boundary && outputs_[p].resetOnStop);
        if (!all && !boundary) continue;
        controlsOwed_ = true;
        const auto played = all ? std::uint16_t{0xffff} : playersOf(plan, p).channels;
        for (std::size_t c = 0; c < port.owed.size(); ++c) {
            if (played >> c & 1) {
                port.owed[c] = Controllers::kAll;
                continue;
            }
            for (std::size_t k = 0; k < Controllers::kCount; ++k)
                if (port.by[c][k] && !placed(port.by[c][k], p))
                    port.owed[c] |= static_cast<std::uint16_t>(1u << k);
        }
    }
}

// The song plays again. What the start itself sets is left to it, so that a note that still rings
// does not hear it twice.
void HardwareMidiRuntime::oweAtStart(const Plan& plan) SUPPLE_RT {
    startOwes_ = false;
    std::array<Controllers::Marks, BackendMidi::kMaxPorts> sets{};
    for (std::size_t i = 0; i < placedCount_; ++i) {
        const auto& state = routes_[placed_[i].slot];
        if (placed_[i].planIndex >= plan.hardwareMidi.size() || state.muted) continue;
        const Node& source = plan.nodes[plan.hardwareMidi[placed_[i].planIndex]->source];
        if (source.rack) continue;
        for (const auto& e :
             state.key.tap == model::Tap::PreFx ? source.midiPreFx : source.midiPostFx) {
            if (e.time != 0) break;
            if (e.kind != host::Event::Kind::Midi || putsBack(e) || e.noteId == kChainsController)
                continue;
            const auto converted = convert(e, state.key.from);
            const auto event = routed(converted.event, state.key.from, state.key.to);
            if (converted.kind == ConvertedKind::Valid && event.size && !yields(plan, state, event))
                sets[static_cast<std::size_t>(state.key.port)][event.bytes[0] & 15] |=
                    Controllers::moves(event.bytes);
        }
    }
    for (std::size_t p = 0; p < controls_.size(); ++p) {
        if (!outputs_[p].enabled || outputs_[p].resetOnStop) continue;
        for (std::size_t c = 0; c < sets[p].size(); ++c)
            controls_[p].owed[c] |= static_cast<std::uint16_t>(Controllers::kAll & ~sets[p][c]);
        controlsOwed_ = true;
    }
}

// Whether `event`, which the song has left at rest in front of a start, is somewhere else for who
// plays through the port (leaveToPlayer).
bool HardwareMidiRuntime::yields(const Plan& plan, const RouteState& state,
                                 const MidiOutputEvent& event) SUPPLE_RT {
    if (!Controllers::atRest(event.bytes)) return false;
    const auto k = static_cast<std::size_t>(Controllers::place(event.bytes));
    return playersOf(plan, static_cast<std::size_t>(state.key.port)).at[event.bytes[0] & 15][k] !=
           Controllers::kRest[k];
}

void HardwareMidiRuntime::putControllersBack(const Plan& plan) SUPPLE_RT {
    controlsOwed_ = false;
    for (std::size_t p = 0; p < controls_.size(); ++p) {
        auto& port = controls_[p];
        Controllers::Marks full{};
        Controllers::take(port.owed, [&](std::size_t c, std::size_t k) SUPPLE_RT {
            const auto value =
                outputs_[p].enabled ? playersOf(plan, p).at[c][k] : Controllers::kRest[k];
            if (port.at[c][k] == value) return;
            if (device_->roomToWrite() && putBack(p, c, k, value)) return;
            full[c] |= static_cast<std::uint16_t>(1u << k);
            controlsOwed_ = true;
        });
        port.owed = full;
    }
}

// Where a controller is held at the port of `state` by another route that is heard: as it stands,
// if that one moved it last.
HardwareMidiRuntime::Held HardwareMidiRuntime::heldBeside(const RouteState& state,
                                                          std::size_t channel,
                                                          std::size_t k) const SUPPLE_RT {
    const auto& port = controls_[static_cast<std::size_t>(state.key.port)];
    Held held{Controllers::kRest[k]};
    for (std::size_t i = 0; i < placedCount_; ++i) {
        const auto& other = routes_[placed_[i].slot];
        if (&other == &state || other.key.port != state.key.port || other.ending || other.muted ||
            !other.values.away(channel, k))
            continue;
        if (other.key.id == port.by[channel][k]) return {port.at[channel][k], other.key.id};
        if (!held.by) held = {other.values.at(channel, k), other.key.id};
    }
    return held;
}

bool HardwareMidiRuntime::putBack(std::size_t port, std::size_t channel, std::size_t k,
                                  Controllers::Value value, std::uint32_t by) SUPPLE_RT {
    const auto status = Controllers::status(channel, k);
    const MidiOutputEvent event{
        0, static_cast<std::uint16_t>(port), shortMidiLength(status), {status, value[0], value[1]}};
    if (!device_->write(event)) return false;
    noteSent(event, by);
    return true;
}

void HardwareMidiRuntime::noteSent(const MidiOutputEvent& event, std::uint32_t route) SUPPLE_RT {
    const auto moves = Controllers::moves(event.bytes);
    if (!moves) return;
    auto& port = controls_[event.port];
    const auto c = static_cast<std::size_t>(event.bytes[0] & 15);
    const bool all = Controllers::resetsAll(event.bytes);
    port.owed[c] &= static_cast<std::uint16_t>(~moves);
    for (std::size_t k = 0; k < Controllers::kCount; ++k) {
        if (!(moves >> k & 1)) continue;
        port.at[c][k] =
            all ? Controllers::kRest[k] : Controllers::Value{event.bytes[1], event.bytes[2]};
        port.by[c][k] = route;
    }
}

// --- what they play ---

void HardwareMidiRuntime::collect(Plan& plan, std::int64_t pos, std::uint32_t frames,
                                  std::uint32_t offset, bool playing,
                                  std::uint64_t epoch) SUPPLE_RT {
    playersKnown_ = false;
    adopt(plan, epoch, playing);
    if (!frames) return;
    for (std::size_t i = 0; i < placedCount_; ++i) {
        const auto [index, slot] = placed_[i];
        if (index >= plan.hardwareMidi.size()) continue;
        collectRoute(plan, *plan.hardwareMidi[index], slot, pos, frames, offset, playing);
    }
    playersKnown_ = false;  // a route may have found its mute only now
    if (startOwes_ && playing) oweAtStart(plan);
    if (controlsOwed_) putControllersBack(plan);  // ahead of all that the routes play from here
}

void HardwareMidiRuntime::collectRoute(Plan& plan, HardwareRoute& route, std::size_t slot,
                                       std::int64_t pos, std::uint32_t frames, std::uint32_t offset,
                                       bool playing) SUPPLE_RT {
    RouteState& state = routes_[slot];
    Node& source = plan.nodes[route.source];
    const bool waits = plan.waitsForPlace(source);
    if (waits && !state.started) return;
    const auto* rack = source.rack && route.rackNotes >= 0
                           ? &source.rack->notesOut[static_cast<std::size_t>(route.rackNotes)]
                           : nullptr;
    const bool before = route.tap == model::Tap::PreFx;
    const auto& stream = before ? source.midiPreFx : source.midiPostFx;
    const auto& origins = before ? source.midiPreTimeline : source.midiPostTimeline;
    if (!state.started) startSounding(state, route, source, playing);
    if (playing && !state.settled && !waits) endStrayNotes(slot, route, stream, origins, offset);

    const auto silentAt = [&](std::int64_t at) SUPPLE_RT {
        bool silent = route.muteCurve.active() ? route.muteCurve.at(at) >= .5 : route.mute;
        if (route.tap == model::Tap::PostFader && !source.rack) {
            silent |= route.sourceMute.active() ? route.sourceMute.at(at) >= .5 : source.mute;
            double ignored = 0;
            route.vcas.evaluate(at, 0, ignored, silent);
        }
        return silent;
    };
    // The note-off of a timeline note that a stop cuts. A port that does not reset keeps the note.
    const auto cutByStop = [&](const MidiOutputEvent& event, bool timeline, int voice) SUPPLE_RT {
        if (playing || state.reset || !timeline || voice < 0 || !noteOff(event) ||
            static_cast<std::size_t>(voice) >= source.midiBefore.size())
            return false;
        const auto& held = source.midiBefore[static_cast<std::size_t>(voice)];
        return held.high && held.kind == MidiSlot::Kind::Timeline;
    };
    // The start of a note that a start inside it finds still ringing at the port.
    const auto goesOn = [&](const MidiOutputEvent& event) SUPPLE_RT {
        if (!noteOn(event)) return false;
        auto& left = state.left[keyIndex(event)];
        if (left == 0) return false;
        --left;
        return true;
    };
    // A controller goes back to where the port's players have it.
    const auto putBackInStream = [&](MidiOutputEvent event) SUPPLE_RT {
        const int k = Controllers::place(event.bytes);
        if (!event.size || k < 0) return;
        state.values.hear(event.bytes, false);
        if (state.muted) return;
        const auto& value = playersOf(plan, static_cast<std::size_t>(state.key.port))
                                .at[event.bytes[0] & 15][static_cast<std::size_t>(k)];
        std::copy(value.begin(), value.end(), event.bytes + 1);
        schedule(slot, event, route.delay, offset, true, true);
    };
    const auto play = [&](const ConvertedMidi& converted, bool timeline, int voice,
                          bool chased = false, bool back = false) SUPPLE_RT {
        if (converted.kind == ConvertedKind::Malformed) dropOutput(state.key.port);
        if (converted.kind != ConvertedKind::Valid) return;
        const auto event = routed(converted.event, state.key.from, state.key.to);
        if (back || (chased && timeline && yields(plan, state, event)))
            return putBackInStream(event);
        if (cutByStop(event, timeline, voice) || (chased && timeline && goesOn(event))) return;
        sound(state, event, timeline);
        // Where nobody is heard, a controller that a plug-in or a rack sends is the song's too.
        const bool song = timeline || (!source.heard && Controllers::moves(event.bytes) != 0);
        if (!event.size) return;
        state.values.hear(event.bytes, song);
        if (state.started && !state.muted) schedule(slot, event, route.delay, offset, song);
    };

    if (waits) {
        // Nothing of it is heard before it is at its place, but what it lets go of on the way there
        // would hang at a port that does not reset: only the song's notes are ended from there.
        if (rack && (playing || !state.reset))
            for (std::size_t i = 0; i < rack->count; ++i) {
                const auto& e = rack->events[i].midi;
                if ((e.status & 0xf0) == 0x80)
                    play(convert(e.frame, {e.status, e.data1, e.data2}, state.key.from), false, -1);
            }
        if (!rack)
            for (std::size_t i = 0; i < stream.size(); ++i)
                if (const auto& e = stream[i]; e.kind == host::Event::Kind::NoteOff &&
                                               e.time < frames && !streamHolds(e) &&
                                               (i >= origins.size() || origins[i] == 0))
                    play(convert(e, state.key.from), false, e.noteId);
        return;
    }

    const auto hearPast = [&](const StreamPast& past, std::uint32_t f) SUPPLE_RT {
        for (const auto& h : past.held)
            if (const auto e = routedAt(f, h.event, state.key.from, state.key.to); e.size)
                state.values.hear(e.bytes, true);
    };

    std::size_t next = 0;
    // The events of frame `f`, or those that end a note: they come before the others.
    const auto playAt = [&](std::uint32_t f, bool ends) SUPPLE_RT {
        if (rack) {
            // A stop ends the notes of a rack that nobody plays. It starts afresh, so nothing else
            // would, where the port has not done it already.
            for (; next < rack->count && rack->events[next].midi.frame == f; ++next) {
                const auto& e = rack->events[next].midi;
                if (ends && (e.status & 0xf0) != 0x80) return;
                if (playing || source.heard || !state.reset)
                    play(convert(f, {e.status, e.data1, e.data2}, state.key.from), false, -1);
            }
            return;
        }
        for (; next < stream.size() && stream[next].time == f; ++next) {
            const auto& e = stream[next];
            if (ends && e.kind != host::Event::Kind::NoteOff) return;
            if (streamHolds(e) || e.noteId == kChainsController) continue;
            play(convert(e, state.key.from), next < origins.size() && origins[next] != 0, e.noteId,
                 chasedMark(e) != 0, putsBack(e));
        }
    };

    const SongClock song(pos, playing);
    for (std::uint32_t f = 0; f < frames; ++f) {
        const std::int64_t at = song.at(f);
        const bool silent = silentAt(at);
        if (silent && !state.muted) schedule(slot, {f, 0, 0, {}}, route.delay, offset);
        if (!state.started || (!silent && state.muted)) {
            playAt(f, true);  // what ends here is over
            // Where the stream starts, it brings what the song holds.
            const bool starts =
                (f == 0 && source.chasing.began) ||
                std::any_of(stream.begin(), stream.end(), [&](const auto& e) SUPPLE_RT {
                    return e.time == f && chasedMark(e) && !streamHolds(e);
                });
            StreamPast& past = source.past;
            if (!playing || starts || !sentPast(plan, source, route.tap, at, past))
                past.held.clear();
            if (!state.started) hearPast(past, f);
            if (!silent) tellHeld(plan, slot, route, past, f, offset);
        }
        state.started = true;
        state.muted = silent;
        playAt(f, false);
    }
}

// A route is heard from `frame` on, in the middle of what it taps: the port gets what the song
// holds there (`past`), then the pedals, wheels and notes that somebody plays or holds.
void HardwareMidiRuntime::tellHeld(const Plan& plan, std::size_t slot, const HardwareRoute& route,
                                   const StreamPast& past, std::uint32_t frame,
                                   std::uint32_t offset) SUPPLE_RT {
    const RouteState& state = routes_[slot];
    RestingValues told;
    std::array<std::uint16_t, kKeys> struck{};
    for (const auto& h : past.held) {
        const auto event = routedAt(frame, h.event, state.key.from, state.key.to);
        if (!event.size) continue;
        if (noteOn(event)) {
            const auto key = keyIndex(event);
            if (struck[key] == state.sounding[key]) continue;
            ++struck[key];
        }
        told.hear(event.bytes, true);
        if (!yields(plan, state, event)) schedule(slot, event, route.delay, offset, true);
    }
    state.values.since(told, [&](std::uint8_t status, std::uint8_t data1, std::uint8_t data2,
                                 bool song) SUPPLE_RT {
        schedule(slot, controller(frame, status, data1, data2), route.delay, offset, song);
    });
    for (std::size_t key = 0; key < kKeys; ++key) {
        const auto channel = static_cast<int>(key / 128), number = static_cast<int>(key % 128);
        for (unsigned n = struck[key]; n < state.sounding[key]; ++n)
            schedule(slot, message(frame, 0x90, channel, number, state.velocity[key]), route.delay,
                     offset, n < state.soundingTimeline[key]);
        // A rack's has no past to look up.
        if (route.rackNotes >= 0 && state.sounding[key] && state.pressure[key])
            schedule(slot, message(frame, 0xa0, channel, number, state.pressure[key]), route.delay,
                     offset, false);
    }
}

// A route that starts in the middle plays the notes that already sound.
void HardwareMidiRuntime::startSounding(RouteState& state, const HardwareRoute& route,
                                        const Node& source, bool playing) SUPPLE_RT {
    const auto add = [&](const auto& held, bool timeline) SUPPLE_RT {
        if (held.channel >= 0 && held.channel < 16 && held.key >= 0 && held.key < 128 &&
            held.velocity > 0 && held.velocity < 128)
            sound(state,
                  routed(message(0, 0x90, held.channel, held.key, held.velocity), state.key.from,
                         state.key.to),
                  timeline);
    };
    if (source.rack && route.rackNotes >= 0) {
        if (!playing && !source.heard) return;
        for (const auto& held :
             source.rack->notesOut[static_cast<std::size_t>(route.rackNotes)].before)
            if (held.high) {
                add(held, false);
                sound(state,
                      routed(message(0, 0xa0, held.channel, held.key, held.pressure),
                             state.key.from, state.key.to),
                      false);
            }
        return;
    }
    const auto fromTimeline = [&](std::size_t voice) SUPPLE_RT {
        return voice < source.midiBefore.size() &&
               source.midiBefore[voice].kind == MidiSlot::Kind::Timeline;
    };
    const auto each = [&](const auto& voices, const auto& stream, const auto& sounds) SUPPLE_RT {
        for (std::size_t voice = 0; voice < voices.size(); ++voice) {
            const auto& held = voices[voice];
            const bool timeline = fromTimeline(voice);
            if (!sounds(held) || (!playing && timeline)) continue;
            // One that starts or ends right here comes with the stream.
            if (std::none_of(stream.begin(), stream.end(), [&](const auto& e) {
                    return e.time == 0 && e.noteId == static_cast<int>(voice) && !streamHolds(e);
                }))
                add(held, timeline);
        }
    };
    if (route.tap == model::Tap::PreFx)
        each(source.midiBefore, source.midiPreFx,
             [](const auto& held) SUPPLE_RT { return held.high && !held.orphan; });
    else  // the bus's own voices: plug-ins add notes, and replace those before them
        each(source.midiPostBefore, source.midiPostFx,
             [](const auto& held) SUPPLE_RT { return held.high; });
}

// The song starts again on a port that does not reset: the notes left ringing there that are not
// held at this place end, since no release for them comes any more.
void HardwareMidiRuntime::endStrayNotes(std::size_t slot, const HardwareRoute& route,
                                        std::span<const host::Event> stream,
                                        std::span<const std::uint8_t> origins,
                                        std::uint32_t offset) SUPPLE_RT {
    RouteState& state = routes_[slot];
    state.settled = true;
    std::array<std::uint16_t, kKeys> goOn{};
    for (std::size_t i = 0; i < stream.size() && stream[i].time == 0; ++i) {
        if (!chasedMark(stream[i]) || streamHolds(stream[i]) || i >= origins.size() || !origins[i])
            continue;
        const auto event =
            routed(convert(stream[i], state.key.from).event, state.key.from, state.key.to);
        if (noteOn(event)) ++goOn[keyIndex(event)];
    }
    for (std::size_t key = 0; key < kKeys; ++key)
        while (state.left[key] > goOn[key]) {
            const auto off =
                message(0, 0x80, static_cast<int>(key / 128), static_cast<int>(key % 128), 0);
            --state.left[key];
            sound(state, off, true);
            schedule(slot, off, route.delay, offset, true);
        }
}

void HardwareMidiRuntime::sound(RouteState& state, const MidiOutputEvent& event,
                                bool timeline) SUPPLE_RT {
    if (noteOn(event)) {
        const auto key = keyIndex(event);
        if (state.sounding[key] < 65535) {
            ++state.sounding[key];
            if (timeline) ++state.soundingTimeline[key];
        }
        state.velocity[key] = event.bytes[2];
        state.pressure[key] = 0;
    } else if (event.size && (event.bytes[0] & 0xf0) == 0xa0) {
        state.pressure[keyIndex(event)] = event.bytes[2];
    } else if (noteOff(event)) {
        const auto key = keyIndex(event);
        if (state.sounding[key]) --state.sounding[key];
        if (timeline && state.soundingTimeline[key]) --state.soundingTimeline[key];
    }
}

void HardwareMidiRuntime::schedule(std::size_t slot, const MidiOutputEvent& event,
                                   std::int64_t delay, std::uint32_t offset, bool timeline,
                                   bool back) SUPPLE_RT {
    auto& state = routes_[slot];
    if (!scheduled_.push(
            frame_ + offset + event.frame + delay,
            {event, state.generation, static_cast<std::uint16_t>(slot), timeline, back}))
        return dropOutput(state.key.port);
    if (!event.size) {  // the mute ends them
        state.ringing.fill(0);
        state.left.fill(0);
    }
    if (!timeline || (!noteOn(event) && !noteOff(event))) return;
    auto& ringing = state.ringing[keyIndex(event)];
    auto& left = state.left[keyIndex(event)];
    if (noteOn(event))
        ringing += ringing < 65535;
    else
        ringing -= ringing > 0;
    left = std::min(left, ringing);
}

// --- what leaves ---

void HardwareMidiRuntime::finish(float* const* out, std::uint32_t channels, std::uint32_t frames,
                                 bool closing) SUPPLE_RT {
    if (closing) {
        close();
    } else {
        // Here too: after a failed block there was no collect().
        for (std::size_t i = 0; i < activeCount_;) {
            auto& state = routes_[slots_[i]];
            if (!state.ending && !enabled(state.key.port)) {
                end(state);
                routesDirty_ = true;
            }
            if (state.ending && release(state, state.gone))
                freeSlotAt(i);
            else
                ++i;
        }
        Scheduled next;
        for (std::int64_t at = 0; scheduled_.pop(frame_ + frames, at, next);)
            send(next, static_cast<std::uint32_t>(std::max<std::int64_t>(0, at - frame_)));
    }
    lead_.process(out, channels, frames);
    frame_ += frames;
}

void HardwareMidiRuntime::send(const Scheduled& scheduled, std::uint32_t frame) SUPPLE_RT {
    RouteState& state = routes_[scheduled.slot];
    if (!state.active || state.ending || state.generation != scheduled.generation) return;
    if (!scheduled.event.size) {
        if (!release(state, true, frame)) {
            state.gone = true;
            end(state);
            routesDirty_ = true;
        }
        return;
    }
    if (scheduled.back) {
        auto& port = controls_[static_cast<std::size_t>(state.key.port)];
        const auto c = static_cast<std::size_t>(scheduled.event.bytes[0] & 15);
        const auto k = static_cast<std::size_t>(Controllers::place(scheduled.event.bytes));
        const auto& [data1, data2] = port.at[c][k];
        const auto& bytes = scheduled.event.bytes;
        if (port.by[c][k] != state.key.id || (data1 == bytes[1] && data2 == bytes[2])) return;
        if (!device_->roomToWrite()) {
            port.owed[c] |= static_cast<std::uint16_t>(1u << k);
            controlsOwed_ = true;
            return;
        }
    }
    // The period's last places are for what ends notes.
    if (!endsNotes(scheduled.event) && !device_->roomToWrite()) {
        dropOutput(state.key.port);
        if (noteOn(scheduled.event)) lostOnset(scheduled);
        return;
    }
    auto event = scheduled.event;
    event.frame = frame;
    (void)write(state, event);
}

// Everything ends, whatever still waits.
void HardwareMidiRuntime::close() SUPPLE_RT {
    scheduled_.clear();
    Channels used{};
    for (std::size_t i = 0; i < activeCount_; ++i) {
        auto& state = routes_[slots_[i]];
        (void)release(state, false);
        used[static_cast<std::size_t>(state.key.port)] |= state.channels;
    }
    resetChannels(used);
    for (std::size_t p = 0; p < controls_.size(); ++p) {
        for (std::size_t c = 0; c < 16; ++c)
            for (std::size_t k = 0; k < Controllers::kCount; ++k)
                if (controls_[p].at[c][k] != Controllers::kRest[k] &&
                    !putBack(p, c, k, Controllers::kRest[k]))
                    dropOutput(static_cast<int>(p));
        controls_[p] = {};
    }
    controlsOwed_ = startOwes_ = false;
}

// Sustain off and all notes off.
void HardwareMidiRuntime::resetChannels(const Channels& channels) SUPPLE_RT {
    for (std::size_t p = 0; p < channels.size(); ++p)
        for (int channel = 0; channel < 16; ++channel)
            if (channels[p] & (1u << channel))
                for (const int controller : {64, 123}) {
                    auto event = message(0, 0xb0, channel, controller, 0);
                    event.port = static_cast<std::uint16_t>(p);
                    if (device_->write(event))
                        noteSent(event, 0);
                    else
                        dropOutput(static_cast<int>(p));
                }
}

// Ends the route's notes and sustain, and with `letsGo` puts back all that it has moved: to where
// another route has it, or to rest. False when the period has no room left: the reserve is for
// resetChannels(), which ends a whole port.
bool HardwareMidiRuntime::release(RouteState& state, bool letsGo, std::uint32_t at) SUPPLE_RT {
    for (std::size_t key = 0; key < kKeys && state.heldCount; ++key)
        while (state.held[key])
            if (!device_->roomToWrite() ||
                !write(state, message(at, 0x80, static_cast<int>(key / 128),
                                      static_cast<int>(key % 128), 0)))
                return false;
    constexpr std::size_t kSustain = 3;
    static_assert(Controllers::kRest[kSustain][0] == 64);
    auto& port = controls_[static_cast<std::size_t>(state.key.port)];
    for (std::size_t c = 0; c < port.at.size(); ++c) {
        if (!(state.channels & (1u << c))) continue;
        for (std::size_t k = 0; k < Controllers::kCount; ++k) {
            const bool mine = port.by[c][k] == state.key.id || state.values.away(c, k);
            if (k != kSustain && (!letsGo || !mine)) continue;
            const Held held = heldBeside(state, c, k);
            // Its sustain comes up even where nobody has it down.
            if (port.at[c][k] == held.value && (held.by || k != kSustain)) {
                port.by[c][k] = held.by;
                continue;
            }
            if (!device_->roomToWrite() || !write(state, controller(at, Controllers::status(c, k),
                                                                    held.value[0], held.value[1])))
                return false;
            port.by[c][k] = held.by;
        }
    }
    return true;
}

bool HardwareMidiRuntime::write(RouteState& state, MidiOutputEvent event) SUPPLE_RT {
    event.port = static_cast<std::uint16_t>(state.key.port);
    if (!device_->write(event)) {
        dropOutput(state.key.port);
        return false;
    }
    noteSent(event, state.key.id);
    if (event.bytes[0] < 0xf0)
        state.channels |= static_cast<std::uint16_t>(1u << (event.bytes[0] & 15));
    if (noteOn(event)) {
        auto& held = state.held[keyIndex(event)];
        if (held < 65535) {
            ++held;
            ++state.heldCount;
        }
    } else if (noteOff(event)) {
        auto& held = state.held[keyIndex(event)];
        if (held) {
            --held;
            --state.heldCount;
        }
    }
    return true;
}

// --- input ---

void HardwareMidiRuntime::hearInput(const MidiInputEvent& event) SUPPLE_RT {
    if (inputCount_ < inputBlock_.size())
        inputBlock_[inputCount_++] = event;
    else
        inputDrops_[event.port].fetch_add(1, std::memory_order_relaxed);
}

void HardwareMidiRuntime::letGoOfInput(std::size_t port, std::uint32_t frame,
                                       const HeldMidi& held) SUPPLE_RT {
    goneHeld_ = held;
    for (std::size_t i = 0; i < inputCount_; ++i)  // (Of keys that are down the times don't count.)
        goneHeld_.hear(inputBlock_[i], frame_ + inputBlock_[i].frame, 0);
    goneHeld_.letGo(port, [&](MidiInputEvent event) SUPPLE_RT {
        event.frame = frame;
        hearInput(event);
    });
}

std::span<const MidiInputEvent> HardwareMidiRuntime::input(std::span<const MidiInputEvent> raw,
                                                           const Plan* plan,
                                                           const HeldMidi& held) SUPPLE_RT {
    if (plan)
        for (std::size_t p = 0; p < outputs_.size(); ++p) {
            const auto& next = plan->midiOutputsSettings[p];
            routesDirty_ |=
                outputs_[p].enabled != next.enabled || outputs_[p].resetOnStop != next.resetOnStop;
            outputs_[p] = next;
        }
    inputCount_ = 0;
    std::array<std::int64_t, BackendMidi::kMaxPorts> delays{};
    for (std::size_t p = 0; plan && p < delays.size(); ++p) {
        const auto& port = plan->midiInputsSettings[p];
        delays[p] = time::samplesAt(port.offsetMs / 1000., plan->rate);
        const auto bit = 1u << p;
        if (!port.enabled && (inputsOff_ & bit) == 0) letGoOfInput(p, 0, held);
        inputsOff_ = port.enabled ? inputsOff_ & ~bit : inputsOff_ | bit;
    }
    // At its port's offset, but not before what came earlier: an offset that is made smaller
    // would let a key come up before it goes down.
    const auto wait = [&](const MidiInputEvent& e) SUPPLE_RT {
        auto& end = inputEnd_[e.port];
        end = std::max(end, frame_ + std::max<std::int64_t>(0, e.frame + delays[e.port]));
        return heard_.push(end, e);
    };
    for (const auto& e : raw) {
        if (e.port < delays.size() && (inputsOff_ >> e.port & 1) != 0) continue;
        if (e.port >= delays.size() || !validMidiInput(e) || !wait(e)) {
            if (e.port < delays.size()) inputDrops_[e.port].fetch_add(1, std::memory_order_relaxed);
        }
    }
    // A port that has lost its device: a message without bytes, behind its last one.
    for (auto gone = device_->inputsGone() & ~inputsOff_; gone != 0; gone &= gone - 1)
        (void)wait(
            {.frame = frames_ - 1, .port = static_cast<std::uint16_t>(std::countr_zero(gone))});
    MidiInputEvent event;
    for (std::int64_t at = 0; heard_.pop(frame_ + frames_, at, event);) {
        if ((inputsOff_ >> event.port & 1) != 0) continue;
        event.frame = static_cast<std::uint32_t>(std::max<std::int64_t>(0, at - frame_));
        if (event.size == 0)
            letGoOfInput(event.port, event.frame, held);
        else
            hearInput(event);
    }
    return {inputBlock_.data(), inputCount_};
}
}  // namespace supple::engine::detail
