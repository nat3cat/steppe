// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/spliced_takes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

#include "playrate/stretch_join.h"
#include "supple/engine/media_cache.h"
#include "supple/json/json.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {
namespace {

// As many frames can be left over by a loop whose passes are rounded.
constexpr std::int64_t kMostRest = 4;
// The most frames that are stretched before what is heard, an hour and a half at 48 kHz.
constexpr double kMostBefore = static_cast<double>(std::int64_t{1} << 28);
// Frames by which printsOf() says a part to be later than it is, for each one that rounding put it
// on.
constexpr double kHalfWentUp = 1e-5;
// Further than anything hears across the end of an item (meetingOf).
constexpr std::int64_t kHeardOfPasses = 8192;

std::int64_t modulo(std::int64_t x, std::int64_t length) {
    const std::int64_t rest = x % length;
    return rest < 0 ? rest + length : rest;
}

// How many frames a pass of all of what a take plays lasts, or 0 if these aren't whole.
std::int64_t wholePass(const model::Session& s, const model::Take& take, double rate) {
    const double frames = model::sourceSeconds(s, take) / take.playrate * rate;
    return frames >= .5 && std::abs(frames - std::round(frames)) < 1e-4 ? std::llround(frames) : 0;
}

// The file of a take that is played at another speed than its own, and not stretched.
const model::MediaSource* resampledFile(const model::Session& s, const model::Take& take,
                                        double rate) {
    const auto* media = take.source ? s.media.find(*take.source) : nullptr;
    if (!media || !(media->sampleRate > 0) || model::activeWarp(take)) return nullptr;
    const MediaVariant variant = variantOf(take);
    return !variant.stretch() && rate / variant.speed() != media->sampleRate ? media : nullptr;
}

// Whether a take plays the frames of its file one by one.
bool playsFrames(const model::MediaSource* media, const model::Take& take, double rate) {
    if (!media || !(media->sampleRate > 0) || model::activeWarp(take)) return false;
    const MediaVariant variant = variantOf(take);
    return !variant.stretch() && rate / variant.speed() == media->sampleRate;
}

// Whether a take goes through a stretcher as it is, without markers.
bool stretches(const model::Session& s, const model::Take& take) {
    return model::sourceSeconds(s, take) > 0 && !model::activeWarp(take) &&
           variantOf(take).stretch();
}

// The same, also with markers.
bool goesThroughStretcher(const model::Session& s, const model::Take& take) {
    return stretches(s, take) || (model::sourceSeconds(s, take) > 0 && model::activeWarp(take) &&
                                  model::keepsPitch(take));
}

// How many there are of it as `take`, which isn't stretched, plays it.
std::int64_t framesOf(const model::MediaSource& media, const model::Take& take, double rate) {
    return std::llround(static_cast<double>(media.frames) *
                        (rate / variantOf(take).speed() / media.sampleRate));
}

// Whether what plays a file of `frames` frame for frame goes on for one frame after these: up to
// `last`, though really only up to `end`, less than one after the file.
bool lacksFrame(std::int64_t frames, std::int64_t last, double end) {
    return last == frames + 1 && end - static_cast<double>(frames) < 1 - 1e-6;
}

// By how much of a frame of the print a part of it began late there, without what printsOf() adds
// to tell which way a half was rounded: at another rate it is none.
double lateIn(const model::PrintedAudio& part, double rate) {
    const double late = (part.start - part.from) * rate;
    if (!part.stretchMarkers.empty()) return late;
    const double at = part.startOffset / part.playrate * rate + late,
                 off = at - std::floor(at) - .5;
    return std::abs(off) < 2 * kHalfWentUp ? late - off : late;
}

// Whether what fades has faded there for at least a frame.
bool fades(const model::Fade& fade, double rate) { return time::samplesAt(fade.length, rate) > 0; }

// `piece` again and again.
Meeting always(Piece piece, double step) {
    piece.drift = driftOf(piece, step);
    return meetingOf([&](std::int64_t) { return std::optional(piece); }, step);
}

}  // namespace

std::int64_t firstFrame(const model::Take& take, double startSec, double rate) {
    // Where the audio itself begins, which is as an item of all of it would be placed.
    const double begins = startSec * rate - take.startOffset * (rate / variantOf(take).speed());
    return time::samplesAt(startSec, rate) - time::samplesAt(begins, 1);
}

std::int64_t firstFrameBehind(const model::Take& take, double late, double rate) {
    if (take.startOffset == 0) return 0;  // also where rounding decides which frame is the first
    const double at = take.startOffset * (rate / variantOf(take).speed()) + late;
    return static_cast<std::int64_t>(std::ceil(at - .5 - 1e-6));
}

double secondsLeftOut(double from, double loop, double playrate, double rate) {
    return loop > 0 && std::abs(from) / playrate * rate > kMostBefore
               ? std::floor(from / loop) * loop
               : 0;
}

double rounded(double seconds) { return std::round(seconds * 1e9) / 1e9; }

WarpedSpan warpedSpan(const model::ItemSpan& item, const model::Take& take, double rate,
                      double loop) {
    // Items of takes recorded together reach the marker from different places. Its frame
    // is the same for all, also when it is half way between two, and that of an item which begins
    // with it.
    double begins = take.stretchMarkers.front().itemPos;
    if (loop > 0) {
        const double pass = model::AudioWarpMap(take, loop).passSeconds();
        begins += secondsLeftOut(-begins, pass, 1, rate);
    }
    const std::int64_t marker = time::samplesAt(item.startSec + begins, rate);
    return {time::samplesAt(item.startSec, rate) - marker,
            time::samplesAt(item.endSec, rate) - marker};
}

model::Take marked(const model::Take& take, double seconds, double from) {
    model::Take out = take;
    out.startOffset = from;
    out.stretchMarkers = {{0, -from / take.playrate, 0},
                          {seconds, (seconds - from) / take.playrate, 0}};
    return out;
}

SplicedTakes::SplicedTakes(const model::Session& session, const model::TakeOwners& owners,
                           double rate)
    : s_(session), owners_(owners), rate_(rate) {
    std::multimap<std::tuple<model::Id, model::Id, std::int64_t>, std::size_t>
        begins;  // track, source
    const auto trackOf = [&](const Laid& laid) {
        return s_.items.find(*owners_.of(laid.take))->track;
    };
    // Whether any file is resampled or stretched, or may have been before it was printed, or is a
    // frame short.
    // What is beside it then matters, though it is not.
    const bool rated = std::ranges::any_of(s_.items, [&](const auto& e) {
        if (e.value->mute || !e.value->activeTake) return false;
        const model::Take& take = *s_.takes.find(*e.value->activeTake);
        const auto* media = take.source ? s_.media.find(*take.source) : nullptr;
        if (!media) return false;
        if (!media->prints.empty() || resampledFile(s_, take, rate_) || model::activeWarp(take) ||
            stretches(s_, take))
            return true;
        if (e.value->loop || !playsFrames(media, take, rate_)) return false;
        const std::vector<Laid> laid = lay(*e.value);
        return !laid.empty() && laid.front().lacks;
    });
    for (const auto& e : s_.items) {
        if (e.value->mute || !e.value->activeTake) continue;
        const auto matters = [&](const model::Take& take) {
            return resampledFile(s_, take, rate_) || stretches(s_, take);
        };
        const model::Take& own = *s_.takes.find(*e.value->activeTake);
        const auto* media = own.source ? s_.media.find(*own.source) : nullptr;
        if (!media || (media->prints.empty() && !matters(own) && !rated)) continue;
        std::optional<Laid> plain;
        for (Laid& laid : lay(*e.value)) {
            const model::Take& take = takeOf(laid);
            if (!laid.part && !matters(take)) {
                plain = std::move(laid);
                continue;
            }
            begins_.emplace(laid.take, laid_.size());
            // (The parts of what is warped are one audio.)
            if (!model::activeWarp(take))
                begins.insert({{e.value->track, *take.source, laid.begin}, laid_.size()});
            laid_.push_back(std::move(laid));
        }
        if (!plain || !rated) continue;
        plain->plain = true;
        laid_.push_back(std::move(*plain));
    }
    for (std::size_t i = 0; i < laid_.size(); ++i) {
        const model::Take& take = takeOf(laid_[i]);
        if (model::activeWarp(take) || laid_[i].plain) continue;
        auto [next, over] = begins.equal_range({trackOf(laid_[i]), *take.source, laid_[i].end});
        // (One at another speed may lie under it.)
        while (next != over && !model::sameSpeed(takeOf(laid_[next->second]), take)) ++next;
        if (next == over) continue;
        laid_[i].after = next->second;
        laid_[next->second].before = i;
    }
    if (rated) meetFiles();
    findRounds();
    findLoops();
    meetStretched();
}

void SplicedTakes::meetFiles() {
    const auto trackOf = [&](const Laid& laid) {
        return s_.items.find(*owners_.of(laid.take))->track;
    };
    std::map<std::pair<model::Id, std::int64_t>, std::vector<std::size_t>> begins, ends;
    for (std::size_t i = 0; i < laid_.size(); ++i) {
        begins[{trackOf(laid_[i]), laid_[i].begin}].push_back(i);
        ends[{trackOf(laid_[i]), laid_[i].end}].push_back(i);
    }
    // Of the first item there. What it is a print of is what was there before, and what that is a
    // print of comes after it.
    const auto beside = [&](const auto& there, const Laid& laid,
                            std::int64_t at) -> std::optional<std::size_t> {
        const auto found = there.find({trackOf(laid), at});
        if (found == there.end()) return std::nullopt;
        std::optional<std::size_t> out;
        for (const std::size_t i : found->second) {
            const Laid& other = laid_[i];
            if (&other == &laid || (other.take == laid.take && !(other.part && laid.part)))
                continue;
            if (out && laid_[*out].take != other.take) break;
            if (!out || other.part) out = i;
        }
        return out;
    };
    for (Laid& laid : laid_) {
        laid.touches = beside(begins, laid, laid.end) || beside(ends, laid, laid.begin);
        if (!laid.after)
            if (const auto next = beside(begins, laid, laid.end);
                next && playsLast(laid) && playsFirst(laid_[*next]) &&
                (laid.lacks || hearsBehind(laid) || hearsBefore(laid_[*next])))
                laid.next = next;
        if (!laid.before)
            if (const auto previous = beside(ends, laid, laid.begin);
                previous && playsLast(laid_[*previous]) && playsFirst(laid) &&
                (laid_[*previous].lacks || hearsBefore(laid) || hearsBehind(laid_[*previous])))
                laid.previous = previous;
    }
    for (std::size_t i = 0; i < laid_.size(); ++i)
        if (laid_[i].lacks && !laid_[i].part && goesOver(laid_[i]).second)
            fills_.emplace(laid_[i].take, i);
}

