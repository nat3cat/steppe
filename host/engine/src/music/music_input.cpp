// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A score reads an immutable interval. Its optional origin lets a musician
// compare that interval with today's take without reading any files.
#include "music/music_hash.h"
#include "music/music_publish.h"
#include "project/media_files.h"
#include "supple/base/sha256.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace supple::engine::music_code {
namespace {
using Sound = std::shared_ptr<const audio::AudioData>;

Error inputError(
    std::string what,
    std::string hint = "choose an audio item or use input 'none' to clear the binding") {
    return Error("music.input", std::move(what), "/input", std::move(hint));
}

// Item edits locate the source range. Play rate, pitch, FX and repetitions
// are deliberately not baked into the samples. The range has no hash while
// its recording has none.
Result<model::MusicInput> rangeOf(const model::Session& s, Id id, const model::Item& item,
                                  const model::Take& take, const model::MediaSource& media) {
    if (media.frames < 1 || !(media.sampleRate >= 8000 && media.sampleRate <= 384000))
        return inputError("invalid input recording");
    const auto span = model::itemSpan(s, item);
    const model::AudioWarpMap warp(take, model::loopSeconds(s, item, take));
    const auto end = warp.sourceAt(span.endSec - span.startSec) * media.sampleRate;
    const double from = warp.sourceAt(0) * media.sampleRate;
    const auto size = static_cast<double>(media.frames);
    if (!std::isfinite(end) || !std::isfinite(from) || end <= from)
        return inputError("the input has no playable source interval");
    double first = std::round(from);
    double count;
    if (item.loop) {
        // Read at most one period in the order it sounds. A split can
        // begin near the end of a recording and continue from frame 0.
        count = std::min(size, std::round(end) - first);
        first = std::fmod(first, size);
        if (first < 0) first += size;
    } else {
        first = std::clamp(first, 0., size);
        count = std::clamp(std::round(end), 0., size) - first;
    }
    if (count <= 0)
        return inputError("the item lies outside its recording",
                          "choose a nonempty range of audio");
    if (first > 9007199254740991. || count > static_cast<double>(music::kMaterialFrames))
        return inputError("the input range is too long",
                          "trim or split the input to at most 12000000 frames");
    if (media.channels < 1 || media.channels > 2)
        return inputError("the input needs mono or stereo audio",
                          "consolidate a mono or stereo mix first");
    return model::MusicInput{media.hash, static_cast<std::int64_t>(first), static_cast<int>(count),
                             id};
}

struct Selection {
    model::MusicInput range;
    Id media;
    bool timing;
};

Result<Selection> selectRecording(const model::Session& s, Id id) {
    const auto* item = s.items.find(id);
    const auto* take = model::activeTake(s, item);
    if (!take || !take->source || take->source->kind != model::Kind::Media)
        return inputError("the input needs an active audio take",
                          "choose an audio item or render the MIDI first");
    const auto* media = s.media.find(*take->source);
    if (!media) return inputError("the input recording is missing");
    auto range = rangeOf(s, id, *item, *take, *media);
    if (!range) return range.error();
    return Selection{std::move(*range), *take->source,
                     take->playrate != 1 || !take->stretchMarkers.empty() || take->startOffset < 0};
}
}  // namespace

// Leave the item id out. Two takes that refer to the same samples
// should agree even after copying a phrase to another item or branch.
std::string rangeHash(const model::MusicInput& range) {
    return sha256Text("music-input/1:" + range.hash + ":" + std::to_string(range.firstFrame) + ":" +
                      std::to_string(range.frames));
}

json::Value describeInput(const model::Session& s, const model::MusicInput& saved) {
    auto out = json::Value::object({{"hash", saved.hash},
                                    {"first_frame", saved.firstFrame},
                                    {"frames", saved.frames},
                                    {"range_hash", rangeHash(saved)}});
    if (!saved.item) return out;
    const auto id = *saved.item;
    out["item"] = id.str();
    if (!s.items.find(id)) {
        out["status"] = "missing";
    } else if (auto now = selectRecording(s, id)) {
        out["status"] = saved == now->range ? "current" : "changed";
        if (!now->range.hash.empty()) out["current_hash"] = rangeHash(now->range);
        if (now->timing)
            out["notice"] =
                "Material uses the original recording's timing. To include playback "
                "timing edits, consolidate a copy of the item first.";
    } else {
        out["status"] = "unavailable";
    }
    return out;
}

