// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the compiled render plan shared by the offline renderer and the
// real-time engine (engine.md §1–2). Not a public interface.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "buffer_pool.h"
#include "chunk_ring.h"
#include "mix_slots.h"
#include "plan_automation.h"
#include "plan_clips.h"
#include "plan_notes.h"
#include "plan_signal.h"
#include "plan_stage.h"
#include "playrate_timeline.h"
#include "recording.h"
#include "strip.h"
#include "supple/engine/offline.h"
#include "supple/engine/realtime.h"
#include "supple/time/timeline.h"
#include "workers.h"

namespace supple::rack {
class Instance;
}

namespace supple::engine::detail {
struct HardwareRoute;

using model::Id;
using model::Kind;
using model::Session;

struct RackNode;  // rack_runtime.h (ADR-0062)

struct Edge {
    std::size_t from = 0;     // node index
    std::size_t to = 0;       // node index of the destination
    Id fromId{};              // the source node's id (indexForCarry)
    std::optional<Id> route;  // empty for parent sends
    // A key route (ADR-0018): the destination chain stage whose sidechain
    // input this feeds (-1: the node's input sum).
    int stage = -1;
    model::Tap tap = model::Tap::PostFader;
    double volumeDb = 0.0, pan = 0.0;
    double staticGain = 1;
    // The source strip's pan (ADR-0066): a following send uses its mode,
    // positions and law, a positioned one pan mode with that law.
    PanSettings source;
    PanCache panCache;
    PanSettings panSettings(double position, std::int64_t at) SUPPLE_RT {
        if (followPan) {
            PanSettings s = source;
            s.pan = position;
            if (stripWidth.active() && !holdStripWidth) s.width = stripWidth.at(at);
            if (stripPanLeft.active() && !holdStripPanLeft) s.left = stripPanLeft.at(at);
            if (stripPanRight.active() && !holdStripPanRight) s.right = stripPanRight.at(at);
            if (stripPanBoost.active() && !holdStripPanBoost)
                s.law.boost = stripPanBoost.at(at) >= .5;
            return s;
        }
        auto law = source.law;
        if (stripPanBoost.active() && !holdStripPanBoost) law.boost = stripPanBoost.at(at) >= .5;
        return {model::PanMode::Pan, position, 100, -100, 100, law};
    }
    bool mono = false, invert = false;
    // The route's channel map (session-model §1.8) as a matrix: destination
    // channel × source channel. Off: identity.
    bool mapped = false;
    float map[2][2] = {{1.0f, 0.0f}, {0.0f, 1.0f}};
    void applyMap(float& l, float& r) const SUPPLE_RT {
        if (!mapped) return;
        const float a = l, b = r;
        l = map[0][0] * a + map[0][1] * b;
        r = map[1][0] * a + map[1][1] * b;
    }
    Automation autoVolume, autoPan, autoMute;  // route envelopes (dB, %, 0/1)
    VcaControls vcas;
    Automation stripWidth, stripPanLeft, stripPanRight, stripPanBoost;
    Automation stripVolume, stripPan, stripMute;  // private copies: source-owned
    bool encode = false, followPan = true, muted = false;
    // A write pass holds the route's or its source strip's level or pan at
    // the static value instead of the compiled curve (ADR-0061).
    bool holdVolume = false, holdPan = false, holdStripVolume = false, holdStripPan = false;
    bool volumeCurve() const SUPPLE_RT { return autoVolume.active() && !holdVolume; }
    bool panCurve() const SUPPLE_RT { return autoPan.active() && !holdPan; }
    bool stripVolumeCurve() const SUPPLE_RT { return stripVolume.active() && !holdStripVolume; }
    bool stripPanCurve() const SUPPLE_RT { return stripPan.active() && !holdStripPan; }
    bool holdStripWidth = false, holdStripPanLeft = false, holdStripPanRight = false,
         holdStripPanBoost = false;
    bool extraPanCurve() const SUPPLE_RT {
        return (stripPanBoost.active() && !holdStripPanBoost) ||
               (followPan && ((stripWidth.active() && !holdStripWidth) ||
                              (stripPanLeft.active() && !holdStripPanLeft) ||
                              (stripPanRight.active() && !holdStripPanRight)));
    }
    ConsoleEncode encoder;
    FaderControl fader;
    Stereo encoded;
    Delay delay;
    bool preserveDelayOnLocate = false;
    // Channel pairs that touch a strip's auxiliary channels (ADR-0020, 0-based
    // channels: 0/1 the main pair): linear, at the route's level, mute and
    // polarity (its envelopes act on the main pair). A source's auxiliary
    // channel is read after its chain; a main channel at the route's tap
    // (post fader: before the encode, at the strip's level). `auxOnly`: the
    // route maps nothing between main pairs.
    struct AuxLink {
        int from = 0, to = 0;
        MonoDelay delay;
        bool preserveDelayOnLocate = false;
    };
    std::vector<AuxLink> auxLinks;
    bool auxOnly = false;
    std::vector<float> auxTmp;
    // Racks (ADR-0062): a send into the target rack's In module `rackIn`
    // (linear: its encoder runs without a console curve), or the source rack's Out
    // module `rackOut` into a channel (its record input). -1: neither.
    int rackIn = -1, rackOut = -1;
    std::int64_t rackLatency = 0, rackPadding = 0;
    // A rack send (ADR-0075): `rackOut` into a buss or master. Its level and
    // mute run at the rack node into `encoded` (linear, never console encoded), and
    // it joins the destination after the decode. It follows the mute and solo
    // of the rack's home channel (`rackHome`, a node index): `homeMute` from
    // its mix slot, `stripMute` its mute curve, `vcas` its VCAs' mutes.
    bool rackSend = false, homeMute = false, homeSilenced = false;
    int rackHome = -1;
    // Its level's modulation (ADR-0096, M-i): an index into its source
    // node's `mixMods`, the node that applies the level; -1: none.
    int modVolume = -1;
    // A MIDI send (ADR-0067): from a channel's MIDI stream or a Note Out
    // (`rackNotes`), to a channel or a Notes module (`midiNotes`). Queues and
    // voices belong to the destination, and stay on its executor; delay
    // matches the solved PDC. A voice per source voice slot (a Note Out: per
    // channel); a track destination takes its voices as inputs from
    // `midiSourceBase` (Node::midiInput).
    bool midi = false;
    int rackNotes = -1, midiNotes = -1, midiFrom = 0, midiTo = 0, midiSourceBase = 0;
    struct MidiPending {
        std::int64_t sample = 0;
        host::Event event;
        int voice = -1;
    };
    struct MidiVoice {
        bool high = false, delivered = false;
        int channel = 0, key = 60, velocity = 96;
        int address = -1;  // per delivered note: Notes and recording tell equal pitches apart
    };
    std::vector<MidiPending> midiQueue;
    std::size_t midiHead = 0, midiCount = 0;
    std::vector<MidiVoice> midiVoices;
    std::vector<int> midiAddresses;  // adoption: the delivered ones, for a Notes destination
    bool midiReconcile = false;
    std::uint32_t midiNextVoice = 0;
    std::uint64_t midiEpoch = 0;
    bool midiStarted = false, midiRelease = false, midiMuted = false;
    // A frontier edge (anticipative source, live target): its source's tap
    // arrives through a ring, and the callback copies it here for the target.
    bool frontier = false;
    std::size_t ring = 0;  // index into Plan::frontierRings
    Stereo frontierBuf;
};

struct Node {
    // Note Out events actually delivered this block, also without an instrument.
    // Capacity is fixed in prepareRackMidi; only this node's executor writes it.
    std::vector<RoutedMidiEvent> routedMidi;
    // Track MIDI (ADR-0067) is independent of the audio/instrument stage.
    // `midiStage` collects this block's inputs: item notes (compiled ids
    // below midiLiveBase), live keys (midiLiveBase + channel * 128 + key) and
    // routed voices (from midiRoutedBase, a range per incoming send). Held
    // notes take slots of a pool sized by how many can sound at once
    // (prepareRackMidi), so budgets and adoption scale with held voices, not
    // with the notes in the timeline. The streams a send taps carry slot ids;
    // post-FX is the chain's MIDI bus after the chain (ADR-0068).
    Stage midiStage;
    std::vector<host::Event> midiPreFx, midiPostFx, midiSortScratch;
    std::vector<std::uint8_t> midiPreTimeline, midiPostTimeline;  // parallel event origins
    std::vector<std::int32_t> midiInstrument;  // parallel to midiPreFx: the note target's id
    std::vector<std::uint8_t> midiChain;       // parallel to midiPreFx: the chain hears it
    // The chain's MIDI bus (ADR-0068): this block's events between stages,
    // the note-output stages in chain order, the bus ids (pre-FX slots, then
    // kBusVoices per note-output stage), and the post-FX held state.
    std::vector<BusEvent> midiBus, midiBusNext, midiBusGen;
    std::vector<int> midiBusStages;
    // Off (chain_midi: instrument): only the note target hears the track's
    // MIDI, no stage is on the bus, and post-FX equals pre-FX.
    bool midiBusOn = true;
    std::int32_t midiBusVoices = 0;
    std::vector<PostVoice> midiPostHeld, midiPostBefore;
    std::vector<std::pair<std::int32_t, std::int32_t>> midiBusRemap;  // adoption: old -> new id
    std::int32_t midiOldPool = 0;                      // adoption: the old plan's pre-FX pool
    std::size_t midiPostRate = 0, midiPostWindow = 0;  // midiEventRate/Window, post-FX
    MidiOrder midiOrder;
    std::vector<MidiSlot> midiHeld, midiBefore;  // the pool; its state at the block's start
    std::vector<std::int32_t> midiFree;          // free slots, a stack
    std::vector<std::int32_t> midiInput;         // input -> slot (-1: none)
    std::vector<MidiRoutedInput> midiRouted;     // routed input -> its delivered note
    std::vector<std::pair<std::int32_t, std::int32_t>> midiRemap;  // adoption: old -> new slot
    std::int32_t midiLiveBase = 0, midiRoutedBase = 0;
    std::vector<bool> midiTakeSources;
    std::uint64_t midiEpoch = 1;
    std::uint64_t midiDropped = 0;  // notes or events past a prepared capacity
    // Bounds on its MIDI stream for the sends that read it: events at one
    // frame, and events in any `block` consecutive frames (not block-aligned).
    std::size_t midiEventRate = 0, midiWindow = 0;
    bool midiReleaseTimeline = false, midiSends = false, hardwareMidiSource = false;

