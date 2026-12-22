// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audio.quantize: the hits of audio items on the grid, by warping or by slicing.
#include <algorithm>
#include <cmath>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "items/audio_args.h"
#include "supple/model/audio_warp.h"

namespace supple::engine {
namespace {

struct QuantizeArgs {
    std::vector<std::string> items;
    double grid = .25, strength = 1, swing = 0, crossfade = .005;
    std::string mode = "warp", reference, hits = "reference";
};

// The grid line nearest to `beat`, the earlier of two; swing moves every second line
// late.
double nearestLine(double beat, double grid, double swing) {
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

// Moves the hits of aligned items to the grid together, by one map from where a hit is
// to where it goes, both in seconds from the items' start.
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
            movements.push_back(json::Value::object({{"from", hits_[i]}, {"to", targets_[i]}}));
        for (Id item : items_) SUPPLE_TRY(args_.mode == "warp" ? warp(item) : slice(item));
        return json::Value::object(
            {{"items", std::move(changed_)}, {"movements", std::move(movements)}});
    }

  private:
    const model::Item& item(Id id) const { return *s_.items.find(id); }
    const model::Take& take(Id item) const { return *s_.takes.find(*this->item(item).activeTake); }
    bool selected(Id take) const {
        return std::any_of(items_.begin(), items_.end(),
                           [&](Id id) { return item(id).activeTake == take; });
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
        const auto span = model::itemSpan(s_, item(reference_));
        start_ = span.startSec;
        spanEnd_ = span.endSec;
        length_ = spanEnd_ - start_;
        for (Id id : items_) SUPPLE_TRY(checkItem(id, span));
        return {};
    }

    Status checkItem(Id id, const model::ItemSpan& span) const {
        const auto& t = take(id);
        const auto& base = take(reference_);
        const auto own = model::itemSpan(s_, item(id));
        SUPPLE_TRY(checkWarpable(s_, *item(id).activeTake));
        if (own.startSec != span.startSec || own.endSec != span.endSec ||
            t.playrate != base.playrate || t.pitch != base.pitch)
            return Error("audio.alignment",
                         "selected audio must have aligned spans, rates and pitch", "/items",
                         "align or trim the items and match take rates and pitch first");
        if (args_.mode == "slice")
            for (Id each : item(id).takes)
                if (!s_.takes.find(each)->stretchMarkers.empty())
                    return Error("audio.slice_warp", "slice requires unwarped takes", "/items",
                                 "remove warping before slicing");
        for (Id peer : t.warpPeers)
            if (!selected(peer))
                return Error("warp.peers", "selection omits linked warp peers", "/items",
                             "select the complete bundle or detach first");
        return {};
    }

    // The stored hits inside the items: the reference's, or every item's with those
    // closer than 5 ms taken as one.
    Status readHits() {
        const bool merged = args_.hits == "merged";
        std::vector<double> all;
        for (Id id : items_) {
            if (!merged && id != reference_) continue;
            const auto& t = take(id);
            if (!t.transients || t.transients->sourceHash != s_.media.find(*t.source)->hash)
                return Error("audio.hits_missing", "detected hits are absent or stale", "/items",
                             "run take.hits.detect and wait for its result edit");
            for (double source : t.transients->positions) {
                const double at = model::audioItemAt(t, source);
                if (at > 0 && at < length_) all.push_back(at);
            }
        }
        std::sort(all.begin(), all.end());
        for (double hit : all)
            if (hits_.empty() || hit - hits_.back() > (merged ? .005 : 1e-9)) hits_.push_back(hit);
        if (hits_.empty())
            return Error("audio.hits_empty", "no interior hits to quantize", "/items",
                         "detect hits at higher sensitivity or set candidates with take.hits.set");
        if (hits_.size() + 2 > model::kMaxAudioMarkers)
            return Error("audio.hit_budget", "too many merged hits", "/items",
                         "use fewer items or lower sensitivity");
        return {};
    }

