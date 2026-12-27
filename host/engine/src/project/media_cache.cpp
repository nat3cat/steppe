// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/media_cache.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "disk/audio_files.h"
#include "disk/page_sources.h"
#include "disk/source_audio.h"
#include "playrate/clip_pass.h"
#include "playrate/stretch.h"
#include "project/media_files.h"
#include "supple/base/files.h"
#include "supple/dsp/dsp.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/model/take_owner.h"
#include "supple/time/timeline.h"

namespace supple::engine {

using detail::DiskStream;
using detail::FilePages;
using detail::SourceAudio;

namespace {
// What is held is counted in vectors and played by their index; what is read
// from the disk has a slot in memory for every page.
constexpr double kMostHeldFrames = static_cast<double>(std::int64_t{1} << 28);
constexpr double kMostStreamedFrames = static_cast<double>(model::kMaxMediaFrames);
constexpr int kMostTogether = 128;  // channels that go through one stretcher

Result<std::string> mediaIdentity(const std::filesystem::path& path, std::string_view hash) {
    if (!hash.empty()) return "hash:" + std::string(hash);
    const auto identity = fileIdentity(path);
    if (!identity)
        return Error("engine.media_missing", "cannot inspect media " + path.string(), {},
                     "restore the source file or import an existing audio_file");
    return *identity;
}

// The same for a name that lasts longer than this process.
std::string lastingIdentity(const std::filesystem::path& path, std::string_view hash) {
    if (!hash.empty()) return "hash:" + std::string(hash);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    const auto time = std::filesystem::last_write_time(path, ec);
    return "file:" + pathToUtf8(path) + "|" + std::to_string(size) + "|" +
           std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

std::string variantName(double rate, const MediaVariant& variant) {
    const bool stretch = variant.stretch();
    const bool pitched = stretch || !variant.preservePitch;
    return "@" + json::formatDouble(rate) + (stretch ? "|s" : "|r") + "|" +
           json::formatDouble(variant.playrate) + "|" +
           json::formatDouble(pitched ? variant.pitch : 0.0);
}

Error tooLong() {
    return Error("engine.media_too_long",
                 "played this slowly, this media lasts longer than can be prepared", {},
                 "use a playrate closer to 1");
}
Error preparationCancelled() {
    return Error("job.cancelled", "source preparation cancelled", {},
                 "retry for the current version");
}

// Frames of a page source or a conversion, interleaved into a file.
Status append(audio::WavStreamWriter& file, const float* const* channels, std::size_t first,
              std::size_t channelCount, std::size_t frames, std::vector<float>& scratch) {
    scratch.resize(frames * channelCount);
    for (std::size_t c = 0; c < channelCount; ++c)
        for (std::size_t n = 0; n < frames; ++n)
            scratch[n * channelCount + c] = channels[first + c][n];
    return file.append(scratch.data(), frames);
}

FrameInput inputOf(const std::shared_ptr<const SourceAudio>& audio) {
    return {audio->sampleRate(), audio->channels(), audio->frames(),
            [audio](std::int64_t first, std::size_t count, float* const* out) {
                return audio->read(first, count, out);
            }};
}

// All of it in memory.
Result<std::shared_ptr<const audio::AudioData>> whole(
    const std::shared_ptr<const SourceAudio>& audio) {
    if (audio->held()) return audio->held();
    auto data = std::make_shared<audio::AudioData>();
    data->sampleRate = audio->sampleRate();
    data->truncated = audio->truncated();
    const auto frames = static_cast<std::size_t>(audio->frames());
    std::vector<float*> out;
    for (std::size_t c = 0; c < audio->channels(); ++c)
        out.push_back(data->channels.emplace_back(frames).data());
    SUPPLE_TRY(audio->read(0, frames, out.data()));
    return std::shared_ptr<const audio::AudioData>(std::move(data));
}

// A file made for this source, kept for as long as it may be read. Somebody else
// may delete it all the same: then it only has to be made again.
class ConvertedPages final : public detail::PageSource {
  public:
    ConvertedPages(detail::AudioFile file, std::unique_ptr<FilePages> pages)
        : file_(std::move(file)), pages_(std::move(pages)) {}
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        auto done = pages_->read(first, count, out);
        std::error_code ec;
        if (!done && !std::filesystem::exists(*file_, ec))
            return Error("media.cache", "converted audio was deleted: " + file_->string(), {},
                         "try again: it is made again from the source");
        return done;
    }
    void close() override { pages_->close(); }

  private:
    detail::AudioFile file_;
    std::unique_ptr<FilePages> pages_;
};
struct OpenedFile {
    std::unique_ptr<detail::PageSource> pages;
    double sampleRate = 0;
    std::size_t channels = 0;
    std::int64_t frames = 0;
    bool truncated = false;
};
// The converted files `names`, as sources, or the first `needed` of them. One that does
// not hold what it should is made again, once.
Result<std::vector<OpenedFile>> converted(const std::filesystem::path& folder,
                                          const std::vector<std::string>& names, double bytes,
                                          const detail::AudioFiles::Make& make,
                                          std::size_t needed = SIZE_MAX) {
    detail::AudioFiles cache(folder.empty() ? detail::AudioFiles::userFolder() : folder);
    for (int attempt = 0;; ++attempt) {
        auto files =
            cache.files(names, static_cast<std::uint64_t>(std::max(bytes, 0.)), make, needed);
        if (!files) return std::move(files).error();
        std::vector<OpenedFile> opened;
        std::optional<Error> bad;
        for (const detail::AudioFile& file : *files) {
            auto pages = FilePages::open(*file, true);
            if (pages && !(*pages)->truncated()) {
                FilePages& p = **pages;
                opened.push_back({nullptr, p.sampleRate(), p.channels(), p.frames(), false});
                opened.back().pages = std::make_unique<ConvertedPages>(file, std::move(*pages));
                continue;
            }
            bad = pages ? Error("media.cache", "a converted file is cut short") : pages.error();
            cache.discard(file);
        }
        if (!bad) return opened;
        if (attempt > 0) return *bad;
    }
}

// A media file that can be read from the middle: the file, or for a format that
// has to be decoded from its start, what that gives.
Result<OpenedFile> openMedia(const std::filesystem::path& path, const std::string& hash,
                             const std::filesystem::path& folder,
                             const std::function<bool()>& cancelled) {
    auto direct = FilePages::open(path, !hash.empty());
    if (direct) {
        FilePages& p = **direct;
        OpenedFile file{nullptr, p.sampleRate(), p.channels(), p.frames(), p.truncated()};
        file.pages = std::move(*direct);
        return file;
    }
    if (direct.error().code != "audio.sequential") return std::move(direct).error();
    const auto info = audio::inspect(path);
    const double bytes =
        info ? static_cast<double>(info->frames) * info->channels * sizeof(float) : 0.;
    auto files = converted(
        folder, {"decoded-1|" + lastingIdentity(path, hash)}, bytes,
        [&](std::span<detail::AudioFiles::Output> outputs) -> Status {
            detail::AudioFiles::Output& output = outputs.front();
            audio::DecodeSink sink;
            sink.begin = [&](double rate, int channels, std::int64_t) {
                return output.open(rate, static_cast<std::size_t>(channels));
            };
            sink.frames = [&](std::span<const float> run) {
                return output.writer.append(run.data(), run.size() / output.writer.channels());
            };
            sink.stop = cancelled;
            const auto before = fileIdentity(path);
            auto decoded = audio::decodeAudio(path, sink);
            if (!decoded)
                return decoded.error().code == "audio.cancelled" ? preparationCancelled()
                                                                 : decoded.error();
            if (hash.empty() && fileIdentity(path) != before)
                return Error("engine.media_changed",
                             "media changed while decoding " + path.string(), {},
                             "finish editing the source file, then reload the project or reimport "
                             "audio_file");
            return okStatus();
        });
    if (!files) return std::move(files).error();
    return std::move(files->front());
}
}  // namespace

std::filesystem::path MediaCache::scratchFolder() {
    auto folder = defaults().folder;
    if (folder.empty()) folder = detail::AudioFiles::userFolder();
    if (std::error_code ec; folder.empty()) folder = std::filesystem::temp_directory_path(ec);
    return folder;
}

audio::AudioStore MediaCache::scratch() {
    return audio::AudioStore(scratchFolder(), defaults().streamAbove);
}

MediaCacheOptions& MediaCache::defaults() {
    static MediaCacheOptions options;
    return options;
}

std::shared_ptr<detail::DiskReader> MediaCache::reader() const {
    return options_.reader ? options_.reader : detail::DiskReader::shared();
}

std::function<void()> MediaCache::letGo(const std::filesystem::path& from,
                                        const std::filesystem::path& to) const {
    const auto disk = reader();
    disk->pause();
    return [=] { disk->resume(from, to); };
}

MediaVariant variantOf(const model::Take& take) {
    return {take.playrate > 0.0 ? take.playrate : 1.0, take.pitch, take.preservePitch,
            take.pitchMode};
}

std::optional<double> recordedSpeed(const model::Session& s, const model::Take& take) {
    const bool keeps = model::keepsPitch(take);
    const double speed = variantOf(take).speed();
    if (keeps != s.project->playrate.preservePitch || (keeps && take.pitch != 0) || speed == 1 ||
        !(speed >= 1 / model::kMaxPlayrate && speed <= 1 / model::kMinPlayrate) ||
        model::activeWarp(take))
        return std::nullopt;
    return speed;
}

namespace {
bool playsRecorded(const model::Session& s, const model::Take& take) {
    const auto speed = recordedSpeed(s, take);
    return speed && undone(*speed, s.project->playrate.rate) && !model::activePlayrateEnvelope(s);
}
}  // namespace

Status MediaCache::supply(std::string hash, std::shared_ptr<const audio::AudioData> data) {
    const auto refuse = [](std::string message, std::string hint) {
        return Error("engine.media_supply", std::move(message), {}, std::move(hint));
    };
    if (hash.empty())
        return refuse("supplied audio needs a content hash", "give the hash its media source has");
    if (!data || data->frames() == 0 || !std::isfinite(data->sampleRate) || data->sampleRate <= 0)
        return refuse("supplied audio is empty or has no sample rate",
                      "give decoded audio with at least one frame");
    for (const auto& channel : data->channels) {
        if (channel.size() != data->frames())
            return refuse("supplied audio has channels of different lengths",
                          "give every channel the same number of frames");
        if (!std::all_of(channel.begin(), channel.end(), [](float v) { return std::isfinite(v); }))
            return refuse("supplied audio has non-finite samples", "give finite samples only");
    }
    // Later, a variant or a prepared set could already hold other audio for it.
    if (!entries_.empty() || !decoded_.empty() || !live_.empty() || prepared_)
        return refuse("the media cache is already in use",
                      "supply audio to a new private cache before anything reads from it");
    if (!supplied_.try_emplace("hash:" + hash, std::move(data)).second)
        return refuse("audio was already supplied for " + hash, "supply each hash once");
    return okStatus();
}

Result<std::shared_ptr<const audio::AudioData>> MediaCache::get(const std::filesystem::path& path,
                                                                double rate,
                                                                const MediaVariant& variant,
                                                                std::string_view contentHash) {
    // Never called by either executor: un-hashed media is stat'ed at plan
    // preparation, and immutable buffers are leased by each prepared plan.
    const auto found = keyOf({path, std::string(contentHash)}, rate, variant);
    if (!found) return found.error();
    const std::string& key = *found;
    const auto identity = mediaIdentity(path, contentHash);
    if (!identity) return identity.error();
    const bool stretch = variant.stretch();
    if (auto it = entries_.find(key); it != entries_.end()) return it->second;
    // Reuse originals only while something actually leases them. Prune on
    // variant misses so cache hits do not scan all live passthrough entries.
    std::erase_if(decoded_, [](const auto& entry) { return entry.second.expired(); });
    std::shared_ptr<const audio::AudioData> data;
    if (auto supplied = supplied_.find(*identity); supplied != supplied_.end())
        data = supplied->second;
    else if (auto decoded = decoded_.find(*identity); decoded != decoded_.end())
        data = decoded->second.lock();
    if (!data) {
        auto read = audio::readAudio(path);
        if (!read) return std::move(read).error();
        // An external replacement during decode must not label new samples
        // with the old file identity. Leave cached/leased buffers untouched.
        if (contentHash.empty()) {
            auto after = mediaIdentity(path, {});
            if (!after) return after.error();
            if (*after != *identity)
                return Error("engine.media_changed",
                             "media changed while decoding " + path.string(), {},
                             "finish editing the source file, then reload the project or reimport "
                             "audio_file");
        }
        data = std::make_shared<const audio::AudioData>(std::move(*read));
        decoded_.insert_or_assign(*identity, data);
    }
    const double planRate = rate > 0 ? rate : data->sampleRate;
    const double targetRate = stretch ? planRate : planRate / variant.speed();
    const double frames = static_cast<double>(data->frames()) * (targetRate / data->sampleRate) /
                          (stretch ? variant.playrate : 1.0);
    if (!(frames <= kMostHeldFrames)) return tooLong();
    if (targetRate > 0 && data->sampleRate != targetRate) {
        auto resampled = audio::resample(*data, targetRate);
        if (!resampled) return std::move(resampled).error();
        data = std::make_shared<const audio::AudioData>(std::move(*resampled));
    }
    if (stretch) {
        auto stretched = stretchAudio(*data, variant.playrate, variant.pitch);
        if (!stretched) return std::move(stretched).error();
        data = std::make_shared<const audio::AudioData>(std::move(*stretched));
    }
    entries_.emplace(key, data);
    return data;
}

Result<std::string> MediaCache::keyOf(const File& file, double rate, const MediaVariant& variant) {
    const auto identity = mediaIdentity(file.path, file.hash);
    if (!identity) return identity.error();
    const std::string name = variantName(rate, variant);
    std::string key = *identity + name;
    // A recording gets its hash once it is written, while it already plays.
    if (!file.hash.empty() && !entries_.contains(key) && !live(key))
        if (const auto known = fileIdentity(file.path)) {
            if (const auto it = entries_.find(*known + name); it != entries_.end())
                entries_.emplace(key, it->second);
            if (auto audio = live(*known + name)) live_.insert_or_assign(key, audio);
            if (const auto it = decoded_.find(*known); it != decoded_.end())
                decoded_.try_emplace(*identity, it->second);
        }
    return key;
}

std::shared_ptr<MediaCache> MediaCache::ofJob(std::shared_ptr<const PreparedSources> known) {
    auto cache = std::make_shared<MediaCache>();
    cache->ofJob_ = true;
    if (known) cache->reuse(*known);
    return cache;
}

void MediaCache::reuse(const PreparedSources& known) {
    for (const auto* played : {&known.takes, &known.prints})
        for (const auto& [id, source] : *played)
            for (const auto& audio : {source.data, source.recorded})
                if (audio && audio->content() != 0)
                    known_.insert_or_assign(audio->content(), audio);
}

MediaCache::Audio MediaCache::known(const std::string& key) const {
    if (known_.empty()) return nullptr;
    const auto it = known_.find(detail::contentId(key));
    auto audio = it == known_.end() ? nullptr : it->second.lock();
    return audio && !(audio->stream() && audio->stream()->failed()) ? audio : nullptr;
}

MediaCache::Audio MediaCache::live(const std::string& key) {
    const auto it = live_.find(key);
    auto audio = it == live_.end() ? nullptr : it->second.lock();
    // One that could not be read is opened again: the file may be back.
    if (audio && audio->stream() && audio->stream()->failed()) audio.reset();
    if (!audio && it != live_.end()) live_.erase(it);
    return audio;
}

Result<MediaCache::Audio> MediaCache::hold(const File& file, double rate,
                                           const MediaVariant& variant) {
    const auto key = keyOf(file, rate, variant);
    if (!key) return key.error();
    if (auto audio = live(*key)) return audio;
    if (auto audio = known(*key)) return audio;
    auto data = get(file.path, rate, variant, file.hash);
    if (!data) return data.error();
    auto audio = std::make_shared<const SourceAudio>(std::move(*data), detail::contentId(*key));
    live_.insert_or_assign(*key, audio);
    return Audio(std::move(audio));
}

Result<MediaCache::Audio> MediaCache::stream(const File& file, double rate,
                                             const MediaVariant& variant,
                                             const std::function<bool()>& cancelled) {
    const auto key = keyOf(file, rate, variant);
    if (!key) return key.error();
    if (auto audio = live(*key); audio && audio->stream()) return audio;
    if (auto audio = known(*key)) return audio;
    OpenedFile opened;
    double target = 0;
    if (variant.stretch()) {
        // From the plain variant, as get() does: at once while both fit in memory.
        auto plain = open(file, rate, {}, cancelled);
        if (!plain) return plain.error();
        const Audio input = *plain;
        if (input->empty())
            return Error("engine.stretch", "there is no audio to stretch", {},
                         "the source file has no frames");
        const double channels = static_cast<double>(input->channels());
        const double result = static_cast<double>(input->frames()) / variant.playrate;
        if (!(result <= kMostStreamedFrames)) return tooLong();
        const bool fits = (static_cast<double>(input->frames()) + result) * channels <=
                          static_cast<double>(options_.holdAtMost);
        const std::string name = (fits ? "stretch-1|" : "stretch-long-1|") +
                                 lastingIdentity(file.path, file.hash) +
                                 variantName(input->sampleRate(), variant);
        auto files = converted(
            options_.folder, {name}, result * channels * sizeof(float),
            [&](std::span<detail::AudioFiles::Output> outputs) -> Status {
                detail::AudioFiles::Output& output = outputs.front();
                SUPPLE_TRY(output.open(input->sampleRate(), input->channels()));
                std::vector<float> scratch;
                const FrameOutput write = [&](const float* const* run, std::size_t frames) {
                    return append(output.writer, run, 0, input->channels(), frames, scratch);
                };
                if (!fits)
                    return stretchLong(inputOf(input), variant.playrate, variant.pitch, write,
                                       cancelled);
                auto data = whole(input);
                if (!data) return data.error();
                auto stretched = stretchAudio(**data, variant.playrate, variant.pitch);
                if (!stretched) return stretched.error();
                const std::vector<const float*> pointers = stretched->pointers();
                constexpr std::size_t kRun = std::size_t{1} << 16;
                for (std::size_t at = 0; at < stretched->frames(); at += kRun) {
                    std::vector<const float*> run = pointers;
                    for (const float*& channel : run) channel += at;
                    SUPPLE_TRY(write(run.data(), std::min(kRun, stretched->frames() - at)));
                }
                return okStatus();
            });
        if (!files) return std::move(files).error();
        opened = std::move(files->front());
        target = input->sampleRate();
        opened.sampleRate = target;  // the file rounds it
        opened.truncated = input->truncated();
    } else {
        auto media = openMedia(file.path, file.hash, options_.folder, cancelled);
        if (!media) return std::move(media).error();
        opened = std::move(*media);
        target = (rate > 0 ? rate : opened.sampleRate) / variant.speed();
        if (!(static_cast<double>(opened.frames) * (target / opened.sampleRate) <=
              kMostStreamedFrames))
            return tooLong();
        if (target != opened.sampleRate) {
            auto pages = std::make_unique<detail::ResampledPages>(
                std::move(opened.pages), opened.channels, opened.frames, opened.sampleRate, target);
            opened.frames = pages->frames();
            opened.pages = std::move(pages);
        }
    }
    auto audio = std::make_shared<const SourceAudio>(
        std::make_shared<DiskStream>(reader(), std::move(opened.pages), opened.channels,
                                     opened.frames),
        target, opened.truncated, detail::contentId(*key));
    live_.insert_or_assign(*key, audio);
    return Audio(std::move(audio));
}

Result<MediaCache::Audio> MediaCache::source(const File& file, double rate,
                                             const MediaVariant& variant, bool streamed,
                                             double samples,
                                             const std::function<bool()>& cancelled) {
    if (!streamed || (!file.hash.empty() && supplied_.contains("hash:" + file.hash)))
        return hold(file, rate, variant);
    auto audio = stream(file, rate, variant, cancelled);
    // A cache folder that is full, or not there, costs memory instead.
    if (!audio && audio.error().code == "media.cache" &&
        samples <= static_cast<double>(options_.holdAtMost))
        return hold(file, rate, variant);
    return audio;
}

Result<MediaCache::Audio> MediaCache::open(const std::filesystem::path& path, double rate,
                                           const MediaVariant& variant,
                                           std::string_view contentHash) {
    return open(File{path, std::string(contentHash)}, rate, variant, {});
}

Result<MediaCache::Audio> MediaCache::open(const File& file, double rate,
                                           const MediaVariant& variant,
                                           const std::function<bool()>& cancelled) {
    double samples = 0;
    if (const auto info = audio::inspect(file.path))  // reading it says what is wrong
        samples = static_cast<double>(info->frames) * info->channels *
                  (rate > 0 ? rate / info->sampleRate : 1.) / variant.speed();
    return source(file, rate, variant, samples > static_cast<double>(options_.streamAbove), samples,
                  cancelled);
}

void MediaCache::trimVariants(std::size_t samples) {
    std::size_t retained = 0;
    for (auto entry = entries_.begin(); entry != entries_.end();) {
        const auto count = entry->second->frames() * entry->second->channelCount();
        if (count > samples - std::min(samples, retained))
            entry = entries_.erase(entry);
        else {
            retained += count;
            ++entry;
        }
    }
    std::erase_if(decoded_, [](const auto& entry) { return entry.second.expired(); });
    std::erase_if(live_, [](const auto& entry) { return entry.second.expired(); });
}

namespace {
// What of a take decides how its source sounds: gain, effects, mutes and hits
// come after it.
model::Take soundOf(const model::Take& take) {
    model::Take t = take;
    t.transients.reset();
    t.music.reset();
    t.rackCapture.reset();  // a link (ADR-0156) is provenance only
    t.chain.clear();
    t.takeMarkers.clear();
    t.name.clear();
    t.gainDb = t.pan = 0;
    t.phaseInvert = false;
    t.channelMode = model::ChannelMode::Normal;
    return t;
}
// The item holding a take, through each take's owner found once
// (model::TakeOwners) rather than by a search per take.
const model::Item* ownerOf(const model::Session& s, const model::TakeOwners& owners, model::Id id) {
    const auto owner = owners.of(id);
    return owner ? s.items.find(*owner) : nullptr;
}
// Where the item of a warped take lies on the project's frames, counted from the one
// its first marker is on.
struct WarpedSpan {
    std::int64_t first, end;
};
WarpedSpan warpedSpan(const model::ItemSpan& item, const model::Take& take, double rate) {
    // Items of takes recorded together reach the marker from different places. Its frame
    // is the same for all, also when it is half way between two.
    const double at = (item.startSec + take.stretchMarkers.front().itemPos) * rate;
    const auto marker = static_cast<std::int64_t>(std::floor(at + .5 + 1e-4));
    return {time::samplesAt(item.startSec, rate) - marker,
            time::samplesAt(item.endSec, rate) - marker};
}
// An edit may have moved the markers of one take a little on the last digit, which must
// not make another run of the same.
double rounded(double seconds) { return std::round(seconds * 1e9) / 1e9; }
// What the first file of a run is read by: the map of `take`, the one that `run` is told
// for, in a buffer that begins `first` frames after its first marker.
model::Take runMap(const model::Take& take, const model::StretchedRun& run, std::int64_t first,
                   double rate) {
    model::Take map;
    map.playrate = take.playrate;
    map.pitch = take.pitch;
    map.preservePitch = take.preservePitch;
    map.pitchMode = take.pitchMode;
    if (!model::activeWarp(take)) return map;
    const auto& marker = take.stretchMarkers.front();
    const double at = rounded(marker.sourcePos + run.files.front().offset);
    for (const auto& m : take.stretchMarkers)
        map.stretchMarkers.push_back(
            {at + rounded(m.sourcePos - marker.sourcePos),
             rounded(m.itemPos - marker.itemPos) - static_cast<double>(first) / rate, m.slope});
    map.startOffset = model::audioSourceAt(map, 0);
    return map;
}
}  // namespace
Result<std::string> sourcePreparationKey(const model::Session& s, const std::filesystem::path& dir,
                                         double rate) {
    json::Value key = json::Value::array();
    key.push_back(rate);
    // A save may move the files, or go into another folder, while they play. Without a hash the
    // file itself says what is in it, which also catches changes from outside.
    const auto fileKey = [&](const model::MediaSource& md) {
        json::Value known = model::toJson(md);
        known.asObject().erase("path");
        json::Value file = json::Value::array();
        file.push_back(std::move(known));
        if (md.hash.empty())
            file.push_back(fileIdentity(detail::mediaFile(s, md, dir)).value_or("missing"));
        return file;
    };
    // Whether a take plays them or not, they have a say in how others sound.
    for (const auto& e : s.media)
        if (!e.value->recording.empty()) {
            key.push_back(e.id.str());
            key.push_back(fileKey(*e.value));
        }
    // What a take plays, and what it was warped with.
    const auto addFiles = [&](json::Value& to, const model::Take& take) {
        to.push_back(fileKey(*s.media.find(*take.source)));
        for (const auto& file : take.warpedWith) to.push_back(fileKey(*s.media.find(file.source)));
    };
    const model::TakeOwners owners(s);
    for (const auto& e : s.takes) {
        const auto& t = *e.value;
        const auto* md = t.source ? s.media.find(*t.source) : nullptr;
        const auto* it = ownerOf(s, owners, e.id);
        if (!md || !it) continue;
        key.push_back(e.id.str());
        key.push_back(it->activeTake == e.id);
        key.push_back(it->activeTake == e.id && playsRecorded(s, t));
        key.push_back(model::toJson(soundOf(t)));
        const auto span = model::itemSpan(s, *it);
        key.push_back(span.endSec - span.startSec);
        key.push_back(it->loop);
        if (md->recording != model::kRecordingUnknown && model::activeWarp(t)) {
            const WarpedSpan frames = warpedSpan(span, t, rate);
            key.push_back(frames.first);
            key.push_back(frames.end);
        }
        addFiles(key, t);
    }
    for (const auto& e : s.tracks)
        if (const auto& freeze = e.value->freeze)
            if (const auto* md = s.media.find(freeze->source)) {
                key.push_back(freeze->source.str());
                key.push_back(fileKey(*md));
            }
    // Clips' active takes. Their order only has a say in what is held and what is read from the
    // disk, so a track that moves needs nothing made again.
    for (const auto& e : s.clips) {
        const model::Clip& clip = *e.value;
        const auto* t = model::activeTake(s, &clip);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md) continue;
        json::Value entry = json::Value::array();
        entry.push_back(e.id.str());
        entry.push_back(clip.activeTake->str());
        entry.push_back(model::toJson(soundOf(*t)));
        addFiles(entry, *t);
        if (model::activeWarp(*t)) {  // made for the clip's period
            entry.push_back(clip.scene.str());
            entry.push_back(clip.mode == model::ClipMode::Once);
            entry.push_back(clip.length);
            entry.push_back(clip.loop.on);
            entry.push_back(clip.loop.start);
            entry.push_back(clip.loop.length);
        }
        key.push_back(std::move(entry));
    }
    return json::writeCanonical(key);
}
bool playSameMedia(const model::Session& a, const model::Session& b) {
    const auto samePrint = [&](const auto& e) {
        const auto& print = e.value->freeze;
        const auto* was = print ? a.tracks.find(e.id) : nullptr;
        return !print || (was && was->freeze && was->freeze->source == print->source);
    };
    return a.items.sameStorage(b.items) && a.takes.sameStorage(b.takes) &&
           a.media.sameStorage(b.media) && a.clips.sameStorage(b.clips) && a.project == b.project &&
           a.timeMap == b.timeMap &&
           (a.tracks.sameStorage(b.tracks) ||
            std::all_of(b.tracks.begin(), b.tracks.end(), samePrint));
}
std::vector<model::Id> clipsInLaunchOrder(const model::Session& s) {
    std::map<model::Id, std::size_t> trackAt;
    std::vector<model::Id> stack(s.project->masters.rbegin(), s.project->masters.rend());
    while (!stack.empty()) {
        const model::Id id = stack.back();
        stack.pop_back();
        if (!trackAt.emplace(id, trackAt.size()).second) continue;
        if (const auto* tr = s.tracks.find(id))
            for (auto it = tr->children.rbegin(); it != tr->children.rend(); ++it)
                stack.push_back(*it);
    }
    struct Key {
        int scene;
        std::size_t track;
        model::Id id;
    };
    std::vector<Key> keys;
    for (const auto& e : s.clips) {
        const auto* scene = s.scenes.find(e.value->scene);
        const auto at = trackAt.find(e.value->track);
        keys.push_back(
            {scene ? scene->order : INT32_MAX, at == trackAt.end() ? SIZE_MAX : at->second, e.id});
    }
    std::sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) {
        return std::tie(a.scene, a.track, a.id) < std::tie(b.scene, b.track, b.id);
    });
    std::vector<model::Id> out;
    for (const Key& k : keys) out.push_back(k.id);
    return out;
}

