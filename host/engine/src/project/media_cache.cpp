// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/media_cache.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <tuple>

#include "disk/audio_files.h"
#include "disk/page_sources.h"
#include "disk/source_audio.h"
#include "playrate/clip_pass.h"
#include "playrate/seams.h"
#include "playrate/stretch.h"
#include "playrate/stretch_join.h"
#include "project/media_files.h"
#include "project/spliced_takes.h"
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
// `s` with every take, and all that is printed, whose speed the playrate undoes as one that is
// resampled for it: so they meet others as what is played of them does. Nothing if there is none.
std::optional<model::Session> asRecorded(const model::Session& s) {
    std::optional<model::Session> out;
    if (!s.project->playrate.preservePitch) {
        if (std::ranges::any_of(s.takes, [&](const auto& e) { return playsRecorded(s, *e.value); }))
            out = s;
        return out;
    }
    model::IdMap<model::Take>::Builder takes(s.takes);
    for (const auto& e : s.takes) {
        if (!playsRecorded(s, *e.value)) continue;
        if (!out) out = s;
        auto take = std::make_shared<model::Take>(*e.value);
        take->preservePitch = false;
        takes.put(e.id, e.rev, std::move(take));
    }
    if (!out) return out;
    out->takes = takes.build();
    model::IdMap<model::MediaSource>::Builder media(s.media);
    for (const auto& e : s.media) {
        if (e.value->prints.empty()) continue;
        auto file = std::make_shared<model::MediaSource>(*e.value);
        for (model::PrintedAudio& print : file->prints) {
            model::Take take;
            take.source = print.source;
            take.playrate = print.playrate;
            take.preservePitch = print.preservePitch;
            take.pitch = print.pitch;
            take.pitchMode = print.pitchMode;
            take.stretchMarkers = print.stretchMarkers;
            if (playsRecorded(s, take)) print.preservePitch = false;
        }
        media.put(e.id, e.rev, std::move(file));
    }
    out->media = media.build();
    return out;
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
    for (const auto& audio : known.heardOnly)
        if (audio->content() != 0) known_.insert_or_assign(audio->content(), audio);
    for (const auto& [name, joined] : known.joins) joins_.insert_or_assign(name, joined);
    forms_.insert(known.forms.begin(), known.forms.end());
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

Result<FrameInput> MediaCache::original(const File& file, bool whole,
                                        const std::function<bool()>& cancelled) {
    const auto identity = mediaIdentity(file.path, file.hash);
    if (!identity) return identity.error();
    std::shared_ptr<const audio::AudioData> data;
    if (const auto supplied = supplied_.find(*identity); supplied != supplied_.end())
        data = supplied->second;
    else if (const auto decoded = decoded_.find(*identity); decoded != decoded_.end())
        data = decoded->second.lock();
    if (!data) {
        const auto direct = FilePages::open(file.path, !file.hash.empty());
        if (direct || direct.error().code != "audio.sequential" || !whole) {
            auto media = openMedia(file.path, file.hash, options_.folder, cancelled);
            if (!media) return std::move(media).error();
            const std::shared_ptr<detail::PageSource> pages = std::move(media->pages);
            return FrameInput{media->sampleRate, media->channels, media->frames,
                              [pages](std::int64_t first, std::size_t count, float* const* out) {
                                  return pages->read(first, count, out);
                              }};
        }
        auto read = audio::readAudio(file.path);
        if (!read) return std::move(read).error();
        data = std::make_shared<const audio::AudioData>(std::move(*read));
        decoded_.insert_or_assign(*identity, data);
    }
    return inputOf(std::make_shared<const SourceAudio>(std::move(data)));
}

// The files that seams of others hear, while sources are prepared. Many seams hear the same one,
// and one that is decoded from end to end for the first stays for the next.
class MediaCache::HeardFiles {
  public:
    // One of the media sources, and whether it may be held if it can't be read in parts.
    struct Source {
        File file;
        bool whole = false;
    };
    HeardFiles(MediaCache& cache, std::function<Source(model::Id)> sourceOf,
               const std::function<bool()>& cancelled)
        : cache_(cache), sourceOf_(std::move(sourceOf)), cancelled_(cancelled) {}

    const File& file(model::Id id) { return find(id).source.file; }
    // What is in it (mediaIdentity). Null: it isn't there.
    const std::string* identity(model::Id id) {
        const std::optional<std::string>& known = find(id).identity;
        return known ? &*known : nullptr;
    }
    // Null if it can't be read. Good until the next one is asked for.
    const FrameInput* open(model::Id id) {
        Known& known = find(id);
        const auto at = std::ranges::find(opened_, id, &Opened::id);
        if (at != opened_.end()) {
            std::rotate(at, at + 1, opened_.end());
        } else if (known.identity && !known.failed) {
            auto input = cache_.original(known.source.file, known.source.whole, cancelled_);
            known.failed = !input || input->frames <= 0;
            if (!known.failed) add(id, std::move(*input), *known.identity);
        }
        return known.failed || !known.identity ? nullptr : &opened_.back().input;
    }
    // The same, which is opened no sooner than it is read once it has been before. `forms` gets to
    // know how long it is.
    std::optional<FrameInput> later(model::Id id,
                                    std::map<std::string, PreparedSources::Form>& forms) {
        const Known& known = find(id);
        if (!known.identity || known.failed) return std::nullopt;
        const std::string name = *known.identity + (known.source.whole ? "" : "|parts");
        const auto form = cache_.forms_.find(name);
        if (form == cache_.forms_.end()) {
            const FrameInput* const now = open(id);
            if (!now) return std::nullopt;
            const PreparedSources::Form is{now->sampleRate, now->channels, now->frames};
            cache_.forms_.emplace(name, is);
            forms.emplace(name, is);
            return *now;
        }
        forms.insert(*form);
        const auto& [rate, channels, frames] = form->second;
        return FrameInput{rate, channels, frames,
                          [this, id, input = std::make_shared<std::optional<FrameInput>>()](
                              std::int64_t first, std::size_t count, float* const* to) -> Status {
                              if (!*input) {
                                  const FrameInput* const now = open(id);
                                  if (!now)
                                      return Error("engine.stretch", "a file can't be read", {},
                                                   {});
                                  *input = *now;
                              }
                              return (*input)->read(first, count, to);
                          }};
    }

  private:
    struct Known {
        Source source;
        std::optional<std::string> identity;
        bool failed = false;
    };
    struct Opened {
        model::Id id;
        FrameInput input;
        std::int64_t held = 0;  // samples
    };
    Known& find(model::Id id) {
        const auto [at, fresh] = known_.try_emplace(id);
        if (fresh) {
            at->second.source = sourceOf_(id);
            if (auto is = mediaIdentity(at->second.source.file.path, at->second.source.file.hash))
                at->second.identity = std::move(*is);
        }
        return at->second;
    }
    void add(model::Id id, FrameInput input, const std::string& identity) {
        const auto decoded = cache_.decoded_.find(identity);
        const bool held = decoded != cache_.decoded_.end() && !decoded->second.expired();
        const std::int64_t samples =
            held ? input.frames * static_cast<std::int64_t>(input.channels) : 0;
        opened_.push_back({id, std::move(input), samples});
        std::int64_t all = 0;
        for (const Opened& each : opened_) all += each.held;
        // The one that was asked for longest ago goes first.
        while (opened_.size() > kMostOpen ||
               (all > cache_.options_.streamAbove && opened_.size() > 1)) {
            all -= opened_.front().held;
            opened_.erase(opened_.begin());
        }
    }

    static constexpr std::size_t kMostOpen = 32;
    MediaCache& cache_;
    std::function<Source(model::Id)> sourceOf_;
    const std::function<bool()>& cancelled_;
    std::map<model::Id, Known> known_;
    std::vector<Opened> opened_;
};

// Makes seams of one file as one variant plays it, each once in the cache. If the file can't be
// read for that, or isn't what it was said to be, there are none.
class MediaCache::SeamMaker {
  public:
    // `frames` and `sampleRate` are the file's. `whole`: one that can't be read in parts may be
    // held. `heard`: for what is heard of other files.
    SeamMaker(MediaCache& cache, const File& file, const MediaVariant& variant, double rate,
              std::int64_t frames, double sampleRate, bool whole,
              const std::function<bool()>& cancelled, HeardFiles* heard = nullptr)
        : cache_(cache),
          file_(file),
          cancelled_(cancelled),
          heard_(heard),
          frames_(frames),
          sampleRate_(sampleRate),
          target_(rate / variant.speed()),
          whole_(whole) {
        const auto identity = mediaIdentity(file.path, file.hash);
        failed_ = !identity;
        if (identity) name_ = *identity + variantName(rate, variant);
    }
    double step() const { return 1 / (target_ / sampleRate_); }
    bool failed() const { return failed_; }
    std::shared_ptr<const detail::Seams> all(const detail::SplicedTakes::Meetings& meetings) {
        detail::Seams seams{(*this)(meetings.start), (*this)(meetings.end), (*this)(meetings.first),
                            (*this)(meetings.pass), meetings.fadesOut};
        if (failed_ || !(seams.start || seams.end || seams.pass)) return nullptr;
        return std::make_shared<const detail::Seams>(std::move(seams));
    }
    std::shared_ptr<const detail::Seam> operator()(const detail::Meeting& meeting) {
        if (failed_ || !meeting) return nullptr;
        std::string name = name_ + "|" + meeting.name();
        for (const auto& other : meeting.others) {
            if (other.holds) continue;
            const std::string* const identity = heard_->identity(other.source);
            if (!identity) return nullptr;  // it isn't heard either
            name += "|" + *identity;
        }
        std::weak_ptr<const detail::Seam>& known = cache_.seams_[name];
        if (auto seam = known.lock()) return seam;
        if (!input_) {
            auto original = cache_.original(file_, whole_, cancelled_);
            failed_ =
                !original || original->frames != frames_ || original->sampleRate != sampleRate_;
            if (failed_) return nullptr;
            input_ = std::move(*original);
            resampler_.emplace(input_->frames, input_->sampleRate, target_);
        }
        std::vector<FrameInput> others;
        for (const auto& other : meeting.others) {
            if (other.holds) {
                auto last = held(*other.holds);
                if (!last) return nullptr;
                others.push_back(std::move(*last));
            } else if (const FrameInput* const input = heard_->open(other.source)) {
                others.push_back(*input);
            } else {
                return nullptr;
            }
        }
        auto made = seamOf(*input_, others, *resampler_, meeting);
        failed_ = !made;
        if (failed_) return nullptr;
        auto seam = std::make_shared<const detail::Seam>(std::move(*made));
        known = seam;
        return seam;
    }

  private:
    // The file's frame `at`, again and again.
    Result<FrameInput> held(std::int64_t at) const {
        std::vector<float> frame(input_->channels);
        std::vector<float*> to;
        for (float& channel : frame) to.push_back(&channel);
        SUPPLE_TRY(input_->read(at, 1, to.data()));
        return FrameInput{input_->sampleRate, input_->channels, INT64_MAX / 4,
                          [frame](std::int64_t, std::size_t count, float* const* out) {
                              for (std::size_t c = 0; c < frame.size(); ++c)
                                  std::fill_n(out[c], count, frame[c]);
                              return okStatus();
                          }};
    }

    MediaCache& cache_;
    const File& file_;
    const std::function<bool()>& cancelled_;
    HeardFiles* heard_;
    std::int64_t frames_;
    double sampleRate_, target_;
    bool whole_, failed_ = false;
    std::string name_;
    std::optional<FrameInput> input_;
    std::optional<dsp::WindowedResampler> resampler_;
};

void MediaCache::addSeams(PreparedSources& to, const detail::SplicedTakes& spliced,
                          const File& file, const MediaVariant& variant,
                          const std::vector<model::Id>& playing, HeardFiles& heard,
                          const std::function<bool()>& cancelled) {
    std::optional<SeamMaker> make;
    for (const model::Id id : playing) {
        if (id.kind != model::Kind::Take || !(spliced.resampled(id) || spliced.fillsLast(id)))
            continue;
        if (cancelled && cancelled()) return;  // and nothing is kept
        PreparedSource& take = to.takes[id];
        if (!take.data) continue;
        if (!make) {
            const auto& media = *to.session.media.find(*to.session.takes.find(id)->source);
            make.emplace(*this, file, variant, to.sampleRate, media.frames, media.sampleRate,
                         take.data->held() != nullptr, cancelled, &heard);
        }
        take.seams = make->all(spliced.of(id, take.data->frames(), make->step()));
        if (make->failed()) return;
    }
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
    std::erase_if(seams_, [](const auto& entry) { return entry.second.expired(); });
    std::erase_if(joins_, [](const auto& entry) { return entry.second.expired(); });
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
// How many frames after its start at `from` seconds the audio of an item ends that doesn't loop and
// has no markers.
std::int64_t audioEnds(const model::Session& s, const model::Take& take, double from, double rate) {
    const double lasts = (model::sourceSeconds(s, take) - take.startOffset) / take.playrate;
    return time::samplesAt(from + lasts, rate) - time::samplesAt(from, rate);
}
using detail::marked;
using detail::rounded;
using detail::WarpedSpan;
using detail::warpedSpan;
// The same of a part of what is printed that is stretched or warped.
WarpedSpan printedSpan(const model::Session& s, const detail::SplicedTakes::Printed& part,
                       double rate) {
    const double end = part.startSec + static_cast<double>(part.length) / rate;
    return warpedSpan(
        {0, part.startSec, end},
        part.round ? marked(part.take, model::sourceSeconds(s, part.take), *part.round) : part.take,
        rate, part.loop ? model::sourceSeconds(s, part.take) : 0);
}
// Whether that is what `take`, which `item` plays, has another part of.
bool isPartOf(const model::Item& item, const model::Take& take,
              const detail::SplicedTakes::Printed& part) {
    const bool warped = model::activeWarp(take);
    return take.source == part.take.source && model::sameSpeed(take, part.take) &&
           warped == model::activeWarp(part.take) &&
           (!warped || (item.loop == part.loop &&
                        model::sameShape(take.stretchMarkers, part.take.stretchMarkers)));
}
// Passes of a loop that an item plays, rounded up so that one which is pulled longer needn't be
// stretched anew each time: by a quarter of them at most.
double passesFor(double passes) {
    const double step = std::max(1., std::exp2(std::floor(std::log2(std::max(1., passes))) - 2));
    return std::ceil(passes / step) * step;
}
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
    // Many takes may play one file.
    std::map<const model::MediaSource*, json::Value> files;
    const auto fileKey = [&](const model::MediaSource& md) -> const json::Value& {
        json::Value& file = files[&md];
        if (!file.isNull()) return file;
        json::Value known = model::toJson(md);
        known.asObject().erase("path");
        known.asObject().erase("prints");  // below, once
        file = json::Value::array();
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
    const detail::SplicedTakes spliced(s, owners, rate);
    const std::optional<model::Session> undone = asRecorded(s);
    std::optional<detail::SplicedTakes> undoneSpliced;
    if (undone) undoneSpliced.emplace(*undone, owners, rate);
    std::set<model::Id> prints;  // that are played
    for (const auto& e : s.takes) {
        const auto& t = *e.value;
        const auto* md = t.source ? s.media.find(*t.source) : nullptr;
        const auto* it = ownerOf(s, owners, e.id);
        if (!md || !it) continue;
        key.push_back(e.id.str());
        key.push_back(it->activeTake == e.id);
        key.push_back(it->activeTake == e.id && playsRecorded(s, t));
        if (it->activeTake == e.id && playsRecorded(s, t)) {  // what that meets
            const auto [before, after] = undoneSpliced->goesOver(e.id);
            for (const auto& other : {before, after}) key.push_back(other ? other->str() : "");
            key.push_back(undoneSpliced->heardOfFiles(e.id));
            if (before || after) {
                const auto at = model::itemSpan(s, *it);
                key.push_back(time::samplesAt(at.endSec, rate) -
                              time::samplesAt(at.startSec, rate));
                key.push_back(detail::firstFrame(t, at.startSec, rate));
            }
        }
        key.push_back(model::toJson(soundOf(t)));
        const auto span = model::itemSpan(s, *it);
        key.push_back(span.endSec - span.startSec);
        key.push_back(it->loop);
        if (it->loop && spliced.resampled(e.id))
            key.push_back(time::samplesAt(it->fadeOut.length, rate) > 0);
        // What it meets, whose entries say the rest, and where in frames.
        const auto [before, after] = spliced.goesOver(e.id);
        if (spliced.resampled(e.id) && (before || after)) {
            for (const auto& other : {before, after}) key.push_back(other ? other->str() : "");
            key.push_back(time::samplesAt(span.endSec, rate) -
                          time::samplesAt(span.startSec, rate));
            key.push_back(detail::firstFrame(t, span.startSec, rate));
            // (Another file may play as it is, and say less of itself.)
            if (auto heard = spliced.heardOfFiles(e.id); !heard.empty())
                key.push_back(std::move(heard));
        }
        if (spliced.fillsLast(e.id)) key.push_back(spliced.heardOfFiles(e.id));
        if (auto printed = spliced.printedBeside(e.id); !printed.empty()) {
            prints.insert(*t.source);
            key.push_back(std::move(printed));
            for (const auto& part : spliced.printedIn(e.id)) {
                if (part.unrolled) key.push_back(printedSpan(s, part, rate).first);
                if (part.round && !part.loop)
                    key.push_back(audioEnds(s, part.take, part.startSec, rate));
                if (model::activeWarp(part.take)) key.push_back(model::toJson(soundOf(part.take)));
            }
        }
        const auto pushSpan = [&](const model::Take& take) {
            const WarpedSpan frames = warpedSpan(span, take, rate);
            key.push_back(frames.first);
            key.push_back(frames.end);
        };
        if (spliced.loops(e.id)) {
            key.push_back(true);
        } else if (const auto from = spliced.goesRound(e.id)) {
            key.push_back(*from);
            pushSpan(marked(t, model::sourceSeconds(s, t), *from));
            if (!it->loop) key.push_back(audioEnds(s, t, span.startSec, rate));
        }
        if (model::activeWarp(t)) pushSpan(t);
        addFiles(key, t);
    }
    for (const auto& meeting : spliced.stretchedMeetings()) {
        key.push_back(meeting.back);
        for (const auto& lane : meeting.lanes) {
            key.push_back(static_cast<double>(lane.turns));
            for (const auto* side : {&lane.before, &lane.after}) {
                key.push_back(*side ? (*side)->join : -1);
                if (!*side) continue;
                for (const auto& part : (*side)->parts)
                    key.push_back(part.take.str() +
                                  (part.print ? "|" + std::to_string(*part.print) : "") + "@" +
                                  std::to_string(part.begin) + "+" + std::to_string(part.length));
            }
        }
    }
    for (const model::Id id : prints) {
        key.push_back(id.str());
        key.push_back(std::move(model::toJson(*s.media.find(id))["prints"]));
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
        if (model::activeWarp(*t) || spliced.resampled(*clip.activeTake) ||
            spliced.stretched(*clip.activeTake) || spliced.fillsLast(*clip.activeTake)) {
            entry.push_back(clip.scene.str());  // made for the clip's period
            entry.push_back(clip.mode == model::ClipMode::Once);
            entry.push_back(clip.length);
            entry.push_back(clip.loop.on);
            entry.push_back(clip.loop.start);
            entry.push_back(clip.loop.length);
            entry.push_back(detail::SplicedTakes::fadesAnywhere(clip, rate));
            entry.push_back(time::samplesAt(clip.fadeOut.length, rate) > 0);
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
// `count` frames from `first` on of `audio` repeated every `round` frames, which has `seams` there.
Status readRound(const SourceAudio& audio, const detail::Seams& seams, std::int64_t round,
                 std::int64_t first, std::size_t count, float* const* out) {
    const auto period = static_cast<std::size_t>(round);
    std::vector<float*> to(audio.channels());
    for (std::size_t done = 0; done < std::min(count, period);) {
        const std::int64_t at =
            (((first + static_cast<std::int64_t>(done)) % round) + round) % round;
        const std::size_t run = std::min(count - done, static_cast<std::size_t>(round - at));
        for (std::size_t c = 0; c < to.size(); ++c) to[c] = out[c] + done;
        SUPPLE_TRY(audio.read(at, run, to.data()));
        for (std::size_t n = 0; seams.pass && n < run; ++n) {
            const std::int64_t frame = at + static_cast<std::int64_t>(n);
            if (const auto heard = heardInPass(seams, round, frame, frame, false, false))
                for (std::size_t c = 0; c < to.size(); ++c)
                    to[c][n] = heard->seam->channels[c][static_cast<std::size_t>(heard->frame)];
        }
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
        std::int64_t frames = 0;
        double sampleRate = 0;
        model::Id source{};
        bool played = true;          // by one of the takes; else it only has a say,
        bool later = false;          // or another render of the job may play it
        std::optional<Error> error;  // it can't be read, and the others go without it
        Audio audio{};               // what it gives, if it is played
        std::uint64_t content = 0;   // names all of what it gives, played or not
        // Else what is heard of it where others of them meet another file (addJoins).
        struct Near {
            std::int64_t first = 0, count = 0;  // frames
            Audio audio{};
        };
        std::vector<Near> near{};
        // Which of them has what a join at frame `join` of it hears; none: it isn't there.
        const Near* nearTo(std::int64_t join, bool first, std::int64_t reach) const {
            const auto found = std::ranges::find_if(near, [&](const Near& n) {
                return n.first <= std::max<std::int64_t>(first ? join - reach : join, 0) &&
                       n.first + n.count >= (first ? join : join + reach);
            });
            return found == near.end() ? nullptr : &*found;
        }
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
    bool round = false;  // each is a loop of its file, which is played as the file is
    // Where its frame 0 is, from the first marker of the takes' own map on.
    std::int64_t begins = 0;
    bool items = false;                        // it is for items, whose places in it are told so
    std::optional<model::ClipWindow> repeats;  // a clip's period, which is played again and again
    double loop = 0;                           // model::loopSeconds
    double duration = 0, frames = 0;           // of the map that is rendered
    double samples = 0;                        // of what they give

    // How many it gives of a file that it plays from end to end.
    std::int64_t framesOf(const Input& input, double rate) const {
        const std::int64_t plain =
            input.sampleRate == rate
                ? input.frames
                : dsp::WindowedResampler(input.frames, input.sampleRate, rate).frames();
        return stretchedFrames(plain, variantOf(map).playrate);
    }
    // Whether it plays files from end to end as `take` does.
    bool playsAs(const model::Take& take) const { return whole && model::sameSpeed(map, take); }
    // Whether it goes round or by its markers as that side of a join does, and has what is heard
    // there.
    using Side = detail::SplicedTakes::StretchedMeeting::Side;
    bool playsAs(const Side& side) const {
        if (side.as == Side::As::File || loop != side.loop || !model::sameSpeed(map, *side.plays))
            return false;
        if (side.as == Side::As::Pass) return round;
        return items && !round && !whole && side.join >= begins &&
               static_cast<double>(side.join - begins) <= frames &&
               model::sameShape(map.stretchMarkers, side.map.stretchMarkers);
    }
    // Where in it, in its frames, that side meets the other. Of what goes round, in a pass.
    std::int64_t joinOf(const Side& side) const {
        return side.as == Side::As::Map ? side.join - begins : side.join;
    }
};

// Which bundles have a file, and which of them play a take, in their order. More may be added while
// they are asked for: there are as many as a song has punches, and each is asked for on every edit.
class MediaCache::Bundled {
  public:
    struct At {
        std::size_t bundle = 0, input = 0;
    };
    explicit Bundled(const std::vector<Bundle>& bundles) : bundles_(bundles) {}

    // (By what is in it, if that is known.)
    const std::vector<At>& of(const File& file) {
        update();
        return file.hash.empty() ? byPath_[file.path] : byHash_[file.hash];
    }
    const std::vector<At>& of(model::Id take) {
        update();
        return byTake_[take];
    }

  private:
    void update() {
        for (; known_ < bundles_.size(); ++known_) {
            const auto add = [&](std::vector<At>& to, std::size_t input) {
                if (to.empty() || to.back().bundle != known_) to.push_back({known_, input});
            };
            const Bundle& bundle = bundles_[known_];
            for (std::size_t i = 0; i < bundle.inputs.size(); ++i) {
                add(byPath_[bundle.inputs[i].file.path], i);
                add(byHash_[bundle.inputs[i].file.hash], i);
            }
            for (const Bundle::Play& play : bundle.plays) add(byTake_[play.take], play.input);
        }
    }

    const std::vector<Bundle>& bundles_;
    std::size_t known_ = 0;
    std::map<std::filesystem::path, std::vector<At>> byPath_;
    std::map<std::string, std::vector<At>> byHash_;
    std::map<model::Id, std::vector<At>> byTake_;
};

Status MediaCache::stretch(Bundle& bundle, double rate, bool streamed,
                           const std::function<bool()>& cancelled) {
    // The stretch of the source that is read; a loop reads all of it, round and round.
    const bool loops = bundle.loop > 0;
    const double from = loops || bundle.whole || bundle.repeats
                            ? 0
                            : std::floor((model::audioSourceAt(bundle.map, -1) - .5) * rate) / rate;
    const bool resampled =
        std::ranges::any_of(bundle.inputs, [&](const auto& in) { return in.sampleRate != rate; });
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
               (!loops      ? ""
                : resampled ? "|loop-2"
                            : "|loop");
        if (bundle.repeats)
            name += (resampled && !loops ? "|round-2|" : "|round|") +
                    json::formatDouble(bundle.repeats->from) + "|" +
                    json::formatDouble(bundle.repeats->looping ? bundle.repeats->length : 0);
    }

    std::string lasting = name, unhashed = name;
    struct Part {
        Bundle::Input* input;
        std::int64_t first;  // the frame of the audio that the map calls 0
        Audio audio;
        std::size_t firstChannel = 0;
        std::int64_t frames = 0;                                    // of what it gives
        detail::Seams seams{};                                      // where a loop of it goes back
        std::vector<std::shared_ptr<const detail::Seam>> joints{};  // after each run of a ClipPass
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
    for (std::size_t p = 0; p < parts.size(); ++p)
        parts[p].input->content = detail::contentId(output(p));
    using Near = Bundle::Input::Near;
    const auto nearOf = [](const Near& near) {
        return "~" + std::to_string(near.first) + "+" + std::to_string(near.count);
    };
    const auto found = [&](std::size_t p, const std::string& what) {
        auto audio = live(output(p) + what);
        // Recordings get their hashes once they are written, while they already play.
        if (!audio) audio = live(unhashed + "#" + std::to_string(p) + what);
        if (!audio) audio = known(output(p) + what);
        const auto kept = entries_.find(output(p) + what);
        if (!audio && kept != entries_.end())
            audio = std::make_shared<const SourceAudio>(kept->second,
                                                        detail::contentId(output(p) + what));
        return audio;
    };
    // What a later render plays is on the disk by then, and its ends are read there: so the next
    // one finds the same files.
    const auto isWhole = [&](const Bundle::Input& input) {
        return input.played || (streamed && input.later);
    };
    bool complete = true;
    for (std::size_t p = 0; p < parts.size(); ++p) {
        Bundle::Input& of = *parts[p].input;
        if (isWhole(of)) {
            of.audio = found(p, "");
            if (of.audio) live_.insert_or_assign(output(p), of.audio);
            complete = complete && of.audio;
            continue;
        }
        for (Near& near : of.near) {
            near.audio = found(p, nearOf(near));
            if (!near.audio)
                if (const auto all = found(p, "")) {  // it was played until now
                    auto data = std::make_shared<audio::AudioData>();
                    data->sampleRate = rate;
                    data->channels.assign(all->channels(),
                                          std::vector<float>(static_cast<std::size_t>(near.count)));
                    std::vector<float*> to;
                    for (auto& channel : data->channels) to.push_back(channel.data());
                    SUPPLE_TRY(
                        all->read(near.first, static_cast<std::size_t>(near.count), to.data()));
                    near.audio = std::make_shared<const SourceAudio>(
                        std::move(data), detail::contentId(output(p) + nearOf(near)));
                }
            if (near.audio) live_.insert_or_assign(output(p) + nearOf(near), near.audio);
            complete = complete && near.audio;
        }
    }
    if (complete) return okStatus();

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
    FrameInput input{rate, channels, static_cast<std::int64_t>(inputFrames),
                     [&](std::int64_t first, std::size_t count, float* const* to) -> Status {
                         for (const Part& part : parts) {
                             float* const* const channel = to + part.firstChannel;
                             SUPPLE_TRY(loops
                                            ? readRound(*part.audio, part.seams, round,
                                                        part.first + first, count, channel)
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
    std::vector<ClipPass::Frames> runs;
    if (pass && !loops) runs = pass->frames(rate);
    for (Part& part : parts) {
        const Bundle::Input& of = *part.input;
        if (!(of.sampleRate > 0) || of.sampleRate == rate || (!loops && runs.empty())) continue;
        SeamMaker make(*this, of.file, {}, rate, of.frames, of.sampleRate,
                       part.audio->held() != nullptr, cancelled);
        if (loops) {
            detail::Piece all{0, round, 0, static_cast<double>(of.frames)};
            all.drift = detail::driftOf(all, make.step());
            part.seams.pass = make(
                detail::meetingOf([&](std::int64_t) { return std::optional(all); }, make.step()));
            continue;
        }
        const auto count = static_cast<std::int64_t>(runs.size());
        const auto pieceOf = [&](std::int64_t n) {
            const auto i = static_cast<std::size_t>((n % count + count) % count);
            const auto [source, frames] = runs[i];
            const double start = pass->runs[i].source * of.sampleRate +
                                 static_cast<double>(part.first) * make.step();
            const double next = i + 1 < runs.size() ? pass->runs[i + 1].at : pass->seconds;
            return std::optional(detail::Piece{part.first + source, frames, start,
                                               start + (next - pass->runs[i].at) * of.sampleRate});
        };
        for (std::int64_t i = 1; i <= count; ++i)
            part.joints.push_back(make(
                detail::meetingOf([&](std::int64_t n) { return pieceOf(i + n); }, make.step())));
    }
    const RunSeams joints = [&](std::size_t run, std::int64_t first, std::size_t count,
                                float* const* to) {
        for (const Part& part : parts) {
            if (part.joints.empty()) continue;
            const detail::Seam* start = part.joints[run ? run - 1 : runs.size() - 1].get();
            for (std::size_t n = 0; n < count; ++n) {
                const auto heard = heardAtEdge(start, part.joints[run].get(), runs[run].count,
                                               first + static_cast<std::int64_t>(n));
                if (!heard) continue;
                for (std::size_t c = 0; c < heard->seam->channels.size(); ++c)
                    to[part.firstChannel + c][n] =
                        heard->seam->channels[c][static_cast<std::size_t>(heard->frame)];
            }
        }
    };
    const auto speed = map.playrate;
    if (bundle.whole && !(static_cast<double>(longest) / speed <= kMostStreamedFrames))
        return tooLong();
    // What is played now, what others hear of the rest, and then what is later.
    struct Made {
        std::size_t part = 0;
        std::int64_t first = 0, count = 0;  // frames of what that gives
        Near* near = nullptr;
    };
    std::vector<Made> made;
    double samples = 0;  // of all of them
    const auto add = [&](Made one) {
        samples +=
            static_cast<double>(one.count) * static_cast<double>(parts[one.part].audio->channels());
        made.push_back(one);
    };
    for (std::size_t p = 0; p < parts.size(); ++p) {
        parts[p].frames = bundle.whole ? stretchedFrames(parts[p].audio->frames(), speed)
                                       : static_cast<std::int64_t>(bundle.frames);
        if (isWhole(*parts[p].input)) add({p, 0, parts[p].frames});
    }
    for (std::size_t p = 0; p < parts.size(); ++p)
        if (!isWhole(*parts[p].input))
            for (Near& near : parts[p].input->near) add({p, near.first, near.count, &near});
    const std::size_t asked = made.size();
    for (std::size_t p = 0; p < parts.size(); ++p)
        if (!isWhole(*parts[p].input) && parts[p].input->later) add({p, 0, parts[p].frames});
    const auto most = static_cast<double>(options_.holdAtMost);
    std::size_t making = streamed || samples <= most ? made.size() : asked;  // from the first on
    // Hands each its channels, as far as it goes.
    const auto render = [&](const auto& write) -> Status {
        std::int64_t done = 0;
        const FrameOutput each = [&](const float* const* run, std::size_t count) -> Status {
            const std::int64_t end = done + static_cast<std::int64_t>(count);
            std::vector<const float*> given;
            for (std::size_t k = 0; k < making; ++k) {
                const auto& [p, first, length, near] = made[k];
                const Part& part = parts[p];
                const std::int64_t begin = std::max(first, done),
                                   until = std::min({first + length, part.frames, end});
                if (begin >= until) continue;
                given.assign(run + part.firstChannel,
                             run + part.firstChannel + part.audio->channels());
                for (const float*& channel : given) channel += begin - done;
                SUPPLE_TRY(write(k, given.data(), static_cast<std::size_t>(until - begin)));
            }
            done = end;
            return okStatus();
        };
        if (pass)
            return playRound(*pass, input, static_cast<std::int64_t>(bundle.frames), each, joints,
                             cancelled);
        return bundle.whole ? stretchLong(input, speed, map.pitch, each, cancelled)
                            : warpFrames(input, map, static_cast<std::int64_t>(bundle.frames), each,
                                         cancelled);
    };
    const auto nameOf = [&](const Made& one) {
        return "#" + std::to_string(one.part) + (one.near ? nearOf(*one.near) : "");
    };
    const auto keep = [&](const Made& one, std::shared_ptr<const SourceAudio> audio) {
        live_.insert_or_assign(name + nameOf(one), audio);
        (one.near ? one.near->audio : parts[one.part].input->audio) = std::move(audio);
    };
    const auto content = [&](const Made& one) { return detail::contentId(name + nameOf(one)); };
    const auto truncated = [&](const Made& one) {
        return bundle.whole && parts[one.part].audio->truncated();
    };
    if (streamed) {
        std::vector<std::string> names;
        for (const Made& one : made) names.push_back(lasting + nameOf(one));
        auto files = converted(
            options_.folder, names, samples * sizeof(float),
            [&](std::span<detail::AudioFiles::Output> outputs) -> Status {
                making = outputs.size();
                for (std::size_t k = 0; k < making; ++k)
                    SUPPLE_TRY(outputs[k].open(rate, parts[made[k].part].audio->channels()));
                std::vector<float> scratch;
                return render([&](std::size_t k, const float* const* run, std::size_t count) {
                    return append(outputs[k].writer, run, 0, parts[made[k].part].audio->channels(),
                                  count, scratch);
                });
            },
            asked);
        if (files) {
            for (std::size_t k = 0; k < asked; ++k) {
                OpenedFile& file = (*files)[k];
                keep(made[k], std::make_shared<const SourceAudio>(
                                  std::make_shared<DiskStream>(reader(), std::move(file.pages),
                                                               file.channels, file.frames),
                                  rate, truncated(made[k]), content(made[k])));
            }
            return okStatus();
        }
        double played = 0;
        for (const Made& one : std::span(made).first(asked))
            if (one.near || parts[one.part].input->played)
                played += static_cast<double>(one.count) *
                          static_cast<double>(parts[one.part].audio->channels());
        if (files.error().code != "media.cache" || played > most) return std::move(files).error();
        return stretch(bundle, rate, false, cancelled);
    }
    std::vector<std::shared_ptr<audio::AudioData>> held;
    for (const Made& one : std::span(made).first(making)) {
        auto data = std::make_shared<audio::AudioData>();
        data->sampleRate = rate;
        data->truncated = truncated(one);
        data->channels.resize(parts[one.part].audio->channels());
        for (auto& channel : data->channels) channel.reserve(static_cast<std::size_t>(one.count));
        held.push_back(std::move(data));
    }
    SUPPLE_TRY(render([&](std::size_t k, const float* const* run, std::size_t count) {
        for (std::size_t c = 0; c < held[k]->channels.size(); ++c)
            held[k]->channels[c].insert(held[k]->channels[c].end(), run[c], run[c] + count);
        return okStatus();
    }));
    for (std::size_t k = 0; k < making; ++k) {
        const std::shared_ptr<const audio::AudioData> data = std::move(held[k]);
        if (ofJob_) entries_.insert_or_assign(name + nameOf(made[k]), data);
        if (k < asked) keep(made[k], std::make_shared<const SourceAudio>(data, content(made[k])));
    }
    return okStatus();
}

// Makes the joins of one meeting.
struct MediaCache::Through {
    struct In {
        std::size_t bundle = 0, input = 0;
    };
    std::map<const detail::SplicedTakes::StretchedMeeting::Side*, In> of;
};
class MediaCache::JoinMaker {
  public:
    using Meeting = detail::SplicedTakes::StretchedMeeting;
    using Side = Meeting::Side;
    JoinMaker(MediaCache& cache, PreparedSources& to, const detail::SplicedTakes& spliced,
              std::vector<Bundle>& bundles, Bundled& bundled, const Through& through,
              HeardFiles& files, PartSeams& parts, const std::function<bool()>& cancelled)
        : cache_(cache),
          to_(to),
          spliced_(spliced),
          bundles_(bundles),
          bundled_(bundled),
          through_(through),
          files_(files),
          parts_(parts),
          cancelled_(cancelled),
          rate_(to.sampleRate),
          together_(to.session) {}

    Status operator()(const Meeting& meeting) {
        std::vector<Lane> all;
        for (const Meeting::Lane& lane : meeting.lanes) {
            Lane made;
            made.of = &lane;
            made.back = meeting.back;
            if (lane.before) made.before = voiceOf(*lane.before, true);
            if (lane.after) made.after = voiceOf(*lane.after, false);
            if (made.before || made.after) all.push_back(std::move(made));
        }
        // Where a recording has more channels than go through one stretcher, each part of them that
        // did has a join of its own.
        std::map<std::size_t, std::vector<Lane>> joins;
        std::map<std::size_t, std::size_t> of;  // what turns, by what it turned to
        for (const Lane& lane : all)
            if (lane.stays() && lane.turns())
                of.try_emplace(lane.turns()->from, lane.stays()->from);
        for (Lane& lane : all) {
            if (lane.stays()) {
                joins[lane.stays()->from].push_back(std::move(lane));
            } else if (const auto to = of.find(lane.turns()->from); to != of.end()) {
                joins[to->second].push_back(std::move(lane));
            }
        }
        for (auto& [from, lanes] : joins) SUPPLE_TRY(make(std::move(lanes), meeting.back));
        return okStatus();
    }

  private:
    // What is heard on one side, and of what is stretched the file.
    struct Voice {
        detail::JoinSide side{};
        std::string name;   // the same for the same
        bool named = true;  // whether it has one
        model::Id source{};
        std::size_t from = 0;  // what went through one stretcher: a bundle, or one more each
        std::int64_t join = 0, frames = 0;
        double speed = 1, pitch = 0;
        std::function<double(double)> map{};  // JoinRead's
        bool stretched = false;
        bool file = false;                  // it plays its file from end to end
        double ahead = 0;                   // how far its file is read ahead of its bundle, seconds
        std::optional<std::size_t> with{};  // the bundle of one that isn't stretched,
        std::optional<FrameInput> tape{};   // and its file, which `map` reads from its edge there
    };
    struct Lane {
        const Meeting::Lane* of = nullptr;
        bool back = true;
        std::optional<Voice> before, after;
        const std::optional<Voice>& stays() const { return back ? after : before; }
        const std::optional<Voice>& turns() const { return back ? before : after; }
    };
    static constexpr std::size_t kPlain = SIZE_MAX;  // what isn't stretched
    // Of each stretcher before the join, or behind it, a file whose place there is known.
    using Firsts = std::map<std::pair<std::size_t, bool>, const Voice*>;

    // What an item plays that isn't stretched together with others, and of one that isn't stretched
    // at all what its last or its first frames are.
    struct Sound {
        Audio audio;
        std::shared_ptr<const detail::Seams> seams;
    };
    Sound soundOf(const Side& side, const Side::Part& at) {
        if (const auto found = to_.takes.find(at.take);
            !at.print && found != to_.takes.end() && !found->second.itemLocal)
            return {found->second.data, found->second.seams};
        const model::MediaSource& md = *to_.session.media.find(*side.plays->source);
        const File file = files_.file(*side.plays->source);
        const MediaVariant variant = variantOf(*side.plays);
        Sound out;
        Audio& audio = beside_[{*side.plays->source, variantName(rate_, variant)}];
        if (!audio) {
            const double samples = static_cast<double>(md.frames) * md.channels * rate_ /
                                   md.sampleRate / variant.speed();
            if (auto made =
                    cache_.source(file, rate_, variant,
                                  samples > static_cast<double>(cache_.options_.streamAbove),
                                  samples, cancelled_))
                audio = std::move(*made);
        }
        out.audio = audio;
        if (!audio || !at.print || variant.stretch()) return out;
        for (const auto& part : spliced_.printedIn(at.take))
            if (part.at == *at.print && (part.lacks || rate_ / variant.speed() != md.sampleRate)) {
                SeamMaker make(cache_, file, variant, rate_, md.frames, md.sampleRate,
                               audio->held() != nullptr, cancelled_, &files_);
                out.seams = make.all(spliced_.of(part, audio->frames(), make.step()));
            }
        return out;
    }

    // Nothing if it can't be read: the other one ends or begins as if it was alone then.
    std::optional<Voice> voiceOf(const Side& side, bool first) {
        const MediaVariant variant = variantOf(*side.plays);
        if (const auto found = through_.of.find(&side); found != through_.of.end())
            return voiceIn(found->second, side, bundles_[found->second.bundle].joinOf(side), first);
        if (side.as == Side::As::Map || (side.as == Side::As::Pass && side.stretched))
            return std::nullopt;  // that isn't heard
        if (variant.stretch() && together_.recordedWith(*side.plays->source).size() > 1) {
            for (const auto& [b, input] : bundled_.of(files_.file(*side.plays->source)))
                if (bundles_[b].playsAs(*side.plays))
                    return voiceIn({b, input}, side, side.join, first);
            return std::nullopt;
        }
        const Sound sound = soundOf(side, side.parts.front());
        if (!sound.audio || sound.audio->empty()) return std::nullopt;
        Voice out;
        out.name = std::to_string(sound.audio->content());
        out.named = sound.audio->content() != 0;
        out.source = *side.plays->source;
        out.join = side.join;
        out.frames = sound.audio->frames();
        out.from = kPlain;
        out.file = side.as == Side::As::File;
        const std::int64_t length = side.parts.front().length;
        if (!variant.stretch()) {
            // Frame n from the join on, as the item has it with its own seams (Clip::heardAt).
            const std::int64_t round = out.file ? 0 : sound.audio->frames();
            if (round) out.name += " round";
            out.side.heard = {
                rate_, sound.audio->channels(), length,
                [sound, length, first, round, join = side.join](std::int64_t at, std::size_t count,
                                                                float* const* to) -> Status {
                    SUPPLE_TRY(round ? readRound(*sound.audio, {}, round, join + at, count, to)
                                     : sound.audio->read(join + at, count, to));
                    if (!sound.seams) return okStatus();
                    for (std::size_t n = 0; n < count; ++n) {
                        const std::int64_t k =
                            (first ? length : 0) + at + static_cast<std::int64_t>(n);
                        auto there = detail::heardAtEdge(first ? nullptr : sound.seams->start.get(),
                                                         first ? sound.seams->end.get() : nullptr,
                                                         length, k);
                        if (round && !there) {
                            const std::int64_t frame =
                                (((join + at + static_cast<std::int64_t>(n)) % round) + round) %
                                round;
                            // (Away from the join it goes on, for it doesn't matter there how
                            // long the item is.)
                            there = detail::heardInPass(
                                *sound.seams, round, frame, k, !first && k >= 0 && k <= frame,
                                first && k < length && k - frame + round == length);
                        }
                        if (there)
                            for (std::size_t c = 0; c < sound.audio->channels(); ++c)
                                to[c][n] =
                                    there->seam
                                        ->channels[c][static_cast<std::size_t>(there->frame)];
                    }
                    return okStatus();
                }};
            return out;
        }
        out.from = bundles_.size() + ++alone_;
        out.stretched = true;
        out.speed = variant.playrate;
        out.pitch = variant.pitch;
        out.side.heard = {rate_, sound.audio->channels(), length,
                          [audio = sound.audio, join = side.join](
                              std::int64_t at, std::size_t count, float* const* to) {
                              return audio->read(join + at, count, to);
                          }};
        const auto file = files_.later(out.source, to_.forms);
        if (!file) return std::nullopt;
        out.side.file = *file;
        out.side.at = first ? static_cast<double>(file->frames) : 0;
        return out;
    }

    // One that goes through a stretcher together with the others of its bundle, or by itself, or
    // that is a tape with them, whether anything plays it or not.
    std::optional<Voice> voiceIn(const Through::In& in, const Side& side, std::int64_t join,
                                 bool first) {
        const Bundle& bundle = bundles_[in.bundle];
        const Bundle::Input& of = bundle.inputs[in.input];
        const bool rounds = side.as == Side::As::Pass;
        const auto passes = static_cast<std::int64_t>(bundle.frames);  // of what goes round
        const Bundle::Input::Near* const near =
            of.audio ? nullptr : of.nearTo(rounds && first ? join + passes : join, first, reach());
        const Audio audio = near ? near->audio : of.audio;
        const auto file = audio && !of.error ? files_.later(of.source, to_.forms) : std::nullopt;
        if (!file) return std::nullopt;
        Voice out;
        out.source = of.source;
        out.join = join;
        out.stretched = side.stretched;
        out.ahead = of.startOffset - bundle.map.startOffset;
        if (out.stretched)
            out.from = in.bundle;
        else
            std::tie(out.from, out.with) = std::pair(kPlain, in.bundle);
        out.file = side.as == Side::As::File;
        out.frames = !out.file ? side.lasts : near ? bundle.framesOf(of, rate_) : audio->frames();
        out.name = std::to_string(of.content);  // the same for all of it and what is near
        const std::int64_t base = near ? near->first : 0;
        out.side.heard = {
            rate_, audio->channels(), audio->frames(),
            [audio, join, base, passes, rounds](std::int64_t at, std::size_t count,
                                                float* const* to) -> Status {
                if (!rounds) return audio->read(join + at - base, count, to);
                std::vector<float*> into(audio->channels());
                for (std::size_t done = 0; done < count;) {
                    const std::int64_t frame =
                        ((join + at + static_cast<std::int64_t>(done)) % passes + passes) % passes;
                    const std::size_t run =
                        std::min(count - done, static_cast<std::size_t>(passes - frame));
                    for (std::size_t c = 0; c < into.size(); ++c) into[c] = to[c] + done;
                    SUPPLE_TRY(audio->read(frame - base, run, into.data()));
                    done += run;
                }
                return okStatus();
            }};
        const FrameInput all = side.loop > 0 ? roundOf(*file) : *file;
        const double at = static_cast<double>(side.join) / rate_;
        const auto reading = [&](double from) {
            return [map = std::make_shared<const model::Take>(side.map), loop = side.loop, at, from,
                    rate = rate_](double off) {
                return (model::AudioWarpMap(*map, loop).sourceAt(at + off / rate) - from) * rate;
            };
        };
        if (!side.stretched) {
            double edge = first ? static_cast<double>(file->frames) / file->sampleRate : 0;
            const double there = model::audioSourceAt(side.map, at, side.loop);
            if (side.loop > 0) edge += std::round((there - edge) / side.loop) * side.loop;
            out.tape = all;
            out.map = reading(edge);
            return out;
        }
        out.speed = variantOf(bundle.map).playrate;
        out.pitch = bundle.map.pitch;
        out.side.file = all;
        if (model::activeWarp(*side.plays))
            out.map = reading(model::audioSourceAt(side.map, at, side.loop));
        return out;
    }
    // `file` again and again.
    static FrameInput roundOf(const FrameInput& file) {
        FrameInput out = file;
        out.loops = true;
        out.read = [file](std::int64_t first, std::size_t count, float* const* to) -> Status {
            std::vector<float*> into(file.channels);
            for (std::size_t done = 0; done < count;) {
                const std::int64_t at =
                    ((first + static_cast<std::int64_t>(done)) % file.frames + file.frames) %
                    file.frames;
                const std::size_t run =
                    std::min(count - done, static_cast<std::size_t>(file.frames - at));
                for (std::size_t c = 0; c < into.size(); ++c) into[c] = to[c] + done;
                SUPPLE_TRY(file.read(at, run, into.data()));
                done += run;
            }
            return okStatus();
        };
        return out;
    }

    // What else was recorded with `known`, which isn't stretched, as it would play.
    void addRest(const Voice& known, const Side& side, std::vector<Voice>& to) {
        for (const auto& [id, offset] : together_.recordedWith(known.source)) {
            const auto is = [&](const Voice& voice) { return sameFile(voice.source, id); };
            if (is(known) || std::ranges::any_of(to, is)) continue;
            const std::string* const identity = files_.identity(id);
            const auto input = identity ? files_.later(id, to_.forms) : std::nullopt;
            if (!input) continue;
            const double target = rate_ / variantOf(*side.plays).speed();
            const bool rounds = side.as == Side::As::Pass;
            Voice voice;
            voice.name =
                *identity + variantName(rate_, variantOf(*side.plays)) + (rounds ? " round" : "");
            voice.source = id;
            voice.from = kPlain;
            voice.join = side.join;
            voice.frames = known.frames;
            voice.side.heard = {
                rate_, input->channels, known.side.heard.frames,
                [in = rounds ? roundOf(*input) : *input, target, join = side.join](
                    std::int64_t at, std::size_t count, float* const* out) -> Status {
                    const dsp::WindowedResampler resampler(in.frames, in.sampleRate, target);
                    const bool same = in.sampleRate == target;
                    const std::int64_t begin =
                                           same ? join + at
                                                : resampler.firstTap(resampler.position(join + at)),
                                       end = same ? begin + static_cast<std::int64_t>(count)
                                                  : resampler.firstTap(resampler.position(
                                                        join + at +
                                                        static_cast<std::int64_t>(count))) +
                                                        resampler.taps();
                    const std::int64_t from = in.loops
                                                  ? begin
                                                  : std::clamp<std::int64_t>(begin, 0, in.frames),
                                       until = in.loops
                                                   ? end
                                                   : std::clamp<std::int64_t>(end, from, in.frames);
                    std::vector<std::vector<float>> all(
                        in.channels, std::vector<float>(static_cast<std::size_t>(end - begin)));
                    std::vector<float*> into;
                    for (auto& channel : all) into.push_back(channel.data() + (from - begin));
                    if (from < until)
                        SUPPLE_TRY(
                            in.read(from, static_cast<std::size_t>(until - from), into.data()));
                    for (std::size_t c = 0; c < all.size(); ++c)
                        for (std::size_t n = 0; n < count; ++n) {
                            if (same) {
                                out[c][n] = all[c][n];
                                continue;
                            }
                            const double position =
                                resampler.position(join + at + static_cast<std::int64_t>(n));
                            const std::span<const float> taps(
                                all[c].data() + (resampler.firstTap(position) - begin),
                                static_cast<std::size_t>(resampler.taps()));
                            out[c][n] = resampler.at(position, taps);
                        }
                    return okStatus();
                }};
            to.push_back(std::move(voice));
        }
    }

    // One channel, or more, of a join, and those of the meeting's lanes that play what it gives.
    struct Heard {
        std::optional<Voice> before, after;
        std::vector<const Meeting::Lane*> of{};
        bool meets = false;  // on a track
        bool tells = true;
    };
    static std::string nameOf(const std::optional<Voice>& voice) {
        return voice ? voice->name + "@" + std::to_string(voice->join) : "";
    }

    Status make(std::vector<Lane> lanes, bool back) {
        std::vector<Heard> all;
        std::map<std::string, std::size_t> known;
        const auto add = [&](std::optional<Voice> before, std::optional<Voice> after,
                             const Meeting::Lane* of) {
            const auto [at, fresh] =
                known.try_emplace(nameOf(before) + "|" + nameOf(after), all.size());
            if (fresh) all.push_back({std::move(before), std::move(after)});
            if (of) all[at->second].of.push_back(of);
        };
        // What meets on a track, first.
        for (Lane& lane : lanes)
            if (lane.before && lane.after) add(lane.before, lane.after, lane.of);
        if (all.empty()) return okStatus();
        const std::size_t meets = all.size();
        for (Heard& each : all) each.meets = true;
        // Of each stretcher the files begin together, and so one tells where they all are.
        Firsts first;
        std::map<std::pair<std::size_t, bool>, const Side*> sides;
        for (const Lane& lane : lanes)
            if (lane.before && lane.after)
                for (const bool before : {true, false}) {
                    const Voice& voice = before ? *lane.before : *lane.after;
                    first.try_emplace({voice.from, before}, &voice);
                    sides.try_emplace({voice.from, before},
                                      before ? &*lane.of->before : &*lane.of->after);
                }
        // The rest of both recordings, whether anything plays it or not: so it doesn't matter to
        // the others whether it does.
        std::array<std::vector<Voice>, 2> rest;
        for (const auto& [at, voice] : first) {
            const auto& [from, before] = at;
            auto& to = rest[before ? 0 : 1];
            const auto meetsToo = [&](const Voice& other) {
                return std::ranges::any_of(std::span(all).first(meets), [&](const Heard& each) {
                    const Voice& own = before ? *each.before : *each.after;
                    return own.from == other.from &&
                           (own.name == other.name || sameFile(own.source, other.source));
                });
            };
            std::vector<Voice> found;
            const Side& side = *sides.at(at);
            if (from < bundles_.size() || voice->with) {
                const std::size_t b = voice->with.value_or(from);
                for (std::size_t i = 0; i < bundles_[b].inputs.size(); ++i)
                    if (auto other = voiceIn({b, i}, side, voice->join, before))
                        found.push_back(std::move(*other));
            } else if (from == kPlain) {
                addRest(*voice, side, found);
            }
            for (Voice& other : found)
                if (!meetsToo(other)) to.push_back(std::move(other));
        }
        for (std::size_t i = 0; i < std::min(rest[0].size(), rest[1].size()); ++i)
            add(rest[0][i], rest[1][i], nullptr);
        // In an order that doesn't depend on the tracks.
        std::ranges::sort(all, {}, [](const Heard& each) {
            const auto key = [](const std::optional<Voice>& voice) {
                return voice ? std::tuple(0, voice->source, voice->name)
                             : std::tuple(1, model::Id{}, std::string());
            };
            return std::tuple(key(each.before), key(each.after));
        });
        // What ends or begins alone follows them, and they don't hear that it does: so they are the
        // same whether one of them goes on.
        std::vector<Heard> with = all;
        for (Heard& each : with) each.of.clear();
        all.swap(with);
        known.clear();
        for (std::size_t i = 0; i < all.size(); ++i)
            known.emplace(nameOf(all[i].before) + "|" + nameOf(all[i].after), i);
        for (Lane& lane : lanes)
            if (!(lane.before && lane.after)) add(lane.before, lane.after, lane.of);
        all.swap(with);
        SUPPLE_TRY(joinApart(std::move(all), first, back));
        const bool any =
            std::ranges::any_of(with, [](const Heard& each) { return !each.of.empty(); });
        return any ? joinApart(std::move(with), first, back) : okStatus();
    }

    // More than one stretcher takes are left without what nobody plays, or made apart.
    Status joinApart(std::vector<Heard> all, const Firsts& first, bool back) {
        const auto channelsOf = [](const Heard& each) {
            return std::max(each.before ? each.before->side.heard.channels : 1,
                            each.after ? each.after->side.heard.channels : 1);
        };
        constexpr auto kMost = static_cast<std::size_t>(kMostTogether);
        std::size_t channels = 0;
        for (const Heard& each : all) channels += channelsOf(each);
        if (channels > kMost)
            std::erase_if(all, [](const Heard& each) { return each.of.empty() && !each.meets; });
        for (std::size_t begin = 0; begin < all.size();) {
            std::size_t end = begin;
            channels = 0;
            while (end < all.size() && (end == begin || channels + channelsOf(all[end]) <= kMost))
                channels += channelsOf(all[end++]);
            SUPPLE_TRY(join(std::span(all).subspan(begin, end - begin), first, back));
            begin = end;
        }
        return okStatus();
    }

    Status join(std::span<Heard> all, const Firsts& first, bool back) {
        if (cancelled_ && cancelled_()) return preparationCancelled();
        const auto both = [](const Heard& each) { return each.before && each.after; };
        const auto meets = std::ranges::find_if(all, both);
        if (meets == all.end()) return okStatus();
        // The files of one stretcher are read from one place in time on, whatever their rates are.
        const auto place = [&](Voice& voice, bool before) {
            const auto found = first.find({voice.from, before});
            if (!voice.side.file || voice.from >= bundles_.size() || found == first.end()) return;
            const Voice& from = *found->second;
            const double seconds =
                (before ? static_cast<double>(from.side.file->frames) / from.side.file->sampleRate
                        : 0) +
                static_cast<double>(voice.join - from.join) * voice.speed / rate_ +
                (voice.ahead - from.ahead);
            voice.side.at = seconds * voice.side.file->sampleRate;
        };
        // (One by itself keeps the name that it has had.)
        const auto alone = [&](const Voice& voice) { return voice.from >= bundles_.size(); };
        const bool one = all.size() == 1 && alone(*meets->before) && alone(*meets->after);
        std::string name = one ? "join-1" : back ? "join-2|back" : "join-2|on";
        bool named = true;
        std::map<std::size_t, std::size_t> turns;
        std::set<std::string> told;
        detail::Join asked;
        asked.back = back;
        asked.first.room = asked.second.room = INT64_MAX;
        for (Heard& each : all) {
            if (each.before) place(*each.before, true);
            if (each.after) place(*each.after, false);
            // (A file has its say once in how loud the second begins.)
            const bool a = told.insert("<" + nameOf(each.before)).second,
                       b = told.insert(">" + nameOf(each.after)).second;
            each.tells = both(each) && (a || b);
            const auto& turning = back ? each.before : each.after;
            const std::size_t as =
                turning ? turns.try_emplace(turning->from, turns.size()).first->second : 0;
            name += "|" + nameOf(each.before) + "|" + nameOf(each.after);
            if (!one) {
                name += "|" + std::to_string(as) + (each.tells ? "" : "-");
                // (Of files that aren't as long as each other it matters which of them meet.)
                for (const auto* voice : {&each.before, &each.after})
                    if (*voice) name += "@" + json::formatDouble((*voice)->side.at);
            }
            detail::JoinLane lane;
            lane.turns = as;
            lane.tells = each.tells;
            lane.follows = !both(each);
            for (const auto* voice : {&each.before, &each.after}) {
                if (!*voice) continue;
                named = named && (*voice)->named;
                (voice == &each.before ? lane.first : lane.second) = (*voice)->side;
                detail::JoinRead& read = voice == &each.before ? asked.first : asked.second;
                read.speed = (*voice)->speed;
                read.pitch = (*voice)->pitch;
                if (!read.map && !(*voice)->tape) read.map = (*voice)->map;
                // Of a file that meets others at both of its ends each has a part of it. How much
                // of it its item plays doesn't matter: what is cut elsewhere sounds as before here.
                if (both(each))
                    read.room = std::min(
                        read.room, (*voice)->stretched
                                       ? (*voice)->frames * (voice == &each.before ? 6 : 4) / 10
                                       : (*voice)->frames);
            }
            asked.lanes.push_back(std::move(lane));
        }
        if (one) name = "join-1|" + nameOf(meets->before) + "|" + nameOf(meets->after);
        std::shared_ptr<const detail::Joined> joined;
        if (named) joined = cache_.joins_[name].lock();
        if (!joined) {
            std::vector<detail::Joined::Lane> tapes(all.size());
            bool taped = false;
            for (std::size_t i = 0; i < all.size(); ++i)
                for (const bool before : {true, false}) {
                    if (!both(all[i]) || !(before ? all[i].before : all[i].after)->tape) continue;
                    auto seam = tapeOf(all[i], before);
                    if (!seam) continue;
                    taped = true;
                    hearSeam(before ? *asked.lanes[i].first : *asked.lanes[i].second, *seam);
                    (before ? tapes[i].end : tapes[i].start) = std::move(*seam);
                }
            auto made = detail::joinStretched(asked, rate_);
            if (!made) return okStatus();  // (a file that can't be read for that does without)
            if (made->lanes.empty())
                for (std::size_t i = 0; i < all.size(); ++i) {
                    // (One that isn't stretched has a frame for it by now.)
                    const Heard& each = all[i];
                    if (!both(each) || !each.before->stretched || !each.before->file ||
                        each.before->join != each.before->frames + 1)
                        continue;
                    auto filled = detail::fillLast(each.before->side.heard, each.after->side.heard);
                    if (!filled) continue;
                    made->lanes.resize(all.size());
                    made->lanes[i].end = std::move(*filled);
                }
            if (taped) made->lanes.resize(all.size());
            for (std::size_t i = 0; taped && i < all.size(); ++i) {
                if (tapes[i].end) made->lanes[i].end = std::move(tapes[i].end);
                if (tapes[i].start) made->lanes[i].start = std::move(tapes[i].start);
            }
            joined = std::make_shared<const detail::Joined>(std::move(*made));
            if (named) cache_.joins_[name] = joined;
        }
        if (named) to_.joins.emplace(name, joined);
        for (std::size_t i = 0; i < joined->lanes.size(); ++i)
            for (const Meeting::Lane* lane : all[i].of) {
                if (lane->before) put(*lane->before, true, joined, joined->lanes[i].end);
                if (lane->after) put(*lane->after, false, joined, joined->lanes[i].start);
            }
        return okStatus();
    }

    // What one that is a tape plays there, once it hears the other; nothing if that can't be read.
    std::optional<detail::Seam> tapeOf(const Heard& meets, bool before) const {
        detail::JoinLane lane;
        for (const bool first : {true, false}) {
            const Voice& voice = first ? *meets.before : *meets.after;
            detail::JoinSide side = voice.side;
            if (voice.tape) {
                side.file = voice.tape;
                side.at = first ? static_cast<double>(voice.tape->frames) : 0;
            }
            (first ? lane.first : lane.second) = std::move(side);
        }
        auto seam =
            detail::joinTape(lane, before, (before ? meets.before : meets.after)->map, rate_);
        return seam ? std::optional(std::move(*seam)) : std::nullopt;
    }
    // Lets the rest of a join hear `seam` there.
    static void hearSeam(detail::JoinSide& side, const detail::Seam& seam) {
        side.heard.read = [read = std::move(side.heard.read),
                           seam = std::make_shared<const detail::Seam>(seam)](
                              std::int64_t at, std::size_t count, float* const* to) -> Status {
            SUPPLE_TRY(read(at, count, to));
            for (std::size_t n = 0; n < count; ++n) {
                const std::int64_t k = at + static_cast<std::int64_t>(n) + seam->before;
                if (k < 0 || k >= seam->before + seam->after) continue;
                for (std::size_t c = 0; c < seam->audio.channels.size(); ++c)
                    to[c][n] = seam->audio.channels[c][static_cast<std::size_t>(k)];
            }
            return okStatus();
        };
    }

    // Each part of what plays there has its frames of it.
    void put(const Side& side, bool ends, const std::shared_ptr<const detail::Joined>& joined,
             const std::optional<detail::Seam>& seam) {
        if (!seam) return;
        const std::int64_t all = ends ? seam->before : seam->after, from = ends ? -all : 0;
        for (const Side::Part& part : side.parts) {
            const std::int64_t first = std::max(from, part.begin),
                               last = std::min(from + all, part.begin + part.length);
            if (first >= last) continue;
            std::shared_ptr<const detail::Seam> own(joined, &*seam);
            if (last - first < all) {
                detail::Seam cut;
                (ends ? cut.before : cut.after) = last - first;
                cut.audio.sampleRate = rate_;
                for (const auto& channel : seam->audio.channels)
                    cut.audio.channels.emplace_back(channel.begin() + (first - from),
                                                    channel.begin() + (last - from));
                own = std::make_shared<const detail::Seam>(std::move(cut));
            }
            const auto set = [&](detail::Seams& seams) { (ends ? seams.end : seams.start) = own; };
            if (part.print) {
                set(parts_[*part.print]);
            } else if (const auto found = to_.takes.find(part.take); found != to_.takes.end()) {
                detail::Seams seams = found->second.seams ? *found->second.seams : detail::Seams{};
                set(seams);
                found->second.seams = std::make_shared<const detail::Seams>(std::move(seams));
            }
        }
    }

    std::int64_t reach() const { return detail::joinReach(rate_); }
    bool sameFile(model::Id a, model::Id b) {
        return a == b || (files_.identity(a) && files_.identity(b) &&
                          *files_.identity(a) == *files_.identity(b));
    }

    MediaCache& cache_;
    PreparedSources& to_;
    const detail::SplicedTakes& spliced_;
    std::vector<Bundle>& bundles_;
    Bundled& bundled_;
    const Through& through_;
    HeardFiles& files_;
    PartSeams& parts_;
    const std::function<bool()>& cancelled_;
    const double rate_;
    const model::StretchedTogether together_;
    std::map<std::pair<model::Id, std::string>, Audio> beside_;  // that nothing here plays
    std::size_t alone_ = 0;
};

Result<MediaCache::PartSeams> MediaCache::addJoins(PreparedSources& to,
                                                   const detail::SplicedTakes& spliced,
                                                   const std::set<model::Id>& needed,
                                                   std::vector<Bundle>& bundles, Bundled& bundled,
                                                   const Through& through, HeardFiles& files,
                                                   const std::function<bool()>& cancelled) {
    PartSeams parts;
    if (spliced.stretchedMeetings().empty()) return parts;
    JoinMaker make(*this, to, spliced, bundles, bundled, through, files, parts, cancelled);
    for (const auto& meeting : spliced.stretchedMeetings()) {
        if (cancelled && cancelled()) return preparationCancelled();
        const auto isNeeded = [&](const auto& side) {
            return side && std::ranges::any_of(side->parts, [&](const auto& part) {
                       return needed.contains(part.take);
                   });
        };
        if (std::ranges::any_of(meeting.lanes, [&](const auto& lane) {
                return isNeeded(lane.before) || isNeeded(lane.after);
            }))
            SUPPLE_TRY(make(meeting));
    }
    return parts;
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
                                const std::vector<std::int64_t>& begins, bool unplayed = false) {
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
                                          md.frames,
                                          md.sampleRate,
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
            if (!bundle.plays.empty() || unplayed) bundles.push_back(std::move(bundle));
    };

    // Files of a recording go through one stretcher, whichever of them are played
    // (docs/specs/playrate.md#stretched-together).
    const model::StretchedTogether together(s);
    const detail::SplicedTakes spliced(s, owners, rate);
    const auto loops = [&](model::Id id) { return spliced.loops(id); };
    // Of a take that is stretched without markers and goes round, though not in whole frames: where
    // in the round it begins.
    const auto roundOf = [&](model::Id id) {
        return spliced.loops(id) ? std::nullopt : spliced.goesRound(id);
    };
    const auto spanOf = [&](model::Id take) {  // in the song, or of a clip from its start
        const auto* item = ownerOf(s, owners, take);
        if (item) return model::itemSpan(s, *item);
        return model::ItemSpan{0, 0, s.clips.find(*owners.of(take))->length};
    };
    // The takes of clips that play what is stretched again and again.
    std::set<model::Id> repeating;
    for (const auto& [take, clip] : launched)
        if (clip->length > 0 && spliced.stretched(take) && !loops(take) &&
            (clip->mode != model::ClipMode::Once ||
             (clip->loop.on && !model::clipWindow(s, *clip, *s.takes.find(take)).begins)))
            repeating.insert(take);
    // Leaves a run without markers the takes that `goes` accepts. Files that aren't as long as a
    // loop of theirs don't fit.
    const auto keepOf = [&](model::StretchedRun& run, double loop, const auto& goes) {
        std::erase_if(run.takes, [&](const auto& heard) { return !goes(heard.take); });
        if (!(loop > 0)) return;
        std::vector<std::size_t> now;
        std::vector<model::StretchedRun::File> files;
        for (const auto& file : run.files) {
            const model::MediaSource& md = *s.media.find(file.source);
            now.push_back(files.size());
            if (md.sampleRate > 0 && static_cast<double>(md.frames) / md.sampleRate == loop)
                files.push_back(file);
        }
        run.files = std::move(files);
        for (auto& heard : run.takes) heard.file = now[heard.file];
    };
    // The takes of such a run that go round as `id` does, or those that are played as they are.
    const auto takeApart = [&](model::Id id, model::StretchedRun& run) {
        const auto loopOf = [&](model::Id take) {
            return loops(take) || roundOf(take) ? model::sourceSeconds(s, *s.takes.find(take)) : 0;
        };
        const double loop = loopOf(id);
        if (loop > 0 && !run.recording) {  // of a file by itself: it isn't told of its copies
            const model::Take& take = *s.takes.find(id);
            run.takes.clear();
            for (const model::Id other : playing)
                if (const auto* t = s.takes.find(other);
                    t && t->source == take.source && model::sameSpeed(*t, take))
                    run.takes.push_back({other, 0});
        }
        keepOf(run, loop, [&](model::Id take) {
            return loopOf(take) == loop && loops(take) == loops(id) && !repeating.contains(take);
        });
    };
    // A loop of what is stretched, for all that go round in it. `unplayed`: only what is heard of
    // it where files meet.
    const auto addPasses = [&](const model::StretchedRun& run, const model::Take& own,
                               bool unplayed = false) {
        const double loop = model::sourceSeconds(s, own), pass = loop / own.playrate;
        Bundle shape;
        shape.map = runMap(marked(own, loop, 0), run, 0, rate);
        shape.loop = loop;
        shape.duration = pass;
        shape.frames = std::round(pass * rate);
        shape.repeats = model::ClipWindow{.period = pass, .length = pass};
        shape.repeats->looping = true;
        shape.repeats->begins = 0;
        shape.round = true;
        addBundles(run, shape, std::vector<std::int64_t>(run.takes.size()), unplayed);
    };
    const auto addLoop = [&](model::Id id) {
        model::StretchedRun run = together.of(together.with(id).front());
        takeApart(id, run);
        addPasses(run, *s.takes.find(run.takes.front().take));
    };
    // Up to where a take is read that has markers, or goes round as if it had, for one that meets
    // it at its start: from its first marker on.
    std::map<model::Id, std::int64_t> readTo;
    using Side = detail::SplicedTakes::StretchedMeeting::Side;
    const std::int64_t reach = detail::joinReach(rate);
    for (const auto& meeting : spliced.stretchedMeetings())
        for (const auto& lane : meeting.lanes)
            if (const auto& side = lane.after; side && side->as == Side::As::Map)
                for (const auto& part : side->parts)
                    if (!part.print) readTo[part.take] = side->join + reach;
    // The parts of prints that something goes on from or to, which reads on into them.
    std::vector<detail::SplicedTakes::Printed> readInto;
    for (const model::Id id : needed)
        for (auto& part : spliced.printedIn(id))
            if (part.unrolled) readInto.push_back(std::move(part));
    const auto addRun = [&](model::Id id, double loop) {
        // As the first of its takes sees it: so it is the same run in every render.
        model::StretchedRun run = together.of(together.with(id).front());
        const bool round = roundOf(id).has_value();
        if (!model::activeWarp(*s.takes.find(id))) takeApart(id, run);
        const auto read = [&](model::Id take) {
            const model::Take& t = *s.takes.find(take);
            return round ? marked(t, loop, *roundOf(take)) : t;
        };
        const model::Take asked = read(run.takes.front().take);
        const bool warped = model::activeWarp(asked);
        std::vector<WarpedSpan> spans(run.takes.size());
        WarpedSpan all{0, 0};  // from the first marker on, wherever the items begin
        for (std::size_t i = 0; warped && i < run.takes.size(); ++i) {
            const model::Id take = run.takes[i].take;
            spans[i] = warpedSpan(spanOf(take), read(take), rate, loop);
            all = {std::min(all.first, spans[i].first), std::max(all.end, spans[i].end)};
            if (const auto to = readTo.find(take); to != readTo.end())
                all.end = std::max(all.end, to->second);
        }
        for (const auto& part : readInto)
            if (warped && std::ranges::any_of(run.takes, [&](const auto& play) {
                    const auto* item = ownerOf(s, owners, play.take);
                    return item && isPartOf(*item, *s.takes.find(play.take), part);
                })) {
                const WarpedSpan span = printedSpan(s, part, rate);
                all = {std::min(all.first, span.first), std::max(all.end, span.end)};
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
        if (round) {
            const double pass = loop / asked.playrate * rate;
            frames = std::ceil(passesFor(frames / pass) * pass);
        }
        Bundle shape;
        shape.map = map;
        shape.begins = all.first;
        shape.items = warped;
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
        const bool warped = model::activeWarp(*t);
        if (loops(id)) {
            addLoop(id);
            continue;
        }
        if (!warped && roundOf(id)) {
            addRun(id, model::sourceSeconds(s, *t));
            continue;
        }
        const double loop = model::loopSeconds(s, *it, *t);
        if (warped && it->loop && loop == 0) {  // a loop of unknown length
            add(id, *t, *md);
            continue;
        }
        if (together.of(id).recording) {
            addRun(id, loop);
            continue;
        }
        add(id, *t, *md);
    }
    // Whether `take`, which has no markers, is of a clip that plays as `clip` does with `id`.
    const auto playsAs = [&](const model::Clip& clip, model::Id id, model::Id take) {
        if (!repeating.contains(take)) return false;
        const model::Clip& other = *s.clips.find(*owners.of(take));
        const model::Take &a = *s.takes.find(id), &b = *s.takes.find(take);
        return a.startOffset == b.startOffset && clip.mode == other.mode &&
               clip.length == other.length && clip.loop == other.loop &&
               model::loopSeconds(s, clip, a) == model::loopSeconds(s, other, b);
    };
    // One period of the clips that play alike. A clip that plays once is as long as the item it
    // would be, and equals it; one that repeats goes round whole frames, as its player does.
    const auto addClips = [&](const model::Clip& clip, model::Id id) {
        model::StretchedRun run = together.of(together.with(id).front());
        const bool warped = model::activeWarp(*s.takes.find(id));
        if (!warped)
            keepOf(run, model::loopSeconds(s, clip, *s.takes.find(id)),
                   [&](model::Id take) { return playsAs(clip, id, take); });
        const model::Take& own = *s.takes.find(run.takes.front().take);
        const model::ClipWindow window = model::clipWindow(s, clip, own);
        const double loop = model::loopSeconds(s, clip, own);
        const model::Take base =
            warped ? own : marked(own, model::sourceSeconds(s, own), own.startOffset);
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
        if (loops(id))
            addLoop(id);
        else if (!warped && roundOf(id))
            addRun(id, model::sourceSeconds(s, *t));
        else if ((warped && clip->length > 0) || repeating.contains(id))
            addClips(*clip, id);
        else if (!warped && together.of(id).recording)
            addRun(id, 0);
        else
            add(id, *t, *md);
    }
    for (const auto& e : s.tracks)
        if (const auto& freeze = e.value->freeze)
            if (const auto* md = s.media.find(freeze->source)) add(freeze->source, {}, *md);
    // What a print stands for where stretched items meet is stretched with its recording, though
    // none of that is played any more.
    Bundled bundled(bundles);
    for (const auto& meeting : spliced.stretchedMeetings())
        for (const auto& lane : meeting.lanes)
            for (const auto* side : {&lane.before, &lane.after}) {
                if (!*side || (*side)->as != Side::As::File || !(*side)->stretched) continue;
                const model::Take& take = *(*side)->plays;
                const auto files = together.recordedWith(*take.source);
                if (files.size() < 2) continue;
                if (std::ranges::none_of(
                        bundled.of(fileOf(*s.media.find(*take.source))),
                        [&](const auto& in) { return bundles[in.bundle].playsAs(take); })) {
                    model::StretchedRun run;
                    run.recording = true;
                    run.files = files;
                    Bundle shape;
                    shape.map = runMap(take, run, 0, rate);
                    shape.whole = true;
                    addBundles(run, shape, {}, true);
                }
            }
    // Of a file that nothing plays the others hear the ends, where files meet: they are kept
    // whether one does or not, for else all of it was stretched again once one comes to.
    const std::int64_t slip = std::llround(model::kMostSlip * rate) + 2;
    for (Bundle& bundle : bundles)
        for (Bundle::Input& input : bundle.inputs) {
            if (!bundle.whole || input.played || !(input.sampleRate > 0)) continue;
            const std::int64_t end = bundle.framesOf(input, rate);
            input.near.push_back({0, reach + slip, nullptr});
            const std::int64_t last = std::max<std::int64_t>(end - reach - slip, 0);
            input.near.push_back({last, end + slip - last, nullptr});
        }
    // One that is longer than the others is heard elsewhere.
    for (const auto& meeting : spliced.stretchedMeetings())
        for (const auto& lane : meeting.lanes)
            for (const auto* side : {&lane.before, &lane.after}) {
                if (!*side || (*side)->as != Side::As::File || !(*side)->stretched) continue;
                const bool first = side == &lane.before;
                const std::int64_t at = (*side)->join;
                for (const auto& in : bundled.of(fileOf(*s.media.find(*(*side)->plays->source)))) {
                    Bundle& bundle = bundles[in.bundle];
                    if (!bundle.playsAs(*(*side)->plays)) continue;
                    for (Bundle::Input& input : bundle.inputs)
                        if (!input.played && !input.nearTo(at, first, reach)) {
                            const std::int64_t begin =
                                std::max<std::int64_t>(first ? at - reach : at, 0);
                            input.near.push_back(
                                {begin, (first ? at : at + reach) - begin, nullptr});
                        }
                }
            }
    // The same for what goes round there, or by its markers.
    Through through;
    const auto inputIn = [&](const Side& side, bool first) -> std::optional<Through::In> {
        for (const auto& part : side.parts) {
            if (part.print) continue;
            for (const auto& [b, input] : bundled.of(part.take))
                if (!bundles[b].whole) return Through::In{b, input};
        }
        // What is printed, and played no more.
        const model::Take& take = *side.plays;
        const File file = fileOf(*s.media.find(*take.source));
        const auto look = [&]() -> std::optional<Through::In> {
            for (const auto& [b, input] : bundled.of(file))
                if (bundles[b].playsAs(side)) return Through::In{b, input};
            return std::nullopt;
        };
        if (const auto found = look()) return found;
        model::StretchedRun run;
        run.recording = true;
        for (const auto& with : together.recordedWith(*take.source)) {
            const model::MediaSource& md = *s.media.find(with.source);
            if (!(side.loop > 0) ||
                (md.sampleRate > 0 && static_cast<double>(md.frames) / md.sampleRate == side.loop))
                run.files.push_back(with);
        }
        if (run.files.empty()) return std::nullopt;
        if (side.as == Side::As::Pass) {
            addPasses(run, take, true);
        } else {
            Bundle shape;
            // From where it was stretched from before it was printed, as far as that is told.
            for (const auto& part : side.parts)
                shape.begins = std::min(shape.begins, side.join + part.begin);
            shape.items = true;
            shape.map = runMap(side.map, run, shape.begins, rate);
            shape.loop = side.loop;
            shape.frames = static_cast<double>(side.join + (first ? 0 : reach) - shape.begins);
            shape.duration = shape.frames / rate;
            addBundles(run, shape, {}, true);
        }
        return look();
    };
    for (const auto& meeting : spliced.stretchedMeetings())
        for (const auto& lane : meeting.lanes)
            for (const auto* side : {&lane.before, &lane.after}) {
                if (!*side || (*side)->as == Side::As::File ||
                    ((*side)->as == Side::As::Pass && !(*side)->stretched))
                    continue;
                const bool first = side == &lane.before;
                const auto in = inputIn(**side, first);
                if (!in) continue;
                through.of.emplace(&**side, *in);
                Bundle& bundle = bundles[in->bundle];
                std::int64_t at = bundle.joinOf(**side);
                // Another part of what was printed may end sooner.
                if (const auto to = static_cast<double>(at + reach);
                    !first && (*side)->as == Side::As::Map && bundle.frames < to) {
                    bundle.samples *= to / bundle.frames;
                    bundle.frames = to;
                    bundle.duration = to / rate;
                }
                const auto frames = static_cast<std::int64_t>(bundle.frames);
                if (first && (*side)->as == Side::As::Pass) at += frames;
                for (Bundle::Input& input : bundle.inputs)
                    if (!input.played && !input.nearTo(at, first, reach)) {
                        const std::int64_t begin =
                            std::max<std::int64_t>(first ? at - reach : at, 0);
                        input.near.push_back({begin, (first ? at : at + reach) - begin, nullptr});
                    }
            }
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

    const auto heardOf = [&](model::Id id) {
        const model::MediaSource& md = *s.media.find(id);
        return HeardFiles::Source{fileOf(md),
                                  samplesOf(md, 1) <= static_cast<double>(options_.streamAbove)};
    };
    HeardFiles heard(*this, heardOf, cancelled);
    std::optional<model::Session> undoneSession;
    std::optional<detail::SplicedTakes> undoneSpliced;  // of that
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
        if (audio) addSeams(*out, spliced, v.file, v.variant, v.takes, heard, cancelled);
        // One that can't be read is an error of what plays without it, or none.
        for (const model::Id id : v.recorded)
            if (audio) {
                PreparedSource& to = out->takes[id];
                to.recorded = *audio;
                const model::MediaSource& md = *s.media.find(*s.takes.find(id)->source);
                if (md.sampleRate == rate) continue;  // it plays its own frames
                if (!undoneSpliced) {
                    undoneSession = asRecorded(s);
                    undoneSpliced.emplace(*undoneSession, owners, rate);
                }
                SeamMaker make(*this, v.file, v.variant, rate, md.frames, md.sampleRate,
                               (*audio)->held() != nullptr, cancelled, &heard);
                const double speed = variantOf(*s.takes.find(id)).speed(),
                             step = make.step() * speed;
                const std::int64_t frames =
                    dsp::WindowedResampler(md.frames, md.sampleRate, rate / speed).frames();
                auto meetings = undoneSpliced->of(id, frames, step);
                for (auto* meeting : {&meetings.start, &meetings.end, &meetings.pass})
                    *meeting = detail::resampledTo(*meeting, step, make.step(), (*audio)->frames());
                meetings.first = {};
                to.recordedSeams = make.all(meetings);
                if (const auto& start = meetings.start) {
                    to.recordedFrom = start.pieces[start.next].from + start.start;
                    to.recordedBegins = start.start == 0;
                }
                if (const auto& end = meetings.end) {
                    to.recordedTo = end.pieces[end.last].from + end.end;
                    to.recordedEnds = end.end == end.pieces[end.last].count;
                }
            }
    }
    const auto endOf = [&](const Bundle::Play& play) -> std::int64_t {
        const auto* item = ownerOf(s, owners, play.take);
        if (!item || item->loop || !roundOf(play.take)) return INT64_MAX;
        return play.first +
               audioEnds(s, *s.takes.find(play.take), model::itemSpan(s, *item).startSec, rate);
    };
    for (std::size_t i = 0; i < bundles.size(); ++i) {
        if (stopped()) return preparationCancelled();
        Bundle& bundle = bundles[i];
        auto audio = stretch(bundle, rate, sizes[variants.size() + i].streamed, cancelled);
        for (const Bundle::Play& play : bundle.plays) {
            PreparedSource& take = out->takes[play.take];
            if (audio)
                take = {bundle.inputs[play.input].audio,
                        !bundle.whole && !bundle.round,
                        play.first,
                        bundle.inputs[play.input].error,
                        std::move(take.recorded),
                        std::move(take.recordedSeams),
                        take.recordedFrom,
                        take.recordedTo,
                        take.recordedBegins,
                        take.recordedEnds,
                        nullptr,
                        endOf(play),
                        {}};
            else
                take.error = audio.error();
        }
        for (const Bundle::Input& input : bundle.inputs) {
            if (audio && input.error && !input.played)
                out->unheard.try_emplace(input.source, *input.error);
            for (const auto& near : input.near)
                if (near.audio) out->heardOnly.push_back(near.audio);
        }
    }
    auto partSeams = addJoins(*out, spliced, needed, bundles, bundled, through, heard, cancelled);
    if (!partSeams) return std::move(partSeams).error();
    // What is printed is the audio of a take that plays it as well.
    std::multimap<model::Id, model::Id> playedBy;  // each source
    const auto playsPrinted = [&](const detail::SplicedTakes::Printed& part, model::Id id) {
        const model::Take& take = *s.takes.find(id);
        const auto audio = out->takes.find(id);
        const auto* item = ownerOf(s, owners, id);
        if (!item || audio == out->takes.end() || !audio->second.data) return false;
        if (model::activeWarp(take) || model::activeWarp(part.take))
            return isPartOf(*item, take, part) && audio->second.itemLocal;
        const auto sound = [&](const model::Take& t) { return variantName(rate, variantOf(t)); };
        return (model::sameSpeed(take, part.take) || sound(take) == sound(part.take)) &&
               loops(id) == part.loops && roundOf(id).has_value() == (part.round && !part.loops);
    };
    for (const model::Id id : needed) {
        const auto* t = s.takes.find(id);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md || md->prints.empty()) continue;
        if (playedBy.empty())
            for (const model::Id other : needed)
                if (const auto* take = s.takes.find(other); take && take->source)
                    playedBy.emplace(*take->source, other);
        for (const auto& part : spliced.printedIn(id)) {
            PreparedSource::Printed to{*part.take.source, part.begin, part.length, part.first,
                                       INT64_MAX,         part.loop,  nullptr,     nullptr};
            std::tie(to.fromStart, to.toEnd) = detail::SplicedTakes::playsEnds(
                s, part.take, part.loop, part.first, part.length, rate);
            to.fadesIn = part.fadesIn;
            to.fadesOut = part.fadesOut;
            to.gainDb = part.gainDb;
            const auto [first, last] = playedBy.equal_range(*part.take.source);
            const auto as = std::find_if(
                first, last, [&](const auto& e) { return playsPrinted(part, e.second); });
            if (as != last) {
                if (stopped()) return preparationCancelled();
                to.data = out->takes[as->second].data;
                const model::Take& take = *s.takes.find(as->second);
                const bool warped = model::activeWarp(take);
                if (warped || (part.round && !part.loops)) {  // as addRun has it
                    // (All that one audio is made for is read later in it where something of that
                    // begins before its own first frame.)
                    const model::ItemSpan span =
                        model::itemSpan(s, *ownerOf(s, owners, as->second));
                    const std::int64_t own =
                        warpedSpan(span,
                                   warped ? take
                                          : marked(take, model::sourceSeconds(s, take),
                                                   *roundOf(as->second)),
                                   rate, part.loop ? model::sourceSeconds(s, take) : 0)
                            .first;
                    to.first =
                        printedSpan(s, part, rate).first + out->takes[as->second].first - own;
                    to.loop = false;
                    if (!warped && !part.loop)
                        to.end = to.first + audioEnds(s, part.take, part.startSec, rate);
                }
                if (spliced.resampled(as->second) || part.lacks) {
                    const model::MediaSource& of = *s.media.find(*part.take.source);
                    const File file = fileOf(of);
                    SeamMaker make(*this, file, variantOf(part.take), rate, of.frames,
                                   of.sampleRate, to.data->held() != nullptr, cancelled, &heard);
                    to.seams = make.all(spliced.of(part, to.data->frames(), make.step()));
                } else if (const auto seams = partSeams->find(part.at); seams != partSeams->end()) {
                    to.seams = std::make_shared<const detail::Seams>(seams->second);
                }
            }
            out->takes[id].printed.push_back(std::move(to));
        }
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
