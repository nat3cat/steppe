// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Offline rendering of a session version (spec: docs/specs/render.md).
//
// The session is compiled into a plan: tracks in topological order (sources
// before the tracks they feed), each track summing its
// inputs (routes and children's parent sends, in a fixed order), playing its
// MIDI items into its FX chain, then its typed Console 9 strip stages and
// fader/pan/mute (ADR-0019). Routes tap pre-FX, pre-fader or post-fader. Plugin delay
// compensation schedules sources by their downstream latency, with edge
// padding at fan-outs (ADR-0051). Items, controls and plugin transport share
// that schedule. Trimming the output tap's timeline shift aligns the render
// with the timeline to the sample.
//
// Deterministic: fixed summation order, independent of worker scheduling.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "supple/base/stop.h"

#include "supple/audio/audio_file.h"
#include "supple/base/frames.h"
#include "supple/base/result.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/launch.h"
#include "supple/host/bridge.h"
#include "supple/host/instance.h"
#include "supple/model/session.h"

namespace supple::rack {
class Catalog;   // module types
class Instance;  // a module's state
}  // namespace supple::rack

namespace supple::engine {

class MediaCache;

// The deadline of a bridged call in an offline render: a minute, thirty
// times the live path's 2 s, since an offline render loses only time by
// waiting; a hung plug-in still fails the render within it.
inline constexpr int kOfflineBridgeDeadlineMs = 60'000;

struct OfflineSettings {
    // Playback/stems apply master rate; analysis and item-FX renders opt out.
    bool applyMasterPlayrate = true;
    model::Id master = model::kMaster;  // mix output root, ignored for isolated track taps
    double startSeconds = 0.0;
    double endSeconds = 0.0;   // exclusive; the tail follows
    double tailSeconds = 0.0;  // rendered after endSeconds
    // What its plug-ins are told. Realtime gives what the device would play.
    host::RenderMode renderMode = host::RenderMode::Realtime;
    std::uint32_t blockSize = 512;
    // Relative media paths resolve against <projectDir>/<project.media_dir>
    // (or <projectDir> itself when the file is found there).
    std::filesystem::path projectDir;
    MediaCache* media = nullptr;  // null: a cache for this render only
    // Where the audio goes, block by block, on the render's thread; begun on the
    // caller's. Null: OfflineResult::audio, for ranges that are short by nature
    // (at most 2^28 frames, "engine.too_long").
    FrameSink* sink = nullptr;
    // The module types racks use; null: the pool's (the built-in ones unless
    // it was given others).
    std::shared_ptr<const rack::Catalog> modules;
    // Threads rendering the graph; 0: every allowed CPU but two. The output is
    // identical for any count.
    unsigned threads = 0;
    // Select one track's output without its sends or master processing.
    std::optional<model::Id> track;
    // An isolated audition of a private note selection. Ignore mute gates
    // on this tap and exclude other tracks' MIDI sends into the player.
    bool auditionNotes = false;
    // Internal freeze capture: full graph schedule, pre-fader main + auxiliaries.
    std::optional<model::Id> freezeTrack;
    // Prepares the plug-ins, reads no audio, and gives the scheduling alone.
    bool freezeProbe = false;
    // Instead of tailSeconds: a second more than anything is heard. It is waited for until the
    // tail its plug-ins report is over, within 600 s, or where that has no end, until nothing came
    // for ten seconds; what still sounds two minutes after the end never stops by itself.
    bool freezeTail = false;
    // Items that aren't heard. They still have their say in how others sound: what is stretched
    // with those, and what those go on from and to where they meet (docs/specs/playrate.md).
    std::set<model::Id> leftOut;
    // Items whose fades aren't heard, though they sound as what fades does where they meet others.
    std::set<model::Id> unfaded;
    // Render through the master with this track as the exclusive solo source.
    std::optional<model::Id> throughMaster;
    model::Tap tap = model::Tap::PostFader;
    std::shared_ptr<const std::atomic<bool>> cancelFlag;  // checked between offline blocks
    std::shared_ptr<std::atomic<double>> progressFlag;
    // Optional worker-side publication, at most once per 500 ms plus final.
    std::function<void(double)> progress;
    double progressBase = 0.0, progressScale = 1.0;
    supple::StopToken stopToken;
    // How long a bridged call may go unanswered before the render fails its
    // plug-in; lifecycle commands get 5/2 of it plus 2 s. Tests shorten it;
    // the product keeps the default.
    int bridgeDeadlineMs = kOfflineBridgeDeadlineMs;
    // Internal (tests, L4 capture): replay these launches, in runningFrame
    // order, from the render's start, which must be the log's play start.
    // The render dialog never sets it: renders play the arrangement only.
    std::vector<LaunchLogEntry> launches;
    // The launches' runningFrame counts song frames from the render's start
    // (a captured_performance's `frame`, render.md), not stream frames:
    // under a master playrate each becomes the first stream frame whose song
    // position reaches it, as live placement finds a boundary. At unity the
    // two are the same. Set by a render of a performance.
    bool launchesInSong = false;
    // Internal (rack.probe, rack.capture): when set, the render appends one row,
    // (running frame, song seconds), at the start of every block it processes, in running-frame
    // order: the song position that frame plays, through the master playrate's clock (the start
    // plus the frame over the rate at unity). A listener records running frames, and under a
    // playrate they are not song time.
    std::vector<std::pair<std::int64_t, double>>* songClock = nullptr;
    // For display only. Keep just block starts, even at rapid changes
    // of playrate. The normal probe clock also resolves within each block.
    bool blockClockOnly = false;
    // Internal (tests): the transport loop, timeline seconds [start, end),
    // which the render wraps at exactly as the live executors do
    // (launcher.md). [startSeconds, endSeconds) is then the running time rendered,
    // and the launches' running frames count across the wraps. Not under a
    // master playrate (`render.loop`).
    std::optional<std::pair<double, double>> loop;
    // Internal (midi.preview): locate one cut in song seconds on the
    // same inverse clock as endSeconds. The render still includes the lead-in.
    std::optional<double> cueSeconds;
};

struct OfflineResult {
    std::int64_t freezeLatency = 0, freezeShift = 0, freezeTailFrames = 0;
    audio::AudioData audio;             // at the project rate; none when it went to a sink
    std::int64_t frames = 0;            // of the audio, wherever it went
    std::uint32_t outputLatency = 0;    // the compensated master latency (samples)
    std::vector<std::string> warnings;  // e.g. missing plugins rendered as pass-through
    std::vector<std::string> log;       // plugin log lines
    // Each plugin's read-only values (meters, readouts) as the render ended,
    // by FX id, for the plugins that have any (instanceReadouts).
    std::map<std::string, json::Value> meters;
    // First output frame at or after cueSeconds, within [0, contentFrames].
    // Zero when no cue requested. Independent of compensated latency.
    std::int64_t cueFrame = 0;
};

// An instance's read-only parameters as they stand: a semantic plugin's by
// patch key in physical units (a choice by its key), any other's by name as
// CLAP values. Main thread.
Result<json::Value> instanceReadouts(host::Instance& in);

Result<OfflineResult> renderOffline(const model::Session& session, InstancePool& pool,
                                    const OfflineSettings& settings);

}  // namespace supple::engine