namespace {
// `count` frames from `first` on of `audio` repeated every `round` frames.
Status readRound(const SourceAudio& audio, std::int64_t round, std::int64_t first,
                 std::size_t count, float* const* out) {
    const auto period = static_cast<std::size_t>(round);
    std::vector<float*> to(audio.channels());
    for (std::size_t done = 0; done < std::min(count, period);) {
        const std::int64_t at =
            (((first + static_cast<std::int64_t>(done)) % round) + round) % round;
        const std::size_t run = std::min(count - done, static_cast<std::size_t>(round - at));
        for (std::size_t c = 0; c < to.size(); ++c) to[c] = out[c] + done;
        SUPPLE_TRY(audio.read(at, run, to.data()));
        done += run;
    }
    for (std::size_t c = 0; c < to.size(); ++c)
        for (std::size_t n = period; n < count; ++n) out[c][n] = out[c][n - period];
    return okStatus();
}
}  // namespace

// Files that go through one stretcher, and the takes that play what comes out.
class MediaCache::Bundle {
  public:
    struct Input {
        File file;
        double startOffset = 0;  // where it is when `map` is at its own
        double samples = 0;      // of its plain variant
        model::Id source{};
        bool played = true;          // by one of the takes; else it only has a say,
        bool later = false;          // or another render of the job may play it
        std::optional<Error> error;  // it can't be read, and the others go without it
    };
    struct Play {
        model::Id take;
        std::size_t input = 0;
        std::int64_t first = 0;  // the frame of the output its item begins at
    };
    std::vector<Input> inputs;
    std::vector<Play> plays;
    model::Take map;     // how they are read
    bool whole = false;  // each file from end to end at the take's speed, as a variant is
    std::optional<model::ClipWindow> repeats;  // a clip's period, which is played again and again
    double loop = 0;                           // model::loopSeconds
    double duration = 0, frames = 0;           // of the map that is rendered
    double samples = 0;                        // of what they give
};