class SplicedTakes::StretchedMeetings {
  public:
    explicit StretchedMeetings(SplicedTakes& of) : t_(of), s_(of.s_), laid_(of.laid_) {}

    void find() {
        findEdges();
        if (edges_.empty()) return;
        findNodes();
        // Those that hang together, through what goes through one stretcher.
        std::vector<bool> done(edges_.size());
        for (std::size_t i = 0; i < edges_.size(); ++i) {
            if (done[i]) continue;
            std::vector<std::size_t> all{i};
            done[i] = true;
            for (std::size_t k = 0; k < all.size(); ++k)
                for (const std::size_t node : edges_[all[k]].nodes)
                    for (const std::size_t other : nodes_[node].edges)
                        if (!done[other]) {
                            done[other] = true;
                            all.push_back(other);
                        }
            std::ranges::sort(all);
            join(all);
        }
    }

  private:
    using Side = StretchedMeeting::Side;
    using Lane = StretchedMeeting::Lane;
    // Two items that meet, of which one is stretched.
    struct Edge {
        std::array<std::size_t, 2> laid{};  // before it, and behind it
        std::array<std::size_t, 2> nodes{};
        std::int64_t at = 0;
        std::array<Side, 2> sides{};
        bool open = true;
    };
    // What went through one stretcher, before some of them or behind them, or what isn't stretched.
    struct Node {
        std::size_t laid = 0;
        bool behind = false, plain = false;
        std::int64_t at = 0, join = 0;
        std::vector<std::size_t> edges{};
        bool stays = false, turns = false;
    };

    model::Id trackOf(std::size_t i) const {
        return s_.items.find(*t_.owners_.of(laid_[i].take))->track;
    }
    // How what lies there is prepared (Side), and which frame of the song its frame 0 would be on.
    struct Reading {
        Side::As as = Side::As::File;
        model::Take map{};
        double loop = 0;
        std::int64_t lasts = 0, origin = 0;
    };
    // Nothing: it has no audio, or nobody knows how it goes round.
    std::optional<Reading> readingOf(std::size_t i) const {
        const Laid& laid = laid_[i];
        const model::Take& take = t_.takeOf(laid);
        const double all = take.source ? model::sourceSeconds(s_, take) : 0;
        if (!(all > 0)) return std::nullopt;
        Reading out;
        out.origin = laid.begin - laid.first;
        const bool warped = model::activeWarp(take);
        const auto round = t_.rounds_.find(i);
        if (!warped && round == t_.rounds_.end()) {
            if (!laid.loop) return out;
            if (stretches(s_, take)) return std::nullopt;
            out.as = Side::As::Pass;
            out.loop = all;
            out.lasts = framesOf(*s_.media.find(*take.source), take, t_.rate_);
            return out.lasts > 0 ? std::optional(out) : std::nullopt;
        }
        if (const std::int64_t pass = warped ? 0 : wholePass(s_, take, t_.rate_); pass > 0) {
            out.as = Side::As::Pass;
            out.loop = all;
            out.lasts = pass;
            return out;
        }
        out.as = Side::As::Map;
        out.map = warped ? take : marked(take, all, round->second);
        out.loop = warped && !laid.loop ? 0 : all;
        const model::AudioWarpMap map(out.map, out.loop);
        out.lasts = std::llround(
            (out.loop > 0 ? map.passSeconds() : map.itemAt(all) - map.itemAt(0)) * t_.rate_);
        const double begins =
            laid.part ? (static_cast<double>(laid.begin) - laid.late) / t_.rate_
                      : model::itemSpan(s_, *s_.items.find(*t_.owners_.of(laid.take))).startSec;
        out.origin =
            laid.begin -
            warpedSpan({0, begins, begins + laid.seconds}, out.map, t_.rate_, out.loop).first;
        // From its first marker on, and to the digit as in another part of what was split.
        const model::StretchMarker front = out.map.stretchMarkers.front();
        const double from = rounded(front.sourcePos);
        for (model::StretchMarker& marker : out.map.stretchMarkers)
            marker = {from + rounded(marker.sourcePos - front.sourcePos),
                      rounded(marker.itemPos - front.itemPos), marker.slope};
        out.map.startOffset = model::audioSourceAt(out.map, 0);
        return out;
    }
    const std::optional<Reading>& reading(std::size_t i) const { return readings_[i]; }
    bool through(std::size_t i) const { return goesThroughStretcher(s_, t_.takeOf(laid_[i])); }
    // Whether it is heard otherwise where it meets another file: also one that is read as a tape.
    bool matters(std::size_t i) const {
        return through(i) || model::activeWarp(t_.takeOf(laid_[i]));
    }
    // By where its audio would begin; of what goes round, in the first pass.
    using Place = std::tuple<model::Id, model::Id, std::int64_t>;
    Place placeOf(std::size_t i) const {
        const Reading& as = *reading(i);
        return {trackOf(i), *t_.takeOf(laid_[i]).source,
                as.as == Side::As::Pass ? modulo(as.origin, as.lasts) : as.origin};
    }
    Side::Part partOf(std::size_t i, std::int64_t join) const {
        const Laid& laid = laid_[i];
        return {laid.take, laid.part ? std::optional(i) : std::nullopt, laid.begin - join,
                laid.end - laid.begin};
    }
    // Whether both are prepared in one way.
    bool alike(std::size_t a, std::size_t b) const {
        const auto &x = reading(a), &y = reading(b);
        const model::Take &one = t_.takeOf(laid_[a]), &other = t_.takeOf(laid_[b]);
        return x && y && x->as == y->as && x->loop == y->loop && model::sameSpeed(one, other) &&
               model::activeWarp(one) == model::activeWarp(other) &&
               (!model::activeWarp(one) ||
                model::sameShape(one.stretchMarkers, other.stretchMarkers));
    }
    Side sideAt(std::size_t i, std::int64_t join) const {
        const Reading& as = *reading(i);
        Side out;
        out.plays = &t_.takeOf(laid_[i]);
        out.as = as.as;
        out.map = as.map;
        out.loop = as.loop;
        out.lasts = as.lasts;
        out.stretched = through(i);
        out.join = join;
        return out;
    }
    std::optional<Side> sideOf(std::size_t at, bool isEnd) const {
        const Laid& meets = laid_[at];
        const model::Take& take = t_.takeOf(meets);
        const auto& as = reading(at);
        if (!as) return std::nullopt;
        // It plays the file to its last frame, or from its first one on, to a frame.
        const double all = model::sourceSeconds(s_, take);
        double speed = variantOf(take).speed(), off = 0;
        if (model::activeWarp(take)) {
            const model::AudioWarpMap map(take, as->loop);
            const double there = isEnd ? meets.seconds : 0, frame = (isEnd ? -1 : 1) / t_.rate_;
            speed = std::abs(map.sourceAt(there + frame) - map.sourceAt(there)) * t_.rate_;
            off = map.sourceAt(there) - (isEnd ? all : 0);
        } else {
            const double from = as->as == Side::As::Map ? t_.rounds_.at(at) : take.startOffset;
            off = isEnd ? from + meets.seconds * speed - all : from;
        }
        if (as->loop > 0) off = std::remainder(off, all);
        if (!(std::abs(off) * t_.rate_ < std::max(1., speed) + 1e-6)) return std::nullopt;
        const std::int64_t join = isEnd ? meets.end : meets.begin;
        std::int64_t frame = join - as->origin;
        if (as->as == Side::As::Pass)
            frame = modulo(frame + as->lasts / 2, as->lasts) - as->lasts / 2;
        Side out = sideAt(at, frame);
        out.parts.push_back(partOf(at, join));
        const std::int64_t near = joinReach(t_.rate_);
        // (What goes round is there again and again, and only what is near is asked for.)
        const auto& [begins, ends] = placed_.at(placeOf(at));
        std::vector<std::size_t> there;
        const std::int64_t from = as->as == Side::As::File ? INT64_MIN : join - near,
                           to = as->as == Side::As::File ? INT64_MAX : join + near;
        if (isEnd)
            for (auto i = ends.upper_bound(from); i != ends.end() && i->first <= meets.end; ++i)
                there.push_back(i->second);
        else
            for (auto i = begins.lower_bound(meets.begin); i != begins.end() && i->first < to; ++i)
                there.push_back(i->second);
        std::ranges::sort(there);
        for (const std::size_t i : there)
            if (i != at && alike(at, i)) out.parts.push_back(partOf(i, join));
        return out;
    }

