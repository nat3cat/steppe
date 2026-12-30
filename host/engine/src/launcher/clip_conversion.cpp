// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/clip_conversion.h"

#include <algorithm>
#include <cmath>

#include "commands/command_validation.h"
#include "launcher/clip_context.h"
#include "launcher/clip_controls.h"
#include "launcher/clip_launch.h"
#include "launcher/laid_fades.h"
#include "playrate/playrate_dsp.h"
#include "project/spliced_takes.h"
#include "supple/engine/media_cache.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/model/context.h"
#include "supple/model/env_curve.h"
#include "supple/model/env_shape.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"
#include "supple/model/source_mapping.h"
#include "supple/model/take_copy.h"
#include "supple/time/timeline.h"

namespace supple::engine {
using model::Id;

double firstBarBeats(const model::Session& s) {
    const auto meter = s.timeMap->meterAt(1);
    return meter.numerator * 4.0 / meter.denominator;
}

namespace {
// Whether `take` begins with the audio, so that what follows its end is its beginning.
bool beginsWithSource(const model::Take& take) {
    return model::activeWarp(take) ? std::abs(model::audioSourceAt(take, 0)) < 1e-9
                                   : take.startOffset == 0;
}

// Whether a period of a MIDI clip ends no note, and lets go of no pedal, that an item which loops
// the content plays on: the clip cuts what its period's end or start lies in, and begins the next
// period anew.
bool periodsMeetCleanly(const model::Session& s, const model::Clip& clip, const model::Take& take) {
    const model::MidiSource* m =
        take.source && take.source->kind == model::Kind::Midi ? s.midi.find(*take.source) : nullptr;
    if (!m || m->sequence.ppq <= 0) return true;
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0, 0};
    const auto beat = [&](std::int64_t tick) {
        return mapping.itemBeat(static_cast<double>(tick) / m->sequence.ppq);
    };
    // What the item lets go of at the end of each of its passes, too.
    const auto ofPass = detail::loopEnds(m->sequence).ofPass;
    for (const detail::ClipControl& c : detail::clipControls(s, clip, take, m->sequence)) {
        const bool alike = c.moves == detail::Moves::End &&
                           std::ranges::any_of(ofPass, [&](const midi::Control& of) {
                               return detail::sameController(of, c.control);
                           });
        if (!alike && !c.firstPeriod &&
            (c.moves == detail::Moves::End || c.moves == detail::Moves::Held))
            return false;
    }
    return std::all_of(m->sequence.notes.begin(), m->sequence.notes.end(),
                       [&](const midi::Note& n) {
                           const double on = beat(n.start), off = beat(n.start + n.length);
                           bool whole = true;
                           window.eachNote(on, off, [&](int, double start, double end, double) {
                               whole &= std::abs(end - start - (off - on)) < 1e-9;
                           });
                           return whole;
                       });
}
}  // namespace

bool clipLaysAsOneItem(const model::Session& s, const model::Clip& clip, const model::Take& take,
                       double rate) {
    const double P = clip.length;
    // Of half a frame, the audio may be given one and the period none.
    const std::int64_t pass = detail::SplicedTakes::passOf(s, take, rate);
    if (pass > 0 && time::samplesAt(P, rate) % pass != 0) return false;
    const double content = model::contentLength(s, take);
    // A clip's fades shape every pass, and an item's only its outer edges.
    const bool fades = clip.fadeIn.length > 0 || clip.fadeOut.length > 0;
    return clip.mode != model::ClipMode::Once && beginsWithSource(take) && !fades &&
           std::abs(P - content) <= 1e-9 * std::max(1.0, P) &&
           (!clip.loop.on || model::clipWindow(s, clip, take).begins) &&
           periodsMeetCleanly(s, clip, take);
}

