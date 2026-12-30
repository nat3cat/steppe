// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The host modules the rack runtime implements itself
// (docs/specs/rack.md#host-modules): Out (audio to the host), In (audio from it), Notes (MIDI to
// poly pitch and gates), Transport (the timeline as clocks and phases) and Mod Out (control signals
// to the host's parameters, ADR-0096). The host binds each to its block's buffers or events before
// Schedule::process. Plugin modules are the engine's (they need its plugin hosting).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/base/rt.h"
#include "supple/rack/instance.h"

namespace supple::rack::host {

inline constexpr std::string_view kOut = "com.suppleaudio.rack.out";
inline constexpr std::string_view kIn = "com.suppleaudio.rack.in";
inline constexpr std::string_view kNotes = "com.suppleaudio.rack.notes";
inline constexpr std::string_view kNotesOut = "com.suppleaudio.rack.notes-out";
inline constexpr std::string_view kTransport = "com.suppleaudio.rack.transport";
inline constexpr std::string_view kModOut = "com.suppleaudio.rack.mod-out";
inline constexpr int kModOutInputs = 16;
inline constexpr std::string_view kAlign = "com.suppleaudio.rack.align";
inline constexpr int kAlignLanes = 4;
inline constexpr std::int64_t kMaxAlignDelay = 1048576;

// Their types, described (each made once).
std::shared_ptr<const ModuleType> outType();
std::shared_ptr<const ModuleType> inType();
std::shared_ptr<const ModuleType> notesType();
std::shared_ptr<const ModuleType> notesOutType();
std::shared_ptr<const ModuleType> transportType();
std::shared_ptr<const ModuleType> modOutType();
std::shared_ptr<const ModuleType> alignType();
// Their instances (main thread).
std::unique_ptr<Instance> make(std::shared_ptr<const ModuleType> type,
                               const Instance::Setup& setup);

// Out: its inputs (poly cables summed, R normalled to L) times its level,
// added into the host's stereo pair from the block's first frame.
class Out final : public HostModule {
  public:
    void bind(float* left, float* right) SUPPLE_RT {
        left_ = left;
        right_ = right;
    }
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    float* left_ = nullptr;
    float* right_ = nullptr;
};

// In: the host's stereo pair at its level.
class In final : public HostModule {
  public:
    void bind(const float* left, const float* right) SUPPLE_RT {
        left_ = left;
        right_ = right;
    }
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    const float* left_ = nullptr;
    const float* right_ = nullptr;
};

// A MIDI short message at a frame of the host's block.
struct MidiEvent {
    std::uint32_t frame = 0;
    std::uint8_t status = 0, data1 = 0, data2 = 0;
    bool live = false;         // from a device, not the timeline
    std::uint64_t source = 0;  // 0: timeline, 1: device, route id + 2: MIDI send
    int noteId = -1;           // addressed notes remain distinct at equal pitches
    // What a start in the middle sends: its place in that order, from 1; it
    // stands before the frame's own events.
    std::uint32_t chased = 0;
};

// Shared with rack.capture: hysteretic gates and MIDI quantization.
struct NoteGate {
    bool high = false;
    bool step(double value) SUPPLE_RT {
        const bool next = high ? !(value < 0.25) : value >= 0.5;
        const bool changed = next != high;
        high = next;
        return changed;
    }
};
int noteKey(double pitch) SUPPLE_RT;
int noteVelocity(double value, bool connected) SUPPLE_RT;

// Poly pitch/gate to MIDI. The host binds a preallocated event span and count
// for each block. While the transport stands, notes start only where the host
// says that someone plays (hear). endAll() ends held notes at the next
// processed frame (a locate or loop wrap). A held note's pressure is sent as
// its key's, one frame after the onset and then wherever it differs on the
// grid: never more than one event of a voice in a frame, which the host's
// buffers are sized for.
class NotesOut final : public HostModule {
  public:
    struct Event {
        MidiEvent midi;
        int voice = 0;
    };
    struct State {
        bool high = false;
        int key = 60, channel = 0, velocity = 96;
        int pressure = 0;
    };
    std::array<State, kChannels> held() const SUPPLE_RT;
    void bind(std::span<Event> events, std::size_t& count) SUPPLE_RT {
        events_ = events;
        count_ = &count;
        count = 0;
    }
    void endAll() SUPPLE_RT { endAll_ = true; }
    void hear(bool someonePlays) SUPPLE_RT { heard_ = someonePlays; }
    void prepare(Instance&) override;
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    struct Voice {
        NoteGate gate;
        int key = 60, channel = 0, velocity = 96;
        int pressure = kUntold;
    };
    static constexpr int kUntold = -1;  // the key may still have an earlier note's
    void send(std::uint32_t frame, int status, int channel, int key, int value,
              int voice) SUPPLE_RT;
    std::array<Voice, kChannels> voices_{};
    std::span<Event> events_;
    std::size_t* count_ = nullptr;
    bool endAll_ = false, heard_ = false;
};

// Notes: MIDI to poly pitch, gate, velocity and pressure. The host gives it
// each block's events in frame order; endAll() releases every note (a stop,
// a locate, a loop wrap).
class Notes final : public HostModule {
  public:
    void bind(std::span<const MidiEvent> events) SUPPLE_RT { events_ = events; }
    void endAll() SUPPLE_RT { endAll_ = true; }
    // The live input changed: a newer generation releases what live events
    // opened (voices, held keys, bend, mod wheel, pressure, sustain) and
    // leaves the timeline's notes playing. Older generations are ignored.
    void liveInput(std::uint64_t generation) SUPPLE_RT {
        if (generation > liveGeneration_) {
            liveGeneration_ = generation;
            endLive_ = true;
        }
    }
    void trackInput(std::uint64_t source) SUPPLE_RT {
        if (trackSource_ != source) {
            trackSource_ = source;
            endTrack_ = true;
        }
    }
    void endSource(std::uint64_t source) SUPPLE_RT;
    // The timeline was edited: its held notes that aren't among `notes`, by
    // their ids, end as by their note-offs. The others wait for theirs.
    void endOthers(std::span<const int> notes) SUPPLE_RT;
    // endSource() where the source goes on elsewhere at once while other notes
    // play on: a voice it leaves drops its gate for a frame, so that what
    // plays on it next, a new note or in the mono modes one that was held
    // under it, starts there.
    void cutSource(std::uint64_t source) SUPPLE_RT;
    // Whether a note of the source sounds, or waits under another in the mono modes.
    bool holds(std::uint64_t source) const SUPPLE_RT;
    void retainSource(std::uint64_t source, std::span<const int> notes) SUPPLE_RT;
    void retainRoutes(std::span<const std::uint64_t> routes) SUPPLE_RT;
    void prepare(Instance& instance) override;
    void restart(Instance& instance) SUPPLE_RT override;
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    struct Voice {
        int key = -1;
        bool held = false, sustained = false;
        std::uint64_t source = 0;
        int noteId = -1;
        double velocity = 0, pressure = 0;
        std::uint64_t age = 0;
        int gap = 0;        // frames the gate drops for a retrigger
        int trigger = 0;    // frames left of the retrigger output
        bool live = false;  // opened by a live event
    };
    void on(const Voice& note, int voices, int mode);
    void onMono(const Voice& note, int mode);
    int voiceFor(const Voice& note, int voices, int mode) const;
    void playStacked(int mode);
    bool unstack(int key, std::uint64_t source, std::optional<int> noteId);
    void off(int key, int mode, std::uint64_t source, int noteId);
    void endVoices();
    void release(Voice& v);
    void handle(const MidiEvent& e, int voices, int mode);
    void releaseLive(int mode);
    std::array<Voice, kChannels> voice_{};
    int monoChoice(int mode) const SUPPLE_RT;
    void prune(std::uint64_t source, std::span<const int> notes,
               std::span<const std::uint64_t> routes) SUPPLE_RT;
    std::array<Voice, 128> stack_{};  // mono modes: independently addressed held keys
    int stacked_ = 0;
    int lastMode_ = 0;
    std::uint64_t trackSource_ = 0;
    bool endTrack_ = false;
    std::span<const MidiEvent> events_;
    std::uint64_t clock_ = 0;
    int rotate_ = 0;
    double bend_ = 0, modwheel_ = 0, channelPressure_ = 0;
    bool sustain_ = false, endAll_ = false, endLive_ = false;
    // Which source set each controller last: live ones reset on endLive_.
    bool bendLive_ = false, modwheelLive_ = false, pressureLive_ = false, sustainLive_ = false;
    std::uint64_t liveGeneration_ = 0;
    int triggerFrames_ = 48;
};

// Mod Out: each input's first channel, clamped to -1..1, taken at each
// point of the rack's grid and held until the next, and at the first frame
// of a run wherever that lies on the grid. The host binds, per
// block, a buffer per input it routes (null: unrouted) and reads each
// frame's held value; a host that cannot run the module this block keeps
// what `held()` last gave.
class ModOut final : public HostModule {
  public:
    using Buffers = std::array<double*, kModOutInputs>;
    void bind(const Buffers& values) SUPPLE_RT { values_ = values; }
    double held(int input) const SUPPLE_RT { return held_[static_cast<std::size_t>(input)]; }
    // The song reaches `input` this many frames after a restart.
    void await(int input, std::int64_t frames) SUPPLE_RT {
        waits_[static_cast<std::size_t>(input)] = std::max<std::int64_t>(frames, 0);
    }
    void restart(Instance& instance) SUPPLE_RT override;
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    Buffers values_{};
    std::array<double, kModOutInputs> held_{};
    std::array<std::int64_t, kModOutInputs> waits_{};  // until a run's first value (< 0: it came)
};

// Align: four independent paired lanes (in_1..4 -> out_1..4). The host
// sets each lane's delay to match the slowest forward-connected upstream
// arrival; lanes pass audio or control signals (1..16 channels) verbatim.
class Align final : public HostModule {
  public:
    struct Lane {
        std::int64_t delay = 0;
        std::size_t write = 0;
        std::size_t priming = 0;
        int gridWidth = 0;
        std::vector<double> samples;  // one frame of up to kChannels per slot
        std::vector<std::uint8_t> widths;
        // Where a new delay takes it to another place, the step from what it played `last` goes off
        // over `glideFrames`: from the next frame on, and again from where the line has filled.
        std::array<double, kChannels> last{}, step{};
        int glideFrames = 0, gliding = 0;
        bool breaks = false;

