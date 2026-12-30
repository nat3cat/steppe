// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/audio_warp.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "supple/model/recordings.h"
#include "supple/model/stretched_together.h"
#include "supple/model/take_owner.h"

namespace supple::model {
double audioSpeed(const Take& t) {
    return t.playrate * (t.preservePitch ? 1.0 : std::pow(2.0, t.pitch / 12.0));
}
Status validateWarpMap(const Take& t, std::string path) {
    auto fail = [&](std::size_t i) -> Status {
        return Error("warp.map", "stretch anchors must increase in source and item time",
                     path + "/stretch_markers/" + std::to_string(i),
                     "use finite, ordered anchors with segment rates between 0.01 and 100");
    };
    if (t.stretchMarkers.size() > kMaxAudioMarkers) return fail(kMaxAudioMarkers);
    for (std::size_t i = 0; i < t.stretchMarkers.size(); ++i) {
        const auto& m = t.stretchMarkers[i];
        if (!std::isfinite(m.sourcePos) || !std::isfinite(m.itemPos) || !std::isfinite(m.slope) ||
            std::abs(m.sourcePos) > 1e9 || std::abs(m.itemPos) > 1e9)
            return fail(i);
        if (i) {
            const auto& before = t.stretchMarkers[i - 1];
            const double delta = m.itemPos - before.itemPos;
            const double rate = (m.sourcePos - before.sourcePos) / delta;
            if (!(delta > 0 && rate >= 0.01 && rate <= 100)) return fail(i);
        }
    }
    return {};
}
bool keepsPitch(const Take& t) { return t.preservePitch && t.pitchMode == "signalsmith"; }
bool warpable(const Take& t) { return keepsPitch(t) || t.pitch == 0; }
bool activeWarp(const Take& t) {
    return !t.stretchMarkers.empty() && warpable(t) && static_cast<bool>(validateWarpMap(t));
}
bool sameSpeed(const Take& a, const Take& b) {
    return a.pitch == b.pitch && keepsPitch(a) == keepsPitch(b) &&
           std::abs(a.playrate - b.playrate) <= 1e-12 * a.playrate;
}
bool sameShape(const std::vector<StretchMarker>& a, const std::vector<StretchMarker>& b) {
    const auto same = [](double x, double y) { return std::abs(x - y) < 1e-9; };  // seconds
    return std::equal(
        a.begin(), a.end(), b.begin(), b.end(),
        [&](const StretchMarker& x, const StretchMarker& y) {
            return same(x.itemPos - a.front().itemPos, y.itemPos - b.front().itemPos) &&
                   same(x.sourcePos - a.front().sourcePos, y.sourcePos - b.front().sourcePos);
        });
}
bool needsStretcher(double playrate, double pitch) {
    // Less than a cent, which nobody hears, while a stretcher smears every attack. A
    // take that followed another machine's clock is this far from 1.
    constexpr double kUnheardRate = 0.0005;
    return std::abs(playrate - 1.0) > kUnheardRate || pitch != 0.0;
}
bool stretched(const Take& t) {
    return keepsPitch(t) && (activeWarp(t) || needsStretcher(t.playrate, t.pitch));
}
namespace {
double map(const Take& t, double x, bool inverse, bool active) {
    const double rate = inverse ? 1 / audioSpeed(t) : audioSpeed(t);
    if (!active) return inverse ? (x - t.startOffset) * rate : t.startOffset + x * rate;
    const auto input = [inverse](const StretchMarker& m) {
        return inverse ? m.sourcePos : m.itemPos;
    };
    const auto output = [inverse](const StretchMarker& m) {
        return inverse ? m.itemPos : m.sourcePos;
    };
    auto after = std::upper_bound(t.stretchMarkers.begin(), t.stretchMarkers.end(), x,
                                  [&](double value, const auto& m) { return value < input(m); });
    if (after == t.stretchMarkers.begin()) return output(*after) + (x - input(*after)) * rate;
    const auto& before = *std::prev(after);
    if (after == t.stretchMarkers.end()) return output(before) + (x - input(before)) * rate;
    const double f = (x - input(before)) / (input(*after) - input(before));
    return output(before) + f * (output(*after) - output(before));
}
}  // namespace
double loopSeconds(const Session& s, const Item& item, const Take& take) {
    const auto* media = item.loop && take.source && take.source->kind == Kind::Media
                            ? s.media.find(*take.source)
                            : nullptr;
    return media && media->frames > 0 && media->sampleRate > 0
               ? static_cast<double>(media->frames) / media->sampleRate
               : 0;
}
AudioWarpMap::AudioWarpMap(const Take& take, double loopSeconds)
    : take_(take), active_(activeWarp(take)) {
    if (!(loopSeconds > 0)) return;
    loop_ = loopSeconds;
    pass_ = loop_ / audioSpeed(take_);
    if (active_) {
        const auto& first = take_.stretchMarkers.front();
        pass_ = map(take_, first.sourcePos + loop_, true, true) - first.itemPos;
    }
}
double AudioWarpMap::sourceAt(double seconds) const {
    if (!active_ || loop_ == 0) return map(take_, seconds, false, active_);
    const double passes = std::floor((seconds - take_.stretchMarkers.front().itemPos) / pass_);
    return passes * loop_ + map(take_, seconds - passes * pass_, false, true);
}
double AudioWarpMap::itemAt(double seconds) const {
    if (!active_ || loop_ == 0) return map(take_, seconds, true, active_);
    const double passes = std::floor((seconds - take_.stretchMarkers.front().sourcePos) / loop_);
    return passes * pass_ + map(take_, seconds - passes * loop_, true, true);
}
double AudioWarpMap::inMarkedPass(double seconds) const {
    if (loop_ == 0) return seconds;
    const double first = active_ ? take_.stretchMarkers.front().itemPos : 0;
    return seconds - std::floor((seconds - first) / pass_) * pass_;
}
double audioSourceAt(const Take& t, double seconds, double loopSeconds) {
    return AudioWarpMap(t, loopSeconds).sourceAt(seconds);
}
double audioItemAt(const Take& t, double seconds) { return AudioWarpMap(t).itemAt(seconds); }
void anchorWarp(Take& t, double itemSeconds, double loopSeconds) {
    auto& markers = t.stretchMarkers;
    if (markers.empty()) {
        const double speed = audioSpeed(t);
        const bool loops = loopSeconds > 0;
        markers = {{t.startOffset, 0, 0},
                   {t.startOffset + (loops ? loopSeconds : itemSeconds * speed),
                    loops ? loopSeconds / speed : itemSeconds, 0}};
        return;
    }
    if (!(loopSeconds > 0)) return;
    const double end = markers.front().itemPos + AudioWarpMap(t, loopSeconds).passSeconds();
    constexpr double kSame = 1e-9;  // seconds; the end of a pass is computed anew each time
    if (std::abs(markers.back().itemPos - end) <= kSame) return;
    // Markers from before the item looped, over what no pass comes to.
    std::erase_if(markers, [&](const auto& m) { return m.itemPos >= end - kSame; });
    markers.push_back({markers.front().sourcePos + loopSeconds, end, 0});
}
void rebaseAudioTake(Take& t, double seconds, double loopSeconds) {
    t.startOffset = audioSourceAt(t, seconds, loopSeconds);
    for (auto& m : t.stretchMarkers) m.itemPos -= seconds;
}
void leaveLoop(Take& t, double loopSeconds) {
    if (!(loopSeconds > 0)) return;
    const AudioWarpMap map(t, loopSeconds);
    const double passes = std::floor(map.sourceAt(0) / loopSeconds + 1e-9);
    if (!(passes >= 1)) return;
    t.startOffset -= passes * loopSeconds;
    for (auto& m : t.stretchMarkers) m.itemPos += passes * map.passSeconds();
}
void slipAudioTake(Take& t, double delta) {
    t.startOffset += delta;
    for (auto& m : t.stretchMarkers) m.sourcePos += delta;
    for (auto& file : t.warpedWith) file.offset -= delta;  // they stay where they are
}
void rateAudioTake(Take& t, double rate) {
    for (auto& m : t.stretchMarkers) m.itemPos *= t.playrate / rate;
    t.playrate = rate;
}
bool warpAlike(const Session& s, const Item& itemA, const Take& a, const Item& itemB,
               const Take& b) {
    // To the rounding of an edit made to each: items may be placed in beats or in seconds.
    const auto same = [](double x, double y) { return std::abs(x - y) < 1e-9; };
    // Those that loop go round together: their audio is equally long.
    if (itemA.loop != itemB.loop || loopSeconds(s, itemA, a) != loopSeconds(s, itemB, b) ||
        !activeWarp(a) || !activeWarp(b) || !sameSpeed(a, b) ||
        a.stretchMarkers.size() != b.stretchMarkers.size())
        return false;
    const auto x = itemSpan(s, itemA), y = itemSpan(s, itemB);
    return same(x.startSec, y.startSec) && same(x.endSec, y.endSec) &&
           std::equal(a.stretchMarkers.begin(), a.stretchMarkers.end(), b.stretchMarkers.begin(),
                      [&](const StretchMarker& m, const StretchMarker& n) {
                          return same(m.itemPos, n.itemPos) &&
                                 same(m.sourcePos - a.startOffset, n.sourcePos - b.startOffset);
                      });
}
bool hitsFit(const Take& take, const MediaSource& media) {
    return take.transients &&
           (take.transients->sourceHash.empty() || take.transients->sourceHash == media.hash);
}
Status validateAudioWarp(const Session& s, bool bundles) {
    std::optional<TakeOwners> owners;  // built at the first warp peer
    for (const auto& e : s.takes) {
        const auto& t = *e.value;
        const std::string path = "/takes/" + e.id.str();
        if ((t.transients || !t.warpPeers.empty() || !t.warpedWith.empty()) &&
            (!t.source || t.source->kind != Kind::Media || !s.media.contains(*t.source)))
            return Error("audio.source", "audio timing data needs an audio source",
                         path + "/source", "use an audio take or remove its audio timing data");
        if (t.transients) {
            const auto& h = *t.transients;
            if (!std::isfinite(h.sensitivity) || h.sensitivity < 0 || h.sensitivity > 1 ||
                h.positions.size() > kMaxAudioMarkers)
                return Error("audio.hits", "invalid transient analysis", path + "/transients",
                             "use sensitivity 0..1 and at most 65536 hits");
            double last = -1;
            for (double p : h.positions) {
                if (!std::isfinite(p) || p < 0 || p <= last)
                    return Error("audio.hits", "hit positions must be finite and increasing",
                                 path + "/transients/positions",
                                 "use unique source seconds in increasing order");
                last = p;
            }
        }
        for (const StretchedFile& file : t.warpedWith)
            if (!s.media.contains(file.source) || !std::isfinite(file.offset))
                return Error("audio.source", "a take was warped with a file that isn't here",
                             path + "/warped_with", "leave the file out");
        if (!bundles || t.warpPeers.empty()) continue;
        if (t.warpPeers.size() > 128 || !std::is_sorted(t.warpPeers.begin(), t.warpPeers.end()) ||
            std::adjacent_find(t.warpPeers.begin(), t.warpPeers.end()) != t.warpPeers.end() ||
            !std::binary_search(t.warpPeers.begin(), t.warpPeers.end(), e.id))
            return Error("warp.peers", "invalid warp bundle", path + "/warp_peers",
                         "use audio.quantize to create a reciprocal bundle including this take");
        auto itemOf = [&](Id take) -> const Item* {
            if (!owners) owners.emplace(s);
            const auto held = owners->of(take);
            return held ? s.items.find(*held) : nullptr;
        };
        const Item* owner = itemOf(e.id);
        for (auto id : t.warpPeers) {
            const auto* peer = s.takes.find(id);
            const Item* other = itemOf(id);
            if (!(peer && owner && other && peer->warpPeers == t.warpPeers &&
                  warpAlike(s, *owner, t, *other, *peer)))
                return Error("warp.peers", "warp peers require aligned spans and a shared map",
                             path + "/warp_peers",
                             "edit all peers together or use audio.warp.detach first; peers that "
                             "loop need audio of the same length");
        }
    }
    return {};
}
bool samePeerPlaces(const Session& s, const Take& a, const Take& b) {
    if (a.warpPeers.size() != b.warpPeers.size()) return false;
    if (a.warpPeers.empty()) return true;
    const TakeOwners owners(s);
    const auto places = [&](const Take& take) {
        std::vector<std::pair<Id, std::size_t>> out;  // a track, and which of an item's takes
        for (const Id peer : take.warpPeers) {
            const auto held = owners.of(peer);
            const Item* item = held ? s.items.find(*held) : nullptr;
            if (!item) continue;
            const auto at = std::find(item->takes.begin(), item->takes.end(), peer);
            out.emplace_back(item->track, static_cast<std::size_t>(at - item->takes.begin()));
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    return places(a) == places(b);
}
void linkCopiedPeers(EditTxn& txn, const Session& s, const CopiedPeers& copied) {
    struct Copy {
        Id take;
        const Item* item;
        double start;
        bool linked = false;
    };
    const TakeOwners owners(s);
    // By the bundle they come from, then by which member of it.
    std::map<std::vector<Id>, std::map<Id, std::vector<Copy>>> bundles;
    for (const auto& [id, from] : copied) {
        const Take* take = s.takes.find(id);
        const auto held = owners.of(id);
        const Item* item = held ? s.items.find(*held) : nullptr;
        if (take && item && take->warpPeers.empty())
            bundles[from.bundle][from.member].push_back({id, item, itemSpan(s, *item).startSec});
    }
    std::set<Id> untold;  // takes of clips that nothing but their scene kept together
    for (auto& [bundle, members] : bundles) {
        if (members.size() != bundle.size()) continue;
        for (auto& [member, copies] : members)
            std::stable_sort(copies.begin(), copies.end(),
                             [](const Copy& a, const Copy& b) { return a.start < b.start; });
        for (const Copy& first : members.begin()->second) {
            const Take& take = *s.takes.find(first.take);
            std::vector<Copy*> found;
            for (auto& [member, copies] : members) {
                auto at = std::lower_bound(
                    copies.begin(), copies.end(), first.start - 1e-9,
                    [](const Copy& copy, double start) { return copy.start < start; });
                while (at != copies.end() && at->start < first.start + 1e-9 &&
                       (at->linked ||
                        !warpAlike(s, *first.item, take, *at->item, *s.takes.find(at->take))))
                    ++at;
                if (at == copies.end() || !(at->start < first.start + 1e-9)) break;
                found.push_back(&*at);
            }
            if (found.size() != bundle.size()) continue;
            std::vector<Id> peers;
            for (Copy* copy : found) {
                copy->linked = true;
                peers.push_back(copy->take);
            }
            std::sort(peers.begin(), peers.end());
            for (const Id id : peers) txn.modify<Take>(id, [&](Take& t) { t.warpPeers = peers; });
            std::set<Id> files;
            bool told = true;
            for (const Id id : peers) {
                files.insert(*s.takes.find(id)->source);
                told = told && !s.takes.find(id)->warpedWith.empty();
            }
            if (!told && !recordedTogether(s, files)) untold.insert(peers.begin(), peers.end());
        }
    }
    if (!untold.empty()) keepWarpedWith(txn, untold);
}
}  // namespace supple::model
