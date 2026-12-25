// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Decoded source audio and what playback reads of it (engine.md): each source
// at the plan's rate, its varispeed, stretch and warp variants, and the
// complete prepared set of a session.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine {

// How a take's audio is played back. `rate` is the rate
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
// The variant a take plays.
MediaVariant variantOf(const model::Take& take);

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
    // Clips whose audio did not fit beside the arrangement's in the budget, in
    // launch order: not prepared, not launchable.
    std::vector<model::Id> clipsSkipped;
};
Result<std::string> sourcePreparationKey(const model::Session& session,
                                         const std::filesystem::path& directory, double rate);
// The in-memory budget for prepared source audio, in samples (all channels).
inline constexpr double kPreparedSampleBudget = static_cast<double>(std::int64_t{1} << 28);
// What preparation holds resident, in samples: each playback variant once. A
// source that plays as it is counts as its own variant, and one that is
// converted is let go afterwards. A warped item counts its rendered span and
// the plain variant it was rendered from, which the cache may keep.
// `arrangement` counts the items' active takes and
// their warp peers; `clips` what the clips' active takes add after them
// (the arrangement first, then the clips in launch order). `clips` is what
// they would all add; `clipsSkipped` are those that do not fit, in order,
// each skipped clip adding nothing (so a later, smaller one may still fit).
// `converting` is the largest decoded source a conversion holds beside its
// result: sources are prepared one at a time, so there is room for one.
// clip.memory refuses an edit that skips any.
struct ResidentSamples {
    double arrangement = 0, clips = 0, converting = 0;
    std::vector<model::Id> clipsSkipped;
};
// The clips in launch order: scene order, then the track tree's display
// order (the masters, each followed depth-first by its children), then id.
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

}  // namespace supple::engine
