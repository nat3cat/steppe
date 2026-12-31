// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One plug-in or rack module in a chain, with everything it keeps between
// blocks.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "playback/chase.h"
#include "playback/cut_window.h"
#include "playback/plan_automation.h"
#include "playback/plan_notes.h"
#include "playback/plan_signal.h"
#include "supple/dsp/oversampler.h"
#include "supple/host/instance.h"

namespace supple::engine::detail {

// How a stage's plug-in is mixed: `level` of its output over its delayed input (the wet level), and
// `gate` of that over what its output channels had, which other pins may make another signal
// (0: bypassed). Each goes to what the user set (Stage::wet, Stage::bypass) or, unless a hand holds
// it, to its envelope's curve, which is heard at the stage's output. They are two fades and stay
// two, so that whatever moves one of them, or stops moving it, goes on from where it is. Neither
// gets anywhere sooner than in Plan::smoothFrames: a step does not click.
struct StageCurves {
    Automation wet, bypass;  // in percent, and on from 0.5
    bool holdWet = false, holdBypass = false;
    // Whether they move in this block: then `levels` and `gates` have them frame by frame, else
    // `level` and `gate` are all of it.
    bool moving = false;
    std::vector<float> levels, gates;
};
struct StagePlace {
    // Where they are after the last block, 0..1; -1: at their next value at once.
    double level = -1.0, gate = -1.0;
    // The way to a wet level that was set: a hand's steps are further apart than its frames, so
    // each takes the whole time however small it is.
    double from = 0.0, to = 0.0;
    std::uint32_t left = 0;
    // How much a plug-in that stopped has to run before its latency is full of what is heard now.
    // Until then its gate stays shut.
    std::int64_t behind = 0;
    std::uint32_t returns = 0;  // host::Instance::returns() as it was last seen
};
struct StageLevels : StageCurves, StagePlace {
    float levelAt(std::uint32_t i) const SUPPLE_RT {
        return moving ? levels[i] : static_cast<float>(level);
    }
    float gateAt(std::uint32_t i) const SUPPLE_RT {
        return moving ? gates[i] : static_cast<float>(gate);
    }
    // How much of the plug-in is heard where its output channels had its input.
    float wetAt(std::uint32_t i) const SUPPLE_RT { return levelAt(i) * gateAt(i); }
    // A bypass that comes and goes keeps its plug-in running, so that it is not behind when it is
    // heard again.
    bool staysBypassed() const SUPPLE_RT { return !bypass.active() || bypass.points().size() == 1; }
    template <class Each>
    void eachCurve(Each&& each) {
        each(wet);
        each(bypass);
    }
    // A run starts where the controls and the curves are, as a render does.
    void restart() SUPPLE_RT {
        level = gate = -1.0;
        behind = 0;
    }
};

// One channel of an oversampled plug-in: its half-band resampler, its samples at the high rate
// and, on the way out, a delay there.
struct OversampledChannel {
    std::unique_ptr<dsp::HalfbandOversampler> filter;
    std::vector<float> high;
    MonoDelay pad;
    float last = 0;  // the last sample out of the pad
};

// One channel of a chain between two of its plug-ins, where the step that a new plan makes there is
// taken off (carryMix).
struct ChainStep {
    RestartTail tail;
    // The last frame before the step was taken off, and the block's first one with it.
    float raw = 0, first = 0;

