// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI sent to devices from tracks and racks, and each port's settings applied to what comes in
// and goes out (ADR-0068).
#pragma once
#include "midi/resting_controllers.h"
#include "playback/plan.h"
#include "playback/timed_queue.h"
#include "realtime/audio_lead.h"
#include "recording/held_midi.h"
#include "supple/engine/backend_midi.h"
namespace supple::engine::detail {

inline constexpr std::size_t kHardwareMidiRoutes = 256, kHardwareMidiQueue = 65536;

// A route of the plan to a device's MIDI input.
struct HardwareRoute {
    Id id, sourceId, noteOutId;
    std::size_t source = 0;
    std::string device;
    model::Tap tap = model::Tap::PostFader;
    int rackNotes = -1, fromChannel = 0, toChannel = 0, port = -1;
    bool mute = false;
    std::int64_t delay = 0;
    Automation muteCurve, sourceMute;
    VcaControls vcas;
};
// Before the plan is published: finds the routes' ports, where one to a name that several share
// becomes a route to each, applies the ports' settings and works out
// each route's delay and the lead they all need.
Status prepareHardwareMidi(Plan& plan, const model::Session& session, const Backend& backend,
                           const MidiPortPreferences& inputs, const MidiPortPreferences& outputs);
// The lead (frames) the plan needs, or would need with output `port`'s offset at `offsetMs` (a port
// of 16 or more: the plan's offsets).
std::int64_t hardwareMidiLead(const Plan& plan, std::size_t port = BackendMidi::kMaxPorts,
                              double offsetMs = 0);

class HardwareMidiRuntime {
  public:
    HardwareMidiRuntime();

    // --- control thread: the audio's lead (AudioLead) ---
    void prepare(double rate, std::uint32_t channels) { lead_.prepare(rate, channels); }
    void ensureHistory() { lead_.allocate(); }
    bool releaseHistory(bool stopped = false) { return lead_.free(stopped); }
    std::size_t historySamples() const { return lead_.samples(); }

    // --- any thread ---
    std::uint32_t lead() const { return lead_.frames(); }
    // Messages one port lost here, that is, not in the backend.
    std::uint64_t dropped(bool output, std::size_t port) const;

    // --- audio thread: a callback is begin(), input(), collect() for each piece of it, finish()
    // ---
    void begin(BackendMidi& device, std::uint32_t frames) SUPPLE_RT;
    // The callback's input with each port's offset and switch applied, `raw` being the device's.
    // `held`: what was down before it. A port that is switched off or loses its device lets go
    // of that here, for the notes that sound as for a recording.
    std::span<const MidiInputEvent> input(std::span<const MidiInputEvent> raw, const Plan* plan,
                                          const HeldMidi& held) SUPPLE_RT;
    // What the plan's routes heard in `frames` from `pos`, `offset` into the callback.
    void collect(Plan& plan, std::int64_t pos, std::uint32_t frames, std::uint32_t offset,
                 bool playing, std::uint64_t epoch) SUPPLE_RT;
    // Sends what is due and delays the audio. `closing`: the last callback, which ends every note.
    void finish(float* const* out, std::uint32_t channels, std::uint32_t frames,
                bool closing) SUPPLE_RT;

  private:
    void letGoOfInput(std::size_t port, std::uint32_t frame, const HeldMidi& held) SUPPLE_RT;
    void hearInput(const MidiInputEvent& event) SUPPLE_RT;