    void findEdges() {
        for (std::size_t i = 0; i < laid_.size(); ++i) {
            readings_.push_back(readingOf(i));
            if (!laid_[i].part) own_.emplace(laid_[i].take, i);
        }
        // Of the first item there, as in meetFiles(). What it is a print of stands for a print.
        std::map<std::pair<model::Id, std::int64_t>, std::size_t> begins, ends;
        for (std::size_t i = 0; i < laid_.size(); ++i) {
            const Laid& laid = laid_[i];
            const model::Id track = trackOf(i);
            for (const auto& [there, at] :
                 {std::pair{&begins, laid.begin}, std::pair{&ends, laid.end}})
                if (const auto [known, added] = there->try_emplace({track, at}, i);
                    !added && laid.part && laid_[known->second].take == laid.take)
                    known->second = i;
            if (!reading(i)) continue;
            auto& [starts, stops] = placed_[placeOf(i)];
            starts.emplace(laid.begin, i);
            stops.emplace(laid.end, i);
        }
        for (const auto& [at, i] : ends) {
            const auto next = begins.find(at);
            if (next == begins.end()) continue;
            if (!goOn(i, next->second) || !(matters(i) || matters(next->second))) continue;
            if (auto before = sideOf(i, true), after = sideOf(next->second, false); before && after)
                edges_.push_back({{i, next->second}, {}, at.second, {*before, *after}});
        }
        std::ranges::stable_sort(edges_, {}, &Edge::at);
    }

    // The files that were recorded with one, itself among them; none if there are no others.
    const std::vector<model::Id>& recordedWith(model::Id source) {
        static const std::vector<model::Id> kNone;
        if (!recordings_) {
            recordings_.emplace();
            std::map<std::string_view, std::set<std::string_view>> contents;
            for (const auto& e : s_.media) {
                const model::MediaSource& md = *e.value;
                if (md.recording.empty()) continue;
                (*recordings_)[md.recording].push_back(e.id);
                contents[md.recording].insert(md.hash.empty() ? md.path : md.hash);
            }
            for (const auto& [name, files] : contents)
                if (files.size() < 2) recordings_->erase(name);
        }
        const auto found = recordings_->find(s_.media.find(source)->recording);
        return found == recordings_->end() ? kNone : found->second;
    }
    // Whether both go through one stretcher.
    bool together(std::size_t a, std::size_t b) {
        if (!through(a) || !through(b) || !alike(a, b)) return false;
        const model::Take &x = t_.takeOf(laid_[a]), &y = t_.takeOf(laid_[b]);
        return (s_.media.find(*x.source)->recording == s_.media.find(*y.source)->recording &&
                !recordedWith(*x.source).empty()) ||
               (!laid_[a].part && !laid_[b].part &&
                std::ranges::find(x.warpPeers, laid_[b].take) != x.warpPeers.end());
    }
    // Whether one stretcher that comes to them, or from them, can read them both.
    bool sameWay(std::size_t a, std::size_t b) const {
        const model::Take &x = t_.takeOf(laid_[a]), &y = t_.takeOf(laid_[b]);
        return model::activeWarp(x) || model::activeWarp(y) ? alike(a, b) : model::sameSpeed(x, y);
    }

    void findNodes() {
        slip_ = std::llround(model::kMostSlip * t_.rate_);
        for (std::size_t e = 0; e < edges_.size(); ++e)
            for (const bool behind : {false, true}) {
                Edge& edge = edges_[e];
                const std::size_t laid = edge.laid[behind];
                const std::int64_t at = edge.sides[behind].join;
                const bool plain = !through(laid);
                std::size_t node = nodes_.size();
                // (One that was slipped against the others a little still fits them.)
                for (std::size_t n = nodes_.size(); !plain && n-- > 0;) {
                    const Node& known = nodes_[n];
                    if (known.at < edge.at - slip_) break;
                    if (known.behind == behind && !known.plain && std::abs(known.join - at) <= 1 &&
                        together(known.laid, laid)) {
                        node = n;
                        break;
                    }
                }
                if (node == nodes_.size()) nodes_.push_back({laid, behind, plain, edge.at, at});
                nodes_[node].edges.push_back(e);
                edge.nodes[behind] = node;
            }
    }

    // Finds which of `all`, which hang together, go on from what and turn to what. All that one
    // stretcher gave stays as it is there, or turns as one, to one thing.
    void join(const std::vector<std::size_t>& all) {
        std::set<std::size_t> nodes;
        std::set<model::Id> takes;
        for (const std::size_t e : all) {
            nodes.insert(edges_[e].nodes.begin(), edges_[e].nodes.end());
            for (const Side& side : edges_[e].sides)
                for (const auto& part : side.parts) takes.insert(part.take);
        }
        for (;;) {
            // What isn't stretched has the phase that it was recorded in, whatever it is of.
            std::vector<std::vector<std::size_t>> asked;
            for (const bool behind : {true, false}) {
                std::vector<std::size_t> plain;
                for (const std::size_t n : nodes)
                    if (nodes_[n].behind == behind && !nodes_[n].turns) {
                        if (nodes_[n].plain)
                            plain.push_back(n);
                        else
                            asked.push_back({n});
                    }
                if (!plain.empty()) asked.push_back(std::move(plain));
            }
            std::vector<std::size_t> most;
            const std::vector<std::size_t>* stays = nullptr;
            for (const auto& from : asked) {
                std::vector<std::size_t> on;
                for (const std::size_t n : from)
                    for (const std::size_t e : nodes_[n].edges) {
                        const Node& other = nodes_[edges_[e].nodes[!nodes_[n].behind]];
                        if (edges_[e].open && !other.plain && !other.stays && !other.turns)
                            on.push_back(e);
                    }
                if (on.size() <= most.size()) continue;
                most = std::move(on);
                stays = &from;
            }
            if (!stays) break;
            for (const std::size_t n : *stays) nodes_[n].stays = true;
            meet(nodes_[stays->front()].behind, most, takes);
        }
        // Where neither is stretched, a tape still hears the other.
        for (const std::size_t e : all)
            if (const auto& [laid, on, at, sides, open] = edges_[e];
                !through(laid[0]) && !through(laid[1])) {
                StretchedMeeting meeting{{{sides[0], sides[1], 0}}, true, {}};
                for (const Side& side : sides)
                    for (const auto& part : side.parts) meeting.takes.insert(part.take);
                t_.stretchedMeetings_.push_back(std::move(meeting));
            }
    }

    void meet(bool back, const std::vector<std::size_t>& edges, const std::set<model::Id>& takes) {
        // (One stretcher has one speed and one pitch on either side.)
        std::vector<std::pair<std::size_t, StretchedMeeting>> made;  // by a node that turns
        std::map<std::size_t, std::pair<std::size_t, std::size_t>> turns;
        for (const std::size_t e : edges) {
            Edge& edge = edges_[e];
            edge.open = false;
            const std::size_t node = edge.nodes[!back];
            nodes_[node].turns = true;
            auto known = turns.find(node);
            if (known == turns.end()) {
                std::size_t of = 0;
                while (of < made.size() && !sameWay(nodes_[made[of].first].laid, nodes_[node].laid))
                    ++of;
                if (of == made.size()) made.push_back({node, {{}, back, takes}});
                const auto as = static_cast<std::size_t>(std::ranges::count_if(
                    turns, [&](const auto& t) { return t.second.first == of; }));
                known = turns.emplace(node, std::pair(of, as)).first;
            }
            const auto [of, as] = known->second;
            made[of].second.lanes.push_back({edge.sides[0], edge.sides[1], as});
        }
        for (const auto& [node, of] : turns)
            addBeside(made[of.first].second, nodes_[node], of.second);
        const Node& stays = nodes_[edges_[edges.front()].nodes[back]];
        if (!stays.plain) addBeside(made.front().second, stays, 0);
        for (auto& [node, meeting] : made) {
            pair(meeting);
            for (const Lane& lane : meeting.lanes)
                for (const auto& side : {lane.before, lane.after})
                    for (std::size_t i = 0; side && i < side->parts.size(); ++i)
                        meeting.takes.insert(side->parts[i].take);
            t_.stretchedMeetings_.push_back(std::move(meeting));
        }
    }

    // Of a microphone whose file goes on behind its item, or begins before it, the two follow on
    // each other all the same, where the others' files end and begin.
    void pair(StretchedMeeting& of) const {
        const auto laidOf = [&](const Side& side) -> std::size_t {
            const Side::Part& part = side.parts.front();
            return part.print ? *part.print : own_.at(part.take);
        };
        for (Lane& before : of.lanes) {
            if (!before.before || before.after) continue;
            const std::size_t i = laidOf(*before.before);
            for (Lane& after : of.lanes) {
                if (after.before || !after.after) continue;
                const std::size_t k = laidOf(*after.after);
                if (trackOf(i) != trackOf(k) || laid_[i].end != laid_[k].begin || !goOn(i, k))
                    continue;
                before.after = std::move(after.after);
                after.after.reset();
                if (!of.back) before.turns = after.turns;
                break;
            }
        }
        std::erase_if(of.lanes, [](const Lane& lane) { return !lane.before && !lane.after; });
    }
    // Whether one is heard to go on into the other, where they lie against each other.
    bool goOn(std::size_t i, std::size_t k) const {
        const Laid &a = laid_[i], &b = laid_[k];
        // (The same audio does by itself, unless each of the two is warped from its own start.)
        const bool warped = model::activeWarp(t_.takeOf(a)) || model::activeWarp(t_.takeOf(b));
        const bool goesOn =
            !warped ? t_.playsOn(a, b)
                    : reading(i) && reading(k) && alike(i, k) && placeOf(i) == placeOf(k);
        return a.take != b.take && !a.fadesOut && !b.fadesIn && !goesOn &&
               hearsAt(a.gainDb, b.gainDb) && hearsAt(b.gainDb, a.gainDb);
    }

