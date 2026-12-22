// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Offline rendering of a session version (spec: docs/specs/engine.md §1, §3).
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
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "supple/base/stop.h"

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/engine/instance_pool.h"
#include "supple/host/clap_host.h"
#include "supple/model/session.h"

namespace supple::rack {
class Catalog;   // module types (ADR-0062)
class Instance;  // a module's state
}  // namespace supple::rack

namespace supple::engine {

// How a take's audio is played back (session-model §1.5). `rate` is the rate
// the clip reads the variant at, one frame per timeline sample:
//  * varispeed — `pitch_mode: "resample"` or `preserve_pitch: false` — the
//    source is resampled to `rate / speed()`, so reading it at `rate` plays
//    it `speed()` times faster and the pitch follows the rate;
//  * stretch — `preserve_pitch` with the `"signalsmith"` mode — the source is
//    stretched (duration / playrate) and transposed by `pitch` semitones with
//    the pitch preserved, deterministically.
// An item with nothing to apply (playrate 1, no pitch) is the plain
// resample, and a `pitch` offset that a resample cannot honour is ignored
// (the compiler warns).
struct MediaVariant {
    double playrate = 1.0;      // 0.01 .. 100
    double pitch = 0.0;         // semitones
    bool preservePitch = true;  // ask for a stretch (needs a stretch mode)
    std::string pitchMode = "signalsmith";

    bool stretch() const {
        return preservePitch && pitchMode == "signalsmith" && (playrate != 1.0 || pitch != 0.0);
    }
    // Source seconds played per timeline second.
    double speed() const { return playrate * (preservePitch ? 1.0 : std::pow(2.0, pitch / 12.0)); }
};

// Immutable decoded audio and playback variants (model/decode thread only).
// Sources with a known hash share their content; otherwise every get checks
// dev/inode/size/nanosecond-mtime before using cached data. Decoded originals
// are weakly indexed; only a plan or passthrough variant keeps them alive.
struct PreparedSource {
    std::shared_ptr<const audio::AudioData> data;
    bool itemLocal = false;
    std::optional<Error> error;
};
// Complete immutable source snapshot. Preparation never owns plug-in instances.
struct PreparedSources {
    std::string key;
    double sampleRate = 0;
    model::Session session;  // immutable provenance for source-dependent edits
    std::map<model::Id, PreparedSource> takes;
    // Clips whose audio did not fit beside the arrangement's in the budget
    // (ADR-0097 "Memory"), in launch order: not prepared, not launchable.
    std::vector<model::Id> clipsSkipped;
};
Result<std::string> sourcePreparationKey(const model::Session& session,
                                         const std::filesystem::path& directory, double rate);
// The in-memory budget for prepared source audio, in samples (all channels).
inline constexpr double kPreparedSampleBudget = static_cast<double>(std::int64_t{1} << 28);
// What preparation holds resident, in samples: each source decoded once and
// each variant of it once. `arrangement` counts the items' active takes and
// their warp peers; `clips` what the clips' active takes add after them
// (ADR-0097 "Memory": the arrangement first, then the clips in launch
// order). `clips` is what they would all add; `clipsSkipped` are those
// that do not fit, in order, each skipped clip adding nothing (so a later,
// smaller one may still fit). clip.memory refuses an edit that skips any.
struct ResidentSamples {
    double arrangement = 0, clips = 0;
    std::vector<model::Id> clipsSkipped;
};
// The clips in launch order (ADR-0097 "Memory"): scene order, then the track
// tree's display order (the masters, each followed depth-first by its
// children), then id.
std::vector<model::Id> clipsInLaunchOrder(const model::Session& session);
ResidentSamples residentSamples(const model::Session& session,
                                const std::filesystem::path& directory, double rate);
class MediaCache {
  public:
    // Gives a private cache decoded audio that has no file yet (a take rendered
    // for a preview): every get() whose contentHash is `hash` builds from `data`
    // instead of reading its path, and the cache holds `data` until it is
    // destroyed (trimVariants keeps it). Only before the cache is first used,
    // and never on the app's live cache. The caller vouches that `data` is what
    // decoding the content named by `hash` would give. Error, with the cache
    // unchanged: "engine.media_supply" (an empty hash; audio that is missing,
    // empty, uneven, non-finite or without a rate; a hash already supplied; a
    // cache already in use).
    Status supply(std::string hash, std::shared_ptr<const audio::AudioData> data);
    // Decoded audio at `rate` (resampled once, then kept; 0: the file's own
    // rate), with `variant` applied (a variant that asks for nothing is the
    // plain resample). The resampler and the stretch are deterministic, so
    // every cache gives the same samples (offline ≡ real time).
    Result<std::shared_ptr<const audio::AudioData>> get(const std::filesystem::path& path,
                                                        double rate = 0,
                                                        const MediaVariant& variant = {},
                                                        std::string_view contentHash = {});
    std::size_t size() const { return entries_.size(); }
    // Bound worker-owned reusable variants; outstanding plan leases and
    // supplied audio remain valid.
    void trimVariants(std::size_t samples = std::size_t{1} << 26);
    // `cancelled` is asked around every source and within each warp, not within
    // a decode, resample or stretch. Once it says so the result is
    // "job.cancelled" and sources() is unchanged, never a partial set.
    Result<std::shared_ptr<const PreparedSources>> prepareSources(
        const model::Session& session, const std::filesystem::path& directory, double rate,
        const std::function<bool()>& cancelled = {});
    void adoptSources(std::shared_ptr<const PreparedSources> sources) {
        prepared_ = std::move(sources);
    }
    const std::shared_ptr<const PreparedSources>& sources() const { return prepared_; }

