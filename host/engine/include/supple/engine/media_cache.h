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
#include "supple/audio/audio_store.h"
#include "supple/base/result.h"
#include "supple/model/audio_warp.h"
#include "supple/model/session.h"

namespace supple::engine {
struct FrameInput;
namespace detail {
class DiskReader;
struct Joined;
struct Seam;
struct Seams;
class SplicedTakes;
class SourceAudio;
}  // namespace detail

// How a take's audio is played back. `rate` is the rate
// the clip reads the variant at, one frame per timeline sample:
//  * varispeed — `pitch_mode: "resample"`, `preserve_pitch: false`, or a rate
//    so close to 1 that nobody hears what it does to the pitch — the source is
//    resampled to `rate / speed()`, so reading it at `rate` plays it `speed()`
//    times faster and the pitch follows the rate;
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
        return preservePitch && pitchMode == "signalsmith" &&
               model::needsStretcher(playrate, pitch);
    }
    // Source seconds played per timeline second.
    double speed() const { return playrate * (preservePitch ? 1.0 : std::pow(2.0, pitch / 12.0)); }
};
// The variant a take plays.
MediaVariant variantOf(const model::Take& take);
// The speed of a take whose own audio a master playrate can give back as it is, at the rate that
// undoes that speed: as one recorded at that rate was played. None if nothing would, because it is
// warped, shifted in pitch, or keeps its pitch where the song doesn't.
std::optional<double> recordedSpeed(const model::Session& session, const model::Take& take);
// Whether the two make 1, to where an hour drifts by less than a frame.
inline bool undone(double speed, double rate) { return std::abs(speed * rate - 1) < 1e-9; }

// What one take plays (model/decode thread only).
struct PreparedSource {
    std::shared_ptr<const detail::SourceAudio> data;
    bool itemLocal = false;  // made for the time of the take's item or clip,
    std::int64_t first = 0;  // which begins at this frame of it
    std::optional<Error> error;
    // Its own audio, if the project's playrate undoes its speed (recordedSpeed).
    std::shared_ptr<const detail::SourceAudio> recorded;
    // What is heard of that where the item meets others, from and up to these frames of it.
    std::shared_ptr<const detail::Seams> recordedSeams;
    std::int64_t recordedFrom = 0, recordedTo = 0;
    // Whether its audio begins and ends there. Else it goes on from the one beside it, or into it.
    bool recordedBegins = false, recordedEnds = false;
    // What is heard where `data` is resampled and goes on from another place of it; null: nothing.
    std::shared_ptr<const detail::Seams> seams;
    // From this frame of `data` on nothing is heard of it: an item that doesn't loop has come to
    // the end of its audio, which goes on there for the ones beside it.
    std::int64_t end = INT64_MAX;
    // What the take plays a print of (model::MediaSource::prints). It isn't heard: a playrate's
    // converter reads on into it from beside the take, if a take there has that audio.
    struct Printed {
        model::Id source;
        std::int64_t begin = 0, length = 0;  // frames, from the item's start
        std::int64_t first = 0;              // of `data`
        std::int64_t end = INT64_MAX;
        bool loop = false;
        std::shared_ptr<const detail::SourceAudio> data;  // null: no other take plays it
        std::shared_ptr<const detail::Seams> seams;
        // Whether its file begins and ends with it, and whether it fades there.
        bool fromStart = false, toEnd = false, fadesIn = false, fadesOut = false;
        double gainDb = 0;  // that is in the print
    };
    std::vector<Printed> printed;
};
// Complete immutable source snapshot. Preparation never owns plug-in instances.
struct PreparedSources {
    std::string key;
    double sampleRate = 0;
    model::Session session;  // immutable provenance for source-dependent edits
    std::filesystem::path directory;
    std::map<model::Id, PreparedSource> takes;
    std::map<model::Id, PreparedSource> prints;  // of frozen tracks, by their media source
    // Files that no take plays, but that takes recorded with them should be stretched
    // with, and that can't be read.
    std::map<model::Id, Error> unheard;
    // What was made where stretched audio meets another file (MediaCache::addJoins), by what it was
    // made of. It isn't made again as long as these are there, nor is it found out again where
    // nothing had to be.
    std::map<std::string, std::shared_ptr<const detail::Joined>> joins;
    // What they were made of that no take plays.
    std::vector<std::shared_ptr<const detail::SourceAudio>> heardOnly;
    // How long each file is that they were made of, by what is in it: that names them, and what is
    // decoded from end to end isn't opened again only for it.
    struct Form {
        double sampleRate = 0;
        std::size_t channels = 0;
        std::int64_t frames = 0;
    };
    std::map<std::string, Form> forms;
    // More of them are being made. A plan with these stands still until they have come.
    bool pending = false;
    // False once reading one of them from the disk has failed.
    bool readable() const;
    // Whether all are there, and every file could be read when they were made.
    bool complete() const;
    // Whether they are the ones of `session`, whose key is `asked`, with its files in `folder`. A
    // file that could not be read may be there under another path.
    bool serve(const std::string& asked, const model::Session& session,
               const std::filesystem::path& folder) const;
};
// Names all that the prepared audio depends on: what the takes play and how, and what is in the
// files. It is the same wherever the files are.
Result<std::string> sourcePreparationKey(const model::Session& session,
                                         const std::filesystem::path& directory, double rate);