std::int64_t playsOutBefore(const model::Session& s, const model::Clip& clip,
                            const model::Take& take, double rate) {
    const std::int64_t fade =
        std::max<std::int64_t>(1, time::samplesAt(detail::kLaunchFadeSeconds, rate));
    const auto fades = [&](const model::Fade& f) { return time::samplesAt(f.length, rate) > 0; };
    if (fades(clip.fadeOut)) return 0;  // which ends it
    if (clip.mode == model::ClipMode::Once) return fade;
    // One laid as one item goes on by itself, and so does what is stretched for the clip.
    if (clipLaysAsOneItem(s, clip, take, rate) || model::activeWarp(take) ||
        (variantOf(take).stretch() && !detail::SplicedTakes::loops(s, clip, rate)))
        return 0;
    const auto hears = detail::SplicedTakes::hearsNextPeriod(s, clip, rate);
    const bool rated = s.project->playrate.rate != 1 || model::activePlayrateEnvelope(s);
    if (!hears &&
        (!rated || (!fades(clip.fadeIn) && detail::SplicedTakes::goesOnByItsLoop(s, clip, rate))))
        return 0;
    // (One that would have faded out just on the end goes on as well: an item of it would hear its
    // loop there.)
    return fade + std::max<std::int64_t>(1, hears.value_or(0)) + (rated ? detail::kTapeReach : 0);
}

namespace {
// What the curve of a clip plays from one place to another. Between two points it moves evenly in
// the clip's own unit.
std::vector<model::EnvPoint> pieceOf(const std::vector<model::EnvPoint>& points,
                                     const time::TimeMap& map, const model::EvenScale& scale,
                                     double from, double to) {
    return model::EnvCurve(points, map, model::Timebase::Time, scale).piece(from, to);
}

// Points from `from` on, as model::startAtZero makes them, but a segment that it cuts keeps its
// course.
void cutFrom(std::vector<model::EnvPoint>& points, const time::TimeMap& map,
             model::Timebase timebase, const model::EvenScale& scale, double from) {
    const auto after =
        std::ranges::find_if(points, [&](const model::EnvPoint& p) { return p.pos > from; });
    if (after == points.begin()) return;
    std::vector<model::EnvPoint> out;
    if (after == points.end()) {
        out = {points.back()};
        out.front().pos = from;
    } else {
        out = model::EnvCurve(points, map, timebase, scale).piece(from, after->pos);
        out.pop_back();
        out.insert(out.end(), after, points.end());
    }
    points = std::move(out);
}

model::EvenScale scaleFor(const model::ScaleOf& scaleOf, const model::EnvTarget& target) {
    return scaleOf ? scaleOf(target) : model::EvenScale{};
}

// The points of the passes up to `reach`, in clip time from the first one's start. A span that ends
// on a boundary takes the next pass's start too: its FX hears what follows within its latency, as
// the clip did.
void repeatPasses(std::vector<model::EnvPoint>& points, const time::TimeMap& map,
                  const model::EvenScale& scale, double period, double reach) {
    const double tolerance = 1e-9 * std::max(1.0, period);
    if (period <= 0 || points.empty() || reach < period - tolerance) return;
    cutFrom(points, map, model::Timebase::Time, scale, 0);
    // Before the first point there is its value, which only a later pass has to go back to.
    const bool waits = points.front().pos > 0;
    const std::vector<model::EnvPoint> whole = pieceOf(points, map, scale, 0, period);
    if (waits) points.insert(points.begin(), {0, points.front().value});
    std::vector<model::EnvPoint> out;
    for (int k = 0; k * period <= reach + tolerance; ++k) {
        const bool last = (k + 1) * period > reach + tolerance;
        for (model::EnvPoint p : last ? points : whole) {
            p.pos += k * period;
            out.push_back(p);
        }
    }
    if (waits) out.erase(out.begin());
    points = std::move(out);
}
}  // namespace

FxEnvelopeMap fxEnvelopesToClip(const model::Session& s, const model::ScaleOf& scaleOf,
                                model::ClipKind kind, double startBeat, double startSec) {
    const auto map = s.timeMap;
    return [map, scaleOf, kind, startBeat, startSec](const model::EnvTarget& target,
                                                     model::Envelope& env) {
        const bool time = env.timebase == model::Timebase::Time;
        cutFrom(env.points, *map, env.timebase, scaleFor(scaleOf, target),
                time ? startSec : startBeat);
        for (auto& p : env.points)
            p.pos = kind == model::ClipKind::Midi
                        ? (time ? map->beatAt(p.pos) : p.pos) - startBeat
                        : (time ? p.pos : map->secondsAt(p.pos)) - startSec;
        env.timebase =
            kind == model::ClipKind::Midi ? model::Timebase::Beats : model::Timebase::Time;
        model::startAtZero(env.points);  // (what was rounded)
    };
}