Status bindInput(Request& work, const std::optional<std::string>& selector) {
    const auto& s = work.snapshot;
    auto& binding = work.recipe.input;
    if (selector && *selector == "none")
        binding.reset();
    else if (selector) {
        constexpr std::string_view saved = "saved:";
        const bool reuse = selector->starts_with(saved);
        auto ref = Id::parse(std::string_view(*selector).substr(reuse ? saved.size() : 0));
        if (!ref || (reuse ? ref->kind != model::Kind::Take && ref->kind != model::Kind::AutoItem
                           : ref->kind != model::Kind::Item))
            return inputError("unknown input reference",
                              "use an audio item such as it_1 or a saved range such as saved:tk_1");
        work.inputRef = *ref;
        if (reuse && ref->kind == model::Kind::AutoItem) {
            const auto* ai = s.autoItems.find(*ref);
            if (!ai || !ai->music || !ai->music->input)
                return inputError("that automation item has no saved input");
            binding = ai->music->input;
        } else if (reuse) {
            const auto* take = s.takes.find(*ref);
            if (!take || !take->music || !take->music->input)
                return inputError("that take has no saved input");
            binding = take->music->input;
        } else {
            auto selected = selectRecording(s, *ref);
            if (!selected) return selected.error();
            binding = std::move(selected->range);
            work.inputMedia = selected->media;
        }
    }
    if (!binding) return {};
    if (!work.inputMedia) {
        work.inputMedia = model::mediaSourceWithHash(s, binding->hash);
        // A portable voice can bring a project copy of a file which
        // was also imported elsewhere. Prefer the local digest name.
        const auto name = "music-" + binding->hash.substr(7) + ".wav";
        for (const auto& media : s.media) {
            if (media.value->hash == binding->hash &&
                (media.value->path == name ||
                 fs::path(media.value->path) == work.mediaDir / name)) {
                work.inputMedia = media.id;
                break;
            }
        }
    }
    if (!work.inputMedia) return inputError("the saved input is missing from this project");
    const auto& media = *s.media.find(*work.inputMedia);
    if (media.channels < 1 || media.channels > 2)
        return inputError("the input needs mono or stereo audio",
                          "consolidate a mono or stereo mix first");
    if (media.frames <= binding->firstFrame || media.frames < binding->frames)
        return inputError("the input no longer covers the selected range");
    return {};
}

namespace {
// `now`, which may have been given its hash meanwhile, or has still to get it.
bool sameRecording(const model::MediaSource& now, model::MediaSource then) {
    if (now.hash.empty()) then.hash.clear();
    return model::toJson(now) == model::toJson(then);
}
}  // namespace

bool inputCurrent(const Request& work, const model::Session& now) {
    if (!work.inputMedia) return true;
    const auto& then = work.snapshot;
    const auto* media = now.media.find(*work.inputMedia);
    if (!media || !sameRecording(*media, *then.media.find(*work.inputMedia))) return false;
    if (!work.inputRef) return true;
    const auto ref = *work.inputRef;
    if (ref.kind == model::Kind::AutoItem) {
        const auto* ai = now.autoItems.find(ref);
        return ai && ai->music && ai->music->input == work.recipe.input;
    }
    if (ref.kind == model::Kind::Take) {
        const auto* saved = now.takes.find(ref);
        return saved && saved->music && saved->music->input == work.recipe.input;
    }
    const auto* item = now.items.find(ref);
    if (!item || item->activeTake != then.items.find(ref)->activeTake) return false;
    const auto* take = now.takes.find(*item->activeTake);
    if (!take || take->source != work.inputMedia) return false;
    auto range = rangeOf(now, ref, *item, *take, *media);
    if (range && range->hash.empty()) range->hash = work.recipe.input->hash;
    return range && *range == *work.recipe.input;
}

void keepInputHash(EngineApp& host, const Request& work) {
    if (!work.inputMedia || !work.recipe.input) return;
    const auto now = host.view();
    const auto* media = now.media.find(*work.inputMedia);
    if (!media || !media->hash.empty()) return;
    const auto& hash = work.recipe.input->hash;
    if (host.history().open()) {
        host.txn().modify<model::MediaSource>(*work.inputMedia,
                                              [&](model::MediaSource& m) { m.hash = hash; });
        return;
    }
    const std::string branch(host.versions().branch());
    if (host.history().store().updateMediaHash(*work.inputMedia, *media, hash, branch))
        host.emit("session.changed",
                  json::Value::object(
                      {{"version", host.versions().headVersion(branch)}, {"branch", branch}}));
}

// A single verified interval per registry keeps knob moves on a long
// recording cheap. Never hold the mutex while hashing or decoding. Other
// jobs can keep their own immutable lease while this entry is replaced.
struct InputCache {
    struct Key {
        fs::path path;
        model::MusicInput binding;
        std::uintmax_t bytes;
        fs::file_time_type written;
        bool sameFile(const Key& other) const {
            return path == other.path && bytes == other.bytes && written == other.written &&
                   binding.hash == other.binding.hash;
        }
    };
    std::mutex mutex;
    Key key{};    // a file whose hash is known to be the binding's; none has no path
    Sound audio;  // null until it is read
};

std::shared_ptr<InputCache> makeInputCache() { return std::make_shared<InputCache>(); }

