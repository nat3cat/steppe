// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/comp_run.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "commands/command_helpers.h"
#include "commands/command_validation.h"
#include "items/take_curves.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/versions.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

using model::CompPiece;

// A piece without its crossfades, and the take it plays.
struct Core {
    Id item;
    std::int64_t lo = 0, hi = 0;
    std::size_t index = 0;
};

const model::Fade& longerFade(const model::Item& left, const model::Item& right) {
    return right.fadeIn.length >= left.fadeOut.length ? right.fadeIn : left.fadeOut;
}

bool warped(const model::Session& s, Id item) {
    return std::ranges::any_of(s.items.find(item)->takes, [&](Id id) {
        const model::Take* take = s.takes.find(id);
        return take && !(take->stretchMarkers.empty() && take->warpPeers.empty());
    });
}

// Why the takes of a run cannot be extended for a crossfade; empty when they can.
std::string cannotExtend(const model::Session& s, const std::vector<Core>& cores, bool warpsStand) {
    std::set<Id> owned;
    bool midi = false;
    for (const Core& core : cores)
        for (Id id : s.items.find(core.item)->takes) {
            const model::Take* take = s.takes.find(id);
            if (!take) continue;
            owned.insert(id);
            owned.insert(take->chain.begin(), take->chain.end());
            if (!take->source || take->source->kind != model::Kind::Media) midi = true;
        }
    if (midi) return "a take is MIDI or empty";
    if (warpsStand &&
        std::ranges::any_of(cores, [&](const Core& core) { return warped(s, core.item); }))
        return "a take has stretch markers";
    for (const auto& e : s.envelopes)
        if (owned.contains(e.value->target.object)) return "a take or its FX has envelopes";
    return {};
}

class RunComper {
  public:
    RunComper(Context& ctx, const model::Session& before, const std::vector<CompPiece>& run,
              const CompEdit& edit, const std::string& who)
        : ctx_(ctx),
          app_(app(ctx)),
          txn_(app_.txn()),
          run_(run),
          edit_(edit),
          who_(who),
          s_(before),
          rate_(s_.project->sampleRate),
          warpsStand_(app_.history().replaying() &&
                      !model::warpsAsNow(app_.history().replayed()->minor)) {
        for (const CompPiece& p : run_) {
            const model::Item& item = *s_.items.find(p.item);
            const auto active =
                std::find(item.takes.begin(), item.takes.end(), item.activeTake.value_or(Id{}));
            before_.push_back({p.item, p.coreStart, p.coreEnd,
                               active == item.takes.end()
                                   ? 0
                                   : static_cast<std::size_t>(active - item.takes.begin())});
        }
    }

    Result<std::vector<CompPiece>> run() {
        planJoins();
        planBreaks();
        if (keepsSeams()) findKeptSeams();
        stripCrossfades();
        SUPPLE_TRY(joinPieces());
        SUPPLE_TRY(splitPieces());
        warnReattacks();
        chooseSeams();
        fadeSeams();
        keepStoredValues();
        std::vector<Id> ids;
        for (const Core& core : cores_) ids.push_back(core.item);
        return model::compRun(app_.view(), std::nullopt, ids);
    }

  private:
    bool keepsSeams() const { return !edit_.crossfade && !edit_.shape; }
    std::int64_t samples(double seconds) const {
        return static_cast<std::int64_t>(std::llround(seconds * rate_));
    }

    // The take the sample plays when done.
    std::size_t indexAt(std::int64_t n) const {
        for (const CompSpan& span : edit_.spans)
            if (span.lo <= n && n < span.hi) return span.index;
        for (const Core& core : before_)
            if (core.lo <= n && n < core.hi) return core.index;
        return 0;
    }

    // Pieces that are one piece cut in two and will play the same take are joined
    // first, so that a moved seam leaves no boundary behind to clamp its crossfade:
    // the result is what the same spans give from scratch.
    void planJoins() {
        for (const Core& core : before_) {
            if (!cores_.empty() && indexAt(core.lo - 1) == indexAt(core.lo) &&
                !(warpsStand_ && (warped(s_, joins_.back().back()) || warped(s_, core.item))) &&
                model::joinablePieces(s_, joins_.back().back(), core.item)) {
                cores_.back().hi = core.hi;
                joins_.back().push_back(core.item);
            } else {
                cores_.push_back(core);
                joins_.push_back({core.item});
            }
        }
    }

    void planBreaks() {
        const auto isSeam = [&](std::int64_t n) {
            return std::any_of(cores_.begin(), cores_.end(),
                               [&](const Core& core) { return core.lo == n; });
        };
        for (const CompSpan& span : edit_.spans)
            for (std::int64_t n : {span.lo, span.hi})
                if (n > run_.front().coreStart && n < run_.back().coreEnd && !isSeam(n) &&
                    indexAt(n - 1) != indexAt(n))
                    breaks_.insert(n);
    }