  private:
    friend struct MediaCacheTestAccess;
    std::map<std::string, std::shared_ptr<const audio::AudioData>> supplied_;  // by identity
    std::map<std::string, std::weak_ptr<const audio::AudioData>> decoded_;
    std::map<std::string, std::shared_ptr<const audio::AudioData>> entries_;
    std::shared_ptr<const PreparedSources> prepared_;
};

// The deadline of a bridged call in an offline render (ADR-0090): a minute,
// thirty times the live path's 2 s, since an offline render loses only time
// by waiting; a hung plug-in still fails the render within it.
inline constexpr int kOfflineBridgeDeadlineMs = 60'000;

// One applied launch of the clip launcher (ADR-0097, engine.md §1.4.2), as
// the engine logs it: at `runningFrame` (stream frames since the play start)
// `track` starts `clip`, returns to the arrangement or stops; `anchorSample`
// (song samples from the plan's start) and `anchorBeat` are the song position
// of that frame, from which the clip's phase runs.
struct LaunchLogEntry {
    enum class Action : std::uint8_t { Clip, Arrangement, Stop };
    std::int64_t runningFrame = 0;
    model::Id track;
    Action action = Action::Clip;
    model::Id clip;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
    std::uint64_t epoch = 0;  // the transport epoch it applied in (the replay ignores it)
    // The scene a scene launch (launch.scene) launched it as; none for a
    // track's own launch, so a commit knows a scene was launched whole
    // without guessing from clips that started together (the replay ignores it).
    std::optional<model::Id> scene;
    // The unwrapped song sample of the switch's boundary: its anchor plus
    // the transport loop passes before it, on the song's own running count
    // (the master playrate's timeline, or the song position at unity), so
    // a capture measures song time between launches under a playrate too
    // (S3 B). At unity it moves with runningFrame (the replay ignores it).
    std::int64_t songFrame = 0;
    bool operator==(const LaunchLogEntry&) const = default;
};

struct OfflineSettings {
    // Playback/stems apply master rate; analysis and item-FX renders opt out.
    bool applyMasterPlayrate = true;
    model::Id master = model::kMaster;  // mix output root, ignored for isolated track taps
    double startSeconds = 0.0;
    double endSeconds = 0.0;   // exclusive; the tail follows
    double tailSeconds = 0.0;  // rendered after endSeconds
    std::uint32_t blockSize = 512;
    // Relative media paths resolve against <projectDir>/<project.media_dir>
    // (or <projectDir> itself when the file is found there).
    std::filesystem::path projectDir;
    MediaCache* media = nullptr;  // null: a cache for this render only
    // The module types racks use (ADR-0062); null: the pool's (the built-in
    // ones unless it was given others).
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
    bool freezeProbe = false;            // prepare and return scheduling metadata only
    double freezeTailLimitSeconds = 2.;  // bounded attempt; caller retries up to 600 s
    bool freezeTail = false;             // reported tail plus a sample-counted silence window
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
    // plug-in (ADR-0090); lifecycle commands get 5/2 of it plus 2 s. Tests
    // shorten it; the product keeps the default.
    int bridgeDeadlineMs = kOfflineBridgeDeadlineMs;
    // Internal (tests, L4 capture): replay these launches, in runningFrame
    // order, from the render's start, which must be the log's play start.
    // The render dialog never sets it: renders play the arrangement only.
    std::vector<LaunchLogEntry> launches;
    // The launches' runningFrame counts song frames from the render's start
    // (a captured_performance's `frame`, engine.md §3.1), not stream frames:
    // under a master playrate each becomes the first stream frame whose song
    // position reaches it, as live placement finds a boundary. At unity the
    // two are the same. Set by a render of a performance, which also refuses
    // a clip past the memory budget (launch.memory at the launch's path).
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
    // which the render wraps at exactly as the live executors do (engine.md
    // §1.4.2). [startSeconds, endSeconds) is then the running time rendered,
    // and the launches' running frames count across the wraps. Not under a
    // master playrate (`render.loop`).
    std::optional<std::pair<double, double>> loop;
    // Internal (midi.preview): locate one cut in song seconds on the
    // same inverse clock as endSeconds. The render still includes the lead-in.
    std::optional<double> cueSeconds;
};

struct OfflineResult {
    std::int64_t freezeLatency = 0, freezeShift = 0, freezeTailFrames = 0;
    audio::AudioData audio;             // master output, stereo, at the project rate
    std::uint32_t outputLatency = 0;    // the compensated master latency (samples)
    std::vector<std::string> warnings;  // e.g. missing plugins rendered as pass-through
    std::vector<std::string> log;       // plugin log lines
    // The compiled graph, one line per track in processing order:
    // "tr_3 in=[tr_2 pre_fader d0 g0.707/0.707] lat_in=0 lat_chain=0 timeline_shift=0".
    // lat_in is the forward arrival diagnostic; timeline_shift schedules the
    // node input at processing position - timeline_shift (ADR-0051).
    std::vector<std::string> graph;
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

// What a render of `track` (renderOffline with OfflineSettings::track)
// reads from `session`, hashed: the closure the renderer keeps (the tracks
// that feed it, the racks whose routes modulate any of them with their home
// tracks, the tracks a kept rack's Notes modules play, and the routes among
// them), with their chains, items, takes, sources, rack modules, cables and
// modulation routes, the envelopes and automation items on any of those, the
// groups of their tracks, the warp peers of its takes (their takes, items and
// media), and the project, tempo, meters and harmonic context. IDs keep their
// spelling, except those `session` has and `original` lacks (a private
// view's own objects, numbered by counters that unrelated creations move),
// which take a range no project reaches; a track outside the closure is not
// read. A background bake compares it at its start and at its commit
// (ADR-0096 M5, review rounds 192 F4 and 193 R1).
std::string upstreamFingerprint(const model::Session& session, model::Id track,
                                const model::Session* original = nullptr);
Result<OfflineResult> renderOffline(const model::Session& session, InstancePool& pool,
                                    const OfflineSettings& settings);

}  // namespace supple::engine