FxEnvelopeMap fxEnvelopesFromClip(const model::Session& s, const model::ScaleOf& scaleOf,
                                  model::ClipKind kind, double pos, double phase, double period,
                                  double length) {
    const auto map = s.timeMap;
    const double startSec = map->secondsAt(pos);
    return [map, scaleOf, kind, pos, phase, period, length, startSec](
               const model::EnvTarget& target, model::Envelope& env) {
        const model::EvenScale scale = scaleFor(scaleOf, target);
        repeatPasses(env.points, *map, scale, period, phase + length);
        // Nothing is before the song's start.
        const double begins = phase - (kind == model::ClipKind::Midi ? pos : startSec);
        cutFrom(env.points, *map, model::Timebase::Time, scale, begins);
        for (auto& p : env.points)
            p.pos = kind == model::ClipKind::Midi ? pos + p.pos - phase
                                                  : map->beatAt(startSec + p.pos - phase);
        env.timebase = model::Timebase::Beats;
        model::startAtZero(env.points);
    };
}

FxEnvelopeMap takeEnvelopesFromClip(const model::Session& s, model::ClipKind kind, double pos,
                                    double phase, double period, double length) {
    const auto map = s.timeMap;
    const double startSec = map->secondsAt(pos);
    return [map, kind, pos, phase, period, length, startSec](const model::EnvTarget&,
                                                             model::Envelope& env) {
        repeatPasses(env.points, *map, {}, period, phase + length);
        for (auto& p : env.points) p.pos -= phase;
        // Before the tempo map bends the unit.
        cutFrom(env.points, *map, model::Timebase::Time, {}, 0);
        if (kind == model::ClipKind::Audio)
            for (auto& p : env.points) p.pos = map->beatAt(startSec + p.pos) - pos;
    };
}

void convertTakeFxEnvelopes(model::EditTxn& t, const model::Session& s, Id take,
                            const FxEnvelopeMap& map) {
    const model::Take* tk = s.takes.find(take);
    if (!tk) return;
    for (const auto& e : s.envelopes)
        if (std::find(tk->chain.begin(), tk->chain.end(), e.value->target.object) !=
            tk->chain.end())
            t.modify<model::Envelope>(e.id,
                                      [&](model::Envelope& env) { map(e.value->target, env); });
}

Result<std::vector<Id>> copyTakesFor(model::EditTxn& t, const model::Session& s,
                                     const std::vector<Id>& takes, bool pooled,
                                     const std::function<double(double)>& envelopePos,
                                     const std::string& path, const FxEnvelopeMap& fxEnvelope,
                                     const FxEnvelopeMap& takeEnvelope) {
    std::vector<Id> out;
    for (Id old : takes) {
        const model::Take* tk = s.takes.find(old);
        if (!tk)
            return Error("item.take", old.str() + " is missing", path,
                         "use a current take id from take.list");
        if (envelopePos || fxEnvelope || takeEnvelope) {
            // Envelopes measured from their owner's start, whose automation items
            // cannot be mapped.
            for (const auto& e : s.envelopes)
                if (((envelopePos || takeEnvelope) && e.value->target.object == old) ||
                    (fxEnvelope && std::find(tk->chain.begin(), tk->chain.end(),
                                             e.value->target.object) != tk->chain.end()))
                    for (const auto& ai : s.autoItems)
                        if (ai.value->envelope == e.id)
                            return Error("clip.unsupported",
                                         e.id.str() + " on " + old.str() +
                                             " has automation items, which do not convert "
                                             "between beats and seconds",
                                         path,
                                         "remove its automation items (autoitem.remove) first");
        }
        model::Take copy = *tk;
        if (pooled && copy.source && copy.source->kind == model::Kind::Midi) {
            if (const model::MidiSource* m = t.get<model::MidiSource>(*copy.source);
                m && !m->pooled)
                t.modify<model::MidiSource>(*copy.source,
                                            [](model::MidiSource& src) { src.pooled = true; });
        } else {
            unpoolCopiedSource(copy, s, t);
        }
        auto fresh = copyTake(s, t, old, std::move(copy), 0,
                              [&](const model::EnvTarget& target, model::Envelope& env) {
                                  if (target.object != old) {
                                      if (fxEnvelope) fxEnvelope(target, env);
                                  } else if (takeEnvelope) {
                                      takeEnvelope(target, env);
                                  } else if (envelopePos) {
                                      for (auto& p : env.points) p.pos = envelopePos(p.pos);
                                  }
                              });
        if (!fresh) return std::move(fresh).error();
        out.push_back(*fresh);
    }
    return out;
}

