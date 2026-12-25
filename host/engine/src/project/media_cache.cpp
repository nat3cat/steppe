// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/media_cache.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "playrate/stretch.h"
#include "project/media_files.h"
#include "supple/base/files.h"
#include "supple/dsp/dsp.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/take_owner.h"

namespace supple::engine {

namespace {
// One variant's samples can never be heard past the render limit, so refuse
// to build (and keep) a variant larger than that.
constexpr std::size_t kMaxVariantFrames = std::size_t{1} << 28;

Result<std::string> mediaIdentity(const std::filesystem::path& path, std::string_view hash) {
    if (!hash.empty()) return "hash:" + std::string(hash);
    const auto identity = fileIdentity(path);
    if (!identity)
        return Error("engine.media_missing", "cannot inspect media " + path.string(), {},
                     "restore the source file or import an existing audio_file");
    return *identity;
}
}  // namespace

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
    if (!entries_.empty() || !decoded_.empty() || prepared_)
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
    auto identity = mediaIdentity(path, contentHash);
    if (!identity) return identity.error();
    const bool stretch = variant.stretch();
    const bool pitched = stretch || !variant.preservePitch;
    const std::string key = *identity + "@" + json::formatDouble(rate) + (stretch ? "|s" : "|r") +
                            "|" + json::formatDouble(variant.playrate) + "|" +
                            json::formatDouble(pitched ? variant.pitch : 0.0);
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
    if (!(frames <= static_cast<double>(kMaxVariantFrames)))
        return Error("engine.media_too_long",
                     "playing this media this slowly would need an unreasonable amount of memory",
                     {}, "use a playrate closer to 1");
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
}