    // The seams the spans leave as they are: the same place, the same two takes
    // either side, and still room for their reach in the cores beside them. The
    // stored pieces hold each seam's own extension and fades.
    void findKeptSeams() {
        std::set<std::int64_t> bounds = breaks_;
        for (const Core& core : cores_) bounds.insert({core.lo, core.hi});
        const auto reachIn = [](std::int64_t fade, std::int64_t extension) {
            return std::max<std::int64_t>(0, fade - extension);  // how far it enters the core
        };
        for (std::size_t k = 0; k + 1 < run_.size(); ++k) {
            const CompPiece &left = run_[k], &right = run_[k + 1];
            const std::int64_t at = left.coreEnd;
            if (before_[k].index == before_[k + 1].index || indexAt(at - 1) != before_[k].index ||
                indexAt(at) != before_[k + 1].index)
                continue;
            const std::int64_t leftLength = at - *std::prev(bounds.lower_bound(at));
            const std::int64_t rightLength = *bounds.upper_bound(at) - at;
            const std::int64_t leftReach = std::max<std::int64_t>(0, left.end - left.coreEnd);
            const std::int64_t rightReach =
                std::max<std::int64_t>(0, right.coreStart - right.start);
            const auto fadeOut = samples(s_.items.find(left.item)->fadeOut.length);
            const auto fadeIn = samples(s_.items.find(right.item)->fadeIn.length);
            // A side whose core did not get shorter is as it was and stays.
            const bool leftFits =
                leftLength >= left.coreEnd - left.coreStart ||
                (rightReach <= leftLength / 2 && reachIn(fadeOut, leftReach) <= leftLength / 2);
            const bool rightFits =
                rightLength >= right.coreEnd - right.coreStart ||
                (leftReach <= rightLength / 2 && reachIn(fadeIn, rightReach) <= rightLength / 2);
            if (leftFits && rightFits) kept_.insert(at);
        }
    }
    // Whether the seam after core `k` is kept.
    bool isKept(std::size_t k) const { return kept_.contains(cores_[k].hi); }

    void moveStart(model::Item& item, double seconds) {
        const double delta = seconds - model::itemSpan(s_, item).startSec;
        for (Id take : item.takes) {
            txn_.modify<model::Take>(take,
                                     [&](model::Take& t) { model::rebaseAudioTake(t, delta); });
            shiftTakeCurves(app_, take, seconds - delta, seconds);
        }
        model::setItemStartSeconds(s_, item, seconds);
    }

    // Every crossfade that does not stay taken out, so that a split sees plain pieces.
    void stripCrossfades() {
        for (std::size_t k = 0; k + 1 < run_.size(); ++k) {
            const CompPiece &left = run_[k], &right = run_[k + 1];
            if (kept_.contains(left.coreEnd)) continue;
            const double seam = static_cast<double>(left.coreEnd) / rate_;
            model::Item l = *txn_.get<model::Item>(left.item);
            model::Item r = *txn_.get<model::Item>(right.item);
            if (left.end != left.coreEnd) model::setItemEndSeconds(s_, l, seam);
            if (right.start != right.coreStart) moveStart(r, seam);
            l.fadeOut = {};
            r.fadeIn = {};
            txn_.put(left.item, std::move(l));
            txn_.put(right.item, std::move(r));
        }
    }

    Status joinPieces() {
        for (const auto& group : joins_)
            for (std::size_t m = 1; m < group.size(); ++m) {
                model::Item left = *txn_.get<model::Item>(group[0]);
                const model::Item right = *txn_.get<model::Item>(group[m]);
                model::setItemEndToItemEnd(s_, left, right);
                left.fadeOut = right.fadeOut;
                txn_.put(group[0], std::move(left));
                // Its modulation routes match the left piece's (joinablePieces), which
                // carries them on: no removal warning.
                const model::Session now = app_.view();
                for (Id id : right.takes)
                    if (const model::Take* take = now.takes.find(id))
                        for (Id fx : take->chain)
                            for (Id route : model::modulationsInto(now, fx))
                                txn_.routeLivesOn(route);
                SUPPLE_TRY(checkTakesLeave(now, right.takes, "/take"));
                model::removeItem(txn_, group[m]);
            }
        return {};
    }

    Status splitPieces() {
        for (const std::int64_t at : breaks_) {
            const auto core = std::find_if(cores_.begin(), cores_.end(),
                                           [&](const Core& c) { return c.lo < at && at < c.hi; });
            if (core == cores_.end()) continue;
            auto parts = model::splitItem(txn_, core->item, beatAt(at));
            if (!parts) return std::move(parts).error();
            const Core right{parts->second, at, core->hi, core->index};
            core->hi = at;
            cores_.insert(std::next(core), right);
        }
        for (Core& core : cores_) core.index = indexAt(core.lo);
        return {};
    }
    double beatAt(std::int64_t sample) const {
        return s_.timeMap->beatAt(static_cast<double>(sample) / rate_);
    }