        void init(std::int64_t d) {
            delay = std::clamp<std::int64_t>(d, 0, kMaxAlignDelay);
            samples.resize(static_cast<std::size_t>(delay) * kChannels);
            widths.resize(static_cast<std::size_t>(delay));
            clear();
        }
        void clear() SUPPLE_RT {
            // A seek invalidates all slots without touching a potentially long line.
            write = 0;
            priming = static_cast<std::size_t>(delay);
            gridWidth = 0;
            last = step = {};
            glideFrames = gliding = 0;
            breaks = false;
        }
        // Goes on for `from`: with its line, or from what it played last over `frames` frames.
        void carry(Lane& from, int frames) SUPPLE_RT {
            if (delay == from.delay) {
                std::swap(*this, from);
                return;
            }
            last = from.last;
            glideFrames = frames;
            breaks = true;
        }
        // One frame of `width` channels on its way there.
        void glide(script::Output& out, int width, int frame) SUPPLE_RT;
        // After a call, where nothing glides.
        void played(const script::Output& out, int width, int frames) SUPPLE_RT;
    };
    struct State {
        std::array<Lane, kAlignLanes> lanes{};
        void init(const std::array<std::int64_t, kAlignLanes>& delays) {
            for (int k = 0; k < kAlignLanes; ++k)
                lanes[static_cast<std::size_t>(k)].init(delays[static_cast<std::size_t>(k)]);
        }
        void clear() SUPPLE_RT {
            for (Lane& lane : lanes) lane.clear();
        }
    };

