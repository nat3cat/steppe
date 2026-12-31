// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the compiled render plan shared by the offline renderer and the
// real-time engine (engine.md). Not a public interface.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "launcher/launch_retime.h"
#include "midi/player_controls.h"
#include "playback/buffer_pool.h"
#include "playback/cut_window.h"
#include "playback/mix_slots.h"
#include "playback/plan_automation.h"
#include "playback/plan_clips.h"
#include "playback/plan_notes.h"
#include "playback/plan_signal.h"
#include "playback/plan_stage.h"
#include "playback/plan_streams.h"
#include "playback/side_output.h"
#include "playback/strip.h"
#include "playback/workers.h"
#include "playrate/playrate_timeline.h"
#include "realtime/chunk_ring.h"
#include "recording/recorder.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/realtime.h"
#include "supple/time/timeline.h"

namespace supple::rack {
class Instance;
}

namespace supple::engine::detail {
struct HardwareRoute;

using model::Id;
using model::Kind;
using model::Session;

struct RackNode;  // rack_node.h

struct Edge;
// What the plan has made of it, with the buffers, the delays and what waits in them.
struct EdgePlan {
    // In an adoption (matchPlans): the edge of the plan before that brought the same signal, by the
    // same route from the same tap, and what becomes of it where this one goes. A MIDI send's is
    // the one between the same ends, by the same route or by one that is gone.
    Edge* was = nullptr;
    enum class Brings : std::uint8_t {
        Anew,       // nothing of it waits in `was`, if there is one
        Elsewhere,  // it went somewhere else: what waits in its delays comes here now
        Otherwise,  // it came here already, treated in another way
        Alike,      // or in the same
    } brings = Brings::Anew;
    bool goesOn = false;      // the next plan brings it to the same place
    std::size_t from = 0;     // node index
    std::size_t to = 0;       // node index of the destination
    std::optional<Id> route;  // empty for parent sends
    // A key route: the destination chain stage whose sidechain input this
    // feeds (-1: the node's input sum).
    int stage = -1;
    model::Tap tap = model::Tap::PostFader;
    bool midi = false;  // a MIDI send
    bool encode = false, muted = false;
    bool auxOnly = false;  // it maps nothing between main pairs (AuxLink)
    bool mono = false, invert = false;
    double volumeDb = 0.0, pan = 0.0;
    double staticGain = 1;
    // The source strip's pan: a following send uses its mode, positions and
    // law, a positioned one pan mode with that law.
    PanSettings source;
    PanCache panCache;
    PanSettings panSettings(double position, const SongClock& song, std::uint32_t frame) SUPPLE_RT {
        if (followPan) {
            PanSettings s = source;
            s.pan = position;
            if (stripWidth.active() && !holdStripWidth) s.width = stripWidth.at(song, frame);
            if (stripPanLeft.active() && !holdStripPanLeft) s.left = stripPanLeft.at(song, frame);
            if (stripPanRight.active() && !holdStripPanRight)
                s.right = stripPanRight.at(song, frame);
            if (stripPanBoost.active() && !holdStripPanBoost)
                s.law.boost = stripPanBoost.at(song, frame) >= .5;
            return s;
        }
        auto law = source.law;
        if (stripPanBoost.active() && !holdStripPanBoost)
            law.boost = stripPanBoost.at(song, frame) >= .5;
        return {model::PanMode::Pan, position, 100, -100, 100, law};
    }
    // The route's channel map as a matrix: destination
    // channel × source channel. Off: identity.
    bool mapped = false;
    std::array<std::array<float, 2>, 2> map{{{1.0f, 0.0f}, {0.0f, 1.0f}}};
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
    static constexpr Automation EdgePlan::* kCurves[] = {
        &EdgePlan::autoVolume,    &EdgePlan::autoPan,       &EdgePlan::autoMute,
        &EdgePlan::stripVolume,   &EdgePlan::stripWidth,    &EdgePlan::stripPanLeft,
        &EdgePlan::stripPanRight, &EdgePlan::stripPanBoost, &EdgePlan::stripPan,
        &EdgePlan::stripMute};
    template <class F>
    void eachCurve(F&& f) SUPPLE_RT {
        for (const auto curve : kCurves) f(this->*curve);
    }
    bool followPan = true;
    // A write pass holds the route's or its source strip's level or pan at
    // the static value instead of the compiled curve.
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
    void addTo(LevelMark& mark) const SUPPLE_RT {
        mark.add(volumeDb).add(autoVolume.mark(volumeCurve()));
        mark.add(pan).add(autoPan.mark(panCurve())).add(source);
        mark.add(stripPanBoost.mark(!holdStripPanBoost));
        if (!followPan) return;
        mark.add(stripPan.mark(stripPanCurve())).add(stripWidth.mark(!holdStripWidth));
        mark.add(stripPanLeft.mark(!holdStripPanLeft)).add(stripPanRight.mark(!holdStripPanRight));
    }
    ConsoleEncode encoder;
    FaderControl fader;
    Stereo encoded;
    Delay delay;
    // An audio edge that brings nothing of a monitored input into what one
    // reaches (compileLiveRegion): a transport cut fades what plays here, where it can
    // still be told from the input.
    bool cutsHere = false;
    std::int64_t late = 0;  // how far behind the song what it brings gets here
    // From a rack someone is heard through: it has no fade of its own where a
    // cut starts it afresh.
    bool restartsHere = false;
    // Channel pairs that touch a strip's auxiliary channels (0-based channels:
    // 0/1 the main pair): linear, at the route's level, mute and polarity, but
    // not panned. A source's auxiliary channel is read after its chain; a main
    // channel at the route's tap (post fader: Node::postLink).
    struct AuxLink {
        int from = 0, to = 0;
        AuxLink* was = nullptr;  // as Edge::was and goesOn
        bool goesOn = false;
        MonoDelay delay;
        CutTail tail;  // where the edge cuts here
        RestartTail restart;
    };
    std::vector<AuxLink> auxLinks;
    std::vector<float> auxTmp;
    // The links' level over the block: a send's from its source, which `linkFader`
    // takes there as `fader` takes the main pair's, a key's as addEdge reads it.
    std::vector<float> linkGain;
    FaderControl linkFader;
    // Racks: a send into the target rack's In module `rackIn` (linear: its encoder
    // runs without a console curve), or the source rack's Out module `rackOut`
    // into a channel (its record input). -1: neither.
    int rackIn = -1, rackOut = -1;
    std::int64_t rackLatency = 0;
    // A rack send: `rackOut` into a buss or master. Its level and mute run at the
    // rack node into `encoded` (linear, never console encoded), and it joins the
    // destination after the decode. It follows the mute and solo of the rack's home
    // channel (`rackHome`, a node index): `homeMute` from its mix slot, `stripMute`
    // its mute curve, `vcas` its VCAs' mutes.
    bool rackSend = false, homeMute = false, homeSilenced = false;
    int rackHome = -1;
    // Its level's modulation: an index into its source node's `mixMods`, the
    // node that applies the level; -1: none.
    int modVolume = -1;
    // A MIDI send: from a channel's MIDI stream or a Note Out (`rackNotes`),
    // to a channel or a Notes module (`midiNotes`). Queues and voices belong
    // to the destination, and stay on its executor; delay matches the solved
    // PDC. A voice per source voice slot (a Note Out: per channel); a track
    // destination takes its voices as inputs from `midiSourceBase`
    // (Node::midiInput).
    int rackNotes = -1, midiNotes = -1, midiFrom = 0, midiTo = 0, midiSourceBase = 0;
    // `sample` counts by `midiClock` (SendRunning), not by the song, which a loop or a seek
    // takes back while an event is still on its way.
    struct MidiPending {
        static constexpr int kSongs = -2;  // no voice, as -1: a controller of the song's
        std::int64_t sample = 0;
        host::Event event;
        int voice = -1;
    };
    struct MidiVoice {
        bool high = false, delivered = false;
        int channel = 0, key = 60, velocity = 96;
        int pressure = 0;  // the key's, since it was struck
        int address = -1;  // per delivered note: Notes and recording tell equal pitches apart
    };
    std::vector<MidiPending> midiQueue;
    std::size_t midiHead = 0, midiCount = 0;
    std::vector<MidiVoice> midiVoices;
    std::vector<int> midiAddresses;  // adoption: the delivered ones, for a Notes destination
    bool midiReconcile = false, midiRelease = false;
    bool midiSilent = false;  // muted at the frame that is being played
    // A frontier edge (anticipative source, live target): its source's tap
    // arrives through a ring, and the callback copies it here for the target.
    bool frontier = false;
    std::size_t ring = 0;  // index into Plan::frontierRings
    Stereo frontierBuf;
};
// How far it has come while it played, where it ends. (Its source's executor runs its encoder and
// its faders.)
struct EdgeRunning {
    std::array<CutTail, 2> tails{};  // where it cuts here
    // Where a new plan or a restart changes what the edge brings, the step is
    // taken off here (carryMix, smoothRestart).
    std::array<RestartTail, 2> restartTails{};
    // LevelMark of a key route, whose level has no ramp of its own; 0: it has not played.
    std::uint64_t keyMark = 0;
};
// And a MIDI send, which has none of that.
struct SendRunning {
    // The frames it has played, by which what waits is due; the number of the next note that it
    // delivers; its source's epoch.
    std::int64_t midiClock = 0;
    std::uint32_t midiNextVoice = 0;
    std::uint64_t midiEpoch = 0;
    bool midiStarted = false, midiMuted = false;
    bool midiCame = false;  // something of its source has come through it since it started
    // What this send has moved away from rest at its target, and what of it the player moved whom
    // its source is heard through. A mute lets go of it.
    RestingControllers::Marks midiMoved{}, midiPlayed{};
    RestingValues midiValues;  // where what came leaves them, muted or not
};
struct Edge : EdgePlan, EdgeRunning, SendRunning {};  // no fields here, as Stage

struct Node;
// What the plan has made of it, with the buffers and what has room of its own.
struct NodePlan {
    // Note Out events actually delivered this block, also without an instrument.
    // Capacity is fixed in prepareRackMidi; only this node's executor writes it.
    std::vector<RoutedMidiEvent> routedMidi;
    // Track MIDI is independent of the audio/instrument stage. `midiStage`
    // collects this block's inputs: item notes (compiled ids below
    // midiLiveBase), live keys (midiLiveBase + channel * 128 + key) and routed
    // voices (from midiRoutedBase, a range per incoming send). Held notes take
    // slots of a pool sized by how many can sound at once (prepareRackMidi),
    // so budgets and adoption scale with held voices, not with the notes in
    // the timeline. The streams a send taps carry slot ids; post-FX is the
    // chain's MIDI bus after the chain.
    Stage midiStage;
    std::vector<host::Event> midiPreFx, midiPostFx, midiSortScratch;
    std::vector<std::uint8_t> midiPreTimeline, midiPostTimeline;  // parallel event origins
    std::vector<std::int32_t> midiInstrument;  // parallel to midiPreFx: the note target's id
    std::vector<std::uint8_t> midiChain;       // parallel to midiPreFx: the chain hears it
    // The chain's MIDI bus: this block's events between stages, the
    // note-output stages in chain order, the bus ids (pre-FX slots, then
    // kBusVoices per note-output stage), and the post-FX held state.
    std::vector<BusEvent> midiBus, midiBusNext, midiBusGen;
    std::vector<int> midiBusStages;
    // Off (chain_midi: instrument): only the note target hears the track's
    // MIDI, no stage is on the bus, and post-FX equals pre-FX.
    bool midiBusOn = true;
    std::int32_t midiBusVoices = 0;
    std::vector<PostVoice> midiPostHeld, midiPostBefore;
    // Adoption: old -> new busBase of the note-output stages that go on.
    std::vector<std::pair<std::int32_t, std::int32_t>> midiBusRemap;
    std::int32_t midiOldPool = 0;                       // adoption: the old plan's pre-FX pool
    std::size_t midiPostBurst = 0, midiPostWindow = 0;  // midiBurst/Window, post-FX
    MidiOrder midiOrder;
    std::vector<MidiSlot> midiHeld, midiBefore;  // the pool; its state at the block's start
    std::vector<std::int32_t> midiFree;          // free slots, a stack
    std::vector<std::int32_t> midiInput;         // input -> slot (-1: none)
    std::vector<MidiRoutedInput> midiRouted;     // routed input -> its delivered note
    std::vector<std::pair<std::int32_t, std::int32_t>> midiRemap;  // adoption: old -> new slot
    std::int32_t midiLiveBase = 0, midiRoutedBase = 0;
    std::vector<bool> midiTakeSources;
    std::uint64_t midiDropped = 0;  // notes or events past a prepared capacity
    // Bounds on its MIDI stream for the sends that read it: the song's events
    // at one frame, those that come a block at a time (someone plays them, or a
    // plug-in), and events in any `block` consecutive frames (not block-aligned).
    std::size_t midiEventRate = 0, midiBurst = 0, midiWindow = 0;
    bool midiReleaseTimeline = false, midiSends = false, hardwareMidiSource = false;
    // For one that begins to hear it, or a stream that it sends to, while it plays on
    // (Stage::joins; the same of what follows the chain): what it holds there, and the most that
    // can be, with what those that send to it hold.
    StreamPast past;
    std::size_t pastRoom = 0;
    bool postJoins = false;