    Id id;  // a track's, or a rack's (rk_*)
    // `in` by the source node's id, ties in `in` order (indexForCarry): an
    // adoption's candidates for an in-edge's predecessor (inEdgesFrom).
    std::vector<std::uint32_t> inBySource;
    // A rack (ADR-0062): its runtime, its Out modules' audio this block and
    // the sends its In modules take. No chain, fader or console stage.
    std::shared_ptr<RackNode> rack;
    std::vector<Stereo> rackOuts, rackIns;
    std::vector<Stage> rackStages;  // its plugin modules' plug-ins
    std::optional<model::TrackFreeze> freeze;
    std::shared_ptr<const audio::AudioData> frozenAudio;
    // Auxiliary channels 3.. (ADR-0020): summed from routes, read and written
    // by plug-in pins, read by routes after the chain; never faded, panned or
    // sent to the parent.
    int auxCount = 0;
    std::vector<std::vector<float>> aux;
    float* channel(int c) SUPPLE_RT {
        return c == 0   ? sum.l.data()
               : c == 1 ? sum.r.data()
                        : aux[static_cast<std::size_t>(c - 2)].data();
    }
    std::vector<std::size_t> in;     // incoming edges, in summation order
    std::vector<std::size_t> out;    // source-owned send encoders
    std::vector<std::size_t> modIn;  // incoming modulation edges (Plan::modEdges)
    // Mixer targets of modulation routes (ADR-0096, M-i), bound by prepare:
    // the node's volume, pan and width (indices into `mixMods`, -1: none),
    // and its sends' levels (Edge::modVolume).
    struct MixMod {
        std::vector<std::uint32_t> routes;  // Plan::modEdges indices, summed
        Id object{};                        // the track or route
        std::string param;                  // volume, pan, width
        // The sum at the current grid interval's start and end: a route
        // delivers each value one interval early (`before` less 32), so the
        // end is known when the interval plays.
        double prev = 0, next = 0;
        bool preserveOnLocate = false;  // a swap just carried it
        std::vector<double> offsets;    // this block's, per frame
        int telemetry = -1;             // its Plan::modOffsets slot
    };
    std::vector<MixMod> mixMods;
    int modVolume = -1, modPan = -1, modWidth = -1;
    double modOffset(int mod, std::uint32_t i) const SUPPLE_RT {
        return mod < 0 ? 0.0 : mixMods[static_cast<std::size_t>(mod)].offsets[i];
    }
    std::vector<Stage> chain;
    // Input FX (a channel's input_chain): they process its record input, which
    // is then monitored and recorded, whenever the track is armed with an
    // audio input, including a rack Out. Live (recording reads it in the callback) and
    // outside compensation; `inputBuf` holds this block's processed input.
    std::vector<Stage> inputChain;
    std::vector<int> recordInputs;  // device channels, 0-based (one = mono to both)
    bool recordRack = false;        // an armed channel's rack Out input
    std::int64_t inputLatency = 0;
    Stereo inputBuf;
    std::int64_t latIn = 0, latChain = 0;  // forward arrival (diagnostic), compensated chain
    // Timeline at this node input is processing position - timelineShift.
    // For paths to main: downstream latency = Plan::outputLatency - timelineShift.
    std::int64_t timelineShift = 0;
    Stereo sum, preFx, preFader, post, postKey;
    std::vector<TimedEvent> events;
    std::size_t nextEvent = 0;
    bool rateEventFresh = true;
    // Notes delivered and not yet ended, per MIDI channel and key; a loop
    // wrap ends them (note-offs at the start of the next block).
    std::array<std::uint8_t, 16 * 128> held{};
    bool releaseHeld = false;
    bool releaseLive = false;  // the device's notes end (its input is no longer heard)
    std::vector<Clip> clips;
    std::vector<TakeChain> takeChains;
    // The clip launcher (ADR-0097): the channel's clips, what it plays, and
    // this block's arrangement gain (null: 1 throughout) with its buffers.
    std::vector<ClipPlayer> players;
    // Audio players this plan keeps only to fade out: the previous plan's
    // whose clip this one lacks (a removal, or a freeze), without their take
    // chain (addRetiring; never launched, listed or fed).
    std::vector<ClipPlayer> retiring;
    LaunchState launch;
    // Clip chains (ADR-0097, amended 2026-11-20): the most latency among its
    // clips' chains. A launch reaches the node that much early as well
    // (`launchNext`, until it applies), so their input takes the new clip.
    std::int64_t launchLead = 0;
    LaunchAction launchNext;
    bool launchNextValid = false;
    // A modulated clip chain (ADR-0096 M5, round 188 G1): a route edge into a
    // stage of one of its clip chains, enabled or not, decided at compile. A
    // launch then reaches the node kAutomationStep frames before its lead as
    // well (`launchEntry`, preenter): the incoming clip's chain is entered
    // there and runs on silence until its input switches (launchNext), so
    // its first grid point falls before the onset at any block size.
    bool modClipChain = false;
    LaunchAction launchEntry;
    bool launchEntryValid = false;
    // A launch applied at this block's start (applyLaunch): on a playrate
    // plan its first frame takes the clip's notes from the anchor on, which
    // may lie behind the previous frame's song position (S3).
    bool launchFresh = false;
    // carryLaunch returned it to the arrangement at this adoption (its clip
    // lost): the adopting executor acks it once and clears it.
    bool launchReturned = false;
    // Callback-only, written when the callback skips this plan (an old-epoch
    // rate handoff): the node is live here or in a handoff skipped before
    // it since the callback's last adoption, so its class move was acked at
    // that skip (Engine::ackSkipped, round 180 F1).
    bool skipLive = false;
    std::int64_t launchFadeFrames = 0;
    const float* arrangementGain = nullptr;
    std::vector<float> arrangementGains;
    Stereo launchBuf;
    // On the playrate path (S3): the playing player's reader, the one for
    // what fades out (a player, or a retiring one), and on a pitch-keeping
    // plan the one warming up for the next launch (S3 step D). A switch
    // rotates them, so a converter's history stays with its reading.
    std::array<PlayerReader, 3> launchReaders;
    std::unique_ptr<LaunchSpare> launchSpare;
    // A pitch-keeping plan's warm-up (S3 step D): a launch of an audio clip
    // reaches the node `launchWarm` frames before it applies (prewarm), and
    // its converter warms up meanwhile. `launchWarmAt`: the stream frame of
    // its switch (the slot's target, the replay's running frame), without
    // the node's shift, so a plan that moves the shift during the warm-up
    // keeps it (review round 157 F1).
    std::int64_t launchWarm = 0, launchWarmAt = 0;
    // The device frame of the last switch, set by the first block after it
    // (applyLaunch marks it pending): a cold reading starts from its quantum
    // and takes its loop cycle, as a warm-up does (S3 step D).
    std::int64_t launchSwitchAt = INT64_MIN;
    // Its song phase on a playrate plan (absolute), taken in that block
    // while the timeline still holds the frame: its ring keeps seconds, not
    // a clip's whole play. NaN: none (a plan without a playrate). Its loop
    // cycle, as the loop is now (switchCycle), is what a cold reading keeps,
    // and one handed on from a tape reader (S3 step D4, round 152 F2).
    double launchSwitchPhase = std::numeric_limits<double>::quiet_NaN();
    bool launchSwitchPending = false;
    LaunchAction launchWarmNext;
    bool launchWarmValid = false;
    // What the launches applied here did, oldest first, until a new epoch
    // takes back those its listener did not hear (LaunchUndo); a full ring
    // drops its oldest, whose key is kept in `launchUndoLostKey` (a take-back
    // past it is not exact: warned, Engine::launchUndoLost_).
    // The switch frames (LaunchUndo::key) of the launches launchNext and
    // launchWarmNext hold, so a take-back drops an early half whose switch
    // was heard.
    std::int64_t launchNextKey = INT64_MIN, launchWarmKey = INT64_MIN;
    std::int64_t launchEntryKey = INT64_MIN;  // the entry's (preenter, M5 G1)
    std::array<LaunchUndo, kLaunchUndos> launchUndos;
    std::size_t launchUndoCount = 0;
    std::int64_t launchUndoLostKey = INT64_MIN;
    std::uint64_t launchUndoLostEpoch = UINT64_MAX;
    // MIDI sizing (prepareRackMidi): the most clip notes sounding at once and
    // the most clip events in a block-long window, over the players.
    std::size_t clipVoices = 0, clipWindow = 0;
    // Masters (ADR-0057): their own items play after the plain gain/pan stage,
    // into `items`, and join `post` there (ramped by the master's mute only);
    // `mix` keeps the output before them, what a master's recording takes.
    // `itemShift`: the timeline shift where the items play (the input's on
    // channels, the input's plus the chain's on masters).
    bool postItems = false;
    std::int64_t itemShift = 0;
    Stereo items, mix;
    // While it records (ADR-0057), a master's items are silent from
    // `silentFrom` to `silentTo` (plan samples of the timeline: the punch
    // range); silent everywhere, they are left out of the plan instead.
    std::int64_t silentFrom = 0, silentTo = 0;
    bool dropItems = false;  // lane_mute, or recording with its items silent everywhere
    bool hasItems() const SUPPLE_RT { return !clips.empty() || !takeChains.empty(); }
    int noteTarget = -1;  // chain index receiving note events
    double volumeDb = 0.0, pan = 0.0;
    double staticGain = 1;
    PanSettings panSettings;  // its pan comes from `pan` or its envelope (ADR-0066)
    PanCache panCache;
    model::StripType type = model::StripType::Channel;
    bool mute = false, master = false, decodeInput = false;
    bool phaseInvert = false, mono = false;
    UtilityControl utility;
    bool soloSilenced = false;
    bool postKeyed = false;
    std::uint32_t stageSlot = 0;  // its first stage's MixSlots::stages entry (forEachStage order)
    ConsoleDecode decoder;
    ConsoleEncode encoder;
    FaderControl fader;
    ConsoleEncode keyEncoder;
    FaderControl keyFader;  // mute/fader/pan without audible-send solo suppression
    // Input monitoring (ADR-0014): the device inputs this track hears (0-based;
    // one = mono to both sides), and whether it is live (monitors, or is fed
    // by a node that does).
    std::vector<int> monitorInputs;
    bool tapeAuto = false;  // monitor auto: the input is heard only while stopped or recording
    // MIDI monitoring (ADR-0016): the device and channel mapping this track
    // plays live; the engine resolves the device to ports.
    struct MidiIn {
        std::string device;
        int fromChannel = 0, toChannel = 0;
        std::uint64_t ports = 0;
    };
    std::optional<MidiIn> midiIn;
    std::array<std::uint8_t, 16 * 128> liveHeld{};  // device notes sounding (per channel/key)
    bool live = false;
    Automation autoVolume, autoPan, autoMute;
    Automation autoWidth, autoPanLeft, autoPanRight, autoPanBoost;
    bool holdWidth = false, holdPanLeft = false, holdPanRight = false, holdPanBoost = false;
    bool extraPanCurve() const SUPPLE_RT {
        return (autoWidth.active() && !holdWidth) || (autoPanLeft.active() && !holdPanLeft) ||
               (autoPanRight.active() && !holdPanRight) || (autoPanBoost.active() && !holdPanBoost);
    }
    bool holdVolume = false, holdPan = false;  // a write pass holds them (ADR-0061)
    bool volumeCurve() const SUPPLE_RT { return autoVolume.active() && !holdVolume; }
    bool panCurve() const SUPPLE_RT { return autoPan.active() && !holdPan; }
    VcaControls vcas;
    std::vector<float> auxPostGain;  // source-owned main-to-aux post-fader gain
    // Metering (engine.md §2.3, P5.3c): the bank slot this strip's post signal
    // is measured into (0xFFFF: unmetered), and the last block's measurements,
    // written by processNode on whichever executor processed it.
    std::uint16_t meterSlot = 0xffff;
    std::uint64_t meterGeneration = 0;
    float meterPeak[2] = {0.0f, 0.0f};
    float meterSumSq[2] = {0.0f, 0.0f};
};

// Every stage of a node: its chain's, then its take chains'.
template <class N, class F>
void forEachStage(N& node, F&& f) {
    for (auto& st : node.rackStages) f(st);
    for (auto& st : node.inputChain) f(st);
    for (auto& st : node.chain) f(st);
    for (auto& tc : node.takeChains)
        for (auto& st : tc.chain) f(st);
}

// A master whose output is recorded (ADR-0057): armed, or still recording.
// Where the callback runs the node it records the node's buffer; where the
// renderer does, the renderer copies it into the plan's record ring `ring`
// each block and the callback pulls it into `pulled` as it plays.
struct RecordTap {
    std::size_t node = 0;
    int ring = -1;  // index into Plan::recordRings; -1: the callback runs the node
    Stereo pulled;
};

// A master's main pair at the device (ADR-0056): 0-based device channels;
// right < 0 plays mono, (L+R)/2, on `left`.
struct OutputTap {
    std::size_t node = 0;
    int left = 0, right = 1;
};

struct Plan {
    // Keep the immutable notes behind the compiled addresses alive. No
    // reference counts or model lookups in the adoption path.
    model::IdMap<model::MidiSource> sourceNotes;
    InstancePool* pool = nullptr;      // main-thread prepare/notifications only
    BufferPool* buffers = nullptr;     // prepare() reuses retired plans' buffers (null: allocates)
    std::uint64_t sessionVersion = 0;  // source session at compile time
    std::uint64_t generation = 0;      // set by the real-time engine when it publishes the plan
    std::vector<Node> nodes;           // topological order
    std::size_t mainMaster = 0;        // tr_0 need not be last (multiple roots and key routes)
    // The masters that play to the device, in project.masters order. Each one
    // is live whenever anything is, and all of them share outputLatency.
    std::vector<OutputTap> outputs;
    // The device channels (bit c: 0-based channel c, below 64) of the taps
    // whose master a monitored path reaches (compileLiveRegion: what makes
    // nodes live, without sync, the masters' promotion or keepLive). The
    // callback's transport de-click never shapes them (realtime.cpp,
    // device_smoothing.h).
    std::uint64_t monitoredOutputs = 0;
    std::vector<Edge> edges;
    std::vector<ModEdge> modEdges;  // modulation routes (ADR-0096), in route id order
    // Telemetry (ADR-0096, M2): each bound target's last offset, written by
    // the executor that runs it (relaxed), read by the main thread. A
    // plug-in's is a fraction of its CLAP range, a mixer target's in dB or
    // percent. modOffsetOf maps each modEdges entry to its target's slot
    // (-1: inert).
    std::unique_ptr<std::atomic<double>[]> modOffsets;
    static_assert(std::atomic<double>::is_always_lock_free, "the executors store offsets");
    std::vector<int> modOffsetOf;
    // Every node by id, sorted (indexForCarry): an adoption finds a node's
    // counterpart in log n steps, whichever earlier plan it carries from.
    // Node ids are unique within a plan (asserted in debug builds).
    struct NodeKey {
        Id id;
        std::uint32_t node = 0;
    };
    std::vector<NodeKey> nodeIndex;
    // The project's console stages (ADR-0106): every encoder's and decoder's.
    model::ConsoleAlgorithm consoleEncode = model::ConsoleAlgorithm::Console9;
    model::ConsoleAlgorithm consoleDecode = model::ConsoleAlgorithm::Console9;
    model::Playrate masterPlayrate;
    Automation rateEnvelope;
    bool rateEnabled = false;
    // ... with stretch converters: the pitch is preserved.
    bool rateStretch = false;
    // An external sync chase can change the rate (ADR-0071): the rate path on with stretch
    // converters even at 1.0, the chase scale composed into masterPlayrate.rate.
    bool syncRate = false;
    // Curves/anchors are complete before publication. Executors advance their
    // disjoint windows and source DSP state; scalar transactions use RT queues.
    std::array<std::unique_ptr<PlayrateTimeline>, 2> timelines, previousTimelines;
    std::array<PlayrateTimeline::Snapshot, 2> rateControl;
    // Main writes before publication; main never reads the renderer/callback
    // handoff fields below. Keep scheduling/transport queries independent of
    // executor adoption, including a seek not yet heard by the callback.
    struct PreparedRateBoundary {
        std::int64_t stream = 0;
        std::uint64_t epoch = 0;
    } preparedRateBoundary;
    std::int64_t rateHandDevice = 0;
    std::uint64_t rateSeekSequence = 0, rateEpochSeekSequence = 0, rateFromGeneration = 0;
    // Prepared from a unity-bypass plan (or none): any unity predecessor plays
    // the same identity trajectory, so the renderer may adopt from either.
    bool rateFromUnity = false;
    bool ratePrepared = false;
    std::int64_t rateOrigin = 0, rateDeviceMargin = 0, rateBackendLatency = 0;
    std::int64_t rateSourceAhead = 0, rateSourceBehind = 0;
    std::int64_t rateSwitchDevice = INT64_MIN, rateSafeDevice = INT64_MIN;
    // How far past a played window its converters read the timelines, beyond
    // the device margin and the guard (rateReserve): nothing for tape, which
    // reads its own quantum; a stretch converter's output lookahead; that and
    // a launched audio clip's warm-up (Node::launchWarm), which reads its
    // switch's quanta from that far before it (prepareRate); and the previous
    // plan's when its launched audio carries on (a retiring launch has no
    // reader of its own: configureRateTransition). Until
    // rateSafeDevice also its outgoing and fallback converters', which read
    // previousTimelines through the crossfade (configureRateTransition).
    std::int64_t rateHorizon = 0, rateCrossHorizon = 0;
    bool rateControlsChanged = false;
    // Commits and places live scalar edits for both timelines (bound at
    // publication; control producer, executor readers).
    std::unique_ptr<ScalarPublication> scalarPublication = std::make_unique<ScalarPublication>();
    // Control-thread history retains edits ahead of the consumed snapshot so
    // structural preparation can reconstruct the same future trajectory.
    std::vector<ScalarRateEdit> scalarHistory;
    double requestedScalar = 1;
    double rateSample(std::int64_t device, bool live = false) const SUPPLE_RT {
        return rateEnabled ? timelines[live ? 1 : 0]->position(device) : double(device);
    }
    double rateSeconds(std::int64_t device, bool live = false) const SUPPLE_RT {
        return rateEnabled ? timelines[live ? 1 : 0]->absolutePosition(device) / rate
                           : startSeconds + double(device) / rate;
    }
    double rate = 48000.0;
    std::uint32_t smoothFrames = 480;  // 10 ms: ramps at plan swaps (carryMix)
    std::unique_ptr<MixSlots> mix = std::make_unique<MixSlots>();
    double startSeconds = 0.0;
    std::int64_t outputLatency = 0;
    std::uint32_t block = 512;
    // Shared with the session version it was compiled from: the plan must not
    // depend on that session staying alive (the real-time engine outlives it).
    std::shared_ptr<const time::TimeMap> timeMap;
    std::vector<std::string> warnings;
    // Channels compile their clips' players (ADR-0097). Off for an offline
    // render with no launch log: renders play the arrangement only.
    bool clipPlayers = true;
    // The project's context as following clips read it (ADR-0098 X4), built
    // with the first such clip.
    std::optional<ProjectFollow> follow;
    // A real-time plan: a plug-in's own gesture holds its writing lanes
    // (ADR-0061, amended 2026-11-20). Offline renders have no hand.
    bool gestureHolds = false;
    std::filesystem::path projectDir;
    std::shared_ptr<const PreparedSources> preparedSources;
    MediaCache* media = nullptr;
    std::vector<host::Instance*> instances;  // every instance the plan processes, sorted
    std::unique_ptr<TaskGraph> graph;        // node dependencies, for processBlockOn
    bool anyLive = false;                    // some node monitors input
    bool heldLive = false;                   // some node is live only through keepLive
    // The two executors' shares (ADR-0014): the renderer's nodes (all when
    // nothing is live) with their task graph, the callback's live nodes (in
    // order), each side's instances (sorted), and the frontier edges.
    std::vector<std::size_t> rendererNodes, liveNodes;
    std::unique_ptr<TaskGraph> rendererGraph, liveGraph;
    std::vector<host::Instance*> rendererInstances, liveInstances;
    // Pooled rack modules need the same exclusive executor handoff as FX.
    std::vector<rack::Instance*> modules, rendererModules, liveModules;
    // Metering (P5.3c): the metered nodes each executor measures, filled with
    // the slots by the engine's load() on the main thread, so an executor
    // iterates a list after a block instead of scanning every node.
    std::vector<std::size_t> rendererMeterNodes, liveMeterNodes, meterNodes;
    std::vector<std::size_t> frontier;
    std::unique_ptr<ChunkRing> rateOutput;  // canonical rate blocks, nonsplit renderer only
    std::vector<std::unique_ptr<ChunkRing>> frontierRings;  // allocated by the engine
    // Recorded masters (ADR-0057), in node order; their rings are allocated
    // by the engine for the taps the renderer runs, like frontier rings.
    std::vector<RecordTap> recordTaps;
    std::vector<std::unique_ptr<ChunkRing>> recordRings;
    // Split: the renderer hands the callback something (frontier or record rings).
    bool feedsCallback() const SUPPLE_RT { return !frontier.empty() || !recordRings.empty(); }
    // Rate plans: prepared by the control thread before publication. Unity
    // plans: filled by the renderer before its callback handoff (ADR-0014/15).
    // Stream position is in frames into the transport epoch.
    std::int64_t handAt = 0;
    std::uint64_t handEpoch = 0;
    // The renderer, playing, carried the nodes this plan moves into the live
    // region at handAt of handEpoch and handed their instances over unreset,
    // with no relocation since: from a plan of the same kind (unity or rate;
    // the renderer's adoptSwap). The callback continues them only if
    // it also adopts exactly at handAt, playing, in that epoch
    // (AdoptArgs::continuous); otherwise it starts them afresh.
    bool handContinuable = false;
    // The renderer carried the live region from its previous plan into this
    // one (its continuable carry), whatever the callback's handoff turns out
    // to be (a stop, a seek, a late adoption): such a join keeps its launch
    // (round 178 F1). Kept when a relocation clears handContinuable.
    bool liveCarried = false;
    // Two executors at work (anticipative engine with live nodes): frontier
    // edges read their rings, not their sources' taps.
    bool split = false;
    // The device's input for this cycle, set by the audio callback before it
    // processes live nodes (null: no device, e.g. offline).
    const float* const* deviceIn = nullptr;
    std::uint32_t deviceInChannels = 0;
    bool deviceRecording = false;  // a take is being recorded (auto monitoring hears the input)
    // The callback's device MIDI (frames within the cycle) and where the part
    // of the cycle being processed starts.
    std::vector<std::shared_ptr<HardwareRoute>> hardwareMidi;
    std::array<MidiPortSettings, 16> midiInputsSettings{}, midiOutputsSettings{};
    std::uint32_t hardwareLead = 0;
    // Per output port, the earliest MIDI it sends relative to its audio
    // before its offset (routed notes, clock, SPP, MTC; frames), or none:
    // hardwareMidiLead() derives the lead from it, for any offset.
    std::array<std::optional<std::int64_t>, 16> hardwareLeadBase{};
    std::span<const MidiInputEvent> deviceMidi;
    std::uint32_t deviceMidiOffset = 0;
    // Armed channels with input FX: what the recorder takes instead of the
    // raw device input (filled by prepare(), pointing into the nodes).
    std::vector<ProcessedInput> processedInputs;
    // Realtime error counter (Engine::shared_.counters.processErrors_; null
    // offline): one per quarantine or continuous run of invalid input to a stage.
    std::atomic<std::uint64_t>* processErrors = nullptr;
};

// What a recorded master records (ADR-0057): its output before its own items.
inline const Stereo& recordSignal(const Node& n) SUPPLE_RT {
    return n.postItems && n.hasItems() ? n.mix : n.post;
}

const Node* findNode(const Plan& p, Id id) SUPPLE_RT;
Node* findNode(Plan& p, Id id) SUPPLE_RT;

}  // namespace supple::engine::detail
