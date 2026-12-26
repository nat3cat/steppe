// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audio.quantize: the hits of audio items on the grid, by warping or by slicing.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "commands/command_helpers.h"
#include "commands/grid_args.h"
#include "commands/owner_args.h"
#include "items/audio_args.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/model/env_shape.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
namespace {

struct QuantizeArgs {
    std::vector<std::string> items;
    double grid = .25, strength = 1, swing = 0, crossfade = .005;
    std::string mode = "warp", reference, hits = "reference";
    std::optional<GridFrom> gridFrom;
};

// The line nearest to `beat` of a grid counted from the song's start, the earlier of two;
// swing moves every second line late.
double nearestSongLine(double beat, double grid, double swing) {
    const auto base = std::floor(beat / (2 * grid)) * 2;
    double best = base * grid, distance = std::abs(beat - best);
    for (int i = -2; i <= 3; ++i) {
        const double k = base + i;
        const double line = k * grid + (std::fmod(std::abs(k), 2.) == 1 ? swing * grid / 2 : 0);
        const double d = std::abs(beat - line);
        if (d < distance || (d == distance && line < best)) {
            best = line;
            distance = d;
        }
    }
    return best;
}

// A clip that plays its whole audio again and again does so by its length or by its loop. With the
// loop it is one pass that can go to the grid, and sounds the same.
void loopWhole(EngineApp& app, const std::vector<std::string>& names) {
    const model::Session s = app.view();
    for (const std::string& name : names) {
        const auto id = Id::parse(name);
        const model::Clip* clip = id ? s.clips.find(*id) : nullptr;
        const model::Take* take = model::activeTake(s, clip);
        if (!take || clip->kind != model::ClipKind::Audio || clip->loop.on ||
            clip->mode == model::ClipMode::Once)
            continue;
        const double audio = model::contentLength(s, *take);
        if (std::abs(model::audioSourceAt(*take, 0)) > 1e-9 ||
            std::abs(clip->length - audio) > 1e-9 * std::max(1.0, audio))
            continue;
        app.txn().modify<model::Clip>(*id, [&](model::Clip& c) { c.loop = {true, 0, audio}; });
    }
}

// Moves the hits of aligned items to the grid together, by one map from where a hit is
// to where it goes, both in seconds from the items' start. A clip is as an item that starts
// with the song and stays at its first tempo and metre, which is what its length is measured by.
// Warped items that loop share the map of one pass, which ends on the grid as its hits do:
// the passes after it are then on the grid as well.
class HitQuantizer {
  public:
    HitQuantizer(const QuantizeArgs& args, Context& ctx)
        : args_(args), ctx_(ctx), app_(app(ctx)), s_(app_.view()) {}

    Result<json::Value> run() {
        SUPPLE_TRY(readItems());
        SUPPLE_TRY(readHits());
        SUPPLE_TRY(findTargets());
        auto movements = json::Value::array();
        for (std::size_t i = 0; i < hits_.size(); ++i)
            movements.push_back(
                json::Value::object({{"from", hits_[i] - from_}, {"to", targets_[i] - from_}}));
        for (Id item : items_) SUPPLE_TRY(args_.mode == "warp" ? warp(item) : slice(item));
        auto left = json::Value::array();
        for (double hit : left_) left.push_back(hit - from_);
        if (!left_.empty())
            ctx_.warn("audio.hits_left",
                      std::to_string(left_.size()) + (left_.size() == 1 ? " hit is" : " hits are") +
                          " not on the grid: another hit is nearer to the same line, the line is "
                          "outside the item, or the hit is on its start",
                      "/items", "use a finer grid, or remove hits with take.hits.set");
        if (clips_) checkPeriods();
        return json::Value::object({{"items", std::move(changed_)},
                                    {"movements", std::move(movements)},
                                    {"left", std::move(left)}});
    }

  private:
    const model::Take& take(Id item) const { return *s_.takes.find(*ownerActiveTake(s_, item)); }
    bool selected(Id take) const {
        return std::any_of(items_.begin(), items_.end(),
                           [&](Id id) { return ownerActiveTake(s_, id) == take; });
    }