// Whether the two share everything of a session that its key is made of. Most edits (a fader, a
// plug-in's parameter) leave that alone, and then neither key needs to be computed.
bool playSameMedia(const model::Session& a, const model::Session& b);
// The clips in launch order: scene order, then the track tree's display
// order (the masters, each followed depth-first by its children), then id.
std::vector<model::Id> clipsInLaunchOrder(const model::Session& session);

// Which audio is held in memory and which is read from the disk while it plays
// (docs/specs/disk-audio.md). Sizes are samples, all channels together.
struct MediaCacheOptions {
    // Longer audio is read from the disk.
    std::int64_t streamAbove = std::int64_t{1} << 24;
    // So is the longest of the rest, while the rest would take more than this.
    std::int64_t holdAtMost = std::int64_t{1} << 28;
    // A warped recording of more is stretched to the end of its files, and then not
    // again when an item is trimmed.
    std::int64_t trimAtMost = std::int64_t{1} << 24;
    // Where converted audio is kept; empty: the user's cache folder.
    std::filesystem::path folder;
    // What reads the disk; null: the process's own, which lives as long as
    // something plays from it.
    std::shared_ptr<detail::DiskReader> reader;
};

// Decoded audio and playback variants (model/decode thread only). Sources with a
// known hash share their content; otherwise every use checks
// dev/inode/size/nanosecond-mtime before using cached data. Decoded originals
// are weakly indexed; only a plan or passthrough variant keeps them alive.
class MediaCache {
  public:
    MediaCache() : MediaCache(defaults()) {}
    explicit MediaCache(MediaCacheOptions options) : options_(std::move(options)) {}
    // For a job that renders parts of one project, one after the other. What it stretches
    // together for one of them is kept for the others, and nothing is made again that
    // `known` has, which is what the project plays from, for as long as it does.
    static std::shared_ptr<MediaCache> ofJob(std::shared_ptr<const PreparedSources> known);
    // What `known` has is not made again, for as long as something plays from it.
    void reuse(const PreparedSources& known);

    // Gives a private cache decoded audio that has no file yet (a take rendered
    // for a preview): every use whose contentHash is `hash` builds from `data`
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
    // The same samples to play, held or read from the disk by the file's length.
    Result<std::shared_ptr<const detail::SourceAudio>> open(const std::filesystem::path& path,
                                                            double rate,
                                                            const MediaVariant& variant = {},
                                                            std::string_view contentHash = {});
    // Room for audio that is made before it is read, such as a render on its way
    // to its files: held, or on the disk once it is longer than what is held here.
    static audio::AudioStore scratch();
    static std::filesystem::path scratchFolder();
    // What reads the disk for it.
    std::shared_ptr<detail::DiskReader> reader() const;
    std::size_t size() const { return entries_.size(); }
    // Bound worker-owned reusable variants; outstanding plan leases and
    // supplied audio remain valid.
    void trimVariants(std::size_t samples = std::size_t{1} << 26);
    // `cancelled` is asked around every source and within each conversion of audio
    // that is not held, not within a decode, resample or stretch of what is.
    // Once it says so the result is "job.cancelled" and sources() is unchanged,
    // never a partial set.
    Result<std::shared_ptr<const PreparedSources>> prepareSources(
        const model::Session& session, const std::filesystem::path& directory, double rate,
        const std::function<bool()>& cancelled = {});
    void adoptSources(std::shared_ptr<const PreparedSources> sources) {
        prepared_ = std::move(sources);
    }
    // From then on somebody makes them for this cache on a thread that may wait, and has it adopt
    // them.
    void leaveToWorker() { left_ = true; }
    // Lets go of everything, for another project. The worker stays.
    void clear() {
        const bool left = left_;
        *this = MediaCache{};
        left_ = left;
    }
    // The sources of a plan that is built on the main thread. Where a worker makes them, those
    // there are for the same media are taken over as they are, unreadable ones too: it is asked
    // for them again. Otherwise as prepareSources().
    Result<std::shared_ptr<const PreparedSources>> planSources(
        const model::Session& session, const std::filesystem::path& directory, double rate);
    const std::shared_ptr<const PreparedSources>& sources() const { return prepared_; }
    // Closes every file that plays from the disk, in this cache and any other, so
    // that those under `from` can move to `to`. They are read from there once the
    // returned function is called.
    std::function<void()> letGo(const std::filesystem::path& from,
                                const std::filesystem::path& to) const;