    // What else is in phase with `node` there, but meets nothing that it could go on into.
    void addBeside(StretchedMeeting& to, const Node& node, std::size_t turns) {
        const model::Take& own = t_.takeOf(laid_[node.laid]);
        const auto& files = recordedWith(*own.source);
        if (files.empty() && own.warpPeers.empty()) return;
        if (bySource_.empty())
            for (std::size_t i = 0; i < laid_.size(); ++i) {
                Played& played = bySource_[*t_.takeOf(laid_[i]).source];
                played.begins.emplace(laid_[i].begin, i);
                played.longest = std::max(played.longest, laid_[i].end - laid_[i].begin);
            }
        std::map<Place, std::vector<std::size_t>> there;
        const auto look = [&](std::size_t i) {
            const auto& as = reading(i);
            if (!as || !together(node.laid, i)) return;
            const Laid& laid = laid_[i];
            std::int64_t at = as->origin + node.join;
            if (as->as == Side::As::Pass)
                at += static_cast<std::int64_t>(std::llround(static_cast<double>(node.at - at) /
                                                             static_cast<double>(as->lasts))) *
                      as->lasts;
            if (std::abs(at - node.at) > slip_) return;
            const std::int64_t near = joinReach(t_.rate_);
            if (node.behind ? laid.begin < at + near && laid.end > at
                            : laid.end > at - near && laid.begin < at)
                there[{trackOf(i), *t_.takeOf(laid).source, at}].push_back(i);
        };
        // (A loop of all microphones may be there hundreds of times.)
        const std::int64_t far = slip_ + joinReach(t_.rate_);
        for (const model::Id file : files) {
            const Played& played = bySource_[file];
            std::vector<std::size_t> around;
            for (auto i = played.begins.lower_bound(node.at - far - played.longest);
                 i != played.begins.end() && i->first <= node.at + far; ++i)
                around.push_back(i->second);
            std::ranges::sort(around);
            for (const std::size_t i : around) look(i);
        }
        for (const model::Id peer : own.warpPeers)
            if (const auto i = own_.find(peer);
                i != own_.end() &&
                std::ranges::find(files, *t_.takeOf(laid_[i->second]).source) == files.end())
                look(i->second);
        for (const Lane& lane : to.lanes)
            if (const auto& side = node.behind ? lane.after : lane.before) {
                const auto& first = side->parts.front();
                const Laid* laid = &laid_[first.print ? *first.print : own_.at(first.take)];
                const model::Id track = s_.items.find(*t_.owners_.of(laid->take))->track;
                for (const std::int64_t off : {-1, 0, 1})  // (as findNodes() has it)
                    there.erase({track, *side->plays->source, laid->begin - first.begin + off});
            }
        for (auto& [place, parts] : there) {
            // The nearest one first, which is what meets the other side if any does.
            std::ranges::stable_sort(parts, {}, [&](std::size_t i) {
                return node.behind ? laid_[i].begin : -laid_[i].end;
            });
            Side side = sideAt(parts.front(), node.join);
            for (const std::size_t i : parts) side.parts.push_back(partOf(i, std::get<2>(place)));
            Lane lane;
            (node.behind ? lane.after : lane.before) = std::move(side);
            lane.turns = turns;
            to.lanes.push_back(std::move(lane));
        }
    }

    SplicedTakes& t_;
    const model::Session& s_;
    const std::vector<Laid>& laid_;
    std::int64_t slip_ = 0;
    std::vector<std::optional<Reading>> readings_;  // of laid_
    std::map<model::Id, std::size_t> own_;          // what each take has there itself
    std::vector<Edge> edges_;
    std::vector<Node> nodes_;
    // Where what is of one place begins, and where it ends.
    using Frames = std::multimap<std::int64_t, std::size_t>;
    std::map<Place, std::pair<Frames, Frames>> placed_;
    std::optional<std::map<std::string_view, std::vector<model::Id>>> recordings_;
    struct Played {
        Frames begins{};
        std::int64_t longest = 0;
    };
    std::map<model::Id, Played> bySource_;
};

void SplicedTakes::meetStretched() {
    if (std::ranges::any_of(laid_, [&](const Laid& laid) {
            return stretches(s_, takeOf(laid)) || model::activeWarp(takeOf(laid));
        }))
        StretchedMeetings(*this).find();
}

bool SplicedTakes::fillsLast(model::Id take) const {
    if (fills_.contains(take)) return true;
    const auto owner = owners_.of(take);
    const auto* clip = owner ? s_.clips.find(*owner) : nullptr;
    const Short lacks = clip ? shortOf(s_, *clip, *s_.takes.find(take), rate_) : Short{};
    return lacks.period || lacks.pass;
}

bool SplicedTakes::lacks(const Laid& laid) const {
    const model::Take& take = takeOf(laid);
    const auto* media = take.source ? s_.media.find(*take.source) : nullptr;
    return !laid.loop && playsFrames(media, take, rate_) &&
           lacksFrame(
               media->frames, laid.first + laid.end - laid.begin,
               (take.startOffset + laid.seconds * variantOf(take).speed()) * media->sampleRate);
}

bool SplicedTakes::playsOn(const Laid& a, const Laid& b) const {
    const model::Take &x = takeOf(a), &y = takeOf(b);
    return x.source == y.source && model::sameSpeed(x, y);
}

std::optional<SplicedTakes::File> SplicedTakes::fileOf(const Laid& laid) const {
    const model::Take& take = takeOf(laid);
    const auto* media = take.source ? s_.media.find(*take.source) : nullptr;
    if (!media || !(media->sampleRate > 0) || model::activeWarp(take) || variantOf(take).stretch())
        return std::nullopt;
    const std::int64_t frames = framesOf(*media, take, rate_);
    if (frames <= 0) return std::nullopt;
    return File{{0, frames, 0, static_cast<double>(media->frames)},
                1 / (rate_ / variantOf(take).speed() / media->sampleRate)};
}

// Where in its file, in frames of it, `laid` begins and ends.
std::optional<std::pair<double, double>> SplicedTakes::spanIn(const Laid& laid,
                                                              const File& file) const {
    const Played plays = playedAlone(laid, file.whole, file.step);
    const std::int64_t pieces = plays.pieces();
    if (pieces <= 0) return std::nullopt;
    return std::pair(plays.at(0).start, plays.at(pieces - 1).end);
}

bool SplicedTakes::hearsBefore(const Laid& laid) const {
    const auto file = fileOf(laid);
    if (!file || !resampledFile(s_, takeOf(laid), rate_)) return false;
    const auto span = spanIn(laid, *file);
    return span && span->first < dsp::WindowedResampler::tapsFor(file->step) / 2.;
}

bool SplicedTakes::hearsBehind(const Laid& laid) const {
    const auto file = fileOf(laid);
    if (!file || !resampledFile(s_, takeOf(laid), rate_)) return false;
    const auto span = spanIn(laid, *file);
    return span &&
           span->second > file->whole.end - dsp::WindowedResampler::tapsFor(file->step) / 2.;
}

bool SplicedTakes::playsFirst(const Laid& laid) const {
    if (laid.loop || model::activeWarp(takeOf(laid))) return true;
    const double from = takeOf(laid).startOffset, frame = 1 / rate_;
    return from > -1e-6 * frame && from < model::sourceSeconds(s_, takeOf(laid)) - frame;
}

bool SplicedTakes::playsLast(const Laid& laid) const {
    if (laid.loop || model::activeWarp(takeOf(laid))) return true;
    if (const auto file = fileOf(laid)) {
        const auto span = spanIn(laid, *file);
        return span && span->second <= file->whole.end;
    }
    const model::Take& take = takeOf(laid);
    return take.startOffset + laid.seconds * take.playrate <
           model::sourceSeconds(s_, take) + 1 / rate_;
}

std::vector<SplicedTakes::Laid> SplicedTakes::lay(const model::Item& item) const {
    std::vector<Laid> out;
    const model::Take& take = *s_.takes.find(*item.activeTake);
    const auto* media = take.source ? s_.media.find(*take.source) : nullptr;
    if (!media || !(media->sampleRate > 0)) return out;
    const model::ItemSpan span = model::itemSpan(s_, item);
    Laid own;
    own.take = *item.activeTake;
    own.begin = time::samplesAt(span.startSec, rate_);
    own.end = time::samplesAt(span.endSec, rate_);
    if (own.end <= own.begin) return out;
    own.loop = item.loop;
    own.fadesIn = fades(item.fadeIn, rate_);
    own.fadesOut = fades(item.fadeOut, rate_);
    own.first = firstFrame(take, span.startSec, rate_);
    own.late = static_cast<double>(own.begin) - span.startSec * rate_;
    own.seconds = span.endSec - span.startSec;
    own.gainDb = item.gainDb + take.gainDb;
    own.lacks = lacks(own);
    out.push_back(own);
    // At another speed it is no longer what the others went on into.
    if (!media->prints.empty() && !model::activeWarp(take) && !variantOf(take).stretch() &&
        variantOf(take).speed() == 1)
        layPrinted(item, own, out);
    return out;
}