    static constexpr std::size_t kKeys = 16 * 128;  // channel, then key
    // What makes a route the same one in another plan: its notes go on.
    struct RouteKey {
        std::uint32_t id = 0;
        Id sourceId, noteOutId;
        int port = -1, from = 0, to = 0;
        std::int64_t delay = 0;
        model::Tap tap = model::Tap::PostFader;
        bool operator==(const RouteKey&) const = default;
    };
    // A route that plays, or still has to end what it played.
    struct RouteState {
        RouteKey key;
        std::uint32_t generation = 0;  // what waits for the route goes with an older one
        bool active = false, ending = false;
        bool reset = true;  // its port's resetOnStop
        bool started = false, muted = false;
        // Where what it taps leaves the controllers that go back to rest, muted or not. One that is
        // `gone` lets go of those that it has moved.
        RestingValues values;
        bool gone = false;
        // Notes on the port that this route has not ended yet, and the channels it used.
        std::array<std::uint16_t, kKeys> held{};
        std::uint32_t heldCount = 0;
        std::uint16_t channels = 0;
        // Notes that sound in what it taps, muted or not, and how many of them the timeline plays.
        std::array<std::uint16_t, kKeys> sounding{}, soundingTimeline{};
        std::array<std::uint8_t, kKeys> velocity{}, pressure{};
        // The timeline's notes that the port holds once what waits has left, and those of them that
        // the last stop or seek left there: a start inside one goes on with it, and any other start
        // ends it.
        std::array<std::uint16_t, kKeys> ringing{}, left{};
        bool settled = true;  // the song has started since then
    };
    using Controllers = RestingControllers;
    using ControllerValues =
        std::array<std::array<Controllers::Value, Controllers::kCount>, 16>;  // by channel
    // What a port's device was last sent of the controllers that go back to rest.
    struct PortControls {
        PortControls() {
            for (auto& channel : at) channel = Controllers::kRest;
        }
        ControllerValues at;
        // The route that moved it there or has it there; 0: none, it was put back.
        std::array<std::array<std::uint32_t, Controllers::kCount>, 16> by{};
        Controllers::Marks owed{};  // to be put back as soon as the period has room
    };
    // Where those who are heard through a port's routes have them.
    struct PortPlayers {
        ControllerValues at;
        std::uint16_t channels = 0;  // that someone plays on, a bit each
    };
    // Where a route has a controller away from rest; `by` 0: at rest, none has.
    struct Held {
        Controllers::Value value{};
        std::uint32_t by = 0;
    };
    struct ActiveRoute {
        std::uint16_t planIndex = 0, slot = 0;
    };
    struct Scheduled {
        MidiOutputEvent event;  // no bytes: the route is muted from here
        std::uint32_t generation = 0;
        std::uint16_t slot = 0;
        bool timeline = false;  // the song's: a stop or a seek takes it back
        bool back = false;      // puts a controller back, unless another route has moved it since
    };
    using Channels = std::array<std::uint16_t, BackendMidi::kMaxPorts>;  // a bit each, by port

    static RouteKey keyOf(const HardwareRoute& route) SUPPLE_RT;
    bool enabled(int port) const SUPPLE_RT;
    void dropOutput(int port) SUPPLE_RT;

    void adopt(Plan& plan, std::uint64_t epoch, bool playing) SUPPLE_RT;
    void endRoutesNotIn(const Plan& plan) SUPPLE_RT;
    bool endRoutes(bool boundary) SUPPLE_RT;
    bool placeRoutes(const Plan& plan, bool boundary) SUPPLE_RT;
    static bool staysIn(const Plan& plan, const RouteKey& key) SUPPLE_RT;
    void end(RouteState& state) SUPPLE_RT;
    void freeSlotAt(std::size_t index) SUPPLE_RT;
    void resetChannels(const Channels& channels) SUPPLE_RT;

    void oweControllers(const Plan& plan, bool boundary) SUPPLE_RT;
    void oweAtStart(const Plan& plan) SUPPLE_RT;
    void putControllersBack(const Plan& plan) SUPPLE_RT;
    bool putBack(std::size_t port, std::size_t channel, std::size_t k, Controllers::Value value,
                 std::uint32_t by = 0) SUPPLE_RT;
    const PortPlayers& playersOf(const Plan& plan, std::size_t port) SUPPLE_RT;
    bool yields(const Plan& plan, const RouteState& state, const MidiOutputEvent& event) SUPPLE_RT;
    Held heldBeside(const RouteState& state, std::size_t channel, std::size_t k) const SUPPLE_RT;
    void noteSent(const MidiOutputEvent& event, std::uint32_t route) SUPPLE_RT;