    Status readItems() {
        auto items = audioItems(s_, args_.items);
        if (!items) return std::move(items).error();
        items_ = std::move(*items);
        reference_ = items_.front();
        if (!args_.reference.empty()) {
            const auto id = Id::parse(args_.reference);
            if (!id || std::find(items_.begin(), items_.end(), *id) == items_.end())
                return Error("audio.reference", "reference must be selected", "/reference",
                             "choose an item from items");
            reference_ = *id;
        }
        clips_ = reference_.kind == model::Kind::Clip;
        if (std::ranges::any_of(items_, [&](Id id) { return id.kind != reference_.kind; }))
            return Error("audio.alignment", "clips and items have no common grid", "/items",
                         "quantize the clips and the items in calls of their own");
        if (clips_ && args_.mode == "slice")
            return Error("audio.slice_clip", "a clip cannot be sliced: it is one piece", "/mode",
                         "use mode warp, or lay the clip on the timeline first (item.add {clip})");
        if (const auto meter = s_.timeMap->meterAt(1); clips_)
            clock_ = std::make_shared<const time::TimeMap>(
                time::TimeMap::constant(s_.timeMap->bpmAt(0), meter.numerator, meter.denominator));
        const auto& base = take(reference_);
        span_ = audioSpan(s_, reference_, base);
        start_ = span_.start;
        from_ = span_.from;
        length_ = span_.seconds;
        loop_ = span_.loop;
        pass_ = model::AudioWarpMap(base, loop_).passSeconds();
        for (Id id : items_) SUPPLE_TRY(checkItem(id));
        return {};
    }

    Status checkItem(Id id) const {
        const auto& t = take(id);
        const auto& base = take(reference_);
        const AudioSpan own = audioSpan(s_, id, t);
        SUPPLE_TRY(checkWarpable(s_, *ownerActiveTake(s_, id)));
        if (own.start != span_.start || own.from != span_.from || own.seconds != span_.seconds ||
            t.playrate != base.playrate || t.pitch != base.pitch)
            return Error("audio.alignment",
                         "selected audio must have aligned spans, rates and pitch", "/items",
                         "align or trim the items and match take rates and pitch first");
        const double pass = model::AudioWarpMap(t, own.loop).passSeconds();
        if (own.loop != loop_ || std::abs(pass - pass_) > 1e-9)
            return Error("audio.alignment", "selected audio loops at different times", "/items",
                         "quantize items that loop with others that loop audio of the same length; "
                         "audio.warp.reset removes warping that differs");
        if (args_.mode == "slice")
            for (Id each : *model::ownerTakes(s_, id))
                if (!s_.takes.find(each)->stretchMarkers.empty())
                    return Error("audio.slice_warp", "slice requires unwarped takes", "/items",
                                 "remove warping before slicing");
        for (Id peer : t.warpPeers)
            if (!selected(peer))
                return Error("warp.peers", "selection omits linked warp peers", "/items",
                             "select the complete bundle or detach first");
        return {};
    }

    bool warpsLoop() const { return args_.mode == "warp" && loop_ > 0; }
    // Nothing but a hit on the start, which stays where it is.
    bool nothingInside() const {
        return hits_.empty() || (!warpsLoop() && hits_.size() == 1 && hits_.front() == from_);
    }

    // The stored hits inside the items: the reference's, or every item's with those
    // closer than 5 ms taken as one. Of a loop, those of the pass that is warped, or
    // of each when it is sliced. One on the start is there too, or another would take its place.
    Status readHits() {
        const bool merged = args_.hits == "merged";
        const double close = merged ? .005 : 1e-9;
        std::vector<double> all;
        for (Id id : items_) {
            if (!merged && id != reference_) continue;
            const auto& t = take(id);
            if (!model::hitsFit(t, *s_.media.find(*t.source)))
                return Error("audio.hits_missing", "detected hits are absent or stale", "/items",
                             "run take.hits.detect and wait for its result edit");
            const model::AudioWarpMap map(t, loop_);
            for (double source : t.transients->positions) {
                double at = map.itemAt(source);
                if (loop_ > 0) at -= std::floor(at / pass_) * pass_;
                if (warpsLoop()) {
                    all.push_back(at);
                    continue;
                }
                if (loop_ > 0 && pass_ - at < apart_) at -= pass_;
                if (std::abs(at - from_) < apart_) at = from_;
                for (; at < length_; at += pass_) {
                    if (at >= from_) all.push_back(at);
                    if (loop_ == 0) break;
                }
            }
        }
        std::sort(all.begin(), all.end());
        for (double hit : all)
            if (hits_.empty() || hit - hits_.back() > close) hits_.push_back(hit);
        // The first hit of the next pass.
        if (warpsLoop() && hits_.size() > 1 && hits_.front() + pass_ - hits_.back() <= close)
            hits_.pop_back();
        if (nothingInside())
            return Error("audio.hits_empty", "no interior hits to quantize", "/items",
                         "detect hits at higher sensitivity or set candidates with take.hits.set");
        if (hits_.size() + 2 > model::kMaxAudioMarkers)
            return Error("audio.hit_budget", "too many merged hits", "/items",
                         "use fewer items or lower sensitivity");
        return {};
    }