Result<ClipItem> itemFromClip(const model::Session& s, const model::Clip& clip,
                              const model::Take& take, Id track, double pos,
                              const std::string& path, const model::ScaleOf& scaleOf) {
    ClipItem out;
    model::Item& item = out.item;
    item.track = track;
    item.gainDb = clip.gainDb;
    item.mute = clip.mute;
    item.color = clip.color;
    // One period from its start: the clip's fades at its edges.
    item.fadeIn = clip.fadeIn;
    item.fadeOut = clip.fadeOut;
    item.loop = model::clipWindow(s, clip, take).begins.has_value();
    const auto map = s.timeMap;
    const double startSec = map->secondsAt(pos);
    if (clip.kind == model::ClipKind::Audio) {
        SUPPLE_TRY(model::checkedBeat(s, map->beatAt(startSec + clip.length), path));
        // The seconds land exactly; the envelope points convert at the tempo
        // where the item lands.
        model::placeItemSeconds(s, item, startSec, startSec + clip.length);
        out.envelopePos = [map, startSec, pos](double secs) {
            return map->beatAt(startSec + secs) - pos;
        };
    } else {
        SUPPLE_TRY(model::checkedBeat(s, pos + clip.length, path));
        model::placeItem(s, item, pos, clip.length);  // in the track's timebase
    }
    out.fxEnvelope = fxEnvelopesFromClip(s, scaleOf, clip.kind, pos);
    return out;
}

std::vector<ClipPass> clipPasses(const model::ClipWindow& w) {
    if (!w.looping || w.begins) return {{0, w.period, 0}};
    std::vector<ClipPass> out;
    const double tolerance = 1e-9 * std::max(1.0, w.period);
    for (int k = 0; k <= kMaxLaidPasses && k * w.length < w.period - tolerance; ++k) {
        const double at = k * w.length, rest = w.period - at;
        out.push_back({at, rest < w.length + tolerance ? rest : w.length, w.from});
    }
    return out;
}

std::optional<std::vector<std::string>> furtherItems(const std::vector<ItemOfClip>& laid) {
    if (laid.size() < 2) return {};
    std::vector<std::string> out;
    for (const ItemOfClip& item : laid) out.push_back(item.item.str());
    return out;
}

schema::Schema<std::vector<std::string>> furtherItemsSchema() {
    return schema::arrayOf(schema::string())
        .doc(
            "From a clip whose loop repeats a part of the content more than once: all the "
            "items it made, in order.");
}

void playFrom(model::Take& take, double from) {
    if (from == 0) return;
    if (take.source && take.source->kind == model::Kind::Media)
        model::rebaseAudioTake(take, from);
    else
        take.startOffset += from * (take.playrate > 0 ? take.playrate : 1.0);
}

Error tooManyPasses(const std::string& name, const std::string& path) {
    return Error("clip.passes",
                 name + " repeats its loop more than " + std::to_string(kMaxLaidPasses) +
                     " times there, each time as an item of its own",
                 path, "give a shorter span, or a longer loop (clip.set)");
}

void convertTakeEnvelopes(model::EditTxn& t, const model::Session& s, Id take,
                          const std::function<double(double)>& pos) {
    for (const auto& e : s.envelopes)
        if (e.value->target.object == take)
            t.modify<model::Envelope>(e.id, [&](model::Envelope& env) {
                for (auto& p : env.points) p.pos = pos(p.pos);
            });
}