Result<std::vector<MediaCache::Audio>> MediaCache::stretch(Bundle& bundle, double rate,
                                                           bool streamed,
                                                           const std::function<bool()>& cancelled) {
    // The stretch of the source that is read; a loop reads all of it, round and round.
    const bool loops = bundle.loop > 0;
    const double from = loops || bundle.whole || bundle.repeats
                            ? 0
                            : std::floor((model::audioSourceAt(bundle.map, -1) - .5) * rate) / rate;
    model::Take map = soundOf(bundle.map);
    double inputFrames = 0;
    std::string name;
    if (bundle.whole) {
        name = "stretch-together-1" + variantName(rate, variantOf(map));
    } else {
        const double end =
            loops ? bundle.loop : model::audioSourceAt(bundle.map, bundle.duration + 1) + .5;
        inputFrames = std::ceil((end - from) * rate);
        if (!(inputFrames >= 0 && inputFrames <= kMostStreamedFrames && bundle.frames >= 0 &&
              bundle.frames <= kMostStreamedFrames))
            return tooLong();
        model::slipAudioTake(map, -from);
        name = "warp-1|" + json::formatDouble(rate) + "|" + json::formatDouble(inputFrames) + "|" +
               json::formatDouble(bundle.frames) + "|" + json::writeCanonical(model::toJson(map)) +
               (loops ? "|loop" : "");
        if (bundle.repeats)
            name += "|round|" + json::formatDouble(bundle.repeats->from) + "|" +
                    json::formatDouble(bundle.repeats->looping ? bundle.repeats->length : 0);
    }

    std::string lasting = name, unhashed = name;
    struct Part {
        Bundle::Input* input;
        std::int64_t first;  // the frame of the audio that the map calls 0
        Audio audio;
        std::size_t firstChannel = 0;
        std::int64_t frames = 0;  // of what it gives
    };
    std::vector<Part> parts;
    for (Bundle::Input& input : bundle.inputs) {
        if (input.error) continue;
        const auto identity = mediaIdentity(input.file.path, input.file.hash);
        if (!identity) {
            input.error = identity.error();
            continue;
        }
        const auto first = static_cast<std::int64_t>(
            std::llround((from + input.startOffset - bundle.map.startOffset) * rate));
        const std::string at = "@" + std::to_string(first);
        name += "|" + *identity + at;
        lasting += "|" + lastingIdentity(input.file.path, input.file.hash) + at;
        unhashed += "|" + fileIdentity(input.file.path).value_or("") + at;
        parts.push_back({&input, first, {}});
    }
    const auto output = [&](std::size_t p) { return name + "#" + std::to_string(p); };
    std::vector<Audio> out(bundle.inputs.size());
    const auto give = [&](std::size_t p, Audio audio) {
        out[static_cast<std::size_t>(parts[p].input - bundle.inputs.data())] = std::move(audio);
    };
    bool complete = true;
    for (std::size_t p = 0; p < parts.size(); ++p) {
        if (!parts[p].input->played) continue;
        auto audio = live(output(p));
        // Recordings get their hashes once they are written, while they already play.
        if (!audio) audio = live(unhashed + "#" + std::to_string(p));
        if (!audio) audio = known(output(p));
        if (const auto kept = entries_.find(output(p)); !audio && kept != entries_.end())
            audio = std::make_shared<const SourceAudio>(kept->second, detail::contentId(output(p)));
        if (audio) live_.insert_or_assign(output(p), audio);
        complete = complete && audio;
        give(p, std::move(audio));
    }
    if (complete) return out;

    std::size_t channels = 0;
    bool unreadable = false;
    for (Part& part : parts) {
        if (cancelled && cancelled()) return preparationCancelled();
        const Bundle::Input& input = *part.input;
        auto audio =
            source(input.file, rate, {}, input.samples > static_cast<double>(options_.streamAbove),
                   input.samples, cancelled);
        if (audio && (*audio)->empty() && (loops || bundle.whole))
            audio = Error("engine.stretch", "there is no audio to stretch", {},
                          "the source file has no frames");
        if (!audio) {
            if (audio.error().code == "job.cancelled") return audio.error();
            part.input->error = audio.error();
            unreadable = true;
            continue;
        }
        part.audio = std::move(*audio);
        part.firstChannel = channels;
        channels += part.audio->channels();
    }
    // The others make another stretch without it.
    if (unreadable) return stretch(bundle, rate, streamed, cancelled);

    // A loop goes round whole frames, as one that isn't warped does. Files that go
    // together are equally long, which may still round to another frame if they
    // differ in rate.
    std::int64_t round = 0, longest = 0;
    for (const Part& part : parts) {
        const std::int64_t frames = part.audio->frames();
        round = round ? std::min(round, frames) : frames;
        longest = std::max(longest, frames);
    }
    FrameInput input{
        rate, channels, static_cast<std::int64_t>(inputFrames),
        [&](std::int64_t first, std::size_t count, float* const* to) -> Status {
            for (const Part& part : parts) {
                float* const* const channel = to + part.firstChannel;
                SUPPLE_TRY(loops ? readRound(*part.audio, round, part.first + first, count, channel)
                                 : part.audio->read(part.first + first, count, channel));
            }
            return okStatus();
        },
        loops};
    if (loops) input.frames = round;
    if (bundle.whole) input.frames = longest;
    std::optional<ClipPass> pass;
    if (bundle.repeats) {
        auto made = clipPass(map, *bundle.repeats, loops ? static_cast<double>(round) / rate : 0);
        if (!made) return std::move(made).error();
        pass = std::move(*made);
    }
    const auto speed = map.playrate;
    if (bundle.whole && !(static_cast<double>(longest) / speed <= kMostStreamedFrames))
        return tooLong();
    // What is played now, then what is later.
    std::vector<std::size_t> made;
    std::size_t played = 0;
    double samples = 0, needed = 0;  // of all of them, and of what is played now
    for (std::size_t p = 0; p < parts.size(); ++p) {
        Part& part = parts[p];
        part.frames = bundle.whole ? stretchedFrames(part.audio->frames(), speed)
                                   : static_cast<std::int64_t>(bundle.frames);
        if (!part.input->played && !part.input->later) continue;
        made.insert(
            part.input->played ? made.begin() + static_cast<std::ptrdiff_t>(played++) : made.end(),
            p);
        const double gives =
            static_cast<double>(part.frames) * static_cast<double>(part.audio->channels());
        samples += gives;
        if (part.input->played) needed += gives;
    }
    std::size_t making = made.size();  // of them, from the first on
    // Hands each part its channels, as far as it goes.
    const auto render = [&](const auto& write) -> Status {
        std::int64_t done = 0;
        const FrameOutput each = [&](const float* const* run, std::size_t count) -> Status {
            for (std::size_t k = 0; k < making; ++k) {
                const Part& part = parts[made[k]];
                const auto left = std::max<std::int64_t>(0, part.frames - done);
                const std::size_t here = std::min(count, static_cast<std::size_t>(left));
                if (here > 0) SUPPLE_TRY(write(k, part, run + part.firstChannel, here));
            }
            done += static_cast<std::int64_t>(count);
            return okStatus();
        };
        if (pass)
            return playRound(*pass, input, static_cast<std::int64_t>(bundle.frames), each,
                             cancelled);
        return bundle.whole ? stretchLong(input, speed, map.pitch, each, cancelled)
                            : warpFrames(input, map, static_cast<std::int64_t>(bundle.frames), each,
                                         cancelled);
    };
    const auto keep = [&](std::size_t p, std::shared_ptr<const SourceAudio> audio) {
        live_.insert_or_assign(output(p), audio);
        give(p, std::move(audio));
    };
    const auto content = [&](std::size_t p) { return detail::contentId(output(p)); };
    const auto truncated = [&](const Part& part) {
        return bundle.whole && part.audio->truncated();
    };
    if (streamed) {
        std::vector<std::string> names;
        for (const std::size_t p : made) names.push_back(lasting + "#" + std::to_string(p));
        auto files = converted(
            options_.folder, names, samples * sizeof(float),
            [&](std::span<detail::AudioFiles::Output> outputs) -> Status {
                making = outputs.size();
                for (std::size_t k = 0; k < making; ++k)
                    SUPPLE_TRY(outputs[k].open(rate, parts[made[k]].audio->channels()));
                std::vector<float> scratch;
                return render([&](std::size_t k, const Part& part, const float* const* run,
                                  std::size_t count) {
                    return append(outputs[k].writer, run, 0, part.audio->channels(), count,
                                  scratch);
                });
            },
            played);
        if (files) {
            for (std::size_t k = 0; k < played; ++k) {
                OpenedFile& file = (*files)[k];
                const std::size_t p = made[k];
                keep(p, std::make_shared<const SourceAudio>(
                            std::make_shared<DiskStream>(reader(), std::move(file.pages),
                                                         file.channels, file.frames),
                            rate, truncated(parts[p]), content(p)));
            }
            return out;
        }
        const auto most = static_cast<double>(options_.holdAtMost);
        if (files.error().code != "media.cache" || needed > most) return std::move(files).error();
        making = samples > most ? played : made.size();
    }
    std::vector<std::shared_ptr<audio::AudioData>> held;
    for (const std::size_t p : std::span(made).first(making)) {
        auto data = std::make_shared<audio::AudioData>();
        data->sampleRate = rate;
        data->truncated = truncated(parts[p]);
        data->channels.resize(parts[p].audio->channels());
        for (auto& channel : data->channels)
            channel.reserve(static_cast<std::size_t>(parts[p].frames));
        held.push_back(std::move(data));
    }
    SUPPLE_TRY(render([&](std::size_t k, const Part&, const float* const* run, std::size_t count) {
        for (std::size_t c = 0; c < held[k]->channels.size(); ++c)
            held[k]->channels[c].insert(held[k]->channels[c].end(), run[c], run[c] + count);
        return okStatus();
    }));
    for (std::size_t k = 0; k < making; ++k) {
        const std::shared_ptr<const audio::AudioData> data = std::move(held[k]);
        if (ofJob_) entries_.insert_or_assign(output(made[k]), data);
        if (k < played) keep(made[k], std::make_shared<const SourceAudio>(data, content(made[k])));
    }
    return out;
}