void SplicedTakes::layPrinted(const model::Item& item, const Laid& own,
                              std::vector<Laid>& to) const {
    const auto& media = *s_.media.find(*s_.takes.find(own.take)->source);
    const std::int64_t frames = framesOf(media, *s_.takes.find(own.take), rate_);
    if (frames <= 0) return;
    const double left = static_cast<double>(media.frames) / media.sampleRate -
                        s_.takes.find(own.take)->startOffset - own.seconds;
    const bool elsewhere = media.sampleRate != rate_;
    // (A print keeps the loop of its item, which it has all the passes of.)
    const bool loops = item.loop && !(elsewhere && left * media.sampleRate > -1 - 1e-6);
    // Of an item that loops only the passes near its ends: what is beside it hears no further.
    const std::int64_t near = std::max(2 * frames, kHeardOfPasses);
    std::vector<std::int64_t> passes;  // the frame of the song each begins at
    std::int64_t pass = own.begin - own.first;
    if (loops) pass = own.begin - modulo(own.first, frames);
    for (; pass < own.end && (passes.empty() || loops); pass += frames) {
        if (pass > own.begin + near && pass < own.end - near)
            pass += (own.end - near - pass) / frames * frames;
        passes.push_back(pass);
    }
    // At another rate than its own the item and its file, which lasts whole frames of that one, may
    // end on different frames, and so may one that was moved. What is behind the item still goes on
    // from what was printed.
    const bool endsWithFile =
        own.lacks || (!loops && elsewhere && std::abs(left) * media.sampleRate < 1 + 1e-6);
    // What was printed began and ended between two frames, and was rounded at the print's rate. At
    // another one it falls on the frames that it would have fallen on there: beside the item, that
    // is, and not inside of its file. `began`: when the file begins, had it not been rounded.
    const bool placed = elsewhere && !loops;
    const auto startOf = [&](const model::PrintedAudio& part) {
        return part.start - lateIn(part, media.sampleRate) / media.sampleRate;
    };
    const double audioFrom =
        model::itemSpan(s_, item).startSec - s_.takes.find(own.take)->startOffset;
    double began = std::numeric_limits<double>::infinity();
    if (placed) {
        for (const model::PrintedAudio& part : media.prints)
            if (part.start * media.sampleRate < .5)
                began = std::min(began, startOf(part));  // the item's own start was this one
        began = std::isfinite(began)
                    ? audioFrom - began
                    : static_cast<double>(time::samplesAt(audioFrom, media.sampleRate)) /
                          media.sampleRate;
    }
    for (const model::PrintedAudio& printed : media.prints) {
        const double from = placed ? began + startOf(printed) : 0;
        const std::int64_t starts = placed ? time::samplesAt(from, rate_) - passes.front()
                                           : std::llround(printed.start * rate_),
                           ends = placed
                                      ? time::samplesAt(from + printed.to - printed.from, rate_) -
                                            passes.front()
                                      : std::llround(printed.end * rate_);
        if (ends <= starts) continue;
        // (Of a print of many items, one that was split plays a few.)
        if (std::ranges::none_of(passes, [&](std::int64_t at) {
                return at + starts < own.end && at + ends > own.begin;
            }))
            continue;
        model::Take take;
        take.source = printed.source;
        take.startOffset = printed.startOffset;
        take.playrate = printed.playrate;
        take.preservePitch = printed.preservePitch;
        take.pitch = printed.pitch;
        take.pitchMode = printed.pitchMode;
        take.stretchMarkers = printed.stretchMarkers;
        const auto whole = std::make_shared<const model::Take>(std::move(take));
        const double late = placed ? static_cast<double>(passes.front() + starts) - from * rate_
                                   : (printed.start - printed.from) * rate_;
        const bool last = endsWithFile && std::abs(printed.end * media.sampleRate -
                                                   static_cast<double>(media.frames)) < .5;
        for (const std::int64_t at : passes) {
            const std::int64_t stops = last ? own.end : at + ends;
            Laid laid;
            laid.take = own.take;
            laid.begin = std::max(at + starts, own.begin);
            laid.end = std::min(stops, own.end);
            if (laid.end <= laid.begin) continue;
            // Cut there as an item is that was split.
            const std::int64_t in = laid.begin - at - starts;
            const double after = in > 0 ? (static_cast<double>(in) + late) / rate_ : 0;
            laid.part = whole;
            if (in > 0) {
                model::Take rest = *whole;
                model::rebaseAudioTake(rest, after);
                laid.part = std::make_shared<const model::Take>(std::move(rest));
            }
            laid.first =
                (placed ? firstFrame(*whole, from, rate_) : firstFrameBehind(*whole, late, rate_)) +
                in;
            laid.late = in > 0 ? 0 : late;
            laid.seconds = printed.to - printed.from - after;
            if (stops > laid.end)
                laid.seconds = (static_cast<double>(laid.end - laid.begin) + laid.late) / rate_;
            laid.gainDb = own.gainDb + printed.gainDb;
            laid.loop = printed.loop;
            laid.fadesIn = (in == 0 && printed.fadesIn) || (laid.begin == own.begin && own.fadesIn);
            laid.fadesOut =
                (laid.end == stops && printed.fadesOut) || (laid.end == own.end && own.fadesOut);
            if (printed.round) laid.round = *printed.round + after * take.playrate;
            laid.lacks = lacks(laid);
            to.push_back(std::move(laid));
        }
    }
}

std::vector<model::PrintedAudio> SplicedTakes::printsOf(const std::vector<model::Id>& takes,
                                                        double startSec, bool faded) const {
    std::vector<model::PrintedAudio> out;
    const std::int64_t start = time::samplesAt(startSec, rate_);
    for (const model::Id id : takes) {
        const auto owner = owners_.of(id);
        const auto* item = owner ? s_.items.find(*owner) : nullptr;
        if (!item || item->mute || item->activeTake != id) continue;
        // (The fades that are in the audio of a print already stay in it.)
        model::Item heard = *item;
        if (!faded) heard.fadeIn.length = heard.fadeOut.length = 0;
        for (const Laid& laid : lay(heard)) {
            const model::Take& take = takeOf(laid);
            model::PrintedAudio part;
            part.start = static_cast<double>(laid.begin - start) / rate_;
            part.end = static_cast<double>(laid.end - start) / rate_;
            // (Which way a half was rounded is told by where the item lay, which the print may
            // leave.)
            double late = laid.late;
            if (!model::activeWarp(take))
                late += kHalfWentUp *
                        static_cast<double>(laid.first - firstFrameBehind(take, late, rate_));
            part.from = part.start - late / rate_;
            part.to = part.from + laid.seconds;
            part.source = *take.source;
            part.startOffset = take.startOffset;
            part.playrate = take.playrate;
            part.preservePitch = take.preservePitch;
            part.pitch = take.pitch;
            part.pitchMode = take.pitchMode;
            part.loop = laid.loop;
            if (model::activeWarp(take)) part.stretchMarkers = take.stretchMarkers;
            part.fadesIn = laid.fadesIn;
            part.fadesOut = laid.fadesOut;
            part.gainDb = laid.gainDb - (faded ? 0 : item->gainDb);
            const auto from = begins_.find(id);
            for (std::size_t i = from == begins_.end() ? laid_.size() : from->second;
                 i < laid_.size() && laid_[i].take == id; ++i)
                if (laid_[i].begin == laid.begin && laid_[i].end == laid.end &&
                    takeOf(laid_[i]).source == take.source)
                    if (const auto round = rounds_.find(i); round != rounds_.end())
                        part.round = round->second;
            out.push_back(std::move(part));
        }
    }
    std::ranges::stable_sort(out, {}, &model::PrintedAudio::start);
    return out;
}

const model::Take& SplicedTakes::takeOf(const Laid& laid) const {
    return laid.part ? *laid.part : *s_.takes.find(laid.take);
}

const SplicedTakes::Laid* SplicedTakes::laidOf(model::Id take) const {
    if (const auto fills = fills_.find(take); fills != fills_.end()) return &laid_[fills->second];
    const auto found = begins_.find(take);
    return found == begins_.end() || laid_[found->second].part ? nullptr : &laid_[found->second];
}

bool SplicedTakes::loops(const model::Session& s, const model::Clip& clip, double rate) {
    if (!clip.activeTake || clip.mode == model::ClipMode::Once || !(clip.length > 0)) return false;
    const model::Take& take = *s.takes.find(*clip.activeTake);
    if (!variantOf(take).stretch() || model::activeWarp(take)) return false;
    const std::int64_t pass = wholePass(s, take, rate), period = time::samplesAt(clip.length, rate);
    if (pass == 0 || period <= 0) return false;
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    return window.looping ? window.begins && period % pass == 0
                          : take.startOffset == 0 && period == pass;
}

void SplicedTakes::findLoops() {
    const auto add = [&](model::Id take) {
        if (wholePass(s_, *s_.takes.find(take), rate_) > 0) loops_.insert(take);
    };
    for (const auto& [at, from] : rounds_)
        if (!laid_[at].part) add(laid_[at].take);
    for (const auto& [take, from] : clipRounds_) add(take);
    for (const auto& e : s_.clips)
        if (loops(s_, *e.value, rate_)) loops_.insert(*e.value->activeTake);
}