Result<model::Clip> clipFromItem(model::EditTxn& t, const model::Session& s, Id itemId, bool pooled,
                                 const std::string& path, const model::ScaleOf& scaleOf,
                                 bool* truncated) {
    const model::Item& it = *s.items.find(itemId);
    model::Clip clip;
    std::optional<model::ClipKind> kind;
    for (Id tk : it.takes) {
        const model::Take* take = s.takes.find(tk);
        const auto k = take ? model::clipKindOf(*take) : std::nullopt;
        if (k && kind && *k != *kind)
            return Error("clip.mixed", itemId.str() + " holds MIDI and audio takes", path,
                         "a clip holds one kind: remove the other takes from the item, or "
                         "copy them into clips of their own");
        if (k) kind = k;
    }
    clip.kind = kind.value_or(model::ClipKind::Midi);
    const auto span = model::itemSpan(s, it);
    std::function<double(double)> envelopePos;
    if (clip.kind == model::ClipKind::Midi) {
        clip.length = model::itemLengthBeats(s, it);
    } else {
        clip.length = span.endSec - span.startSec;
        const auto map = s.timeMap;
        envelopePos = [map, span](double beats) {
            return map->secondsAt(span.startBeat + beats) - span.startSec;
        };
    }
    auto copied =
        copyTakesFor(t, s, it.takes, pooled, envelopePos, path,
                     fxEnvelopesToClip(s, scaleOf, clip.kind, span.startBeat, span.startSec));
    if (!copied) return std::move(copied).error();
    clip.takes = *copied;
    // A clip's takes hold none of the four context members: the clip's context and follow are the
    // clip's (ADR-0098, following is playback). An item whose active take follows gives the clip
    // that take's context over the span copied, re-based and in clip beats, and its follow; the
    // key and the chord in force at the span's start are carried in at 0, so the clip has a key.
    for (const Id tk : clip.takes)
        t.modify<model::Take>(
            tk, [](model::Take& k) { model::fitTakeContext(k, model::TakeHome::Clip); });
    if (clip.kind == model::ClipKind::Midi && it.activeTake)
        if (const model::Take* active = s.takes.find(*it.activeTake);
            active && active->follow != model::ClipFollow::None) {
            const double rate = active->playrate > 0 ? active->playrate : 1.0;
            const double u0 = active->contextPhase + active->startOffset;
            bool cut = false;
            clip.context = model::contextOver(*active, u0, u0 + clip.length * rate, &cut);
            if (truncated) *truncated = cut;
            for (model::ContextPoint& p : clip.context) p.beat /= rate;
            clip.follow = active->follow;
        }
    for (std::size_t k = 0; k < it.takes.size(); ++k)
        if (it.activeTake == it.takes[k]) clip.activeTake = clip.takes[k];
    if (!clip.activeTake && !clip.takes.empty()) clip.activeTake = clip.takes.front();
    if (it.loop && it.activeTake)
        if (const model::Take* active = s.takes.find(*it.activeTake))
            if (const double content = model::contentLength(s, *active); content > 0)
                clip.loop = {true, 0.0, content};
    clip.mute = it.mute;
    clip.gainDb = it.gainDb;
    clip.color = it.color;
    // An audio item's fades become the clip's, shaping each pass;
    // a MIDI item's play nothing, and a MIDI clip holds none.
    if (clip.kind == model::ClipKind::Audio) {
        clip.fadeIn = it.fadeIn;
        clip.fadeOut = it.fadeOut;
    }
    // An item's name is its active take's.
    if (it.activeTake)
        if (const model::Take* active = s.takes.find(*it.activeTake)) clip.name = active->name;
    return clip;
}

void nameItemFromClip(model::EditTxn& t, const model::Clip& clip, const model::Item& item) {
    if (clip.name.empty() || !item.activeTake) return;
    t.modify<model::Take>(*item.activeTake, [&](model::Take& k) { k.name = clip.name; });
}

namespace {

// Whether one looped item plays `clip` period after period: it has no fade, its
// period is its content, or whole repeats of it when its loop is on, and it cuts no note.
bool repeatsAsOneItem(const model::Session& s, const model::Clip& clip, const model::Take& take) {
    if (clip.fadeIn.length > 0 || clip.fadeOut.length > 0) return false;
    if (clip.loop.on && !model::clipWindow(s, clip, take).begins) return false;
    const double content = model::contentLength(s, take);
    const double times = content > 0 ? clip.length / content : 0;
    const bool whole = clip.loop.on
                           ? times >= 1 - 1e-9 && std::abs(times - std::round(times)) < 1e-9
                           : beginsWithSource(take) && std::abs(times - 1) < 1e-9;
    return whole && periodsMeetCleanly(s, clip, take);
}

// Lays periods of `clip`, or parts of them, on `track`: a span that begins at `startBeat`.
class PeriodLayer {
  public:
    // `span`: how long the whole is. With `moved` only this take of the clip, which goes into the
    // first item itself; the others get copies.
    PeriodLayer(model::EditTxn& t, const model::Session& s, Id clipId, const model::Take& active,
                Id track, double startBeat, double span, bool pooled, std::optional<Id> moved,
                const std::string& path, const model::ScaleOf& scaleOf)
        : t_(t),
          s_(s),
          clipId_(clipId),
          clip_(*s.clips.find(clipId)),
          active_(active),
          track_(track),
          startBeat_(startBeat),
          startSec_(s.timeMap->secondsAt(startBeat)),
          tolerance_(1e-9 * std::max(1.0, span)),
          pooled_(pooled),
          moved_(moved),
          path_(path),
          scaleOf_(scaleOf),
          passes_(clipPasses(model::clipWindow(s, clip_, active))) {}