    bool fromSong() const { return args_.gridFrom.value_or(GridFrom::Song) == GridFrom::Song; }

    double nearestLine(double beat) const {
        if (fromSong()) return nearestSongLine(beat, args_.grid, args_.swing);
        return time::BarGrid(*clock_, args_.grid, args_.swing).nearestLine(beat);
    }

    // The length nearest to a pass of `beats` from beat `at` that puts the next pass's hits
    // on the lines as well.
    double passOnGrid(double at, double beats) const {
        // Swing moves every second line: a pass of an odd number would swing the others.
        const double step = args_.swing > 0 ? 2 * args_.grid : args_.grid;
        const double steps = std::round(beats / step) * step;
        if (fromSong()) return steps;
        // Whole bars do too, where the step does not divide one.
        const double bar = clock_->barLength(clock_->barBeat(at).bar);
        const double bars = std::max(1.0, std::round(beats / bar)) * bar;
        return std::abs(bars - beats) <= std::abs(steps - beats) ? bars : steps;
    }

    // A hit and where it goes, in seconds from where the takes start.
    struct Move {
        double from, to;
        double distance() const { return std::abs(to - from); }
    };
    // Whether both moves can be made: in order, and with a stretch between them that a
    // map can hold in every item.
    bool fit(const Move& a, const Move& b) const {
        if (b.to <= a.to + apart_) return false;
        if (args_.mode == "slice") return true;
        return std::ranges::all_of(maps_, [&](const model::AudioWarpMap& map) {
            return holds((map.sourceAt(b.from) - map.sourceAt(a.from)) / (b.to - a.to));
        });
    }
    static bool holds(double rate) { return rate >= 0.01 && rate <= 100; }

    // Whether the clips are warped alike, so that what they don't play can keep its map and they
    // are still stretched as one.
    bool alike() const {
        const auto& base = take(reference_).stretchMarkers;
        return std::ranges::all_of(items_, [&](Id id) {
            const auto& own = take(id).stretchMarkers;
            return model::sameShape(base, own) &&
                   (base.empty() || std::abs(base.front().itemPos - own.front().itemPos) < 1e-9);
        });
    }
    // The markers of a clip's take that lie before the part it plays. Without any, the take's
    // start is one.
    std::vector<model::StretchMarker> before(Id id) const {
        std::vector<model::StretchMarker> out;
        if (from_ == 0 || !alike()) return out;
        const auto& t = take(id);
        for (const auto& m : t.stretchMarkers)
            if (m.itemPos < from_ - apart_) out.push_back(m);
        if (out.empty() && from_ > apart_) out.push_back({model::audioSourceAt(t, 0), 0, 0});
        return out;
    }
    // Whether a hit can go to the start: what a clip has before the part it plays is stretched
    // to there, while the audio before the start of an item goes.
    bool fitsStart(const Move& move) const {
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (const auto earlier = before(items_[i]); !earlier.empty()) {
                const auto& m = earlier.back();
                if (!holds((maps_[i].sourceAt(move.from) - m.sourcePos) / (from_ - m.itemPos)))
                    return false;
            }
        return true;
    }

    // Each hit goes to its grid line, as far as those around it let it. Of hits that would
    // land on one line the nearest goes there; the others move with the audio between their
    // neighbours. So does one whose line is at the item's end or outside the item.
    Status findTargets() {
        for (Id id : items_) maps_.emplace_back(take(id), loop_);
        // A pass has no boundary: what comes before its first hit is the end of another.
        const bool bounded = !warpsLoop();
        const Move start{from_, from_}, end{length_, length_};
        std::vector<Move> kept;
        const auto fits = [&](const Move& move) {
            if (!kept.empty()) return fit(kept.back(), move);
            if (!bounded) return true;
            return move.to == from_ ? fitsStart(move) : fit(start, move);
        };
        for (double hit : hits_) {
            const double beat = clock_->beatAt(start_ + hit - from_);
            const double moved = beat + args_.strength * (nearestLine(beat) - beat);
            Move move{hit, clock_->secondsAt(moved) - start_ + from_};
            if (bounded) {
                // One that belongs on the item's start is put there: the audio before it goes.
                // One that is there can't go on: nothing is left to play before it.
                if (std::abs(move.to - from_) <= apart_) move.to = from_;
                if (hit == from_ && move.to != from_) continue;
                if (move.to < from_ || !fit(move, end)) continue;
            }
            while (!kept.empty() && !fits(move) && move.distance() < kept.back().distance())
                kept.pop_back();
            if (fits(move)) kept.push_back(move);
        }
        if (!bounded) findPass(kept);
        auto all = std::exchange(hits_, {});
        for (const Move& move : kept) {
            hits_.push_back(move.from);
            targets_.push_back(move.to);
        }
        std::ranges::set_difference(all, hits_, std::back_inserter(left_));
        if (nothingInside())
            return Error("audio.collision", "no hit has a grid line inside the item", "/grid",
                         "use a finer grid or lower strength");
        return {};
    }