    // Standalone configuration (without a host Plan). Main thread.
    void configure(const std::array<std::int64_t, kAlignLanes>& delays) { owned_.init(delays); }
    // Plan-owned delay buffers bound for the duration of a block. Audio thread.
    void bind(State* state) SUPPLE_RT { state_ = state ? state : &owned_; }
    void unbind() SUPPLE_RT { state_ = &owned_; }
    void restart(Instance& instance) SUPPLE_RT override;
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    State owned_;
    State* state_ = &owned_;
};

// Transport: the timeline as gates, clocks and phases.
class Transport final : public HostModule {
  public:
    void prepare(Instance& instance) override;
    void restart(Instance& instance) SUPPLE_RT override;
    void rewind() SUPPLE_RT override;
    void process(const HostContext& ctx) SUPPLE_RT override;

  private:
    double expected_ = 0;  // the song position the next block should start at
    bool wasPlaying_ = false;
    double lastTicks_ = -1;
    // The song positions the current bar and beat began at.
    static constexpr double kNoneYet = -std::numeric_limits<double>::infinity();
    double barAt_ = kNoneYet, beatAt_ = kNoneYet;
    int reset_ = 0, bar_ = 0, beat_ = 0, clock_ = 0;
    bool low_ = false;  // for a frame: rewind() ended a trigger, and the next one rises after it
    int triggerFrames_ = 48;
};

}  // namespace supple::rack::host