    // `length` of one period from `offset` into the span, in the clip's unit: an item for each pass
    // of its loop that repeats a part of its content, and else one.
    Status period(double offset, double length) {
        for (const ClipPass& pass : passes_) {
            if (pass.at >= length - tolerance_) break;
            if (laid_.size() >= static_cast<std::size_t>(kMaxLaidPasses))
                return tooManyPasses(name(), path_);
            SUPPLE_TRY(lay(offset + pass.at, std::min(pass.length, length - pass.at), pass));
        }
        return {};
    }
    // Several periods as one item that loops.
    Status looped(double length) { return lay(0, length, passes_.front()); }

    std::string name() const { return "a clip of " + s_.tracks.find(clip_.track)->name; }
    std::vector<ItemOfClip> take() { return std::move(laid_); }

  private:
    Status lay(double offset, double length, const ClipPass& pass) {
        const auto& map = s_.timeMap;
        const bool audio = clip_.kind == model::ClipKind::Audio;
        const double beat = audio ? map->beatAt(startSec_ + offset) : startBeat_ + offset;
        auto shaped = itemFromClip(s_, clip_, active_, track_, beat, path_, scaleOf_);
        if (!shaped) return std::move(shaped).error();
        model::Item item = std::move(shaped->item);
        const bool loops = length > clip_.length + tolerance_;
        item.loop |= loops;
        if (std::abs(length - clip_.length) > tolerance_) {
            // Cut short by the span before its fade-out: it ends at the cut.
            if (!loops) item.fadeOut = {};
            if (audio) {
                const double from = startSec_ + offset;
                SUPPLE_TRY(model::checkedBeat(s_, map->beatAt(from + length), path_));
                model::placeItemSeconds(s_, item, from, from + length);
            } else {
                SUPPLE_TRY(model::checkedBeat(s_, beat + length, path_));
                model::placeItem(s_, item, beat, length);
            }
        }
        const bool moves = moved_ && laid_.empty();
        const std::vector<Id> takes = moved_ ? std::vector<Id>{*moved_} : clip_.takes;
        if (moves) {
            if (shaped->envelopePos) convertTakeEnvelopes(t_, s_, *moved_, shaped->envelopePos);
            convertTakeFxEnvelopes(t_, s_, *moved_, shaped->fxEnvelope);
            item.takes = takes;
        } else {
            // Over more than one period, or inside of one, the take's envelopes are where the clip
            // has them, as its FX's are.
            const bool part = loops || pass.at > 0;
            auto copied = copyTakesFor(
                t_, s_, takes, pooled_, shaped->envelopePos, path_,
                fxEnvelopesFromClip(s_, scaleOf_, clip_.kind, beat, pass.at, clip_.length, length),
                part ? takeEnvelopesFromClip(s_, clip_.kind, beat, pass.at, clip_.length, length)
                     : FxEnvelopeMap{});
            if (!copied) return std::move(copied).error();
            item.takes = std::move(*copied);
        }
        for (const Id take : item.takes)
            t_.modify<model::Take>(take, [&](model::Take& k) { playFrom(k, pass.from); });
        for (std::size_t k = 0; k < takes.size(); ++k)
            if (moved_ || clip_.activeTake == takes[k]) item.activeTake = item.takes[k];
        if (!moved_) nameItemFromClip(t_, clip_, item);
        const Id id = t_.create(std::move(item), clipId_);
        laid_.push_back({id, pass.at});
        return audio && passes_.size() > 1 ? fade(id, offset - pass.at, pass.at + length)
                                           : Status{};
    }