    // A clip that repeats something else than its whole audio is as long as it was made, and so
    // is the part that repeats inside it.
    void checkPeriods() {
        if (args_.strength != 1) return;
        const model::Session now = app_.view();
        const auto check = [&](Id id, const char* what, double seconds) {
            const double beats = clock_->beatAt(seconds);
            if (std::abs(passOnGrid(0, beats) - beats) > 1e-6)
                ctx_.warn("audio.quantize_length",
                          id.str() + what + json::formatDouble(seconds) +
                              " s long, which is no whole number of bars or grid steps: only its "
                              "first pass is on the grid",
                          "/items", "make it as long as a number of steps (clip.set)");
        };
        for (Id id : items_) {
            const model::Clip& clip = *now.clips.find(id);
            if (clip.mode == model::ClipMode::Loop) check(id, " is ", clip.length);
            if (clip.loop.on && clip.loop.length < clip.length - apart_)
                check(id, " repeats a part that is ", clip.loop.length);
        }
    }

    // The quantized pass of a loop, whose first hit follows its last.
    void findPass(std::vector<Move>& kept) {
        const double first = clock_->beatAt(start_);
        const double beats = clock_->beatAt(start_ + pass_) - first;
        const double moved = beats + args_.strength * (passOnGrid(first, beats) - beats);
        newPass_ = clock_->secondsAt(first + moved) - start_;
        while (!kept.empty()) {
            const Move next{kept.front().from + pass_, kept.front().to + newPass_};
            if (fit(kept.back(), next)) break;
            if (kept.size() > 1 && kept.front().distance() > kept.back().distance())
                kept.erase(kept.begin());
            else
                kept.pop_back();
        }
        if (!kept.empty() && args_.strength == 1 && length_ > newPass_ &&
            std::abs(clock_->beatAt(start_ + length_) - first - moved * length_ / newPass_) > 1e-6)
            ctx_.warn("audio.quantize_tempo",
                      "the tempo changes inside the item: only the first pass of the loop is on "
                      "the grid; mode slice quantizes every pass",
                      "/items");
    }

    // Stretch markers at the hits; several takes warp as one bundle.
    Status warp(Id id) {
        const auto& original = take(id);
        auto warped = original;
        const model::AudioWarpMap map(original, loop_);
        auto& markers = warped.stretchMarkers;
        markers = before(id);
        // The start of the item stays where it is, unless a hit goes there.
        if (warpsLoop() ? targets_.front() > apart_ && targets_.back() < newPass_ - apart_
                        : targets_.front() > from_)
            markers.push_back({map.sourceAt(from_), from_, 0});
        for (std::size_t i = 0; i < hits_.size(); ++i)
            markers.push_back({map.sourceAt(hits_[i]), targets_[i], 0});
        if (warpsLoop())
            markers.push_back(
                {markers.front().sourcePos + loop_, markers.front().itemPos + newPass_, 0});
        else
            markers.push_back({map.sourceAt(length_), length_, 0});
        if (clips_ && !warpsLoop() && alike())
            std::ranges::copy_if(original.stretchMarkers, std::back_inserter(markers),
                                 [&](const auto& m) { return m.itemPos > length_ + apart_; });
        if (!warpsLoop()) warped.startOffset = model::audioSourceAt(warped, 0);
        warped.warpPeers.clear();
        // Clips that are warped alike are stretched as one without it.
        if (items_.size() > 1 && !clips_) {
            for (Id each : items_) warped.warpPeers.push_back(*ownerActiveTake(s_, each));
            std::sort(warped.warpPeers.begin(), warped.warpPeers.end());
        }
        SUPPLE_TRY(model::validateWarpMap(warped, "/items"));
        app_.txn().put(*ownerActiveTake(s_, id), std::move(warped));
        if (clips_) keepClipLoop(app_.txn(), s_, id);
        changed_.push_back(id.str());
        return {};
    }

