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
#include "playrate/stretch.h"
#include "project/media_files.h"
#include "supple/base/files.h"
#include "supple/dsp/dsp.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/take_owner.h"

namespace supple::engine {

using detail::DiskStream;
using detail::FilePages;
using detail::SourceAudio;

namespace {
// What is held is counted in vectors and played by their index; what is read
// from the disk has a slot in memory for every page.
constexpr double kMostHeldFrames = static_cast<double>(std::int64_t{1} << 28);
constexpr double kMostStreamedFrames = static_cast<double>(model::kMaxMediaFrames);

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
// The converted files `names`, as sources. One that does not hold what it should
// is made again, once.
Result<std::vector<OpenedFile>> converted(const std::filesystem::path& folder,
                                          const std::vector<std::string>& names, double bytes,
                                          const detail::AudioFiles::Make& make) {
    detail::AudioFiles cache(folder.empty() ? detail::AudioFiles::userFolder() : folder);
    for (int attempt = 0;; ++attempt) {
        auto files = cache.files(names, static_cast<std::uint64_t>(std::max(bytes, 0.)), make);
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
}  // namespace
Result<std::string> sourcePreparationKey(const model::Session& s, const std::filesystem::path& dir,
                                         double rate) {
    json::Value key = json::Value::array();
    key.push_back(dir.generic_string());
    key.push_back(rate);
    const model::TakeOwners owners(s);
    for (const auto& e : s.takes) {
        const auto& t = *e.value;
        const auto* md = t.source ? s.media.find(*t.source) : nullptr;
        const auto* it = ownerOf(s, owners, e.id);
        if (!md || !it) continue;
        // File metadata catches unhashed external changes.
        key.push_back(e.id.str());
        key.push_back(it->activeTake == e.id);
        key.push_back(model::toJson(soundOf(t)));
        key.push_back(model::toJson(*md));
        const auto span = model::itemSpan(s, *it);
        key.push_back(span.endSec - span.startSec);
        key.push_back(it->loop);
        if (md->hash.empty()) {
            const auto path = detail::mediaFile(s, *md, dir);
            std::error_code ec;
            const auto size = std::filesystem::file_size(path, ec);
            key.push_back(ec ? "missing" : std::to_string(size));
            const auto stamp = std::filesystem::last_write_time(path, ec);
            key.push_back(
                ec ? "missing"
                   : std::to_string(static_cast<long long>(stamp.time_since_epoch().count())));
        }
    }
    // Clips' active takes.
    for (const model::Id id : clipsInLaunchOrder(s)) {
        const model::Clip& clip = *s.clips.find(id);
        const auto* t = model::activeTake(s, &clip);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md) continue;
        json::Value entry = json::Value::array();
        entry.push_back(id.str());
        entry.push_back(clip.activeTake->str());
        entry.push_back(model::toJson(soundOf(*t)));
        entry.push_back(model::toJson(*md));
        if (md->hash.empty()) {
            std::error_code ec;
            const auto path = detail::mediaFile(s, *md, dir);
            const auto size = std::filesystem::file_size(path, ec);
            entry.push_back(ec ? "missing" : std::to_string(size));
            const auto stamp = std::filesystem::last_write_time(path, ec);
            entry.push_back(
                ec ? "missing"
                   : std::to_string(static_cast<long long>(stamp.time_since_epoch().count())));
        }
        key.push_back(std::move(entry));
    }
    return json::writeCanonical(key);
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

// Takes warped together, by one stretch, into the span of their item.
class MediaCache::Bundle {
  public:
    struct Peer {
        model::Id take;
        File file;
        double startOffset = 0;
        double samples = 0;  // of its plain variant
    };
    std::vector<Peer> peers;
    model::Take map;  // the first one's
    double loop = 0;  // model::loopSeconds
    double duration = 0;
    double samples = 0;  // of what they give
};

Result<std::vector<MediaCache::Audio>> MediaCache::warp(const Bundle& bundle, double rate,
                                                        bool streamed,
                                                        const std::function<bool()>& cancelled) {
    // The stretch of the source that is read; a loop reads all of it, round and round.
    const bool loops = bundle.loop > 0;
    const double from =
        loops ? 0 : std::floor((model::audioSourceAt(bundle.map, -1) - .5) * rate) / rate;
    const double end =
        loops ? bundle.loop : model::audioSourceAt(bundle.map, bundle.duration + 1) + .5;
    const double inputFrames = std::ceil((end - from) * rate);
    // Clip boundaries are rounded separately on the project timeline. Their
    // difference can be ceil(duration), so retain that last source frame.
    const double outputFrames = std::ceil(bundle.duration * rate);
    if (!(inputFrames >= 0 && inputFrames <= kMostStreamedFrames && outputFrames >= 0 &&
          outputFrames <= kMostStreamedFrames))
        return tooLong();
    model::Take map = soundOf(bundle.map);
    model::slipAudioTake(map, -from);

    std::string name = "warp-1|" + json::formatDouble(rate) + "|" +
                       json::formatDouble(inputFrames) + "|" + json::formatDouble(outputFrames) +
                       "|" + json::writeCanonical(model::toJson(map)) + (loops ? "|loop" : "");
    std::string lasting = name;
    std::vector<std::int64_t> firsts;
    for (const Bundle::Peer& peer : bundle.peers) {
        firsts.push_back(static_cast<std::int64_t>(
            std::llround((from + peer.startOffset - bundle.map.startOffset) * rate)));
        const auto identity = mediaIdentity(peer.file.path, peer.file.hash);
        if (!identity) return identity.error();
        const std::string at = "@" + std::to_string(firsts.back());
        name += "|" + *identity + at;
        lasting += "|" + lastingIdentity(peer.file.path, peer.file.hash) + at;
    }
    std::vector<Audio> out;
    for (std::size_t p = 0; p < bundle.peers.size(); ++p)
        if (auto audio = live(name + "#" + std::to_string(p))) out.push_back(std::move(audio));
    if (out.size() == bundle.peers.size()) return out;
    out.clear();

    std::vector<Audio> inputs;
    std::vector<std::size_t> firstChannel;
    std::size_t channels = 0;
    for (const Bundle::Peer& peer : bundle.peers) {
        if (cancelled && cancelled()) return preparationCancelled();
        auto audio =
            source(peer.file, rate, {}, peer.samples > static_cast<double>(options_.streamAbove),
                   peer.samples, cancelled);
        if (!audio) return audio.error();
        firstChannel.push_back(channels);
        channels += (*audio)->channels();
        inputs.push_back(std::move(*audio));
    }
    // A loop goes round whole frames, as one that isn't warped does. Peers have
    // audio of the same length, which may still round to another frame if their
    // files differ in rate.
    std::int64_t round = 0;
    if (loops) {
        round = inputs.front()->frames();
        for (const Audio& audio : inputs) round = std::min(round, audio->frames());
        if (round <= 0)
            return Error("engine.stretch", "there is no audio to stretch", {},
                         "the source file has no frames");
    }
    const FrameInput input{rate, channels, loops ? round : static_cast<std::int64_t>(inputFrames),
                           [&](std::int64_t first, std::size_t count, float* const* to) -> Status {
                               for (std::size_t p = 0; p < inputs.size(); ++p) {
                                   const std::int64_t at = firsts[p] + first;
                                   float* const* const out = to + firstChannel[p];
                                   SUPPLE_TRY(loops ? readRound(*inputs[p], round, at, count, out)
                                                    : inputs[p]->read(at, count, out));
                               }
                               return okStatus();
                           },
                           loops};
    const auto frames = static_cast<std::int64_t>(outputFrames);
    const auto keep = [&](std::size_t p, std::shared_ptr<const SourceAudio> audio) {
        live_.insert_or_assign(name + "#" + std::to_string(p), audio);
        out.push_back(std::move(audio));
    };
    const auto content = [&](std::size_t p) {
        return detail::contentId(name + "#" + std::to_string(p));
    };
    if (streamed) {
        std::vector<std::string> names;
        for (std::size_t p = 0; p < inputs.size(); ++p)
            names.push_back(lasting + "#" + std::to_string(p));
        auto files = converted(
            options_.folder, names, outputFrames * static_cast<double>(channels) * sizeof(float),
            [&](std::span<detail::AudioFiles::Output> outputs) -> Status {
                for (std::size_t p = 0; p < inputs.size(); ++p)
                    SUPPLE_TRY(outputs[p].open(rate, inputs[p]->channels()));
                std::vector<float> scratch;
                return warpFrames(
                    input, map, frames,
                    [&](const float* const* run, std::size_t count) -> Status {
                        for (std::size_t p = 0; p < inputs.size(); ++p)
                            SUPPLE_TRY(append(outputs[p].writer, run, firstChannel[p],
                                              inputs[p]->channels(), count, scratch));
                        return okStatus();
                    },
                    cancelled);
            });
        if (files) {
            for (std::size_t p = 0; p < inputs.size(); ++p) {
                OpenedFile& file = (*files)[p];
                keep(p, std::make_shared<const SourceAudio>(
                            std::make_shared<DiskStream>(reader(), std::move(file.pages),
                                                         file.channels, file.frames),
                            rate, false, content(p)));
            }
            return out;
        }
        if (files.error().code != "media.cache" ||
            bundle.samples > static_cast<double>(options_.holdAtMost))
            return std::move(files).error();
    }
    std::vector<std::shared_ptr<audio::AudioData>> held;
    for (const Audio& audio : inputs) {
        auto data = std::make_shared<audio::AudioData>();
        data->sampleRate = rate;
        data->channels.resize(audio->channels());
        for (auto& channel : data->channels) channel.reserve(static_cast<std::size_t>(frames));
        held.push_back(std::move(data));
    }
    SUPPLE_TRY(warpFrames(
        input, map, frames,
        [&](const float* const* run, std::size_t count) {
            for (std::size_t p = 0; p < held.size(); ++p)
                for (std::size_t c = 0; c < held[p]->channels.size(); ++c) {
                    const float* const channel = run[firstChannel[p] + c];
                    held[p]->channels[c].insert(held[p]->channels[c].end(), channel,
                                                channel + count);
                }
            return okStatus();
        },
        cancelled));
    for (std::size_t p = 0; p < held.size(); ++p)
        keep(p, std::make_shared<const SourceAudio>(std::move(held[p]), content(p)));
    return out;
}

bool PreparedSources::readable() const {
    return std::none_of(takes.begin(), takes.end(), [](const auto& take) {
        const auto& audio = take.second.data;
        return audio && audio->stream() && audio->stream()->failed();
    });
}

Result<std::shared_ptr<const PreparedSources>> MediaCache::prepareSources(
    const model::Session& s, const std::filesystem::path& dir, double rate,
    const std::function<bool()>& cancelled) {
    dsp::DenormalGuard denormals;
    auto key = sourcePreparationKey(s, dir, rate);
    if (!key) return key.error();
    if (prepared_ && prepared_->key == *key && prepared_->readable()) return prepared_;
    const auto stopped = [&] { return cancelled && cancelled(); };
    auto out = std::make_shared<PreparedSources>();
    out->key = *key;
    out->sampleRate = rate;
    out->session = s;
    const model::TakeOwners owners(s);
    std::set<model::Id> needed;
    for (const auto& e : s.items)
        if (e.value->activeTake) needed.insert(*e.value->activeTake);
    for (auto id : std::vector<model::Id>(needed.begin(), needed.end()))
        if (const auto* t = s.takes.find(id))
            needed.insert(t->warpPeers.begin(), t->warpPeers.end());

    // Everything the session plays, once each, by what it sounds like: a source
    // that several takes play is shared by them.
    struct Variant {
        File file;
        MediaVariant variant;
        std::vector<model::Id> takes;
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
    const auto add = [&](model::Id id, const model::Take& take, const model::MediaSource& md) {
        Variant v{fileOf(md), variantOf(take), {}};
        const auto [at, fresh] = known.try_emplace(
            (md.hash.empty() ? pathToUtf8(v.file.path) : md.hash) + variantName(rate, v.variant),
            variants.size());
        if (fresh) {
            sizes.push_back({samplesOf(md, v.variant.speed())});
            variants.push_back(std::move(v));
        }
        variants[at->second].takes.push_back(id);
    };
    std::set<model::Id> planned;
    for (auto id : needed) {
        if (planned.contains(id)) continue;
        const auto* t = s.takes.find(id);
        const auto* it = ownerOf(s, owners, id);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!t || !md || !it) continue;
        const double loop = model::loopSeconds(s, *it, *t);
        if (!model::activeWarp(*t) || (it->loop && loop == 0)) {  // a loop of unknown length
            add(id, *t, *md);
            continue;
        }
        const auto span = model::itemSpan(s, *it);
        Bundle bundle;
        bundle.duration = span.endSec - span.startSec;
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
            bundle.peers.push_back(
                {peerId, fileOf(*media), peer->startOffset, samplesOf(*media, 1)});
            bundle.samples += std::ceil(bundle.duration * rate) * media->channels;
            planned.insert(peerId);
        }
        bundles.push_back(std::move(bundle));
    }
    // A clip's take is never warped (clip.add refuses one), so it is a variant of
    // the whole source.
    for (const model::Id id : clipsInLaunchOrder(s)) {
        const model::Clip& clip = *s.clips.find(id);
        const auto* t = model::activeTake(s, &clip);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (md) add(*clip.activeTake, *t, *md);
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

    for (std::size_t i = 0; i < variants.size(); ++i) {
        if (stopped()) return preparationCancelled();
        const Variant& v = variants[i];
        auto audio =
            source(v.file, rate, v.variant, sizes[i].streamed, sizes[i].samples, cancelled);
        for (const model::Id id : v.takes) {
            if (audio)
                out->takes[id].data = *audio;
            else
                out->takes[id].error = audio.error();
        }
    }
    for (std::size_t i = 0; i < bundles.size(); ++i) {
        if (stopped()) return preparationCancelled();
        auto audio = warp(bundles[i], rate, sizes[variants.size() + i].streamed, cancelled);
        for (std::size_t p = 0; p < bundles[i].peers.size(); ++p) {
            PreparedSource& take = out->takes[bundles[i].peers[p].take];
            if (audio)
                take = {(*audio)[p], true, {}};
            else
                take.error = audio.error();
        }
    }
    // Asked for during the last source: nothing is kept.
    if (stopped()) return preparationCancelled();
    prepared_ = out;
    return prepared_;
}

}  // namespace supple::engine