    Status findTargets() {
        double previous = 0;
        for (double hit : hits_) {
            const double beat = s_.timeMap->beatAt(start_ + hit);
            const double moved =
                beat + args_.strength * (nearestLine(beat, args_.grid, args_.swing) - beat);
            const double target = s_.timeMap->secondsAt(moved) - start_;
            if (target <= previous + 1 / s_.project->sampleRate || target >= length_)
                return Error("audio.collision", "quantized hits collide or reach the item boundary",
                             "/grid", "use a finer grid or lower strength");
            targets_.push_back(target);
            previous = target;
        }
        return {};
    }

    // Stretch markers at the hits; several takes warp as one bundle.
    Status warp(Id id) {
        const auto& original = take(id);
        auto warped = original;
        warped.stretchMarkers = {{model::audioSourceAt(original, 0), 0, 0}};
        for (std::size_t i = 0; i < hits_.size(); ++i)
            warped.stretchMarkers.push_back(
                {model::audioSourceAt(original, hits_[i]), targets_[i], 0});
        warped.stretchMarkers.push_back({model::audioSourceAt(original, length_), length_, 0});
        warped.warpPeers.clear();
        if (items_.size() > 1) {
            for (Id each : items_) warped.warpPeers.push_back(*item(each).activeTake);
            std::sort(warped.warpPeers.begin(), warped.warpPeers.end());
        }
        SUPPLE_TRY(model::validateWarpMap(warped, "/items"));
        app_.txn().put(*item(id).activeTake, std::move(warped));
        changed_.push_back(id.str());
        return {};
    }

    // Splits the item at its hits and moves the pieces, each starting a little before
    // its hit to crossfade with the one before.
    Status slice(Id original) {
        std::vector<Id> pieces{original};
        for (double hit : hits_) {
            auto split =
                invokeCommand("item.split",
                              json::Value::object({{"item", pieces.back().str()},
                                                   {"at", s_.timeMap->beatAt(start_ + hit)}}),
                              ctx_);
            if (!split) return std::move(split).error();
            pieces.push_back(*Id::parse(split->find("right")->asString()));
        }
        // Where each piece's material begins and where it goes, the end last.
        std::vector<double> from{0}, to{0};
        from.insert(from.end(), hits_.begin(), hits_.end());
        from.push_back(length_);
        to.insert(to.end(), targets_.begin(), targets_.end());
        for (std::size_t i = 0; i < pieces.size(); ++i) SUPPLE_TRY(place(pieces[i], i, from, to));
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
            last ? spanEnd_ : std::min(start_ + to[i] + from[i + 1] - from[i], start_ + to[i + 1]);
        if (!(end > start))
            return Error("audio.slice_range", "slice movement removes its duration", "/strength",
                         "lower quantization strength");
        for (Id take : item.takes)
            app_.txn().modify<model::Take>(take, [&](model::Take& t) {
                if (t.source && t.source->kind == model::Kind::Midi)
                    t.startOffset += (s_.timeMap->beatAt(start_ + from[i] - lead) -
                                      s_.timeMap->beatAt(start_ + from[i])) *
                                     t.playrate;
                else
                    model::rebaseAudioTake(t, -lead);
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
    double start_ = 0, spanEnd_ = 0, length_ = 0;  // the items' span, in seconds
    std::vector<double> hits_, targets_;
    json::Value changed_ = json::Value::array();
};

}  // namespace

void registerAudioQuantizeCommand(cmd::Registry& registry) {
    Command<QuantizeArgs, json::Value> c("audio.quantize", Kind::Edit);
    c.summary = "Quantize detected audio hits together using stretch markers or slices.";
    c.description =
        "Consumes stored source hits. Detect absent/stale hits with take.hits.detect. Aligned "
        "items share one timing map; warp mode jointly processes their channels. Slice mode "
        "requires unwarped input; strength 0 splits without moving hits.";
    c.args = schema::object<QuantizeArgs>("audio_quantize")
                 .field("items", &QuantizeArgs::items,
                        schema::arrayOf(timelineItemArg()).minItems(1).maxItems(128))
                 .field("grid", &QuantizeArgs::grid, schema::number().range(1. / 1024, 1024))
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
    c.run = [](const QuantizeArgs& a, Context& ctx) { return HitQuantizer(a, ctx).run(); };
    addAudioCommand(registry, std::move(c));
}

}  // namespace supple::engine