    // Splits the item at its hits and moves the pieces, each starting a little before
    // its hit to crossfade with the one before. A hit on the start cuts what is before it.
    Status slice(Id original) {
        std::vector<Id> pieces{original};
        // Where each piece's material begins and where it goes, the end last.
        std::vector<double> from{0}, to{0};
        for (std::size_t i = 0; i < hits_.size(); ++i) {
            if (targets_[i] == 0) {
                from.front() = hits_[i];
                continue;
            }
            auto split =
                invokeCommand("item.split",
                              json::Value::object({{"item", pieces.back().str()},
                                                   {"at", clock_->beatAt(start_ + hits_[i])}}),
                              ctx_);
            if (!split) return std::move(split).error();
            pieces.push_back(*Id::parse(split->find("right")->asString()));
            from.push_back(hits_[i]);
            to.push_back(targets_[i]);
        }
        from.push_back(length_);
        if (from.front() > 0) SUPPLE_TRY(cutStart(original, from.front()));
        for (std::size_t i = 0; i < pieces.size(); ++i) SUPPLE_TRY(place(pieces[i], i, from, to));
        return {};
    }

    // The item's takes `seconds` further in, with the curves on them.
    Status cutStart(Id piece, double seconds) {
        const auto now = app_.view();
        const auto& item = *now.items.find(piece);
        const double beats = clock_->beatAt(start_ + seconds) - clock_->beatAt(start_);
        for (Id id : item.takes) {
            app_.txn().modify<model::Take>(id, [&](model::Take& t) {
                if (t.source && t.source->kind == model::Kind::Midi)
                    t.startOffset += beats * t.playrate;
                else
                    model::rebaseAudioTake(t, seconds, model::loopSeconds(now, item, t));
            });
            for (const auto& e : now.envelopes) {
                if (e.value->target.object != id) continue;
                app_.txn().modify<model::Envelope>(e.id, [&](model::Envelope& env) {
                    for (auto& p : env.points) p.pos -= beats;
                    model::startAtZero(env.points);
                });
                for (const auto& a : now.autoItems)
                    if (a.value->envelope == e.id)
                        app_.txn().modify<model::AutomationItem>(
                            a.id, [&](model::AutomationItem& each) { each.position -= beats; });
            }
        }
        return {};
    }

    // How far before its hit piece `i` starts.
    double leadIn(std::size_t i, const std::vector<double>& from,
                  const std::vector<double>& to) const {
        return i ? std::min({args_.crossfade, (from[i] - from[i - 1]) / 2, to[i]}) : 0;
    }

    Status place(Id piece, std::size_t i, const std::vector<double>& from,
                 const std::vector<double>& to) {
        const auto now = app_.view();
        auto item = *now.items.find(piece);
        const bool last = i + 1 == to.size();
        const double lead = leadIn(i, from, to);
        const double start = start_ + to[i] - lead;
        const double end =
            last ? start_ + length_
                 : std::min(start_ + to[i] + from[i + 1] - from[i], start_ + to[i + 1]);
        if (!(end > start))
            return Error("audio.slice_range", "slice movement removes its duration", "/strength",
                         "lower quantization strength");
        for (Id take : item.takes)
            app_.txn().modify<model::Take>(take, [&](model::Take& t) {
                if (t.source && t.source->kind == model::Kind::Midi)
                    t.startOffset += (clock_->beatAt(start_ + from[i] - lead) -
                                      clock_->beatAt(start_ + from[i])) *
                                     t.playrate;
                else
                    model::rebaseAudioTake(t, -lead, model::loopSeconds(now, item, t));
            });
        model::placeItemSeconds(now, item, start, end);
        if (i) {
            const double before = start_ + std::min(to[i - 1] + from[i] - from[i - 1], to[i]);
            item.fadeIn.length = before > start ? before - start : lead;
            item.fadeIn.shape = model::FadeShape::Linear;
        }
        if (!last) {
            const double next = start_ + to[i + 1] - leadIn(i + 1, from, to);
            item.fadeOut.length =
                end > next ? end - next : std::min(args_.crossfade, (end - start) / 2);
            item.fadeOut.shape = model::FadeShape::Linear;
        }
        app_.txn().put(piece, std::move(item));
        changed_.push_back(piece.str());
        return {};
    }

