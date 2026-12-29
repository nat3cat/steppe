// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/spliced_takes.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "supple/engine/media_cache.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {
namespace {

// As many frames can be left over by a loop whose passes are rounded.
constexpr std::int64_t kMostRest = 4;

std::int64_t modulo(std::int64_t x, std::int64_t length) {
    const std::int64_t rest = x % length;
    return rest < 0 ? rest + length : rest;
}

// How many frames a pass of all of what a take plays lasts, or 0 if these aren't whole.
std::int64_t wholePass(const model::Session& s, const model::Take& take, double rate) {
    const double frames = model::sourceSeconds(s, take) / take.playrate * rate;
    return frames >= .5 && std::abs(frames - std::round(frames)) < 1e-4 ? std::llround(frames) : 0;
}

}  // namespace

SplicedTakes::SplicedTakes(const model::Session& session, const model::TakeOwners& owners,
                           double rate)
    : s_(session), owners_(owners), rate_(rate) {
    std::map<std::tuple<model::Id, model::Id, std::int64_t>, model::Id> begins;  // track, source
    const auto each = [&](const auto& visit) {
        for (const auto& e : s_.items) {
            const model::Item& item = *e.value;
            if (item.mute || !item.activeTake ||
                !(resampled(*item.activeTake) || stretched(*item.activeTake)))
                continue;
            const model::ItemSpan span = model::itemSpan(s_, item);
            visit(item, *s_.takes.find(*item.activeTake), time::samplesAt(span.startSec, rate_),
                  time::samplesAt(span.endSec, rate_));
        }
    };
    each([&](const model::Item& item, const model::Take& take, std::int64_t start,
             std::int64_t end) {
        if (end > start) begins.try_emplace({item.track, *take.source, start}, *item.activeTake);
    });
    each([&](const model::Item& item, const model::Take& take, std::int64_t start,
             std::int64_t end) {
        if (end <= start) return;
        const auto next = begins.find({item.track, *take.source, end});
        if (next == begins.end()) return;
        if (!model::sameSpeed(*s_.takes.find(next->second), take)) return;
        joins_[*item.activeTake].after = next->second;
        joins_[next->second].before = *item.activeTake;
    });
    findRounds();
    findLoops();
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
    for (const auto& [take, from] : rounds_)
        if (wholePass(s_, *s_.takes.find(take), rate_) > 0) loops_.insert(take);
    for (const auto& e : s_.clips)
        if (loops(s_, *e.value, rate_)) loops_.insert(*e.value->activeTake);
}

void SplicedTakes::findRounds() {
    const double frame = 1 / rate_;
    const auto loopOf = [&](model::Id id) { return model::sourceSeconds(s_, *s_.takes.find(id)); };
    const auto passes = [&](double from, double to, double loop) {
        return std::floor((from + frame) / loop) != std::floor((to - frame) / loop);
    };
    for (const auto& e : s_.items) {
        if (!e.value->activeTake || !stretched(*e.value->activeTake)) continue;
        if (joins(*e.value->activeTake).before) continue;
        std::vector<std::pair<model::Id, double>> row;
        double end = 0;
        bool goes = false;
        const auto finish = [&] {
            if (goes) rounds_.insert(row.begin(), row.end());
            row.clear();
            goes = false;
        };
        for (std::optional<model::Id> id = *e.value->activeTake; id; id = joins(*id).after) {
            const model::Take& take = *s_.takes.find(*id);
            const model::Item& item = *s_.items.find(*owners_.of(*id));
            const double loop = loopOf(*id), own = take.startOffset, speed = take.playrate;
            const model::ItemSpan span = model::itemSpan(s_, item);
            const double lasts = (span.endSec - span.startSec) * speed;
            // Without a loop it is silent where it has no audio.
            const bool plays = item.loop || (own > -frame && own + lasts < loop + frame);
            const bool on = !row.empty() && std::abs(std::remainder(own - end, loop)) < frame;
            if (!plays || !on) finish();
            if (!plays) continue;
            const double from = row.empty() ? own : end;
            row.emplace_back(*id, from);
            end = from + lasts;
            // One that loops plays the loop however short it is, so that lengthening it changes
            // nothing of it, and what is laid of a clip sounds as the clip.
            goes = goes || passes(row.front().second, end, loop) ||
                   (item.loop && wholePass(s_, take, rate_) > 0);
        }
        finish();
    }
    for (const auto& e : s_.clips) {
        const model::Clip& clip = *e.value;
        if (!clip.activeTake || clip.mode != model::ClipMode::Once || !stretched(*clip.activeTake))
            continue;
        const model::Take& take = *s_.takes.find(*clip.activeTake);
        const double end = take.startOffset + clip.length * take.playrate;
        if (model::clipWindow(s_, clip, take).begins &&
            passes(take.startOffset, end, loopOf(*clip.activeTake)))
            rounds_.emplace(*clip.activeTake, take.startOffset);
    }
}

bool SplicedTakes::resampled(model::Id id) const {
    const auto* take = s_.takes.find(id);
    const auto* media = take && take->source ? s_.media.find(*take->source) : nullptr;
    if (!media || !(media->sampleRate > 0) || model::activeWarp(*take)) return false;
    const MediaVariant variant = variantOf(*take);
    return !variant.stretch() && rate_ / variant.speed() != media->sampleRate;
}

