// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: modular racks in the render plan (ADR-0062, rack.md#in-the-mixer). A rack
// is a node of its own: sends reach its In modules, its Out modules feed the
// channels whose record input they are, as edges, so compensation and the
// executors' split treat it as any strip. Its module instances live in the
// RackPool across plans, as plug-ins live in the InstancePool.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "playback/executors.h"
#include "playback/plan.h"
#include "rack/plugin_module.h"
#include "supple/engine/realtime.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/schedule.h"

namespace supple::engine::detail {

// What a send's notes come from in a Notes module: 0 and 1 are the timeline and
// the device (MidiEvent::source).
inline std::uint64_t routeNamespace(const Edge& edge) SUPPLE_RT {
    return std::uint64_t{edge.route->n} + 2;
}

// One Notes module's MIDI: its source track's compiled events and a device.
struct NotesFeed {
    rack::host::Notes* notes = nullptr;
    Id id;
    std::vector<std::uint64_t> routes;
    std::optional<Id> source;
    std::vector<TimedEvent> events;  // plan samples at the rack's input, sorted
    std::size_t next = 0;
    ChaseIndex chase;            // over its events
    ChaseState chasing;          // the starts of what its source track plays
    StreamPast past;             // and what an edit changed of its controllers
    std::vector<int> heldNotes;  // of an edited song, for the module; reserved
    PlayerControls controls{true};
    OwnControllers ownControls;
    RestingControllers::Marks left{};  // as Node::midiLeft
    Stage midiStage;
    std::vector<rack::host::MidiEvent> block;  // this block's, reserved
    std::vector<rack::host::MidiEvent> sortScratch;
    MidiOrder order;
    std::optional<std::string> device;  // live input, matched as a MIDI route's
    std::uint64_t ports = 0;
    std::optional<std::string> sourceDevice;
    std::uint64_t sourcePorts = 0;
    int fromChannel = 0, toChannel = 0;
    bool sourceAuto = false;
    std::uint64_t liveGeneration = 0;  // the Notes module's live input (RackPool)
    // The clip launcher: what its source track plays, switched by the same
    // launches at the rack's own position, and the track's clips. While a
    // clip, a stop or a held clip holds the track, the timeline's events pass
    // unplayed; `releaseHeld`: end what the track source holds at the next
    // block's start (the switch).
    LaunchState launch;
    std::vector<ClipPlayer> players;      // the source track's clips; an audio one has no notes
    std::vector<host::Event> clipEvents;  // this block's, reserved
    bool follows = false;                 // its source track has clips: launches reach it
    bool releaseHeld = false;
    bool launchFresh = false;  // as NodeLaunch::fresh
    // An edit brings it to its source track, and the executor has yet to give it what plays there
    // (LaunchQueue::joinFeeds). Until then `launch` is what the listener heard of the track when
    // the plan was published: since the launch that switched at `heardStream` of `heardEpoch`.
    bool joins = false;
    // What it plays as its plan takes over from another in which it followed the same track. None:
    // it didn't, or is new (decideReads).
    std::optional<LaunchReads> reads;
    std::uint64_t heardEpoch = 0;
    std::int64_t heardStream = INT64_MIN;
};
// A module parameter's envelope, read by the schedule once per grid block.
struct RackCurve final : rack::ParamCurve {
    Id envelope;
    std::uint32_t slot = 0;  // in MixSlots::knobEnvelopes
    bool held = false;       // a write pass has the knob: it plays, not the curve (ADR-0061)
    Automation curve;        // plan samples, unshifted
    const struct RackNode* rack = nullptr;
    double at(std::int64_t position) SUPPLE_RT override;
};

// The transport at a grid block, from the plan's time map.
struct RackClock final : rack::Clock {
    const Plan* plan = nullptr;
    const struct RackNode* rack = nullptr;
    script::Transport transport(std::int64_t position) SUPPLE_RT override;
    script::Transport callTransport(std::int64_t position) SUPPLE_RT override;
};

struct NotesOutBinding {
    rack::host::NotesOut* module = nullptr;
    model::Id id;
    std::vector<rack::host::NotesOut::Event> events;  // sized on main, written on audio
    std::array<rack::host::NotesOut::State, rack::kChannels> before{};
    std::size_t count = 0;
    std::int64_t latency = 0;
};

// One Align host module's plan-owned delay state, sized on the main thread
// in prepareRackLatencies and carried across edits in carryRack.
struct AlignBinding {
    model::Id id;
    rack::host::Align* module = nullptr;
    rack::host::Align::State state;
    std::array<std::int64_t, rack::host::kAlignLanes> applied{};
};

struct RackNode {
    Id rack;
    std::vector<Id> modules;  // the patch's, in id order
    std::vector<rack::Instance*> instances;
    std::unique_ptr<rack::Schedule> schedule;
    std::vector<rack::host::Out*> outs;  // Node::rackOuts, in module id order
    std::vector<Id> outIds;
    // For each, what it plays from: the modules and cables ahead of it, as one number.
    std::vector<std::uint64_t> outPatches;
    std::vector<std::int64_t> outLatencies;
    // The step where a new plan makes another patch of it is taken off here (carryRackOuts).
    std::vector<std::array<RestartTail, 2>> outSteps;
    std::vector<rack::host::In*> ins;  // Node::rackIns
    std::vector<Id> inIds;
    // Mod Out modules, in module id order, and their latencies. `modValues[k *
    // kModOutInputs + i]`: input i of Mod Out k at each frame of the block,
    // sized only where a modulation route reads it; `modHeld`, each one's
    // value at the end of the last block this plan ran.
    std::vector<rack::host::ModOut*> modOuts;
    std::vector<Id> modOutIds;
    std::vector<std::int64_t> modOutLatencies;
    std::vector<std::array<std::int64_t, rack::host::kModOutInputs>> modOutInputLatencies;
    std::vector<std::vector<double>> modValues;
    std::vector<double> modHeld;
    // Main-thread snapshot of prepared latencies for rack.get and the UI.
    RackLatencyInfo latencyInfo;
    std::int64_t captureTail = 0;  // extra frames that an offline listener needs
    // This block the modules were the other executor's: Mod Outs held their
    // last values and emitters send nothing.
    bool modStale = false;
    std::vector<NotesFeed> notes;
    std::vector<NotesOutBinding> notesOut;
    std::vector<AlignBinding> aligns;
    std::vector<PluginBinding> plugins;
    void eachStep(auto&& visit) SUPPLE_RT {
        for (auto& steps : outSteps)
            for (RestartTail& tail : steps) visit(tail);
        for (PluginBinding& b : plugins)
            for (RestartTail& tail : b.steps) visit(tail);
    }
    std::vector<std::unique_ptr<RackCurve>> curves;
    RackClock clock;
    std::int64_t origin = 0;  // the absolute timeline sample of plan sample 0
    // While stopped the rack keeps running on its own clock, from where the
    // transport stood (`stoppedAt`, plan samples at its input).
    std::uint64_t midiEpoch = 1;
    bool playing = false, started = false;
    std::int64_t own = 0, stoppedAt = 0;
    // What `own` is ahead of the transport's pass while the rack's input is still in the one
    // before.
    std::int64_t passed = 0;
    // The plan sample at a position of the schedule's: on a line without loop passes, as
    // Plan::songSample and an Automation take it.
    std::int64_t sampleAt(std::int64_t position) const SUPPLE_RT {
        return playing ? position - origin - passed : stoppedAt;
    }
    bool live = false;
    // locate defers shared state changes until owned: what the Notes and what
    // the Note Out modules hold ends, and every module's restart
    // (Instance::restart).
    bool resetNotes = false, resetOutputs = false;
    bool resetModules = false;
    // The song stopped or jumped under a rack someone is heard through
    // (RackLocate::RingOn), and it hasn't heard of it yet.
    bool cut = false;
    // A loop wrapped, and the resets above are due unless someone holds a note:
    // then only the song's end.
    bool wrapped = false;
};

}  // namespace supple::engine::detail