    const QuantizeArgs& args_;
    Context& ctx_;
    EngineApp& app_;
    const model::Session s_;
    std::vector<Id> items_;
    Id reference_;
    bool clips_ = false;
    std::shared_ptr<const time::TimeMap> clock_ = s_.timeMap;
    AudioSpan span_;                // the reference's, and every other's
    double start_ = 0;              // of it,
    double from_ = 0, length_ = 0;  // and where in the takes it begins and ends
    // Of items that loop: their audio, a pass of it, and that pass quantized, in seconds.
    double loop_ = 0, pass_ = 0, newPass_ = 0;
    std::vector<double> hits_, targets_;  // those that move, and where to
    std::vector<double> left_;            // those that do not
    std::vector<model::AudioWarpMap> maps_;
    const double apart_ = 1 / s_.project->sampleRate;
    json::Value changed_ = json::Value::array();
};

}  // namespace

void registerAudioQuantizeCommand(cmd::Registry& registry) {
    Command<QuantizeArgs, json::Value> c("audio.quantize", Kind::Edit);
    c.summary = "Quantize detected audio hits together using stretch markers or slices.";
    c.description =
        "Consumes stored source hits. Detect absent/stale hits with take.hits.detect. Aligned "
        "items share one timing map; warp mode jointly processes their channels. Slice mode "
        "requires unwarped input; strength 0 splits without moving hits. Items that loop share the "
        "map of one pass, whose length goes to the grid as well, so that every pass is on it. The "
        "grid counts its steps, and the pairs swing moves, from each bar's start, so every bar "
        "line is on it in any metre; grid_from song counts from beat 0. A hit "
        "that belongs on the items' start is put there, and the audio before it is cut; one that "
        "is on the start stays. Of hits nearest to one line the closest goes there; the others, "
        "and a hit whose line is at the end or outside the items, move with the audio around "
        "them: left has their times in seconds from the start, with a warning audio.hits_left. "
        "Clips are quantized from their start at the song's first tempo and metre, and only "
        "warped; one that repeats its whole audio stays as many passes long. One that repeats a "
        "part of it has the hits of that part quantized, and what it doesn't play keeps its "
        "place; a clip or a part that repeats and is no whole number of steps long is warned of "
        "(audio.quantize_length).";
    c.args = schema::object<QuantizeArgs>("audio_quantize")
                 .field("items", &QuantizeArgs::items,
                        schema::arrayOf(ownerIdArg()).minItems(1).maxItems(128))
                 .field("grid", &QuantizeArgs::grid, schema::number().range(1. / 1024, 1024))
                 .field("grid_from", &QuantizeArgs::gridFrom, gridFromArg())
                 .field("strength", &QuantizeArgs::strength, schema::number().range(0, 1))
                 .defaultValue(1.)
                 .field("swing", &QuantizeArgs::swing, schema::number().range(0, 1))
                 .defaultValue(0.)
                 .field("crossfade", &QuantizeArgs::crossfade, schema::number().range(0, .05))
                 .defaultValue(.005)
                 .field("mode", &QuantizeArgs::mode,
                        schema::enumeration<std::string>({{"warp", "warp"}, {"slice", "slice"}}))
                 .defaultValue(std::string("warp"))
                 .field("reference", &QuantizeArgs::reference)
                 .defaultValue(std::string())
                 .field("hits", &QuantizeArgs::hits,
                        schema::enumeration<std::string>(
                            {{"reference", "reference"}, {"merged", "merged"}}))
                 .defaultValue(std::string("reference"))
                 .build();
    c.examples = {
        {"Warp to sixteenths", j(R"({"items":["it_1"],"grid":0.25})"), j(R"("<any>")"),
         "song_with_hits"},
        {"Split without moving", j(R"({"items":["it_1"],"grid":0.25,"mode":"slice","strength":0})"),
         j(R"("<any>")"), "song_with_hits"}};
    c.resolve = [](QuantizeArgs& a, Context& ctx) -> Status {
        resolveGridFrom(a.gridFrom, ctx);
        return {};
    };
    c.run = [](const QuantizeArgs& a, Context& ctx) {
        loopWhole(app(ctx), a.items);
        return HitQuantizer(a, ctx).run();
    };
    addAudioCommand(registry, std::move(c));
}

}  // namespace supple::engine