bool SplicedTakes::stretched(model::Id id) const {
    const auto* take = s_.takes.find(id);
    return take && model::sourceSeconds(s_, *take) > 0 && !model::activeWarp(*take) &&
           variantOf(*take).stretch();
}

std::optional<double> SplicedTakes::goesRound(model::Id take) const {
    const auto found = rounds_.find(take);
    return found == rounds_.end() ? std::nullopt : std::optional(found->second);
}

SplicedTakes::Joins SplicedTakes::joins(model::Id take) const {
    const auto found = joins_.find(take);
    return found == joins_.end() ? Joins{} : found->second;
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
    const bool rounded = !goesOn && passes > 0 &&
                         rest <= std::min<std::int64_t>(kMostRest, loop.count / 2) &&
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
    if (loop.count <= 0) return {offset, length, start, start + lasts};
    const std::int64_t in = modulo(offset - loop.from, loop.count), first = loop.count - in;
    const double pass = loop.end - loop.start;
    Piece piece = n == 0 ? Piece{loop.from + in, std::min(first, length), begins(), loop.end}
                         : Piece{loop.from, loop.count, loop.start, loop.end};
    if (n > 0 && n + 1 == pieces()) {
        piece.count = length - first - (n - 1) * loop.count;
        piece.end = begins() + lasts - static_cast<double>(n) * pass;
    } else if (n == 0 && length < first) {
        piece.end = begins() + lasts;
    }
    return piece;
}

SplicedTakes::Played SplicedTakes::played(model::Id id, const Piece& whole, double step) const {
    const model::Take& take = *s_.takes.find(id);
    const model::Item& item = *s_.items.find(*owners_.of(id));
    const model::ItemSpan span = model::itemSpan(s_, item);
    const double speed = variantOf(take).speed(), rate = rate_ / speed * step;  // the file's
    Played out;
    out.step = step;
    out.offset = time::samplesAt(take.startOffset, rate_ / speed);
    out.length = time::samplesAt(span.endSec, rate_) - time::samplesAt(span.startSec, rate_);
    out.start = take.startOffset * rate;
    out.lasts = (span.endSec - span.startSec) * speed * rate;
    if (!item.loop) return out;
    out.loop = whole;
    if (const auto after = joins(id).after) {
        const double next = s_.takes.find(*after)->startOffset;
        out.goesOn = modulo(time::samplesAt(next, rate_ / speed) - out.offset - out.length,
                            whole.count) == 0;
    }
    return out;
}

SplicedTakes::Meetings SplicedTakes::of(model::Id id, std::int64_t frames, double step) const {
    Meetings out;
    const auto owner = owners_.of(id);
    if (!owner || frames <= 0) return out;
    const model::Take& take = *s_.takes.find(id);
    const auto& media = *s_.media.find(*take.source);
    const Piece whole{0, frames, 0, static_cast<double>(media.frames)};
    const auto always = [&](const Piece& piece) {
        return meetingOf([&](std::int64_t) { return std::optional(piece); }, step);
    };
    if (const auto* item = s_.items.find(*owner)) {
        const Played plays = played(id, whole, step);
        if (item->loop && plays.pieces() > 1) out.pass = always(whole);
        const auto& [before, after] = joins(id);
        // The pieces of the items that lie side by side, from the end of one of them on.
        const auto meet = [&](model::Id from) {
            const auto pieces = [&](std::int64_t n) -> std::optional<Piece> {
                std::optional<model::Id> at = from;
                if (n < 0) {
                    for (; at; at = joins(*at).before) {
                        const Played part = played(*at, whole, step);
                        if (-n <= part.pieces()) return part.at(part.pieces() + n);
                        n += part.pieces();
                    }
                    return std::nullopt;
                }
                for (at = joins(from).after; at; at = joins(*at).after) {
                    const Played part = played(*at, whole, step);
                    if (n < part.pieces()) return part.at(n);
                    n -= part.pieces();
                }
                return std::nullopt;
            };
            return meetingOf(pieces, step);
        };
        if (before) out.start = meet(*before);
        if (after) out.end = meet(id);
        return out;
    }
    const auto* clip = s_.clips.find(*owner);
    if (!clip || !(clip->length > 0)) return out;
    const double speed = variantOf(take).speed(), rate = rate_ / speed * step;
    const model::ClipWindow window = model::clipWindow(s_, *clip, take);
    Played plays;
    plays.step = step;
    plays.offset = time::samplesAt(take.startOffset, rate_ / speed);
    plays.length = time::samplesAt(clip->length, rate_);
    plays.start = take.startOffset * rate;
    plays.lasts = clip->length * speed * rate;
    if (window.begins) {
        plays.loop = whole;
    } else if (window.looping) {
        plays.offset += time::samplesAt(window.from, rate_);
        plays.start += window.from * speed * rate;
        plays.loop = {plays.offset, time::samplesAt(window.length, rate_), plays.start,
                      plays.start + window.length * speed * rate};
        if (plays.loop.count <= 0) return out;
    }
    const std::int64_t count = plays.pieces();
    if (window.looping) out.pass = always(plays.loop);
    if (clip->mode == model::ClipMode::Once || count <= 0) return out;
    // (A loop that is played whole each time goes on into the next period.)
    if (window.begins && plays.length % frames == 0) return out;
    out.end =
        meetingOf([&](std::int64_t n) { return std::optional(plays.at(modulo(n, count))); }, step);
    out.start = out.end;
    return out;
}

}  // namespace supple::engine::detail