    void run(float* x, std::uint32_t frames) noexcept SUPPLE_RT {
        if (frames == 0) return;
        raw = x[frames - 1];
        tail.run(x, frames);
        first = x[0];
    }
};

struct Stage;
// What the plan has made of it, with the buffers and the delays.
struct StagePlan {
    // In an adoption (matchPlans): the stage of the plan before that it goes on from, in the same
    // chain; or, where its plug-in came from another chain, that one's.
    Stage* was = nullptr;
    const Stage* elsewhere = nullptr;
    enum class Runs : std::uint8_t {
        Anew,   // the plug-in was not in the chain; `was` had the same effect with another, or null
        Again,  // it was, and has been restarted since, or has missed what passed by it
        On,     // it still holds what is on its way through it, but is heard otherwise
        Alike,  // and is heard as before
    } runs = Runs::Anew;
    int rackMidiBase = -1;  // kRoutedNoteBase on a track's note target
    // The MIDI bus (ADR-0068): a note-output stage's ordinal among them
    // (-1: none), its first bus id and its held output notes.
    int busPart = -1;
    bool busMerge = false;
    // It puts no audio out: it runs for its notes or for what it shows of its input (a meter, a
    // sender), and the audio passes it, delayed by its latency.
    bool dryThrough = false;
    // It begins to hear a stream that plays on, and is told what that holds (StageRunning::told).
    bool joins = false;
    bool hears = false;  // it has a main input
    std::int32_t busBase = 0;
    std::vector<BusVoice> busHeld;
    host::Instance* instance = nullptr;  // null: placeholder (pass-through)
    Id fx;
    std::vector<ParamLane> lanes;
    // The own values of parameters that an earlier plan automated and this one doesn't, by CLAP id:
    // sent in its first block, then none.
    std::vector<std::pair<std::uint32_t, double>> returns;
    std::vector<std::uint32_t> laneModRoutes;  // Plan::modEdges indices, by lane
    std::uint32_t laneSlot = 0;  // its first lane's MixSlots::lanes entry (forEachStage order)
    // Modulation (ADR-0096): a slot per parameter any plan has modulated on
    // this FX (InstancePool::modulatedParams), sorted by id, and each slot's
    // routes (Plan::modEdges indices). `modEvents` are reserved per block.
    std::vector<ModParam> mods;
    std::vector<std::uint32_t> modRoutes;
    std::size_t modEvents = 0;
    bool bypass = false, instrument = false;
    bool autoBypassOnSilence = false, processed = false;
    bool faultCleared = false;
    std::int64_t inputLatency = 0;  // stage input's timeline shift, also corrects output events
    bool rateLive = false;
    double wet = 1.0;
    StageLevels levels;
    // Its plug-in is taken out while this plan plays, to restart: what it hears passes by it.
    bool takenOut = false;
    std::int64_t latency = 0;
    std::int64_t reported = 0;  // the plug-in's own part of it, at its rate
    Delay dry;                  // bypassed or partly-dry signal, delayed to match the stage
    Stereo out;
    // The key (ADR-0020): what key edges and key pins bring sums here before the stage runs.
    // `keyMore`: its channels past the pair, as far as one of those names them and the plug-in has
    // them. `keyPtr`: what process() gets, the pair's, then theirs.
    bool keyed = false;
    std::uint32_t keyChannels = 0;  // of the plug-in's (1: the key is mixed to mono)
    Stereo key;
    std::vector<std::vector<float>> keyMore;
    // What keys that a new plan lacks last brought to each, fading out.
    std::vector<FadingStep> keyGone;
    std::vector<const float*> keyPtr;
    float* keyChannel(int c) SUPPLE_RT {
        return c == 0   ? key.l.data()
               : c == 1 ? key.r.data()
                        : keyMore[static_cast<std::size_t>(c - 2)].data();
    }
    // Pins: the channels of its chain (0-based) the plug-in reads, writes (-1: none)
    // and keys from (one for both sides of its key; past the pair -1: none). Pinned stages, and
    // every stage of a chain with more channels than the pair, delay the channels they do not write
    // by their latency (chanDelay, one per channel; in a parallel group, layoutGroup).
    int inPin[2] = {0, 1}, outPin[2] = {0, 1};
    std::size_t inPins = 0, outPins = 0;  // how many the model has (mainChannels)
    // What to do about channels of its main ports that have no pin, for the warning of them.
    const char* unpinnedHint = "";
    // The channel (0-based; -1: silence) of each channel its main input has past the pair,
    // as far as the pins go, and the pointers process() gets then: the pair's, then theirs.
    std::vector<int> inMore;
    std::vector<const float*> inPtr;
    std::vector<int> keyPins;
    bool pinned = false;
    std::vector<MonoDelay> chanDelay;
    Stereo pinBuf;
    // Auxiliary outputs: the channel (0-based; -1: none) each of the
    // plug-in's auxiliary output channels writes, as far as it has them; their
    // buffers for one block and the pointers process() gets.
    std::vector<int> auxOutPin;
    // The first of them that are its main output's own: an effect's mix with what their channels
    // had, as its pair does. An instrument's replace it, as every auxiliary output.
    std::size_t wetOuts = 0;
    std::vector<std::vector<float>> auxOut;
    std::vector<float*> auxOutPtr;
    bool auxWritten = false;  // the plug-in ran this block: its aux outputs are fresh
    std::vector<host::Event> blockEvents;
    std::vector<HeldVoice> voices, pendingVoices;          // bounded input preflight
    std::vector<NoteSource> noteSources, noteSourceIndex;  // immutable compiled identities
    NoteTurns turns;
    std::vector<std::int32_t> sourceIds;  // parallel to this block's inputs
    // A plugin module's stage: its module numbers its notes itself and
    // addresses their expressions and per-note amounts by those ids
    // (music-racks.md#play-a-voice-note-by-note), so they pass unchanged.
    bool ownNoteIds = false;
    std::size_t releases = 0;  // leading addressed releases already use running ids
    std::uint64_t voiceDropped = 0;
    // Modulation events that waited past their grid point for room: a full
    // block, or a bridged block's cut; the engine reports them.
    std::uint64_t modDeferred = 0;
    std::vector<host::OutputEvent> outStorage;
    host::OutputEvents outEvents;
    // PDC policy (fx.pdc): an ignored stage keeps its own dry delay but adds
    // nothing to its chain's compensation.
    bool pdcIgnore = false;
    // Parallel groups (fx.parallel): a stage marked parallel runs beside the
    // one before it on the same input. `group` is the index of the group's
    // first stage (-1: serial), which holds the block's input and sum of each
    // channel of `groupChannels`: those that any of its stages writes.
    // `branch`: the channels this one writes, each with its place there and a
    // delay to the group's latency.
    bool parallel = false;
    int group = -1;
    bool groupEnd = false;
    std::int64_t before = 0;  // compensated latency of its chain ahead of its input
    struct Branch {
        int channel = 0;
        std::size_t at = 0;
        MonoDelay align;
    };
    std::vector<Branch> branch;
    std::vector<int> groupChannels;
    // Each channel of its chain where it comes in, to a parallel group with its first stage.
    // `arrives`: a new plan brought it into a chain that plays, and what it changes at its first
    // frame is the step to take off behind it.
    std::vector<ChainStep> steps;
    bool arrives = false;
    // In a take's chain that a new plan has changed: the frames of its input that it still has to
    // hear before the next block, to be where that block has it (catchUp), how it comes to them,
    // and what it has said meanwhile.
    enum class Enters : std::uint8_t {
        GoesOn,  // they follow what it heard last
        Again,   // it has heard them, or others from about there
        First,   // it has heard nothing yet
    } enters = Enters::GoesOn;
    std::int64_t lacks = 0;
    std::vector<std::vector<float>> groupIn, groupOut;
    // Oversampling (fx.oversampling): the plug-in runs at `os` times the plan
    // rate behind half-band resamplers, one for each channel it is given: its
    // input, its key, and the pair it plays with its auxiliary outputs behind.
    // Its latency is padded by `osPad` samples at the high rate, to a whole
    // number of plan samples. The pointers are what process() gets.
    int os = 1;
    std::int64_t osPad = 0;
    std::vector<OversampledChannel> osIn, osKey, osOut;
    std::vector<const float*> osInPtr, osKeyPtr;
    std::vector<float*> osOutPtr;
};
// What its plug-in was sent last beside the notes, which it keeps wherever it goes.
struct StageSent {
    // The instance and its modulationEpoch() that the memo of Stage::mods was last checked
    // against; a change marks it stale.
    const host::Instance* modHeard = nullptr;
    std::uint32_t modEpoch = 0;
    // A run starts at its next block (a restarting locate, a loop wrap, an offline render's first
    // block: startModulationRun), which sends every slot at its first frame whatever the grid, so
    // what follows a locate off the grid is the offline render's from there. A plan's adoption and
    // a handoff do not set it, and the next block consumes it whether or not the stage's chain runs
    // or sends.
    bool modRunStart = false;
    // The frames until the first value of a run comes out of its routes' delays, which began empty:
    // the plug-in is sent it there, on the grid or not. -1: it has come.
    std::int64_t modArrives = -1;
    // Echoes: the blocks this stage's
    // plug-in has processed, and the parameters whose own gesture it has
    // open. Only lanes send it parameter values, and each lane notes its last
    // sending block (ParamLane::sentBlock). Outside such a gesture, a value
    // it reports for a parameter its lane sent this block or the one before
    // is the host's value repeated, never its edit: it is dropped before the
    // main thread (`dropEchoes`). Fixed sizes: nothing allocates on the audio
    // path.
    static constexpr std::size_t kOpenGestures = 16;
    std::uint64_t blocks = 0;
    std::array<std::uint32_t, kOpenGestures> openGesture{};
    std::size_t openGestures = 0;
};
// How far it has come while it played.
struct StageRunning {
    // What it knows of its track's notes and controllers: the instance that heard them, its resets
    // and its activations then, and whether the pre-FX stream reached it. Another instance, or one
    // that was reset or activated anew, `joins` a stream that plays on, and so does one the stream
    // reaches again (the plug-in that made its notes is bypassed): it alone is told what the stream
    // holds there.
    const host::Instance* told = nullptr;
    std::uint32_t toldResets = 0, toldActivations = 0;
    bool reached = false;
    std::uint32_t activation = 0;  // Instance::activations() when what it holds began
    std::uint32_t nextNoteId = 0;
    // On the MIDI bus in the last block (running, not bypassed: else the bus passes). And for each
    // of its first 8 output ports, the channels (a bit each) its MIDI output has moved a
    // controller, pitch bend or pressure on since it last reset them: what a block whose output is
    // lost resets (ADR-0081).
    bool busLive = false;
    std::array<std::uint16_t, 8> busControllers{};
    // It heard the notes of a take's chain, and since a new plan another does: it is to let go of
    // its voices, and of the controllers that stand away from rest (`leaves`).
    bool letsGo = false;
    ChaseState::Moved leaves{};
    // With autoBypassOnSilence, what a plug-in that sleeps may be waiting for though no event says
    // it: of the transport, and where the song comes in the frame after the last, at its input.
    bool sleeping = false;
    struct ToldSong {
        bool playing = false;
        double tempo = 0;
        std::uint16_t numerator = 0, denominator = 0;
        bool operator==(const ToldSong&) const = default;
    } toldSong;
    double songNext = std::numeric_limits<double>::quiet_NaN();
    std::uint64_t slept = 0;  // the frames since it was last called, asleep
    bool badInput = false;    // it heard invalid samples in the last block, which counts once
};
// Each base goes on into the next plan in its own way (carryMix), so a field belongs in one of
// them, and none here.
struct Stage : StagePlan, StageSent, StageRunning {};

// 0 without a plug-in.
inline std::uint32_t activationNow(const Stage& st) SUPPLE_RT {
    return st.instance ? st.instance->activations() : 0;
}
// The latency a stage adds to its chain's compensation.
inline std::int64_t compLatency(const Stage& st) { return st.pdcIgnore ? 0 : st.latency; }

// The stages of a chain that take what comes to `first` at once, up to the one returned: a parallel
// group, or one alone. And the first of those that end before `end`.
inline std::size_t unitEnd(const std::vector<Stage>& chain, std::size_t first) SUPPLE_RT {
    std::size_t end = first + 1;
    if (chain[first].group < 0) return end;
    while (end < chain.size() && chain[end].group == chain[first].group) ++end;
    return end;
}
inline std::size_t unitStart(const std::vector<Stage>& chain, std::size_t end) SUPPLE_RT {
    const int group = chain[end - 1].group;
    return group < 0 ? end - 1 : static_cast<std::size_t>(group);
}
// A stage's latency as its plug-in has it now. It may have changed since the plan was made, and the
// next one is on its way.
inline std::int64_t latencyNow(const Stage& st) SUPPLE_RT {
    if (!st.instance || st.takenOut) return st.latency;
    const std::int64_t more = std::int64_t{st.instance->activeLatency()} - st.reported;
    return std::max<std::int64_t>(st.latency + more / st.os, 0);
}
inline std::int64_t unitLatency(const std::vector<Stage>& chain, std::size_t first,
                                std::size_t end) SUPPLE_RT {
    std::int64_t most = 0;
    for (std::size_t k = first; k < end; ++k) most = std::max(most, latencyNow(chain[k]));
    return most;
}

}  // namespace supple::engine::detail
