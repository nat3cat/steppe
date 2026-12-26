// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/zero_crossing.h"

#include <algorithm>
#include <cmath>

#include "disk/source_audio.h"
#include "supple/engine/app.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

using model::Id;

// Whether the prepared samples of `id` are still what the take plays. The
// item's place and the take's start offset do not matter, unless they are baked
// into the samples (`itemLocal`), so a batch can split several items from one
// preparation.
bool sameTake(const PreparedSources& prepared, const model::Session& s, Id id, bool itemLocal) {
    const auto* now = s.takes.find(id);
    const auto* was = prepared.session.takes.find(id);
    if (!now || !was || now->source != was->source || now->playrate != was->playrate ||
        now->pitch != was->pitch || now->preservePitch != was->preservePitch ||
        now->pitchMode != was->pitchMode || now->stretchMarkers != was->stretchMarkers ||
        now->warpPeers != was->warpPeers)
        return false;
    const auto* media = now->source ? s.media.find(*now->source) : nullptr;
    const auto* oldMedia = was->source ? prepared.session.media.find(*was->source) : nullptr;
    if (!media || !oldMedia || (itemLocal && now->startOffset != was->startOffset)) return false;
    // A file that a save or a search for it moved is the same by its hash.
    if (media->hash.empty() && prepared.session.project->mediaDir != s.project->mediaDir)
        return false;
    model::MediaSource moved = *oldMedia;
    if (!media->hash.empty()) moved.path = media->path;
    return model::toJson(moved) == model::toJson(*media);
}

// Whether a take is stretched with the same files, and from the same place on.
bool sameRun(const PreparedSources& prepared, const model::Session& s, Id take) {
    const auto now = model::StretchedTogether(s).of(take);
    const auto was = model::StretchedTogether(prepared.session).of(take);
    return now.files == was.files && now.from == was.from;
}

bool stillCurrent(const PreparedSources& prepared, const model::Session& s, const model::Item& item,
                  bool itemLocal) {
    const model::Take& take = *s.takes.find(*item.activeTake);
    if (!sameTake(prepared, s, *item.activeTake, itemLocal) ||
        !sameRun(prepared, s, *item.activeTake))
        return false;
    if (!itemLocal) return !model::activeWarp(take);
    const model::Item* original = nullptr;
    for (const auto& entry : prepared.session.items)
        if (entry.value->activeTake == item.activeTake) original = entry.value.get();
    if (!original || item.loop != original->loop) return false;
    const auto now = model::itemSpan(s, item);
    const auto was = model::itemSpan(prepared.session, *original);
    return now.endSec - now.startSec == was.endSec - was.startSec &&
           std::all_of(take.warpPeers.begin(), take.warpPeers.end(),
                       [&](Id peer) { return sameTake(prepared, s, peer, itemLocal); });
}

// The take's audio by song frame, after its channel mode.
class HeardAudio {
  public:
    HeardAudio(const detail::SourceAudio& audio, const model::Take& take, bool loop,
               std::int64_t offset)
        : audio_(audio),
          reading_(audio.stream() ? audio.stream()->reader().get() : nullptr),
          mode_(take.channelMode),
          loop_(loop),
          offset_(offset),
          frames_(audio.frames()) {}

    float at(std::int64_t frame, std::size_t channel) const {
        auto place = offset_ + frame;
        if (loop_) place = ((place % frames_) + frames_) % frames_;
        if (place < 0 || place >= frames_) return 0.f;
        const float l = audio_.sample(0, place, detail::Miss::Wait);
        const float r = audio_.channels() > 1 ? audio_.sample(1, place, detail::Miss::Wait) : l;
        switch (mode_) {
            case model::ChannelMode::Normal:
                return channel == 0 ? l : r;
            case model::ChannelMode::ReverseStereo:
                return channel == 0 ? r : l;
            case model::ChannelMode::MonoMix:
                return .5f * (l + r);
            case model::ChannelMode::Left:
                return l;
            case model::ChannelMode::Right:
                return r;
        }
        return 0.f;
    }

    // The louder channel over the frames first..last, the left one on a tie.
    std::size_t louder(std::int64_t first, std::int64_t last) const {
        double energy[2]{};
        for (auto n = first; n <= last; ++n)
            for (std::size_t ch = 0; ch < 2; ++ch) {
                const double x = static_cast<double>(at(n, ch));
                if (std::isfinite(x)) energy[ch] += x * x;
            }
        return energy[1] > energy[0] ? 1 : 0;
    }

  private:
    const detail::SourceAudio& audio_;
    detail::ReadSection reading_;
    model::ChannelMode mode_;
    bool loop_;
    std::int64_t offset_, frames_;
};

bool crosses(float before, float x) {
    return std::isfinite(x) && std::isfinite(before) &&
           (x == 0 || (before < 0 && x > 0) || (before > 0 && x < 0));
}

}  // namespace

Result<double> priorZeroCrossing(EngineApp& app, const model::Session& s, const model::Item& item,
                                 double cursor) {
    const auto* take = model::activeTake(s, &item);
    if (!take || !take->source || take->source->kind != model::Kind::Media)
        return Error("item.split_not_audio", "zero-crossing split needs an active audio take",
                     "/item", "use snap none to split MIDI or empty items at the cursor");
    const auto span = model::itemSpan(s, item);
    if (!(cursor > span.startSec && cursor < span.endSec))
        return Error("item.split_range", "split must be inside the item", "/at",
                     "choose a beat strictly after the start and before the end");
    const Error pending("item.split_source_pending", "current source audio is not prepared",
                        "/item",
                        "start the engine (engine.start with backend dummy is sufficient), "
                        "wait for source preparation and retry");
    const auto& prepared = app.media().sources();
    if (!prepared || (app.engine() && prepared->sampleRate != app.engine()->config().sampleRate))
        return pending;
    const auto found = prepared->takes.find(*item.activeTake);
    if (found == prepared->takes.end()) return pending;
    const auto& source = found->second;
    if (!stillCurrent(*prepared, s, item, source.itemLocal)) return pending;
    if (source.error)
        return Error("item.split_source", source.error->message, "/item",
                     "relink or repair the audio source, then retry after source "
                     "preparation");
    if (!source.data || !(prepared->sampleRate > 0)) return pending;
    if (source.data->empty()) return cursor;

    const double rate = prepared->sampleRate;
    const MediaVariant variant = variantOf(*take);
    const auto start = time::samplesAt(span.startSec, rate);
    const auto end = time::samplesAt(span.endSec, rate);
    const auto offset = source.itemLocal
                            ? source.first
                            : time::samplesAt(take->startOffset, rate / variant.speed());
    const HeardAudio heard(*source.data, *take, item.loop && !source.itemLocal, offset - start);
    const auto first =
        std::max(start + 1, static_cast<std::int64_t>(std::ceil((cursor - .1) * rate)));
    const auto last = std::min(end - 1, static_cast<std::int64_t>(std::floor(cursor * rate)));
    const std::size_t channel = heard.louder(first, last);
    // A cursor between two silent samples is already at zero: keep it exact.
    if (first <= last && heard.at(last, channel) == 0 && heard.at(last + 1, channel) == 0)
        return cursor;
    for (auto n = last; n >= first; --n) {
        const double at = static_cast<double>(n) / rate;
        if (at > span.startSec && at < span.endSec && at <= cursor &&
            crosses(heard.at(n - 1, channel), heard.at(n, channel)))
            return at;
    }
    return cursor;
}

}  // namespace supple::engine