void SplicedTakes::findRounds() {
    const double frame = 1 / rate_;
    const auto passes = [&](double from, double to, double loop) {
        return std::floor((from + frame) / loop) != std::floor((to - frame) / loop);
    };
    struct Part {
        std::size_t at;
        double from;
    };
    std::vector<Part> row;
    bool goes = false;
    // What was printed has the phase that it had. Those beside it go on from there and up to it.
    const auto finish = [&] {
        double moved = 0;
        const auto first = std::ranges::find_if(
            row, [&](const Part& part) { return laid_[part.at].round.has_value(); });
        if (first != row.end()) moved = *laid_[first->at].round - first->from;
        if (!row.empty() && row.front().from + moved < 0) moved = 0;  // it began later than that
        const double loop =
            row.empty() ? 0 : model::sourceSeconds(s_, takeOf(laid_[row.front().at]));
        const auto leftOut = [&](const Part& part) {
            return secondsLeftOut(part.from + moved, loop, takeOf(laid_[part.at]).playrate, rate_);
        };
        double left = row.empty() ? 0 : leftOut(row.front());
        for (const Part& part : row) {
            if (const auto& round = laid_[part.at].round) {
                const double was = std::exchange(moved, *round - part.from);
                if (std::abs(moved - was) > loop) left = leftOut(part);  // it says otherwise
            }
            if (std::abs(moved) < 1e-9) moved = 0;
            if (goes) rounds_.emplace(part.at, part.from + moved - left);
        }
        row.clear();
        goes = false;
    };
    for (std::size_t head = 0; head < laid_.size(); ++head) {
        if (laid_[head].before || !stretches(s_, takeOf(laid_[head]))) continue;
        double end = 0;
        for (std::optional<std::size_t> at = head; at; at = laid_[*at].after) {
            const Laid& laid = laid_[*at];
            const model::Take& take = takeOf(laid);
            const double loop = model::sourceSeconds(s_, take), own = take.startOffset;
            // Without a loop it is silent where it has no audio.
            const bool plays = laid.loop || (own > -frame && own < loop - frame);
            double lasts = laid.seconds * take.playrate;
            const bool ends = !laid.loop && own + lasts > loop + frame;
            if (ends) lasts = loop - own;
            const bool on = !row.empty() && std::abs(std::remainder(own - end, loop)) < frame;
            if (!plays || !on) finish();
            if (!plays) continue;
            const double from = row.empty() ? own : end;
            row.push_back({*at, from});
            end = from + lasts;
            // One that loops goes round however short it is, so that its length changes nothing of
            // what was there, and what is laid of a clip sounds as the clip.
            goes = goes || laid.loop || laid.round || passes(row.front().from, end, loop);
            if (ends) finish();
        }
        finish();
    }
    for (const auto& e : s_.clips) {
        const model::Clip& clip = *e.value;
        if (!clip.activeTake || clip.mode != model::ClipMode::Once || !stretched(*clip.activeTake))
            continue;
        const model::Take& take = *s_.takes.find(*clip.activeTake);
        if (model::clipWindow(s_, clip, take).begins)  // as its item
            clipRounds_.emplace(
                *clip.activeTake,
                take.startOffset - secondsLeftOut(take.startOffset, model::sourceSeconds(s_, take),
                                                  take.playrate, rate_));
    }
}

bool SplicedTakes::resampled(model::Id id) const {
    const auto* take = s_.takes.find(id);
    return take && resampledFile(s_, *take, rate_);
}

bool SplicedTakes::stretched(model::Id id) const {
    const auto* take = s_.takes.find(id);
    return take && stretches(s_, *take);
}

std::optional<double> SplicedTakes::goesRound(model::Id take) const {
    if (const auto clip = clipRounds_.find(take); clip != clipRounds_.end()) return clip->second;
    const Laid* const own = laidOf(take);
    if (!own) return std::nullopt;
    const auto found = rounds_.find(static_cast<std::size_t>(own - laid_.data()));
    return found == rounds_.end() ? std::nullopt : std::optional(found->second);
}

SplicedTakes::Beside SplicedTakes::beside(const Laid& laid) const {
    const auto& before = laid.before ? laid.before : laid.previous;
    const auto& after = laid.after ? laid.after : laid.next;
    return {before ? &laid_[*before] : nullptr, after ? &laid_[*after] : nullptr};
}

SplicedTakes::Beside SplicedTakes::goesOver(const Laid& laid) const {
    auto [before, after] = beside(laid);
    if (before && (before->fadesOut || laid.fadesIn)) before = nullptr;
    if (after && (laid.fadesOut || after->fadesIn)) after = nullptr;
    return {before, after};
}

SplicedTakes::Beside SplicedTakes::heardBy(const Laid& laid) const {
    auto [before, after] = goesOver(laid);
    if (before && !playsOn(laid, *before) && !hearsBefore(laid)) before = nullptr;
    if (after && !playsOn(laid, *after) && !laid.lacks && !hearsBehind(laid)) after = nullptr;
    return {before, after};
}

SplicedTakes::Joins SplicedTakes::takesOf(const Beside& beside) {
    Joins out;
    if (beside.first) out.before = beside.first->take;
    if (beside.second) out.after = beside.second->take;
    return out;
}

SplicedTakes::Joins SplicedTakes::joins(model::Id take) const {
    const Laid* laid = laidOf(take);
    return laid ? takesOf(beside(*laid)) : Joins{};
}

SplicedTakes::Joins SplicedTakes::goesOver(model::Id take) const {
    const Laid* laid = laidOf(take);
    return laid ? takesOf(goesOver(*laid)) : Joins{};
}

std::set<model::Id> SplicedTakes::rowsOf(const std::set<model::Id>& takes) const {
    std::set<model::Id> out;
    std::set<std::size_t> done;
    const auto addHeard = [&](const Laid* at, const auto& next) {
        for (std::int64_t frames = 0; at && frames < kHeardOfPasses; frames += at->end - at->begin)
            if (at = next(*at); at)
                out.insert(at->take);
            else
                break;
    };
    for (const model::Id take : takes) {
        out.insert(take);
        const Laid* const from = laidOf(take);
        if (!from) continue;
        addHeard(from, [&](const Laid& at) { return beside(at).first; });
        addHeard(from, [&](const Laid& at) { return beside(at).second; });
        const auto begin = static_cast<std::size_t>(from - laid_.data());
        if (!done.insert(begin).second) continue;
        for (auto at = laid_[begin].before; at && done.insert(*at).second; at = laid_[*at].before)
            out.insert(laid_[*at].take);
        for (auto at = laid_[begin].after; at && done.insert(*at).second; at = laid_[*at].after)
            out.insert(laid_[*at].take);
    }
    for (const StretchedMeeting& meeting : stretchedMeetings_)
        if (std::ranges::any_of(meeting.takes, [&](model::Id id) { return takes.contains(id); }))
            out.insert(meeting.takes.begin(), meeting.takes.end());
    return out;
}

template <class Visit>
void SplicedTakes::eachPrinted(model::Id take, Visit&& visit) const {
    const auto from = begins_.find(take);
    if (from == begins_.end()) return;
    for (std::size_t i = from->second; i < laid_.size() && laid_[i].take == take; ++i)
        if (laid_[i].part) visit(i);
}

std::vector<SplicedTakes::Printed> SplicedTakes::printedIn(model::Id take) const {
    std::vector<Printed> out;
    const auto owner = owners_.of(take);
    const auto* item = owner ? s_.items.find(*owner) : nullptr;
    if (!item) return out;
    const std::int64_t start = time::samplesAt(model::itemSpan(s_, *item).startSec, rate_);
    eachPrinted(take, [&](std::size_t i) {
        const Laid& laid = laid_[i];
        Printed part;
        part.take = *laid.part;
        part.begin = laid.begin - start;
        part.length = laid.end - laid.begin;
        part.first = laid.first;
        part.loop = laid.loop;
        part.fadesIn = laid.fadesIn;
        part.fadesOut = laid.fadesOut;
        part.gainDb = laid.gainDb - item->gainDb - s_.takes.find(take)->gainDb;
        part.startSec = (static_cast<double>(laid.begin) - laid.late) / rate_;
        if (const auto round = rounds_.find(i); round != rounds_.end()) {
            part.round = round->second;
            part.loops = wholePass(s_, *laid.part, rate_) > 0;
        }
        part.unrolled = model::activeWarp(*laid.part) ||
                        (part.round && !part.loops && (laid.before || laid.after || laid.touches));
        part.lacks = laid.lacks;
        part.at = i;
        out.push_back(std::move(part));
    });
    return out;
}

std::string SplicedTakes::printedBeside(model::Id take) const {
    std::string out;
    for (const Printed& part : printedIn(take)) {
        const Laid& laid = laid_[part.at];
        for (const Laid* other : {beside(laid).first, beside(laid).second})
            out += (other ? other->take.str() : "") + ",";
        out += std::to_string(part.begin) + "+" + std::to_string(part.length) + "@" +
               std::to_string(part.first) + (laid.fadesIn ? "<" : "") + (laid.fadesOut ? ">" : "") +
               (part.round ? "~" + json::formatDouble(*part.round) : "") + heardOfFiles(laid) + ";";
    }
    return out;
}

std::string SplicedTakes::heardOfOthers(model::Id id) const {
    std::string out = heardOfStretched(id);
    const auto [before, after] = joins(id);
    if (!before && !after) return out;
    if (const auto from = goesRound(id))
        return out + (loops(id) ? "loop " : "round ") + json::formatDouble(*from);
    return resampled(id) || fillsLast(id) ? out + namesOf(*laidOf(id)) : out;
}

std::string SplicedTakes::nameOf(const StretchedMeeting::Side& side, const model::Session& s) {
    const auto& file = *s.media.find(*side.plays->source);
    const MediaVariant variant = variantOf(*side.plays);
    std::string out = file.hash.empty() ? file.path : file.hash;
    if (!file.recording.empty()) out += " of " + file.recording;
    for (const double x : {variant.playrate, variant.pitch, static_cast<double>(variant.stretch())})
        out += " " + json::formatDouble(x);
    if (side.as == StretchedMeeting::Side::As::File) return out;
    out += side.as == StretchedMeeting::Side::As::Pass ? " round" : " from its marker";
    if (side.loop > 0) out += " again and again";
    if (model::activeWarp(*side.plays)) {
        const auto& first = side.map.stretchMarkers.front();
        for (const auto& m : side.map.stretchMarkers)
            out += " " + json::formatDouble(m.sourcePos - first.sourcePos) + ":" +
                   json::formatDouble(m.itemPos - first.itemPos);
    }
    return out;
}