    // A boundary between MIDI pieces that play one take and could not be joined
    // (the notes of one half were edited, say) stops a held note and strikes it again.
    void warnReattacks() {
        const model::Session now = app_.view();
        const auto isMidi = [&](const Core& core) {
            const model::Item& item = *now.items.find(core.item);
            const model::Take* take = model::activeTake(now, &item);
            return take && take->source && take->source->kind == model::Kind::Midi;
        };
        std::string beats;
        for (std::size_t k = 0; k + 1 < cores_.size(); ++k)
            if (cores_[k].index == cores_[k + 1].index && isMidi(cores_[k]) &&
                isMidi(cores_[k + 1]))
                beats += (beats.empty() ? "" : ", ") + std::to_string(beatAt(cores_[k].hi));
        if (!beats.empty())
            ctx_.warn("comp.midi_boundary",
                      who_ + "held notes sound again at the boundaries (beats " + beats +
                          ") between pieces of one take that could not be joined: they differ in "
                          "their notes or settings",
                      "/spans");
    }

    // The crossfade after a core: how far it reaches either side, in samples.
    struct Seam {
        std::int64_t half = 0;
        model::FadeShape shape = model::FadeShape::Cos;
    };

    void chooseSeams() {
        seams_.assign(cores_.size() - 1, wantedSeam());
        if (keepsSeams()) keepMovedSeam();
        const std::string refusal = cannotExtend(app_.view(), cores_, warpsStand_);
        extends_ = refusal.empty();
        const model::Session placed = app_.view();
        bool skipped = false, clamped = false;
        for (std::size_t k = 0; k < seams_.size(); ++k) {
            const std::int64_t wanted =
                cores_[k].index == cores_[k + 1].index || isKept(k) ? 0 : seams_[k].half;
            seams_[k].half = 0;
            if (wanted == 0) continue;
            if (!extends_) {
                skipped = true;
                continue;
            }
            const std::int64_t left = cores_[k].hi - cores_[k].lo;
            const std::int64_t right = cores_[k + 1].hi - cores_[k + 1].lo;
            seams_[k].half =
                std::min({wanted, left / 2, right / 2,
                          std::max<std::int64_t>(0, left - keptReachIntoStart(placed, k)),
                          std::max<std::int64_t>(0, right - keptReachIntoEnd(placed, k + 1))});
            clamped |= seams_[k].half < wanted;
        }
        if (skipped)
            ctx_.warn("comp.crossfade_skipped",
                      who_ + "the seams are hard cuts: " + refusal +
                          ", and a crossfade would have to move it",
                      "/crossfade");
        if (clamped)
            ctx_.warn("comp.crossfade_clamped",
                      who_ +
                          "a crossfade is shorter than asked: the pieces beside the seam are "
                          "short, or a seam kept beside it takes the room",
                      "/crossfade");
    }

    // The edit's crossfade (cos when it gives only a length), else the run's own.
    Seam wantedSeam() const {
        const model::CompCrossfade own = model::compCrossfade(s_, run_);
        return {samples(edit_.crossfade.value_or(own.seconds) / 2.0),
                edit_.shape ? *edit_.shape : (edit_.crossfade ? model::FadeShape::Cos : own.shape)};
    }

    // A seam moved on its own (one old seam touched, one new one, between the same
    // two takes) keeps its own length, its longer fade's, and shape, as a seam drag does.
    void keepMovedSeam() {
        std::vector<std::size_t> touched, made;
        for (std::size_t k = 0; k + 1 < run_.size(); ++k)
            if (before_[k].index != before_[k + 1].index && !kept_.contains(run_[k].coreEnd))
                touched.push_back(k);
        for (std::size_t k = 0; k + 1 < cores_.size(); ++k)
            if (cores_[k].index != cores_[k + 1].index && !isKept(k)) made.push_back(k);
        if (touched.size() != 1 || made.size() != 1) return;
        const std::size_t from = touched[0], to = made[0];
        if (before_[from].index != cores_[to].index ||
            before_[from + 1].index != cores_[to + 1].index)
            return;
        const model::Fade& fade =
            longerFade(*s_.items.find(run_[from].item), *s_.items.find(run_[from + 1].item));
        seams_[to] = {samples(fade.length / 2.0), fade.shape == model::FadeShape::Linear
                                                      ? model::FadeShape::Linear
                                                      : model::FadeShape::Cos};
    }