namespace {
Result<InputCache::Key> inputFile(const Request& work) {
    const auto& media = *work.snapshot.media.find(*work.inputMedia);
    std::error_code ec;
    fs::path path = media.path;
    if (!path.is_absolute()) {
        auto folder = work.mediaDir;
        if (!fs::exists(folder / path, ec) && !ec && !work.projectDir.empty())
            folder = work.projectDir;
        path = folder / path;
        if (!detail::resolvedInside(folder, path))
            return inputError("the recording lies outside its project folder");
    }
    if (!fs::is_regular_file(path, ec)) return inputError("the input recording is missing");
    const auto size = fs::file_size(path, ec);
    if (ec) return inputError("cannot read the input recording");
    InputCache::Key key{path, *work.recipe.input, size, fs::last_write_time(path, ec)};
    if (ec) return inputError("cannot check the input recording");
    return key;
}
}  // namespace

Status nameInput(Request& work, const std::function<bool()>& cancelled) {
    auto& binding = work.recipe.input;
    if (!binding || !binding->hash.empty() || work.recording) return {};
    auto key = inputFile(work);
    if (!key) return std::move(key).error();
    auto& cache = *work.inputCache;
    {
        std::lock_guard lock(cache.mutex);
        key->binding.hash = cache.key.binding.hash;
        if (cache.key.sameFile(*key)) binding->hash = key->binding.hash;
    }
    if (binding->hash.empty()) {
        auto hash = sha256File(key->path, cancelled);
        if (!hash) return std::move(hash).error();
        binding->hash = key->binding.hash = std::move(*hash);
        std::lock_guard lock(cache.mutex);
        cache.key = std::move(*key);
        cache.audio.reset();
    }
    // What describes this input finds the recording as the project will have it.
    auto& all = work.snapshot.media;
    const auto* entry = all.entry(*work.inputMedia);
    auto named = std::make_shared<model::MediaSource>(*entry->value);
    named->hash = binding->hash;
    all = all.with(*work.inputMedia, entry->rev, std::move(named));
    return {};
}

Result<Sound> loadInput(const Request& work, const std::function<bool()>& cancelled) {
    if (!work.recipe.input) return Sound{};
    if (work.recording) return work.recording->sound;
    const auto& binding = *work.recipe.input;
    const auto& media = *work.snapshot.media.find(*work.inputMedia);
    const auto file = inputFile(work);
    if (!file) return file.error();
    const InputCache::Key& key = *file;
    const fs::path& path = key.path;
    std::error_code ec;
    auto& cache = *work.inputCache;
    bool verified = false;
    {
        std::lock_guard lock(cache.mutex);
        verified = cache.key.sameFile(key);
        if (verified && cache.audio && cache.key.binding == binding &&
            cache.audio->sampleRate == media.sampleRate &&
            cache.audio->channelCount() == static_cast<std::size_t>(media.channels))
            return cache.audio;
    }
    if (!verified) {
        auto hash = sha256File(path, cancelled);
        if (!hash) return hash.error();
        if (*hash != binding.hash)
            return inputError(
                "the recording has changed on disk",
                "restore the file or import the new recording and bind it explicitly");
    }
    const auto read = [&](std::int64_t first, std::int64_t frames) -> Result<audio::AudioData> {
        auto data = audio::readAudioHead(path, {frames, 2, cancelled, first});
        if (!data) return data.error();
        if (data->frames() != static_cast<std::size_t>(frames))
            return inputError("the recording is shorter than declared and may be damaged",
                              "consolidate the audible section or choose a shorter range");
        if (data->sampleRate != media.sampleRate ||
            data->channelCount() != static_cast<std::size_t>(media.channels))
            return inputError("the input format differs from the project's recording");
        return data;
    };
    const bool whole = binding.frames == media.frames;
    const auto first = whole ? 0 : binding.firstFrame;
    const auto count = std::min<std::int64_t>(media.frames - first, binding.frames);
    auto decoded = read(first, count);
    if (!decoded) return decoded.error();
    if (whole && binding.firstFrame) {
        for (auto& channel : decoded->channels)
            std::rotate(channel.begin(), channel.begin() + binding.firstFrame, channel.end());
    } else if (count < binding.frames) {
        auto rest = read(0, binding.frames - count);
        if (!rest) return rest.error();
        for (std::size_t i = 0; i < rest->channelCount(); ++i) {
            auto& channel = decoded->channels[i];
            channel.insert(channel.end(), rest->channels[i].begin(), rest->channels[i].end());
        }
    }
    if (fs::file_size(path, ec) != key.bytes || ec ||
        fs::last_write_time(path, ec) != key.written || ec)
        return inputError("the recording changed while reading it");
    for (const auto& channel : decoded->channels)
        if (!std::all_of(channel.begin(), channel.end(), [](float x) { return std::isfinite(x); }))
            return inputError("the recording contains a non-finite sample");
    auto audio = std::make_shared<const audio::AudioData>(std::move(*decoded));
    {
        std::lock_guard lock(cache.mutex);
        cache.key = key;
        cache.audio = audio;
    }
    return audio;
}
}  // namespace supple::engine::music_code