namespace {
bool noneOf(const PreparedSources& s, bool (*which)(const PreparedSource&)) {
    const auto is = [&](const auto& entry) { return which(entry.second); };
    return std::none_of(s.takes.begin(), s.takes.end(), is) &&
           std::none_of(s.prints.begin(), s.prints.end(), is);
}
}  // namespace

bool PreparedSources::readable() const {
    return noneOf(*this, [](const PreparedSource& source) {
        return source.data && source.data->stream() && source.data->stream()->failed();
    });
}

bool PreparedSources::complete() const {
    return !pending && unheard.empty() &&
           noneOf(*this, [](const PreparedSource& source) { return source.error.has_value(); });
}

bool PreparedSources::serve(const std::string& asked, const model::Session& s,
                            const std::filesystem::path& folder) const {
    if (key != asked || !readable()) return false;
    if (complete()) return true;
    if (directory != folder || session.project->mediaDir != s.project->mediaDir) return false;
    return session.media.sameStorage(s.media) ||
           std::all_of(s.media.begin(), s.media.end(), [&](const auto& e) {
               const auto* was = session.media.find(e.id);
               return was && was->path == e.value->path;
           });
}

Result<std::shared_ptr<const PreparedSources>> MediaCache::prepareSources(
    const model::Session& s, const std::filesystem::path& dir, double rate,
    const std::function<bool()>& cancelled) {
    dsp::DenormalGuard denormals;
    auto key = sourcePreparationKey(s, dir, rate);
    if (!key) return key.error();
    if (prepared_ && !prepared_->pending && prepared_->serve(*key, s, dir)) return prepared_;
    const auto stopped = [&] { return cancelled && cancelled(); };
    auto out = std::make_shared<PreparedSources>();
    out->key = *key;
    out->sampleRate = rate;
    out->session = s;
    out->directory = dir;
    const model::TakeOwners owners(s);
    std::set<model::Id> needed;
    for (const auto& e : s.items)
        if (e.value->activeTake) needed.insert(*e.value->activeTake);
    for (auto id : std::vector<model::Id>(needed.begin(), needed.end()))
        if (const auto* t = s.takes.find(id))
            needed.insert(t->warpPeers.begin(), t->warpPeers.end());

    std::vector<std::pair<model::Id, const model::Clip*>> launched;  // what the clips play
    for (const model::Id id : clipsInLaunchOrder(s))
        if (const auto* clip = s.clips.find(id); clip->activeTake)
            launched.emplace_back(*clip->activeTake, clip);

    // Everything the session plays, once each, by what it sounds like: a source
    // that several takes play is shared by them.
    struct Variant {
        File file;
        MediaVariant variant;
        std::vector<model::Id> takes;     // that play it, or the media source, for a print
        std::vector<model::Id> recorded;  // the takes whose own audio it is
    };
    std::vector<Variant> variants;
    std::vector<Bundle> bundles;
    struct Size {
        double samples = 0;
        bool streamed = false;
    };
    std::vector<Size> sizes;  // the variants', then the bundles'
    std::map<std::string, std::size_t> known;
    const auto fileOf = [&](const model::MediaSource& md) {
        return File{detail::mediaFile(s, md, dir), md.hash};
    };
    const auto samplesOf = [&](const model::MediaSource& md, double speed) {
        return md.sampleRate > 0
                   ? static_cast<double>(md.frames) * md.channels * rate / md.sampleRate / speed
                   : 0.;
    };
    const auto variantAt = [&](const model::MediaSource& md,
                               const MediaVariant& variant) -> Variant& {
        Variant v{fileOf(md), variant, {}, {}};
        const auto [at, fresh] = known.try_emplace(
            (md.hash.empty() ? pathToUtf8(v.file.path) : md.hash) + variantName(rate, v.variant),
            variants.size());
        if (fresh) {
            sizes.push_back({samplesOf(md, v.variant.speed())});
            variants.push_back(std::move(v));
        }
        return variants[at->second];
    };
    const auto add = [&](model::Id id, const model::Take& take, const model::MediaSource& md) {
        variantAt(md, variantOf(take)).takes.push_back(id);
    };
    std::set<model::Id> playing = needed;
    for (const auto& [take, clip] : launched) playing.insert(take);
    std::set<model::Id> planned;

    // How far a file is read ahead of the first one of its run, in seconds.
    const auto ahead = [](const model::StretchedRun& run, const model::StretchedRun::File& file) {
        return rounded(file.offset - run.files.front().offset);
    };
    // The bundles of a run, each made as `shape` is, whose map reads the first file. The takes
    // begin at the frames `begins` of them.
    const auto addBundles = [&](const model::StretchedRun& run, const Bundle& shape,
                                const std::vector<std::int64_t>& begins) {
        std::vector<Bundle> made;
        std::vector<std::size_t> in, at;  // the bundle and the input of each file
        int channels = 0;
        for (const auto& file : run.files) {
            const model::MediaSource& md = *s.media.find(file.source);
            if (made.empty() || channels + md.channels > kMostTogether) {
                made.push_back(shape);
                channels = 0;
            }
            channels += md.channels;
            in.push_back(made.size() - 1);
            at.push_back(made.back().inputs.size());
            made.back().inputs.push_back({fileOf(md),
                                          shape.map.startOffset + ahead(run, file),
                                          samplesOf(md, 1),
                                          file.source,
                                          false,
                                          false,
                                          {}});
        }
        for (std::size_t i = 0; i < run.takes.size(); ++i) {
            const auto& [take, file] = run.takes[i];
            planned.insert(take);
            const bool now = playing.contains(take);
            if (!now && !ofJob_) continue;
            Bundle& bundle = made[in[file]];
            Bundle::Input& input = bundle.inputs[at[file]];
            const bool counted = input.played || input.later;
            (now ? input.played : input.later) = true;
            if (now) bundle.plays.push_back({take, at[file], begins[i]});
            if (counted) continue;
            const model::MediaSource& md = *s.media.find(run.files[file].source);
            bundle.samples += shape.whole ? samplesOf(md, variantOf(shape.map).speed())
                                          : shape.frames * md.channels;
        }
        for (Bundle& bundle : made)
            if (!bundle.plays.empty()) bundles.push_back(std::move(bundle));
    };

    // Files of a recording go through one stretcher, whichever of them are played
    // (docs/specs/playrate.md#stretched-together).
    const model::StretchedTogether together(s);
    const auto spanOf = [&](model::Id take) {  // in the song, or of a clip from its start
        const auto* item = ownerOf(s, owners, take);
        if (item) return model::itemSpan(s, *item);
        return model::ItemSpan{0, 0, s.clips.find(*owners.of(take))->length};
    };
    const auto addRun = [&](model::Id id, double loop) {
        // As the first of its takes sees it: so it is the same run in every render.
        const model::StretchedRun run = together.of(together.with(id).front());
        const model::Take& asked = *s.takes.find(run.takes.front().take);
        const bool warped = model::activeWarp(asked);
        std::vector<WarpedSpan> spans(run.takes.size());
        WarpedSpan all{0, 0};  // from the first marker on, wherever the items begin
        for (std::size_t i = 0; warped && i < run.takes.size(); ++i) {
            const model::Id take = run.takes[i].take;
            spans[i] = warpedSpan(spanOf(take), *s.takes.find(take), rate);
            all = {std::min(all.first, spans[i].first), std::max(all.end, spans[i].end)};
        }
        const model::Take map = runMap(asked, run, all.first, rate);
        double frames = static_cast<double>(all.end - all.first);
        double samples = 0, end = 0;  // of all the files; seconds
        for (const auto& file : run.files) {
            const model::MediaSource& md = *s.media.find(file.source);
            samples += frames * md.channels;
            if (md.sampleRate > 0)
                end = std::max(end,
                               static_cast<double>(md.frames) / md.sampleRate - ahead(run, file));
        }
        if (warped && loop == 0 && samples > static_cast<double>(options_.trimAtMost))
            frames = std::max(frames, std::ceil(model::audioItemAt(map, end) * rate));
        Bundle shape;
        shape.map = map;
        shape.whole = !warped;
        shape.loop = loop;
        shape.frames = frames;
        shape.duration = frames / rate;
        std::vector<std::int64_t> begins;
        for (const WarpedSpan& span : spans) begins.push_back(span.first - all.first);
        addBundles(run, shape, begins);
    };

    for (auto id : needed) {
        const auto* t = s.takes.find(id);
        const auto* it = ownerOf(s, owners, id);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!t || !md || !it) continue;
        if (it->activeTake == id && playsRecorded(s, *t)) variantAt(*md, {}).recorded.push_back(id);
        if (planned.contains(id)) continue;
        const double loop = model::loopSeconds(s, *it, *t);
        const bool warped = model::activeWarp(*t);
        if (warped && it->loop && loop == 0) {  // a loop of unknown length
            add(id, *t, *md);
            continue;
        }
        if (together.of(id).recording) {
            addRun(id, loop);
            continue;
        }
        if (!warped) {
            add(id, *t, *md);
            continue;
        }
        // Its recording is not known (model::kRecordingUnknown).
        const auto span = model::itemSpan(s, *it);
        Bundle bundle;
        bundle.duration = span.endSec - span.startSec;
        // Clip boundaries are rounded separately on the project timeline. Their
        // difference can be ceil(duration), so retain that last source frame.
        bundle.frames = std::ceil(bundle.duration * rate);
        bundle.loop = loop;
        const auto peers = t->warpPeers.empty() ? std::vector<model::Id>{id} : t->warpPeers;
        const auto* base = s.takes.find(peers.front());
        if (!base) return Error("warp.peers", "missing warp peer", {}, "detach the invalid bundle");
        bundle.map = *base;
        for (auto peerId : peers) {
            const auto* peer = s.takes.find(peerId);
            const auto* media = peer && peer->source ? s.media.find(*peer->source) : nullptr;
            if (!media)
                return Error("warp.peers", "warp peer has no audio source", {},
                             "choose audio takes");
            bundle.plays.push_back({peerId, bundle.inputs.size(), 0});
            bundle.inputs.push_back({fileOf(*media),
                                     peer->startOffset,
                                     samplesOf(*media, 1),
                                     *peer->source,
                                     true,
                                     false,
                                     {}});
            bundle.samples += bundle.frames * media->channels;
            planned.insert(peerId);
        }
        bundles.push_back(std::move(bundle));
    }
    // One period of the clips that play alike. A clip that plays once is as long as the item it
    // would be, and equals it; one that repeats goes round whole frames, as its player does.
    const auto addClips = [&](const model::Clip& clip, model::Id id) {
        const model::StretchedRun run = together.of(together.with(id).front());
        const model::Take& base = *s.takes.find(run.takes.front().take);
        const model::ClipWindow window = model::clipWindow(s, clip, base);
        const double loop = model::loopSeconds(s, clip, base);
        const bool once = clip.mode == model::ClipMode::Once && (!window.looping || window.begins);
        if (once && run.recording) return addRun(id, loop);
        Bundle shape;
        shape.map = run.recording ? runMap(base, run, 0, rate) : base;
        if (run.recording)  // from the clip's start, not from its first marker
            model::rebaseAudioTake(shape.map, -rounded(base.stretchMarkers.front().itemPos), loop);
        shape.loop = loop;
        shape.duration = clip.length;
        shape.frames = once ? std::ceil(clip.length * rate)
                            : static_cast<double>(time::samplesAt(clip.length, rate));
        if (!once) shape.repeats = window;
        addBundles(run, shape, std::vector<std::int64_t>(run.takes.size()));
    };
    for (const auto& [id, clip] : launched) {
        if (planned.contains(id)) continue;
        const auto* t = s.takes.find(id);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md) continue;
        const bool warped = model::activeWarp(*t);
        if (warped && clip->length > 0)
            addClips(*clip, id);
        else if (!warped && together.of(id).recording)
            addRun(id, 0);
        else
            add(id, *t, *md);
    }
    for (const auto& e : s.tracks)
        if (const auto& freeze = e.value->freeze)
            if (const auto* md = s.media.find(freeze->source)) add(freeze->source, {}, *md);
    for (const Bundle& bundle : bundles) sizes.push_back({bundle.samples});

    // The long ones are read from the disk, and of the rest the longest while
    // they would take too much memory together.
    double held = 0;
    std::vector<std::size_t> byLength;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        sizes[i].streamed = !(sizes[i].samples <= static_cast<double>(options_.streamAbove));
        if (sizes[i].streamed) continue;
        held += sizes[i].samples;
        byLength.push_back(i);
    }
    std::stable_sort(byLength.begin(), byLength.end(), [&](std::size_t a, std::size_t b) {
        return sizes[a].samples > sizes[b].samples;
    });
    for (const std::size_t i : byLength) {
        if (held <= static_cast<double>(options_.holdAtMost)) break;
        sizes[i].streamed = true;
        held -= sizes[i].samples;
    }

    for (std::size_t i = 0; i < variants.size(); ++i) {
        if (stopped()) return preparationCancelled();
        const Variant& v = variants[i];
        auto audio =
            source(v.file, rate, v.variant, sizes[i].streamed, sizes[i].samples, cancelled);
        for (const model::Id id : v.takes) {
            const bool print = id.kind == model::Kind::Media;
            PreparedSource& to = (print ? out->prints : out->takes)[id];
            if (!audio)
                to.error = audio.error();
            else if (print && (*audio)->truncated())
                to.error = Error("freeze.media_missing", "its file is cut short", "/track",
                                 "restore the frozen media or use track.unfreeze");
            else
                to.data = *audio;
        }
        // One that can't be read is an error of what plays without it, or none.
        for (const model::Id id : v.recorded)
            if (audio) out->takes[id].recorded = *audio;
    }
    for (std::size_t i = 0; i < bundles.size(); ++i) {
        if (stopped()) return preparationCancelled();
        Bundle& bundle = bundles[i];
        auto audio = stretch(bundle, rate, sizes[variants.size() + i].streamed, cancelled);
        for (const Bundle::Play& play : bundle.plays) {
            PreparedSource& take = out->takes[play.take];
            if (audio)
                take = {(*audio)[play.input], !bundle.whole, play.first,
                        bundle.inputs[play.input].error, std::move(take.recorded)};
            else
                take.error = audio.error();
        }
        for (const Bundle::Input& input : bundle.inputs)
            if (audio && input.error && !input.played)
                out->unheard.try_emplace(input.source, *input.error);
    }
    // Asked for during the last source: nothing is kept.
    if (stopped()) return preparationCancelled();
    prepared_ = out;
    return prepared_;
}

Result<std::shared_ptr<const PreparedSources>> MediaCache::planSources(
    const model::Session& s, const std::filesystem::path& dir, double rate) {
    if (left_ && prepared_ && prepared_->sampleRate == rate) {
        if (prepared_->directory == dir && playSameMedia(prepared_->session, s)) return prepared_;
        auto key = sourcePreparationKey(s, dir, rate);
        if (!key) return std::move(key).error();
        if (prepared_->key == *key) return prepared_;
        reuse(*prepared_);
    }
    return prepareSources(s, dir, rate);
}

}  // namespace supple::engine