    // What a kept seam takes of a piece's core: the other piece's audio running in,
    // and this piece's own fade reaching in, as long as the user set it. A rebuilt
    // fade must not run into it.
    std::int64_t keptReachIntoStart(const model::Session& placed, std::size_t i) const {
        if (i == 0 || !isKept(i - 1)) return 0;
        const model::Item& item = *placed.items.find(cores_[i].item);
        const std::int64_t own = std::max<std::int64_t>(0, cores_[i].lo - startOf(placed, i));
        const std::int64_t theirs = std::max<std::int64_t>(0, endOf(placed, i - 1) - cores_[i].lo);
        return std::max(theirs, samples(item.fadeIn.length) - own);
    }
    std::int64_t keptReachIntoEnd(const model::Session& placed, std::size_t i) const {
        if (i + 1 >= cores_.size() || !isKept(i)) return 0;
        const model::Item& item = *placed.items.find(cores_[i].item);
        const std::int64_t own = std::max<std::int64_t>(0, endOf(placed, i) - cores_[i].hi);
        const std::int64_t theirs =
            std::max<std::int64_t>(0, cores_[i].hi - startOf(placed, i + 1));
        return std::max(theirs, samples(item.fadeOut.length) - own);
    }
    std::int64_t startOf(const model::Session& s, std::size_t i) const {
        return time::samplesAt(model::itemSpan(s, *s.items.find(cores_[i].item)).startSec, rate_);
    }
    std::int64_t endOf(const model::Session& s, std::size_t i) const {
        return time::samplesAt(model::itemSpan(s, *s.items.find(cores_[i].item)).endSec, rate_);
    }

    // Each piece with its take, extended by whole samples over the seams that are
    // rebuilt, the audio taken back or forward with it.
    void fadeSeams() {
        const auto fade = [&](const Seam& seam) {
            model::Fade f;
            if (seam.half > 0) {
                f.length = static_cast<double>(2 * seam.half) / rate_;
                f.shape = seam.shape;
            }
            return f;
        };
        for (std::size_t i = 0; i < cores_.size(); ++i) {
            const Core& core = cores_[i];
            model::Item item = *txn_.get<model::Item>(core.item);
            item.activeTake = item.takes[core.index];
            if (i > 0 && !isKept(i - 1)) {
                const Seam& seam = seams_[i - 1];
                if (extends_) moveStart(item, static_cast<double>(core.lo - seam.half) / rate_);
                item.fadeIn = fade(seam);
            }
            if (i + 1 < cores_.size() && !isKept(i)) {
                const Seam& seam = seams_[i];
                if (extends_)
                    model::setItemEndSeconds(s_, item,
                                             static_cast<double>(core.hi + seam.half) / rate_);
                item.fadeOut = fade(seam);
            }
            txn_.put(core.item, std::move(item));
        }
    }

    // A value that is where it was, to a nanosecond, stays as stored: a second call
    // with the same arguments gives the same bytes.
    void keepStoredValues() {
        const auto keep = [](double& value, double old) {
            if (std::fabs(value - old) <= 1e-9) value = old;
        };
        for (const CompPiece& piece : run_) {
            if (!txn_.exists<model::Item>(piece.item)) continue;  // joined to another
            const model::Item& was = *s_.items.find(piece.item);
            model::Item now = *txn_.get<model::Item>(piece.item);
            keep(now.position, was.position);
            keep(now.length, was.length);
            keep(now.fadeIn.length, was.fadeIn.length);
            keep(now.fadeOut.length, was.fadeOut.length);
            txn_.put(piece.item, std::move(now));
            for (Id id : was.takes) {
                model::Take take = *txn_.get<model::Take>(id);
                const model::Take& old = *s_.takes.find(id);
                keep(take.startOffset, old.startOffset);
                for (std::size_t i = 0; i < take.stretchMarkers.size(); ++i)
                    keep(take.stretchMarkers[i].itemPos, old.stretchMarkers[i].itemPos);
                txn_.put(id, std::move(take));
            }
        }
    }

    Context& ctx_;
    EngineApp& app_;
    model::EditTxn& txn_;
    const std::vector<CompPiece>& run_;
    const CompEdit& edit_;
    const std::string& who_;
    const model::Session s_;
    const double rate_;
    const bool warpsStand_;               // warped takes are neither joined nor extended
    std::vector<Core> before_;            // the run's pieces as they are now
    std::vector<Core> cores_;             // the pieces it becomes
    std::vector<std::vector<Id>> joins_;  // each core's pieces, the first staying
    std::set<std::int64_t> breaks_;       // where a piece is cut
    std::set<std::int64_t> kept_;         // the seams that stay as they are
    std::vector<Seam> seams_;             // after each core but the last
    bool extends_ = true;                 // the takes can run past a seam
};

}  // namespace

Result<std::vector<CompPiece>> comp(Context& ctx, const model::Session& before,
                                    const std::vector<CompPiece>& run, const CompEdit& edit,
                                    const std::string& who) {
    return RunComper(ctx, before, run, edit, who).run();
}

}  // namespace supple::engine