    // The fades of the period from `offset` go over all of its passes; `end`: of the item `id`, in
    // the period.
    Status fade(Id id, double offset, double end) {
        const double rate = s_.project->sampleRate, from = (startSec_ + offset) * rate;
        const double out = clip_.length - clip_.fadeOut.length;
        std::vector<LaidFade> fades;
        if (clip_.fadeIn.length > 0)
            fades.push_back({from, from + clip_.fadeIn.length * rate, clip_.fadeIn, false});
        if (clip_.fadeOut.length > 0 && end > out + tolerance_)
            fades.push_back({from + out * rate, from + clip_.length * rate, clip_.fadeOut, true});
        if (layFades(t_, id, fades, rate)) return {};
        return Error("clip.unsupported",
                     name() +
                         " fades over more than one pass of its loop, and the volume envelope "
                         "of its take is turned off",
                     path_, "turn the envelope on or remove it, or set the clip's fades to 0");
    }

    model::EditTxn& t_;
    const model::Session& s_;
    const Id clipId_;
    const model::Clip& clip_;
    const model::Take& active_;
    const Id track_;
    const double startBeat_, startSec_, tolerance_;
    const bool pooled_;
    const std::optional<Id> moved_;
    const std::string& path_;
    const model::ScaleOf& scaleOf_;
    const std::vector<ClipPass> passes_;
    std::vector<ItemOfClip> laid_;
};

}  // namespace

Result<std::vector<ItemOfClip>> moveTakeToTimeline(model::EditTxn& t, const model::Session& s,
                                                   Id clipId, Id take, Id track, double startBeat,
                                                   const std::string& path,
                                                   const model::ScaleOf& scaleOf) {
    const double length = s.clips.find(clipId)->length;
    PeriodLayer layer(t, s, clipId, *s.takes.find(take), track, startBeat, length, false, take,
                      path, scaleOf);
    SUPPLE_TRY(layer.period(0, length));
    return layer.take();
}

Result<std::vector<ItemOfClip>> layClipOnTimeline(model::EditTxn& t, const model::Session& s,
                                                  Id clipId, Id track, double startBeat,
                                                  double endBeat, bool pooled,
                                                  const std::string& path,
                                                  const model::ScaleOf& scaleOf) {
    const model::Clip& clip = *s.clips.find(clipId);
    const std::string name = "a clip of " + s.tracks.find(clip.track)->name;
    if (clip.takes.empty() || !clip.activeTake)
        return Error("item.source", name + " has no take to lay on the timeline", path,
                     "give the clip a take first (take.add), or remove it");
    SUPPLE_TRY(checkItemTrack(s, track, clip.takes, path));
    const model::Take* active = s.takes.find(*clip.activeTake);
    if (!active)
        return Error("item.take", clip.activeTake->str() + " is missing", path,
                     "use a current take id from take.list");
    const auto map = s.timeMap;
    const bool audio = clip.kind == model::ClipKind::Audio;
    const double span =
        audio ? map->secondsAt(endBeat) - map->secondsAt(startBeat) : endBeat - startBeat;
    const double tolerance = 1e-9 * std::max(1.0, span);
    // A pass the span's end cuts inside its fade-out plays that fade-out to the
    // pass's end, past the span's end, as launch.commit lays a clip still playing
    // at a capture's end; cut before its fade-out it ends at the cut, keeping its
    // fade-in. Never a hard cut through a fade.
    const auto played = [&](double length) {
        const bool playsOut = audio && length < clip.length - tolerance &&
                              clip.fadeOut.length > 0 &&
                              length > clip.length - clip.fadeOut.length + tolerance;
        return playsOut ? clip.length : length;
    };

    PeriodLayer layer(t, s, clipId, *active, track, startBeat, span, pooled, {}, path, scaleOf);
    if (clip.mode != model::ClipMode::Loop || clip.length >= span - tolerance) {
        SUPPLE_TRY(layer.period(0, played(std::min(clip.length, span))));
        return layer.take();
    }
    if (repeatsAsOneItem(s, clip, *active)) {
        SUPPLE_TRY(layer.looped(span));
        return layer.take();
    }
    if (span / clip.length > kMaxLaidPasses)
        return Error("scene.bars",
                     name + " repeats more than " + std::to_string(kMaxLaidPasses) +
                         " times in these bars, each time as an item of its own",
                     path, "give fewer bars, or a longer clip");
    for (std::int64_t k = 0; double(k) * clip.length < span - tolerance; ++k) {
        const double offset = double(k) * clip.length;
        SUPPLE_TRY(layer.period(offset, played(std::min(clip.length, span - offset))));
    }
    return layer.take();
}

}  // namespace supple::engine