namespace {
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
        // Only source-affecting fields: gain/FX/mute and hit overlays do not
        // re-run preparation. File metadata catches unhashed external changes.
        auto take = t;
        take.transients.reset();
        take.music.reset();
        take.rackCapture.reset();  // a link (ADR-0156) is provenance only
        take.chain.clear();
        take.takeMarkers.clear();
        take.name.clear();
        take.gainDb = take.pan = 0;
        take.phaseInvert = false;
        take.channelMode = model::ChannelMode::Normal;
        key.push_back(e.id.str());
        key.push_back(it->activeTake == e.id);
        key.push_back(model::toJson(take));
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
    // Clips' active takes, in launch order: the order decides which fit.
    for (const model::Id id : clipsInLaunchOrder(s)) {
        const model::Clip& clip = *s.clips.find(id);
        const auto* t = model::activeTake(s, &clip);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md) continue;
        json::Value entry = json::Value::array();
        entry.push_back(id.str());
        entry.push_back(clip.activeTake->str());
        auto take = *t;
        take.transients.reset();
        take.music.reset();
        take.rackCapture.reset();  // a link is provenance only
        take.chain.clear();
        take.takeMarkers.clear();
        take.name.clear();
        take.gainDb = take.pan = 0;
        take.phaseInvert = false;
        take.channelMode = model::ChannelMode::Normal;
        entry.push_back(model::toJson(take));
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

ResidentSamples residentSamples(const model::Session& s, const std::filesystem::path& dir,
                                double rate) {
    const model::TakeOwners owners(s);
    std::set<model::Id> needed;
    for (const auto& e : s.items)
        if (e.value->activeTake) needed.insert(*e.value->activeTake);
    for (auto id : std::vector<model::Id>(needed.begin(), needed.end()))
        if (const auto* t = s.takes.find(id))
            needed.insert(t->warpPeers.begin(), t->warpPeers.end());
    ResidentSamples out;
    std::set<std::string> variants;
    struct Price {
        double kept = 0;        // what this take adds to what is held
        double converting = 0;  // its decoded source, if a conversion replaces it
        std::vector<std::string> variants;
    };
    // One take's share. A warped, unlooped item's audio is rendered for its
    // span, from the plain variant the cache may still hold; anything else
    // plays a variant of the whole source. Audio that needs no conversion is
    // its own variant.
    const auto price = [&](const model::Take& take, const model::MediaSource& md,
                           const model::Item* item) {
        Price p;
        const double source = static_cast<double>(md.frames) * md.channels;
        const auto identity =
            md.hash.empty() ? detail::mediaFile(s, md, dir).generic_string() : md.hash;
        const auto hold = [&](const MediaVariant& variant) {
            const bool stretch = variant.stretch();
            const double speed = variant.speed();
            auto key = identity + (stretch ? "|s" : "|r") + json::formatDouble(variant.playrate) +
                       "|" +
                       json::formatDouble(stretch || !variant.preservePitch ? variant.pitch : 0.);
            if (variants.contains(key)) return;
            p.kept += source * rate / md.sampleRate / speed;
            if (stretch || md.sampleRate != rate / speed) p.converting = source;
            p.variants.push_back(std::move(key));
        };
        if (item && model::activeWarp(take) && !item->loop) {
            const auto span = model::itemSpan(s, *item);
            p.kept += std::ceil((span.endSec - span.startSec) * rate) * md.channels;
            hold({});
        } else {
            hold(variantOf(take));
        }
        return p;
    };
    const auto keep = [&](const Price& p, double& total) {
        total += p.kept;
        out.converting = std::max(out.converting, p.converting);
        variants.insert(p.variants.begin(), p.variants.end());
    };
    for (auto id : needed) {
        const auto* take = s.takes.find(id);
        const auto* md = take && take->source ? s.media.find(*take->source) : nullptr;
        const auto* item = ownerOf(s, owners, id);
        if (!md || !item || md->sampleRate <= 0) continue;
        keep(price(*take, *md, item), out.arrangement);
    }
    // Clips in launch order: each that fits is counted (and shares what it
    // holds with the later ones); each that does not is skipped.
    double fitted = 0;
    for (const model::Id id : clipsInLaunchOrder(s)) {
        const model::Clip& clip = *s.clips.find(id);
        const auto* take = model::activeTake(s, &clip);
        const auto* md = take && take->source ? s.media.find(*take->source) : nullptr;
        if (!md || md->sampleRate <= 0) continue;
        const Price p = price(*take, *md, nullptr);
        out.clips += p.kept;
        if (out.arrangement + fitted + p.kept + std::max(out.converting, p.converting) >
            kPreparedSampleBudget)
            out.clipsSkipped.push_back(id);
        else
            keep(p, fitted);
    }
    return out;
}

Result<std::shared_ptr<const PreparedSources>> MediaCache::prepareSources(
    const model::Session& s, const std::filesystem::path& dir, double rate,
    const std::function<bool()>& cancelled) {
    dsp::DenormalGuard denormals;
    auto key = sourcePreparationKey(s, dir, rate);
    if (!key) return key.error();
    if (prepared_ && prepared_->key == *key) return prepared_;
    const auto stopped = [&] { return cancelled && cancelled(); };
    const auto stoppedError = [] {
        return Error("job.cancelled", "source preparation cancelled", {},
                     "retry for the current version");
    };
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
    const ResidentSamples resident = residentSamples(s, dir, rate);
    const double estimate = resident.arrangement + resident.converting;
    if (!(estimate >= 0 && estimate <= kPreparedSampleBudget))
        return Error("media.budget", "prepared sources exceed the in-memory sample budget", {},
                     "use shorter source files, fewer channels or a faster playback rate");
    for (auto id : needed) {
        if (out->takes.contains(id)) continue;
        if (stopped()) return stoppedError();
        const auto* t = s.takes.find(id);
        const auto* it = ownerOf(s, owners, id);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!t || !md || !it) continue;
        if (!model::activeWarp(*t) || it->loop) {
            const MediaVariant variant = variantOf(*t);
            auto data = get(detail::mediaFile(s, *md, dir), rate, variant, md->hash);
            if (data)
                out->takes[id].data = *data;
            else
                out->takes[id].error = data.error();
            continue;
        }
        const auto span = model::itemSpan(s, *it);
        const double duration = span.endSec - span.startSec;
        const auto peers = t->warpPeers.empty() ? std::vector<model::Id>{id} : t->warpPeers;
        const auto* base = s.takes.find(peers.front());
        if (!base) return Error("warp.peers", "missing warp peer", {}, "detach the invalid bundle");
        std::vector<std::shared_ptr<const audio::AudioData>> inputs;
        std::size_t channels = 0;
        for (auto peerId : peers) {
            if (stopped()) return stoppedError();
            const auto* peer = s.takes.find(peerId);
            const auto* media = peer && peer->source ? s.media.find(*peer->source) : nullptr;
            if (!media)
                return Error("warp.peers", "warp peer has no audio source", {},
                             "choose audio takes");
            auto data = get(detail::mediaFile(s, *media, dir), rate, {}, media->hash);
            if (!data) return data.error();
            channels += (*data)->channelCount();
            inputs.push_back(*data);
        }
        const double from = std::floor((model::audioSourceAt(*base, -1) - .5) * rate) / rate;
        const double end = model::audioSourceAt(*base, duration + 1) + .5;
        const double inputFrames = std::ceil((end - from) * rate);
        // Clip boundaries are rounded separately on the project timeline. Their
        // difference can be ceil(duration), so retain that last source frame.
        const double outputFrames = std::ceil(duration * rate);
        if (!channels || channels > 128 || inputFrames < 0 || outputFrames < 0 ||
            (inputFrames + outputFrames) * static_cast<double>(channels) > (1 << 28))
            return Error("warp.budget", "warp bundle exceeds the channel-frame budget", {},
                         "shorten the items or detach some channels");
        audio::AudioData packed;
        packed.sampleRate = rate;
        for (std::size_t p = 0; p < peers.size(); ++p) {
            const auto* peer = s.takes.find(peers[p]);
            const auto first = static_cast<std::int64_t>(
                std::llround((from + peer->startOffset - base->startOffset) * rate));
            for (const auto& channel : inputs[p]->channels) {
                auto& samples =
                    packed.channels.emplace_back(static_cast<std::size_t>(inputFrames), 0.f);
                for (std::size_t n = 0; n < samples.size(); ++n) {
                    const auto at = first + static_cast<std::int64_t>(n);
                    if (at >= 0 && static_cast<std::size_t>(at) < channel.size())
                        samples[n] = channel[static_cast<std::size_t>(at)];
                }
            }
        }
        auto map = *base;
        model::slipAudioTake(map, -from);
        auto warped = warpAudio(packed, map, static_cast<std::size_t>(outputFrames), cancelled);
        if (!warped) return warped.error();
        std::size_t channel = 0;
        for (std::size_t p = 0; p < peers.size(); ++p) {
            auto data = std::make_shared<audio::AudioData>();
            data->sampleRate = rate;
            for (std::size_t c = 0; c < inputs[p]->channelCount(); ++c)
                data->channels.push_back(std::move(warped->channels[channel++]));
            out->takes[peers[p]] = {std::move(data), true, {}};
        }
    }
    // Clips after the arrangement, in launch order, as far as the budget goes
    // (ADR-0097). A clip's take is never warped (clip.add refuses one), so it
    // is a variant of the whole source.
    out->clipsSkipped = resident.clipsSkipped;
    for (const model::Id id : clipsInLaunchOrder(s)) {
        if (std::find(out->clipsSkipped.begin(), out->clipsSkipped.end(), id) !=
            out->clipsSkipped.end())
            continue;
        if (stopped()) return stoppedError();
        const model::Clip& clip = *s.clips.find(id);
        const auto* t = model::activeTake(s, &clip);
        const auto* md = t && t->source ? s.media.find(*t->source) : nullptr;
        if (!md || out->takes.contains(*clip.activeTake)) continue;
        const MediaVariant variant = variantOf(*t);
        auto data = get(detail::mediaFile(s, *md, dir), rate, variant, md->hash);
        if (data)
            out->takes[*clip.activeTake].data = *data;
        else
            out->takes[*clip.activeTake].error = data.error();
    }
    // Asked for during the last source: nothing is kept.
    if (stopped()) return stoppedError();
    prepared_ = out;
    return prepared_;
}

}  // namespace supple::engine