    Id id;  // a track's, or a rack's (rk_*)
    // In an adoption (matchPlans): the node of the plan before that it goes on from. Null: it is
    // new, or `changesHands`: it was the other executor's.
    Node* was = nullptr;
    bool changesHands = false;
    // ... and whether it hears the MIDI device on as that one did. If not, the keys held there end
    // with the next block, whoever sounds them.
    bool deviceGoesOn = false;
    bool live = false;  // it monitors, or is fed by a node that does
    // What edges that a new plan lacks last brought here, fading out: `gone` with the inputs of
    // each channel of the strip, before the decode for the pair of those that are encoded
    // (NodeRunning::goneEncoded), and `goneIn` for each In module of a rack.
    std::vector<FadingStep> gone;
    std::vector<std::array<FadingStep, 2>> goneIn;
    // What the recording under way calls the track; none if it is another that it means by this id.
    std::optional<Id> recordedAs;
    // A rack: its runtime, its Out modules' audio this block and the sends its
    // In modules take. No chain, fader or console stage.
    std::shared_ptr<RackNode> rack;
    std::vector<Stereo> rackOuts, rackIns;
    std::vector<Stage> rackStages;  // its plugin modules' plug-ins
    std::optional<model::TrackFreeze> freeze;
    std::shared_ptr<const SourceAudio> frozenAudio;
    // Auxiliary channels 3..: summed from routes, read and written by plug-in
    // pins, read by routes after the chain; never faded, panned or sent to the
    // parent.
    int auxCount = 0;
    std::vector<std::vector<float>> aux;
    ChainAudio audio() SUPPLE_RT { return {sum, aux}; }
    float* channel(int c) SUPPLE_RT { return audio().channel(c); }
    // Channel `c` as the first insert hears it; null: nothing takes it.
    float* beforeFx(std::size_t c) SUPPLE_RT {
        if (c < 2) return (c == 0 ? preFx.l : preFx.r).data();
        return c - 2 < preFxMore.size() ? preFxMore[c - 2].data() : nullptr;
    }
    std::vector<std::size_t> in;     // incoming edges, in summation order
    std::vector<std::size_t> sends;  // of those, the MIDI sends
    std::vector<std::size_t> out;    // source-owned send encoders
    std::vector<std::size_t> modIn;  // incoming modulation edges (Plan::modEdges)
    // Mixer targets of modulation routes, bound by prepare: the node's volume,
    // pan and width (indices into `mixMods`, -1: none), and its sends' levels
    // (Edge::modVolume).
    struct MixMod {
        std::vector<std::uint32_t> routes;  // Plan::modEdges indices, summed
        Id object{};                        // the track or route
        std::string param;                  // volume, pan, width
        MixMod* was = nullptr;              // in an adoption: the same before (matchPlans)
        // The sum at the current grid interval's start and end: a route
        // delivers each value one interval early (`before` less 32), so the
        // end is known when the interval plays.
        double prev = 0, next = 0;
        LevelMark set;  // its routes and their depths
        // The frames until the first value of a run comes, which is where both begin. -1: it has.
        std::int64_t arrives = -1;
        std::vector<double> offsets;  // this block's, per frame
        int telemetry = -1;           // its Plan::modOffsets slot
    };
    std::vector<MixMod> mixMods;
    int modVolume = -1, modPan = -1, modWidth = -1;
    double modOffset(int mod, std::uint32_t i) const SUPPLE_RT {
        return mod < 0 ? 0.0 : mixMods[static_cast<std::size_t>(mod)].offsets[i];
    }
    std::uint64_t modSet(int mod) const SUPPLE_RT {
        return mod < 0 ? 0 : mixMods[static_cast<std::size_t>(mod)].set.value();
    }
    std::vector<Stage> chain;
    // Input FX (a channel's input_chain): they process its record input, which
    // is then monitored and recorded, whenever the track is armed with an
    // audio input, including a rack Out. Live (recording reads it in the callback) and
    // outside compensation; `inputBuf` holds this block's processed input, `inputMore` its
    // channels past the second, which are recorded. Where no pin reaches those they run beside
    // the chain, held back by its latency (`inputMoreDelay`).
    std::vector<Stage> inputChain;
    std::vector<int> recordInputs;  // device channels, 0-based (one = mono to both)
    bool recordRack = false;        // an armed channel's rack Out input
    std::int64_t inputLatency = 0;
    Stereo inputBuf;
    std::vector<std::vector<float>> inputMore;
    std::vector<MonoDelay> inputMoreDelay;
    std::int64_t latIn = 0, latChain = 0;  // forward arrival (diagnostic), compensated chain
    // Timeline at this node input is processing position - timelineShift.
    // For paths to main: downstream latency = Plan::outputLatency - timelineShift.
    std::int64_t timelineShift = 0;
    // `preFx` is what the first insert hears. The channels past the pair are kept apart only where
    // a send takes them there (`preFxMore`).
    Stereo sum, preFx, preFader, post, postKey;
    std::vector<std::vector<float>> preFxMore;
    Stereo rackInput;  // what `recordRack` records: the inputs, without the items over them
    std::vector<TimedEvent> events;
    std::size_t nextEvent = 0;
    ChaseIndex chase;    // over its events
    ChaseState chasing;  // the starts of its stream, the timeline's or a launched clip's
    OwnControllers ownControls;
    std::vector<Clip> clips;  // by item
    // On a playrate plan, what is read only to go on into: what the items that play a print are
    // prints of, for those beside them, and those beside them once more, for the prints
    // (joinItems).
    std::deque<Clip> beside;
    std::vector<Clip*> rows;  // all of both, each row of them in its order (Clip::row)
    std::vector<TakeChain> takeChains;
    // How far ahead of the song `clip` is read: through its take chain's
    // latency, less its own shift.
    std::int64_t leadOf(const Clip& clip) const SUPPLE_RT {
        return (clip.takeChain >= 0 ? takeChains[static_cast<std::size_t>(clip.takeChain)].latency
                                    : 0) -
               clip.deviceShift;
    }
    // The clip launcher: the channel's clips, what it plays, and this block's
    // arrangement gain (null: 1 throughout) with its buffers.
    std::vector<ClipPlayer> players;
    // Audio players this plan keeps only to fade out: the previous plan's
    // whose clip this one lacks (a removal, or a freeze), without their take
    // chain (addRetiring; never launched, listed or fed).
    std::vector<ClipPlayer> retiring;
    NodeLaunch launch;
    // Its launches applied ahead of the listener, until a new epoch takes back
    // those not heard; null where no launch reaches the node.
    std::unique_ptr<LaunchUndos> launchUndos;
    // The most latency among its clips' chains: how early a launch reaches
    // them (NodeLaunch::next).
    std::int64_t launchLead = 0;
    // Callback-only, written when the callback skips this plan (an old-epoch
    // rate handoff): the node is live here or in a handoff skipped before
    // it since the callback's last adoption, so its class move was acked at
    // that skip (LaunchQueue::ackSkipped).
    bool skipLive = false;
    std::int64_t launchFadeFrames = 0;
    const float* arrangementGain = nullptr;
    std::vector<float> arrangementGains;
    Stereo launchBuf;
    // On the playrate path: the playing player's reader, the one for what
    // fades out (a player, or a retiring one), and on a pitch-keeping plan the
    // one warming up for the next launch, `launchWarm` frames before its
    // switch. A switch rotates them, so a converter's history stays with its
    // reading.
    std::array<PlayerReader, 3> launchReaders;
    LaunchSpares launchSpares;
    std::int64_t launchWarm = 0;
    // MIDI sizing (prepareRackMidi): the most clip notes sounding at once and
    // the most clip events in a block-long window, over the players.
    std::size_t clipVoices = 0, clipWindow = 0;
    // Masters: their own items play after the plain gain/pan stage, into
    // `items`, and join `post` there (ramped by the master's mute only); `mix`
    // keeps the output before them, what a master's recording takes.
    // `itemShift`: the timeline shift where the items play (the input's on
    // channels, the input's plus the chain's on masters).
    bool postItems = false;
    std::int64_t itemShift = 0;
    // How far behind the transport a take chain's input runs, negative: ahead of it.
    std::int64_t inputShift(const TakeChain& tc) const SUPPLE_RT {
        return itemShift - (tc.clipChain ? launchLead : tc.latency);
    }
    // The same for its instrument, which has the notes at its own input.
    std::int64_t notesShift(const TakeChain& tc) const SUPPLE_RT {
        return inputShift(tc) +
               (tc.noteTarget < 0 ? 0 : tc.chain[static_cast<std::size_t>(tc.noteTarget)].before);
    }
    Stereo items, mix;
    // While it records, a master's items are silent in the punch range (plan
    // samples of the timeline); silent everywhere, they are left out of the
    // plan instead.
    SilentSpan silent;
    bool dropItems = false;  // lane_mute, or recording with its items silent everywhere
    bool hasItems() const SUPPLE_RT { return !clips.empty() || !takeChains.empty(); }
    // Monitored input reaches it (compileLiveRegion), so that what it plays is
    // someone playing: a transport cut leaves its plug-ins or modules, notes and
    // delays alone (becomes()).
    bool heard = false;
    // Each channel where its chain ends (Stage::steps, for what comes after it), where its input
    // chain does, and of what it plays in the end, its chain's sound or its print.
    std::vector<ChainStep> chainEnd, inputEnd;
    std::vector<RestartTail> printSteps;  // then as many for what a print has from before them
    // Then a cut fades its own items and launched clips before they join
    // (Edge::cutsHere).
    bool cutsItems = false;
    ReadsOn reads;
    int noteTarget = -1;  // chain index receiving note events
    double volumeDb = 0.0, pan = 0.0;
    double staticGain = 1;
    PanSettings panSettings;  // its pan comes from `pan` or its envelope
    PanCache panCache;
    model::StripType type = model::StripType::Channel;
    bool mute = false, master = false, decodeInput = false;
    bool phaseInvert = false, mono = false;
    bool soloSilenced = false;
    bool postKeyed = false, postLinked = false;  // who reads postKey and postLink
    std::uint32_t stageSlot = 0;  // its first stage's MixSlots::stages entry (forEachStage order)
    ConsoleDecode decoder;
    ConsoleEncode encoder, keyEncoder;
    // Input monitoring: the device inputs this track hears (0-based; one = mono
    // to both sides).
    std::vector<int> monitorInputs;
    bool tapeAuto = false;  // monitor auto: the input is heard only while stopped or recording
    // MIDI monitoring: the device and channel mapping this track plays live;
    // the engine resolves the device to ports.
    struct MidiIn {
        std::string device;
        int fromChannel = 0, toChannel = 0;
        std::uint64_t ports = 0;
        // Whether the keys held on the one get their ends through the other.
        bool hearsAs(const MidiIn& o) const SUPPLE_RT {
            return ports == o.ports && fromChannel == o.fromChannel && toChannel == o.toChannel;
        }
    };
    std::optional<MidiIn> midiIn;
    Automation autoVolume, autoPan, autoMute;
    Automation autoWidth, autoPanLeft, autoPanRight, autoPanBoost;
    static constexpr Automation NodePlan::* kCurves[] = {
        &NodePlan::autoVolume,  &NodePlan::autoPan,      &NodePlan::autoWidth,
        &NodePlan::autoPanLeft, &NodePlan::autoPanRight, &NodePlan::autoPanBoost,
        &NodePlan::autoMute};
    template <class F>
    void eachCurve(F&& f) SUPPLE_RT {
        for (const auto curve : kCurves) f(this->*curve);
    }
    bool holdWidth = false, holdPanLeft = false, holdPanRight = false, holdPanBoost = false;
    bool extraPanCurve() const SUPPLE_RT {
        return (autoWidth.active() && !holdWidth) || (autoPanLeft.active() && !holdPanLeft) ||
               (autoPanRight.active() && !holdPanRight) || (autoPanBoost.active() && !holdPanBoost);
    }
    bool holdVolume = false, holdPan = false;  // a write pass holds them
    bool volumeCurve() const SUPPLE_RT { return autoVolume.active() && !holdVolume; }
    bool panCurve() const SUPPLE_RT { return autoPan.active() && !holdPan; }
    VcaControls vcas;
    // The main pair behind the fader as links take it (Edge::auxLinks): at the level of
    // `keyFader`, before pan and encode. A master's with its items.
    Stereo postLink;
    // Metering (realtime.md): the bank slot this strip's post signal
    // is measured into (0xFFFF: unmetered), and the last block's measurements,
    // written by processNode on whichever executor processed it.
    std::uint16_t meterSlot = 0xffff;
    std::uint64_t meterGeneration = 0;
    float meterPeak[2] = {0.0f, 0.0f};
    float meterSumSq[2] = {0.0f, 0.0f};
};
// How far it has come while it played.
struct NodeRunning {
    // It has run heard (Node::heard): what it holds is what somebody has been heard through. Until
    // then it is the song's alone, which a cut ends as it does elsewhere (ringsOn).
    bool wasHeard = false;
    bool releaseHeld = false;  // the song's notes end at the start of the next block (a loop wrap)
    // A cut the strip plays through (`heard`): the song's notes end at the
    // start of the next block, and the controllers it moved go back.
    bool releaseSong = false;
    PlayerControls controls;
    std::uint64_t midiEpoch = 1;
    RestingControllers::Marks midiLeft{};  // what the sends that a new plan lacks had moved
    bool postReached = false;              // its stream reaches what follows the chain
    FaderControl fader;
    FaderControl keyFader;  // mute/fader/pan without audible-send solo suppression
    UtilityControl utility;
    std::array<FadingStep, 2> goneEncoded{};  // NodePlan::gone
    std::array<CutTail, 2> itemTails{};       // where it cuts its items
    // Where a new plan plays other audio at the playhead, the step this leaves in what the items
    // and the launched clip add is taken off here (smoothItemChanges).
    std::array<RestartTail, 2> itemSteps{};
    std::array<float, 2> played{};  // a master's last frame, as the device's channels take it
};
struct Node : NodePlan, NodeRunning {  // no fields here, as Stage
    bool ringsOn() const SUPPLE_RT { return heard && wasHeard; }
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

// A master whose output is recorded: armed, or still recording. Where the
// callback runs the node it records the node's buffer; where the renderer
// does, the renderer copies it into the plan's record ring `ring` each
// block and the callback pulls it into `pulled` as it plays.
struct RecordTap {
    std::size_t node = 0;
    int ring = -1;  // index into Plan::recordRings; -1: the callback runs the node
    Stereo pulled;
};

// A master's main pair at the device: 0-based device channels; right < 0
// plays mono, (L+R)/2, on `left`.
struct OutputTap {
    std::size_t node = 0;
    int left = 0, right = 1;
    bool waits = false;  // it was left out of the block before (Plan::waitsForPlace)
};

// What the renderer offers with a plan that moves nodes of its own into the callback's live region:
// their state on one frame, from which the callback goes on, or not at all. A plan has its frame
// whether anything is offered or not: a rate plan's is prepared by the control thread before it is
// published, a unity plan's is where the renderer adopted it.
struct Handover {
    std::int64_t at = 0;  // frames into `epoch`
    std::uint64_t epoch = 0;
    // The nodes' state, and their plug-ins not reset: carried there while playing, with no
    // relocation since.
    bool state = false;
    // What it had launched on them, which stays with them however the callback comes to the plan (a
    // stop, a seek, a late adoption).
    bool launches = false;
    // Whether an executor that plays frame `stream` of `now` next goes on from the state.
    bool goesOnAt(std::uint64_t now, std::int64_t stream) const SUPPLE_RT {
        return state && now == epoch && stream == at;
    }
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
    // What masters that no longer play at a device channel last played there, and those that do
    // now, fading (carryOutputs): the executor's that writes the device's channels.
    std::array<FadingStep, 64> outputSteps{};
    SideChannels side;  // the main master's; 1 and 2 when it does not play to the device
    // The device channels (bit c: 0-based channel c, below 64) of the taps
    // whose master a monitored path reaches (compileLiveRegion: what makes
    // nodes live, without sync, the masters' promotion or keepLive). The
    // callback's transport de-click never shapes them (device_smoothing.h);
    // the playback in them fades where it joins (Edge::cutsHere).
    std::uint64_t monitoredOutputs = 0;
    static_assert(model::kMaxDeviceOutputs <= 64);
    std::vector<Edge> edges;
    std::vector<ModEdge> modEdges;  // modulation routes, in route id order
    // Telemetry: each bound target's last offset, written by the executor that
    // runs it (relaxed), read by the main thread. A plug-in's is a fraction of
    // its CLAP range, a mixer target's in dB or percent. modOffsetOf maps each
    // modEdges entry to its target's slot (-1: inert).
    std::unique_ptr<std::atomic<double>[]> modOffsets;
    static_assert(std::atomic<double>::is_always_lock_free, "the executors store offsets");
    std::vector<int> modOffsetOf;
    // The rack cables that reach a plug-in's parameter through its envelope, each with that
    // parameter's slot.
    std::vector<std::pair<Id, int>> cableOffsetOf;
    // What an adoption matches two plans by, whichever earlier one it carries from (matchPlans):
    // each sorted, and each key once in a plan (indexForCarry asserts both in debug builds).
    struct NodeKey {
        Id id;
        std::uint32_t node = 0;
        Id key() const SUPPLE_RT { return id; }
    };
    std::vector<NodeKey> nodeIndex;
    // The takes with a chain of their own (Node::takeChains).
    struct TakeKey {
        Id take;
        std::uint32_t node = 0, chain = 0;
        Id key() const SUPPLE_RT { return take; }
    };
    std::vector<TakeKey> takeIndex;
    // The plug-ins in any chain. An instance stands in one place of a plan.
    struct StageKey {
        host::Instance* instance = nullptr;
        std::uint32_t node = 0;
        Stage* stage = nullptr;
        host::Instance* key() const SUPPLE_RT { return instance; }
    };
    std::vector<StageKey> stageIndex;
    // The edges that bring audio. A route brings one signal of its source to one place, and a
    // strip sends one to its parent (without a route), wherever that is.
    struct EdgeKey {
        Id from, route{};
        std::uint32_t edge = 0;
        auto key() const SUPPLE_RT { return std::tie(from, route); }
    };
    std::vector<EdgeKey> edgeIndex;
    // The MIDI sends. A route may bring the same to several places. Those between the same ends
    // stand together: from a track or a rack's Note Out, to a track or a rack's Notes module, on
    // the same channels.
    struct SendKey {
        Id from, notesOut{}, to, notes{};
        int fromChannel = 0, toChannel = 0;
        Id route;
        std::uint32_t edge = 0;
        auto ends() const SUPPLE_RT {
            return std::tie(from, notesOut, to, notes, fromChannel, toChannel);
        }
        auto key() const SUPPLE_RT { return std::tuple_cat(ends(), std::tie(route)); }
    };
    std::vector<SendKey> sendIndex;
    // The project's console stages: every encoder's and decoder's.
    model::ConsoleAlgorithm consoleEncode = model::ConsoleAlgorithm::Console9;
    model::ConsoleAlgorithm consoleDecode = model::ConsoleAlgorithm::Console9;
    model::Playrate masterPlayrate;
    Automation rateEnvelope;
    bool rateEnabled = false;
    // ... with stretch converters: the pitch is preserved.
    bool rateStretch = false;
    // The song may still be gliding to the rate where this plan takes over
    // (Engine::Impl::loadNow), so that no take is read as it was recorded.
    bool rateGlides = false;
    // Takes are read as they were recorded, which holds at this rate alone; and the speeds
    // of those that can be, in order (recordedSpeed).
    bool readsRecorded = false;
    std::vector<double> recordedSpeeds;
    bool couldReadRecorded(double playrate) const {
        return std::any_of(recordedSpeeds.begin(), recordedSpeeds.end(),
                           [&](double speed) { return undone(speed, playrate); });
    }
    // An external sync chase can change the rate: the rate path on with stretch converters
    // even at 1.0, the chase scale composed into masterPlayrate.rate.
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
    std::uint64_t rateSeekSequence = 0, rateFromGeneration = 0;
    // The seek it was made after, or comes with: no executor takes it under an older transport,
    // where it would play somewhere else.
    std::uint64_t seekSequence = 0;
    // The new tempos since launches were made, in order (Engine::loadOnBeats).
    std::vector<std::shared_ptr<const LaunchRetime>> retimes;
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
    // The song at the transport's own frame `device`.
    double rateSample(std::int64_t device, bool live = false) const SUPPLE_RT {
        return rateEnabled ? timelines[live ? 1 : 0]->position(device) : double(device);
    }
    // How many song samples pass while `frames` do, loops counted on.
    double songFrames(std::int64_t device, std::uint32_t frames, bool live) const SUPPLE_RT {
        if (!rateEnabled) return frames;
        const PlayrateTimeline& timeline = *timelines[live ? 1 : 0];
        return timeline.phase(device + frames) - timeline.phase(device);
    }
    double rateSeconds(std::int64_t device, bool live = false) const SUPPLE_RT {
        return rateEnabled ? timelines[live ? 1 : 0]->absolutePosition(device) / rate
                           : startSeconds + double(device) / rate;
    }
    // The song for what stands at `device`, some frames behind the transport or ahead of it, which
    // may be in another pass of the loop.
    double songSample(std::int64_t device, bool live) const SUPPLE_RT {
        return rateSample(rateEnabled ? device : fold(live).song(device), live);
    }
    double songSeconds(std::int64_t device, bool live) const SUPPLE_RT {
        return rateSeconds(rateEnabled ? device : fold(live).song(device), live);
    }
    // Each executor's loop passes, without a playrate.
    std::unique_ptr<std::array<LoopFold, 2>> folds = std::make_unique<std::array<LoopFold, 2>>();
    // How far behind the transport (or, negative, ahead of it) something is that a block reads as a
    // whole: no block crosses the start of a loop pass there (untilPasses, rateUntil). Sorted.
    std::vector<std::int64_t> passShifts{0};
    // The place at frame `pos` on the clock of what runs `shift` behind the transport, whose events
    // and spans were compiled that much later. What runs ahead goes on past the loop's end there.
    // (A playrate plan's clock is the device's.)
    std::int64_t clockAt(std::int64_t pos, std::int64_t shift, bool live) const SUPPLE_RT {
        return rateEnabled ? pos : fold(live).behind(pos - shift) + shift;
    }
    // The frame that a frozen track's print, heard `behind` the transport, plays at `pos`.
    double printFrame(std::int64_t pos, std::int64_t behind, bool live) const SUPPLE_RT {
        if (rateEnabled) return timelines[live ? 1 : 0]->absolutePosition(pos - behind);
        return static_cast<double>(time::samplesAt(startSeconds, rate) +
                                   clockAt(pos, behind, live) - behind);
    }
    LoopFold& fold(bool live) SUPPLE_RT { return (*folds)[live ? 1 : 0]; }
    // Whether an executor whose transport is at `pos` can go on in another loop (LoopFold::takes).
    // `unheard`: the frames it has processed that the device has still to play.
    bool takesLoop(std::int64_t pos, bool live, std::int64_t unheard = 0) const SUPPLE_RT {
        const std::int64_t behind = std::max<std::int64_t>(outputLatency, passShifts.back());
        return rateEnabled || fold(live).takes(pos - behind - unheard);
    }
    const LoopFold& fold(bool live) const SUPPLE_RT { return (*folds)[live ? 1 : 0]; }
    double rate = 48000.0;
    std::uint32_t smoothFrames = 480;  // 10 ms: ramps at plan swaps (carryMix)
    std::unique_ptr<MixSlots> mix = std::make_unique<MixSlots>();
    double startSeconds = 0.0;
    // The most frames that the chains of takes, all of them together, hear besides in one callback
    // to catch up (shareCatchUp): the device waits for it.
    static constexpr std::int64_t kCallbackCatchesUp = 2048;
    Silenced silenced;
    // The frames processed since the song stands, by the renderer and by the callback's live nodes,
    // each written by its own executor.
    std::array<std::int64_t, 2> stood{};
    // Whether each has processed one since it was placed anew: only what was heard can step.
    std::array<bool, 2> ran{};
    // The transport has moved and the callback's live nodes wait for their place. Those that nobody
    // is heard through start anew there, and what they still play until then reaches no other strip
    // and no device. The callback's own: the renderer asks of its own nodes only.
    bool placing = false;
    bool waitsForPlace(const Node& source) const SUPPLE_RT {
        return source.live && !source.heard && placing;
    }
    // The same for what an audio edge brings: a frozen strip that notes go through plays the song,
    // and what still waits in the delay behind the renderer is of before the jump.
    bool waitsForPlace(const Edge& e) const SUPPLE_RT {
        const Node& source = nodes[e.from];
        return waitsForPlace(source) || ((source.live ? e.cutsHere : e.frontier) && placing);
    }
    // Where the song is in a block of an executor's nodes.
    SongClock songAt(std::int64_t pos, bool playing, bool live) const SUPPLE_RT {
        return {pos, playing, stood[live ? 1 : 0]};
    }
    std::int64_t outputLatency = 0;
    // The farthest behind the song that anything of the plan plays.
    std::int64_t latest = 0;
    // At unity: how far past the frames it has processed an executor may already
    // have followed the loop, for the chains that run ahead of the song.
    std::int64_t loopReach = 0;
    std::uint32_t block = 512;
    // Shared with the session version it was compiled from: the plan must not
    // depend on that session staying alive (the real-time engine outlives it).
    std::shared_ptr<const time::TimeMap> timeMap;
    std::vector<std::string> warnings;
    // Channels compile their clips' players. Off for an offline render with no
    // launch log: renders play the arrangement only.
    bool clipPlayers = true;
    // The project's context as following clips read it, built with the first
    // such clip.
    std::optional<ProjectFollow> follow;
    // A real-time plan: a plug-in's own gesture holds its writing lanes.
    // Offline renders have no hand.
    bool gestureHolds = false;
    std::filesystem::path projectDir;
    std::shared_ptr<const PreparedSources> preparedSources;
    // Some of its media is still being made (PreparedSources::pending). Its executors run, but the
    // transport's time stands still until another plan has it.
    bool awaitsMedia = false;
    MediaCache* media = nullptr;
    // Audio read from the disk while it plays, and what a page of it that is not
    // in memory does: silence for the executors, which ask for it first, a wait
    // for a render that is not real time.
    PlanStreams streams;
    Miss diskMiss = Miss::Wait;
    std::vector<host::Instance*> instances;  // every instance the plan processes, sorted
    std::unique_ptr<TaskGraph> graph;        // node dependencies, for processBlockOn
    bool anyLive = false;                    // some node monitors input
    bool heldLive = false;                   // some node is live only through keepLive
    // The two executors' shares: the renderer's nodes (all when nothing is
    // live) with their task graph, the callback's live nodes (in order), each
    // side's instances (sorted), and the frontier edges.
    std::vector<std::size_t> rendererNodes, liveNodes;
    std::unique_ptr<TaskGraph> rendererGraph, liveGraph;
    std::vector<host::Instance*> rendererInstances, liveInstances;
    // Pooled rack modules need the same exclusive executor handoff as FX.
    std::vector<rack::Instance*> modules, rendererModules, liveModules;
    // Metering: the metered nodes each executor measures, filled with
    // the slots by the engine's load() on the main thread, so an executor
    // iterates a list after a block instead of scanning every node.
    std::vector<std::size_t> rendererMeterNodes, liveMeterNodes, meterNodes;
    std::vector<std::size_t> frontier;
    std::unique_ptr<ChunkRing> rateOutput;  // canonical rate blocks, nonsplit renderer only
    std::vector<std::unique_ptr<ChunkRing>> frontierRings;  // allocated by the engine
    // Recorded masters, in node order; their rings are allocated by the engine
    // for the taps the renderer runs, like frontier rings.
    std::vector<RecordTap> recordTaps;
    std::vector<std::unique_ptr<ChunkRing>> recordRings;
    // Split: the renderer hands the callback something (frontier or record rings).
    bool feedsCallback() const SUPPLE_RT { return !frontier.empty() || !recordRings.empty(); }
    Handover hand;
    // Two executors at work (anticipative engine with live nodes): frontier
    // edges read their rings, not their sources' taps.
    bool split = false;
    // The device's input for this cycle, set by the audio callback before it
    // processes live nodes (null: no device, e.g. offline).
    const float* const* deviceIn = nullptr;
    std::uint32_t deviceInChannels = 0;
    bool deviceRecording = false;  // a take is being recorded (auto monitoring hears the input)
    // How playback that joins monitored input fades in the part the callback
    // is about to process: what the renderer handed over (frontier edges),
    // and what the callback plays itself. Null: nothing fades (offline,
    // always).
    const CutWindow* cutAhead = nullptr;
    const CutWindow* cut = nullptr;
    // What fades at `n` in this part. (Beside a renderer they are the callback's alone, and stand
    // only while it runs a part.)
    const CutWindow* cutAt(const Node& n) const SUPPLE_RT {
        return split && !n.live ? nullptr : cut;
    }
    const CutWindow* cutAt(const Edge& e) const SUPPLE_RT {
        return split && e.frontier ? cutAhead : cutAt(nodes[e.to]);
    }
    // A take records what plays (a master, or a rack's Out): it equals the
    // render, so nothing fades while it does.
    bool recordsPlayback = false;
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
    // Realtime error counter (processErrors_; null
    // offline): one per quarantine or continuous run of invalid input to a stage.
    std::atomic<std::uint64_t>* processErrors = nullptr;
};

// What a recorded master records: its output before its own items.
inline const Stereo& recordSignal(const Node& n) SUPPLE_RT { return n.postItems ? n.mix : n.post; }

const Node* findNode(const Plan& p, Id id) SUPPLE_RT;
Node* findNode(Plan& p, Id id) SUPPLE_RT;

}  // namespace supple::engine::detail