std::string SplicedTakes::heardOfStretched(model::Id id) const {
    const std::int64_t near = joinReach(rate_);
    std::string out;
    for (const StretchedMeeting& meeting : stretchedMeetings_) {
        if (!meeting.takes.contains(id)) continue;
        const auto joined = [&](const StretchedMeeting::Lane& lane) {
            std::string all;
            for (const auto& side : {lane.before, lane.after})
                all += side ? nameOf(*side, s_) + " " + std::to_string(side->join) + "|" : "|";
            return all;
        };
        for (const auto& lane : meeting.lanes)
            for (const bool first : {true, false}) {
                const auto &own = first ? lane.before : lane.after,
                           &other = first ? lane.after : lane.before;
                if (!own || (!own->stretched && !model::activeWarp(*own->plays)))
                    continue;  // it keeps its frames
                for (const auto& part : own->parts) {
                    if (part.take != id || part.print || part.begin >= near ||
                        part.begin + part.length <= -near)
                        continue;
                    out += first ? "before " : "behind ";
                    if (other) out += nameOf(*other, s_);
                    for (const std::int64_t x : {own->join, other ? other->join : 0, part.begin})
                        out += " " + json::formatDouble(static_cast<double>(x));
                    // What it stays in phase with has its say: what meets there as well, and all
                    // of these recordings, played or not.
                    std::set<std::string> beside, recordings;
                    for (const auto& with : meeting.lanes) {
                        if (&with != &lane && with.before && with.after)
                            beside.insert(joined(with));
                        for (const auto* side : {&with.before, &with.after})
                            if (*side)
                                recordings.insert(
                                    s_.media.find(*(*side)->plays->source)->recording);
                    }
                    for (const auto& e : s_.media)
                        if (const model::MediaSource& md = *e.value;
                            !md.recording.empty() && recordings.contains(md.recording))
                            beside.insert(md.recording + ": " +
                                          (md.hash.empty() ? md.path : md.hash));
                    for (const std::string& each : beside) out += "\n" + each;
                    out += ";";
                }
            }
    }
    return out;
}

std::string SplicedTakes::namesOf(const Laid& laid) const {
    const auto file = fileOf(laid);
    if (!file) return {};
    const Meetings meetings = of(laid, file->whole.count, file->step);
    std::string out;
    for (const Meeting& meeting : {meetings.start, meetings.end})
        out += meeting ? meeting.name() + ";" : ";";
    return out == ";;" ? std::string() : out;
}

std::string SplicedTakes::heardOfFiles(const Laid& laid) const {
    const auto [before, after] = heardBy(laid);
    if (laid.lacks) return after ? namesOf(laid) : std::string();
    const bool other = (before && !playsOn(laid, *before)) || (after && !playsOn(laid, *after));
    return other && resampledFile(s_, takeOf(laid), rate_) ? namesOf(laid) : std::string();
}

std::string SplicedTakes::heardOfFiles(model::Id take) const {
    const Laid* const laid = laidOf(take);
    return laid ? heardOfFiles(*laid) : std::string();
}

std::int64_t SplicedTakes::Played::pieces() const {
    if (length <= 0) return 0;
    if (loop.count <= 0) return 1;
    const std::int64_t first = loop.count - modulo(offset - loop.from, loop.count);
    if (length <= first) return 1;
    const std::int64_t passes = (length - first) / loop.count, rest = (length - first) % loop.count;
    // A few frames that are only there because the passes last whole ones belong to the last pass,
    // unless they are the first of a pass that was split.
    const double end = begins() + lasts - static_cast<double>(passes) * (loop.end - loop.start);
    const bool rounded = !goesOn && rest <= std::min<std::int64_t>(kMostRest, loop.count / 2) &&
                         std::abs(end - loop.end) < step / 2;
    return 1 + passes + (rest > 0 && !rounded ? 1 : 0);
}

double SplicedTakes::Played::begins() const {
    const double there =
        loop.start + static_cast<double>(modulo(offset - loop.from, loop.count)) * step;
    const double pass = loop.end - loop.start;
    return start - std::round((start - there) / pass) * pass;
}

Piece SplicedTakes::Played::at(std::int64_t n) const {
    if (loop.count <= 0) {
        // It ends with the file if it does so within the last frame, or is longer by less than one
        // of the song's or the file's, as that of a print can be.
        const double end = start + lasts, over = end - all;
        const bool whole = over >= -step * .5001 && over <= std::max(step, 1.) + 1e-6;
        return {offset, length, start, whole ? all : end, 0, drift};
    }
    const std::int64_t in = modulo(offset - loop.from, loop.count), first = loop.count - in;
    const double pass = loop.end - loop.start;
    const bool last = n + 1 == pieces();
    Piece piece = n == 0 ? Piece{loop.from + in, last ? length : first, begins(), loop.end}
                         : Piece{loop.from, loop.count, loop.start, loop.end};
    piece.drift = drift;
    if (n == 0) {
        if (in == 0) piece.start = loop.start;
        piece.lead = drift * static_cast<double>(in);
        piece.in = in;
    }
    if (n > 0 && last) {
        piece.count = length - first - (n - 1) * loop.count;
        piece.end = begins() + lasts - static_cast<double>(n) * pass;
        if (piece.count == loop.count) piece.end = loop.end;  // as if a split was there
    } else if (last && length != first) {
        piece.end = begins() + lasts;
    }
    return piece;
}

std::optional<Piece> SplicedTakes::Played::beyond(std::int64_t n) const {
    if (loop.count <= 0) return std::nullopt;
    Piece pass = loop;
    pass.drift = drift;
    // The rest of the pass that it begins or ends in, and then whole ones.
    const std::int64_t in = modulo(offset - loop.from + (n < 0 ? 0 : length), loop.count);
    if (heardOtherwise(loop.count, step) != loop.count && (n < 0 || (in == 0 && !fadesOut)))
        return std::nullopt;
    if (in == 0 || (n != 0 && n != -1)) return pass;
    if (n == -1) return Piece{loop.from, in, loop.start, loop.end, 0, drift};
    return Piece{
        loop.from + in, loop.count - in, loop.start, loop.end, drift * static_cast<double>(in),
        drift};
}

SplicedTakes::Played SplicedTakes::played(const Laid& laid, const Piece& whole, double step) const {
    Played out = playedAlone(laid, whole, step);
    if (!laid.loop) return out;
    // (Where nothing meets, as heardInPass has it.)
    const Laid* after = heardBy(laid).second;
    out.goesOn = !after || (playsOn(laid, *after) &&
                            modulo(after->first - out.offset - out.length, whole.count) == 0);
    return out;
}

SplicedTakes::Played SplicedTakes::playedAlone(const Laid& laid, const Piece& whole,
                                               double step) const {
    const model::Take& take = takeOf(laid);
    const double speed = variantOf(take).speed(), rate = rate_ / speed * step;  // the file's
    Played out;
    out.step = step;
    out.offset = laid.first;
    out.all = whole.end;
    out.length = laid.end - laid.begin;
    out.start = take.startOffset * rate;
    out.lasts = laid.seconds * speed * rate;
    if (!laid.loop) return out;
    out.loop = whole;
    out.drift = driftOf(whole, step);
    out.fadesOut = laid.fadesOut;
    return out;
}

bool SplicedTakes::playsAll(const model::Session& s, const model::Clip& clip,
                            const model::Take& take) {
    return clip.mode != model::ClipMode::Once && take.startOffset == 0 &&
           !model::clipWindow(s, clip, take).looping &&
           std::abs(clip.length - model::sourceSeconds(s, take) / take.playrate) <=
               1e-9 * std::max(1., clip.length);
}

SplicedTakes::Played SplicedTakes::playedOnce(const model::Session& s, const model::Clip& clip,
                                              const model::Take& take, const Piece& whole,
                                              double step, double rate) {
    const double speed = variantOf(take).speed(), file = rate / speed * step;  // its frames
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    Played plays;
    plays.step = step;
    plays.offset = firstFrame(take, 0, rate);
    plays.length = time::samplesAt(clip.length, rate);
    plays.start = take.startOffset * file;
    plays.lasts = clip.length * speed * file;
    plays.all = whole.end;
    if (window.begins) {
        plays.loop = whole;
    } else if (window.looping) {
        plays.offset += time::samplesAt(window.from, rate);
        plays.start += window.from * speed * file;
        const std::int64_t pass = time::samplesAt(window.length, rate);
        const double end = plays.start + window.length * speed * file,
                     over =
                         std::min(end, plays.start + static_cast<double>(pass) * step) - whole.end;
        // (Longer than the file by less than a frame it ends with that, as at() has it. An item of
        // a pass lasts no more than its frames.)
        plays.loop = {plays.offset, pass, plays.start,
                      over > 0 && over < 1 - 1e-6 ? whole.end : end};
    }
    plays.drift = driftOf(plays.loop, step);
    if (playsAll(s, clip, take)) plays.drift = driftOf(whole, step);
    return plays;
}

bool SplicedTakes::fadesAnywhere(const model::Clip& clip, double rate) {
    return fades(clip.fadeIn, rate) || fades(clip.fadeOut, rate);
}

std::int64_t SplicedTakes::passOf(const model::Session& s, const model::Take& take, double rate) {
    const auto* media = take.source ? s.media.find(*take.source) : nullptr;
    if (!media || !(media->sampleRate > 0)) return 0;
    return variantOf(take).stretch() ? wholePass(s, take, rate) : framesOf(*media, take, rate);
}

std::pair<bool, bool> SplicedTakes::playsEnds(const model::Session& s, const model::Take& take,
                                              bool loop, std::int64_t first, std::int64_t length,
                                              double rate) {
    const std::int64_t frames = std::llround(model::sourceSeconds(s, take) / take.playrate * rate);
    if (frames <= 0) return {};
    if (model::activeWarp(take)) {
        const double all = model::sourceSeconds(s, take);
        const model::AudioWarpMap map(take, loop ? all : 0);
        const auto isAt = [&](double seconds, double edge) {
            const double at = map.sourceAt(seconds), frame = 1.5 / rate,
                         speed = (map.sourceAt(seconds + frame) - map.sourceAt(seconds - frame)) /
                                 (2 * frame),
                         off = loop ? std::remainder(at, all) : at - edge;
            return std::abs(off) < frame * std::max(1., speed);
        };
        return {isAt(0, 0), isAt(static_cast<double>(length) / rate, all)};
    }
    const auto isAt = [&](std::int64_t frame, std::int64_t edge) {
        const std::int64_t off = frame - edge;
        return std::abs(loop ? modulo(off + 1, frames) - 1 : off) <= 1;
    };
    return {isAt(first, 0), isAt(first + length, frames)};
}