    void collectRoute(Plan& plan, HardwareRoute& route, std::size_t slot, std::int64_t pos,
                      std::uint32_t frames, std::uint32_t offset, bool playing) SUPPLE_RT;
    void tellHeld(const Plan& plan, std::size_t slot, const HardwareRoute& route,
                  const StreamPast& past, std::uint32_t frame, std::uint32_t offset) SUPPLE_RT;
    void startSounding(RouteState& state, const HardwareRoute& route, const Node& source,
                       bool playing) SUPPLE_RT;
    void takeBack() SUPPLE_RT;
    void endStrayNotes(std::size_t slot, const HardwareRoute& route,
                       std::span<const host::Event> stream, std::span<const std::uint8_t> origins,
                       std::uint32_t offset) SUPPLE_RT;
    void lostOnset(const Scheduled& scheduled) SUPPLE_RT;
    void keepRinging(RouteState& state) SUPPLE_RT;
    void sound(RouteState& state, const MidiOutputEvent& event, bool timeline) SUPPLE_RT;
    void schedule(std::size_t slot, const MidiOutputEvent& event, std::int64_t delay,
                  std::uint32_t offset, bool timeline = false, bool back = false) SUPPLE_RT;

    void send(const Scheduled& scheduled, std::uint32_t frame) SUPPLE_RT;
    bool release(RouteState& state, bool letsGo, std::uint32_t at = 0) SUPPLE_RT;
    bool write(RouteState& state, MidiOutputEvent event) SUPPLE_RT;
    void close() SUPPLE_RT;

    BackendMidi* device_ = nullptr;
    std::uint32_t frames_ = 0;
    std::int64_t frame_ = 0;  // the callback's first, since the start
    AudioLead lead_;

    std::array<RouteState, kHardwareMidiRoutes> routes_{};
    // Every slot of routes_: the active ones first, activeCount_ of them.
    std::array<std::uint16_t, kHardwareMidiRoutes> slots_{};
    std::size_t activeCount_ = 0;
    std::array<ActiveRoute, kHardwareMidiRoutes> placed_{};  // the plan's routes that play
    std::size_t placedCount_ = 0;
    bool routesDirty_ = true;  // place them again
    std::array<PortControls, BackendMidi::kMaxPorts> controls_{};
    bool controlsOwed_ = false, startOwes_ = false;  // startOwes_: until the song plays again
    std::array<PortPlayers, BackendMidi::kMaxPorts> players_{};
    bool playersKnown_ = false;  // players_ is this block's
    // The newest plan's, ahead of the plan that plays: a port switched off is silent at once.
    std::array<MidiPortSettings, BackendMidi::kMaxPorts> outputs_{};
    TimedQueue<Scheduled, kHardwareMidiQueue> scheduled_;

    // Identity only: a block that failed may outlive its plan.
    const Plan* plan_ = nullptr;
    std::uint64_t planGeneration_ = 0, epoch_ = 0;
    bool playing_ = false;

    TimedQueue<MidiInputEvent, kHardwareMidiQueue> heard_;
    std::array<MidiInputEvent, kMaxMidiInputEvents> inputBlock_{};
    std::size_t inputCount_ = 0;   // of inputBlock_
    std::uint32_t inputsOff_ = 0;  // the ports switched off, a bit each
    std::array<std::int64_t, BackendMidi::kMaxPorts> inputEnd_{};  // of what waits in heard_
    HeldMidi goneHeld_;  // while letGoOfInput works it out

    std::array<std::atomic<std::uint64_t>, BackendMidi::kMaxPorts> outputDrops_{}, inputDrops_{};
};

}  // namespace supple::engine::detail