  private:
    friend struct MediaCacheTestAccess;
    using Audio = std::shared_ptr<const detail::SourceAudio>;
    struct File {
        std::filesystem::path path;
        std::string hash;
    };
    class Bundle;
    class Bundled;

    static MediaCacheOptions& defaults();
    // The key of a variant, by its content; an entry found under what the file was
    // known by before it had a hash moves to it.
    Result<std::string> keyOf(const File& file, double rate, const MediaVariant& variant);
    Audio live(const std::string& key);
    // What the project plays under this key.
    Audio known(const std::string& key) const;
    Result<Audio> open(const File& file, double rate, const MediaVariant& variant,
                       const std::function<bool()>& cancelled);
    // What is live already, else held.
    Result<Audio> hold(const File& file, double rate, const MediaVariant& variant);
    Result<Audio> stream(const File& file, double rate, const MediaVariant& variant,
                         const std::function<bool()>& cancelled);
    // Held, or streamed where `streamed` asks for it and the cache folder allows.
    Result<Audio> source(const File& file, double rate, const MediaVariant& variant, bool streamed,
                         double samples, const std::function<bool()>& cancelled);
    // Gives each of its inputs that is played its audio, or says why it has none: it can't be read.
    // Of the others only what is asked for (Bundle::Input::near).
    Status stretch(Bundle& bundle, double rate, bool streamed,
                   const std::function<bool()>& cancelled);

    class HeardFiles;
    class SeamMaker;
    // The file as it is, to read some of it: `whole` if that is what it takes and fits.
    Result<FrameInput> original(const File& file, bool whole,
                                const std::function<bool()>& cancelled);
    // What is heard where the takes `playing` this variant of a file go on from another place of
    // it. One that the file can't be read for any more does without.
    void addSeams(PreparedSources& to, const detail::SplicedTakes& spliced, const File& file,
                  const MediaVariant& variant, const std::vector<model::Id>& playing,
                  HeardFiles& heard, const std::function<bool()>& cancelled);
    // The same where items that are stretched meet those of other files. By what each lies in: a
    // take, or the part of a print (SplicedTakes::Printed::at), which `to` gets no place for.
    using PartSeams = std::map<std::size_t, detail::Seams>;
    struct Through;  // which bundle gives what goes round, or by its markers, where files meet
    Result<PartSeams> addJoins(PreparedSources& to, const detail::SplicedTakes& spliced,
                               const std::set<model::Id>& needed, std::vector<Bundle>& bundles,
                               Bundled& bundled, const Through& through, HeardFiles& heard,
                               const std::function<bool()>& cancelled);
    class JoinMaker;

    MediaCacheOptions options_;
    bool ofJob_ = false;
    std::map<std::string, std::weak_ptr<const detail::Seam>> seams_;
    std::map<std::string, std::weak_ptr<const detail::Joined>> joins_;
    std::map<std::string, PreparedSources::Form> forms_;
    std::map<std::uint64_t, std::weak_ptr<const detail::SourceAudio>> known_;  // by content
    std::map<std::string, std::shared_ptr<const audio::AudioData>> supplied_;  // by identity
    std::map<std::string, std::weak_ptr<const audio::AudioData>> decoded_;
    std::map<std::string, std::shared_ptr<const audio::AudioData>> entries_;
    std::map<std::string, std::weak_ptr<const detail::SourceAudio>> live_;  // what plans play
    std::shared_ptr<const PreparedSources> prepared_;
    bool left_ = false;  // leaveToWorker()
};

}  // namespace supple::engine