bool SplicedTakes::goesOnByItsLoop(const model::Session& s, const model::Clip& clip, double rate) {
    const model::Take* take = clip.activeTake ? s.takes.find(*clip.activeTake) : nullptr;
    if (!take || !model::clipWindow(s, clip, *take).begins) return false;
    const std::int64_t pass = passOf(s, *take, rate);
    return pass > 0 && time::samplesAt(clip.length, rate) % pass == 0;
}

SplicedTakes::Short SplicedTakes::shortOf(const model::Session& s, const model::Clip& clip,
                                          const model::Take& take, double rate) {
    const auto* media = take.source ? s.media.find(*take.source) : nullptr;
    if (!(clip.length > 0) || !playsFrames(media, take, rate)) return {};
    const Piece whole{0, media->frames, 0, static_cast<double>(media->frames)};
    const Played plays = playedOnce(s, clip, take, whole, 1, rate);
    const Piece& loop = plays.loop;
    Short out;
    out.pass = lacksFrame(whole.count, loop.from + loop.count, loop.end);
    out.period = clip.mode != model::ClipMode::Once && !fadesAnywhere(clip, rate) &&
                 (loop.count > 0 ? out.pass && plays.length % loop.count == 0
                                 : lacksFrame(whole.count, plays.offset + plays.length,
                                              plays.start + plays.lasts));
    return out;
}

std::optional<std::int64_t> SplicedTakes::hearsNextPeriod(const model::Session& s,
                                                          const model::Clip& clip, double rate) {
    const model::Take* take = clip.activeTake ? s.takes.find(*clip.activeTake) : nullptr;
    if (take && shortOf(s, clip, *take, rate).period) return 1;
    const auto* media = take ? resampledFile(s, *take, rate) : nullptr;
    if (!media || clip.mode == model::ClipMode::Once || !(clip.length > 0)) return std::nullopt;
    const Piece whole{0, framesOf(*media, *take, rate), 0, static_cast<double>(media->frames)};
    const double step = 1 / (rate / variantOf(*take).speed() / media->sampleRate);
    const Played plays = playedOnce(s, clip, *take, whole, step, rate);
    if (whole.count <= 0 || plays.length <= 0) return std::nullopt;
    if (fadesAnywhere(clip, rate)) {
        // Its loop doesn't go on where the period ends with it, as that of an item cut before does.
        const Piece end = plays.at(plays.pieces() - 1);
        const bool ends = clip.loop.on && plays.loop.count > 0 &&
                          end.from + end.count == plays.loop.from + plays.loop.count;
        return ends ? heardOtherwise(plays.loop.count, step) : 0;
    }
    if (goesOnByItsLoop(s, clip, rate)) return std::nullopt;
    const std::int64_t last = plays.at(plays.pieces() - 1).count;
    return heardOtherwise(last, step) + (plays.pieces() > 1 ? heardBehind(last, step) : 0);
}

SplicedTakes::Meetings SplicedTakes::of(const Printed& part, std::int64_t frames,
                                        double step) const {
    return of(laid_[part.at], frames, step);
}

SplicedTakes::Meetings SplicedTakes::of(const Laid& laid, std::int64_t frames, double step) const {
    Meetings out;
    if (frames <= 0) return out;
    const Piece whole{0, frames, 0,
                      static_cast<double>(s_.media.find(*takeOf(laid).source)->frames)};
    if (laid.loop) out.pass = always(whole, step);
    out.fadesOut = laid.fadesOut;
    const auto [before, after] = heardBy(laid);
    // What each of those plays, in frames of this file.
    std::vector<Meeting::Other> others;
    struct Row {
        Played plays;
        double scale = 1;
        std::size_t other = 0;
        std::optional<Piece> piece(std::optional<Piece> of) const {
            if (!of || other == 0) return of;
            for (double* x : {&of->start, &of->end, &of->lead, &of->drift}) *x /= scale;
            of->other = other;
            return of;
        }
    };
    const auto numbered = [&](Meeting::Other other) {
        const auto at = std::ranges::find(others, other);
        const auto number = static_cast<std::size_t>(at - others.begin()) + 1;
        if (at == others.end()) others.push_back(std::move(other));
        return number;
    };
    const auto rowOf = [&](const Laid& at) -> std::optional<Row> {
        if (&at == &laid || playsOn(at, laid)) return Row{played(at, whole, step)};
        const auto file = hearsAt(laid.gainDb, at.gainDb) ? fileOf(at) : std::nullopt;
        if (!file) return std::nullopt;
        const double scale = file->step / step;
        return Row{played(at, file->whole, file->step), scale,
                   numbered({*takeOf(at).source, scale, std::nullopt})};
    };
    // Beside what is stretched, or much quieter, the last frame of this file is heard on, as long
    // as anything hears.
    const auto held = [&](const Row& last, bool behind) -> std::optional<Piece> {
        if (last.other != 0) return std::nullopt;
        const double edge =
            behind ? last.plays.at(last.plays.pieces() - 1).end - 1 : last.plays.at(0).start;
        const auto frame = static_cast<std::int64_t>(std::ceil(edge - 1e-6));
        constexpr std::int64_t kLong = kHeardOfPasses * 8;
        Piece piece{0, kLong, 0, static_cast<double>(kLong) * step};
        piece.other = numbered(
            {{}, 1, std::clamp<std::int64_t>(frame, 0, static_cast<std::int64_t>(whole.end) - 1)});
        return piece;
    };
    // The pieces of the items that lie side by side, on both sides of where two of them meet.
    const auto meet = [&](const Laid* first, const Laid* second) {
        others.clear();
        const auto pieces = [&](std::int64_t n) -> std::optional<Piece> {
            Row row = *rowOf(laid);
            const bool behind = n >= 0;
            // (As long as it is this file, another one is there only if its end hears that.)
            bool own = true;
            const auto next = [&](const Laid& at) {
                own = own && playsOn(laid, at);
                const Beside there = own ? heardBy(at) : goesOver(at);
                return behind ? there.second : there.first;
            };
            for (const Laid* at = behind ? second : first; at; at = next(*at)) {
                auto there = rowOf(*at);
                if (!there) return n == 0 || n == -1 ? held(row, behind) : std::nullopt;
                row = std::move(*there);
                const std::int64_t count = row.plays.pieces();
                if (behind && n < count) return row.piece(row.plays.at(n));
                if (!behind && -n <= count) return row.piece(row.plays.at(count + n));
                n += behind ? -count : count;
            }
            return row.piece(row.plays.beyond(n));
        };
        Meeting met = meetingOf(pieces, step);
        // Only what is heard: a file further away that is missing would take the seam with it.
        for (Piece& piece : met.pieces) {
            if (piece.other == 0) continue;
            const Meeting::Other& other = others[piece.other - 1];
            const auto at = std::ranges::find(met.others, other);
            piece.other = static_cast<std::size_t>(at - met.others.begin()) + 1;
            if (at == met.others.end()) met.others.push_back(other);
        }
        return met;
    };
    if (before && !laid.lacks) out.start = meet(before, &laid);
    if (after) out.end = meet(&laid, after);
    out.end.fills = laid.lacks;
    if (laid.lacks) return out;
    // (Where a pass that was split comes to its end, its parts aren't those of one that goes
    // on.)
    out.start.parts = out.end.parts = laid.loop;
    return out;
}

SplicedTakes::Meetings SplicedTakes::of(model::Id id, std::int64_t frames, double step) const {
    Meetings out;
    const auto owner = owners_.of(id);
    if (!owner || frames <= 0) return out;
    const model::Take& take = *s_.takes.find(id);
    const auto& media = *s_.media.find(*take.source);
    const Piece whole{0, frames, 0, static_cast<double>(media.frames)};
    if (const auto* item = s_.items.find(*owner)) {
        if (const Laid* const laid = laidOf(id)) return of(*laid, frames, step);
        if (item->loop) out.pass = always(whole, step);  // one that is muted
        out.fadesOut = fades(item->fadeOut, rate_);
        return out;
    }
    const auto* clip = s_.clips.find(*owner);
    if (!clip || !(clip->length > 0)) return out;
    const Played plays = playedOnce(s_, *clip, take, whole, step, rate_);
    if (playsFrames(&media, take, rate_)) {
        const Short lacks = shortOf(s_, *clip, take, rate_);
        const auto filled = [&](const Pieces& pieces) {
            Meeting meeting = meetingOf(pieces, step);
            meeting.fills = true;
            return meeting;
        };
        if (lacks.pass) out.pass = filled([&](std::int64_t) { return std::optional(plays.loop); });
        if (lacks.period)
            out.end = filled(
                [&](std::int64_t n) { return std::optional(plays.at(modulo(n, plays.pieces()))); });
        return out;
    }
    if (clip->loop.on && plays.loop.count > 0) out.pass = always(plays.loop, step);
    out.fadesOut = fades(clip->fadeOut, rate_);
    const std::int64_t count = plays.pieces();
    // (A loop that is played whole each time goes on into the next period, and what fades does
    // not.)
    if (clip->mode == model::ClipMode::Once || count <= 0 || fadesAnywhere(*clip, rate_) ||
        goesOnByItsLoop(s_, *clip, rate_))
        return out;
    out.end =
        meetingOf([&](std::int64_t n) { return std::optional(plays.at(modulo(n, count))); }, step);
    out.start = out.end;
    if (count == 1 && !playsAll(s_, *clip, take) &&
        heardOtherwise(plays.length, step) == plays.length)
        out.first = meetingOf(
            [&](std::int64_t n) { return n < -1 ? std::nullopt : std::optional(plays.at(0)); },
            step);
    return out;
}

}  // namespace supple::engine::detail
