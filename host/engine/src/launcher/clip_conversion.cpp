// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/clip_conversion.h"

#include <algorithm>
#include <cmath>

#include "commands/command_validation.h"
#include "launcher/clip_checks.h"
#include "launcher/clip_context.h"
#include "supple/model/audio_warp.h"
#include "supple/model/context.h"
#include "supple/model/env_shape.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"
#include "supple/time/timeline.h"

namespace supple::engine {
using model::Id;

double firstBarBeats(const model::Session& s) {
    const auto meter = s.timeMap->meterAt(1);
    return meter.numerator * 4.0 / meter.denominator;
}

double contentLength(const model::Session& s, const model::Take& take) {
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    if (!take.source) return 0;
    if (take.source->kind == model::Kind::Midi) {
        const model::MidiSource* m = s.midi.find(*take.source);
        if (!m || m->sequence.ppq <= 0) return 0;
        return static_cast<double>(m->sequence.length) / m->sequence.ppq / rate;
    }
    const model::MediaSource* md = s.media.find(*take.source);
    if (!md || md->sampleRate <= 0) return 0;
    return static_cast<double>(md->frames) / md->sampleRate / rate;
}

bool clipLaysAsOneItem(const model::Session& s, const model::Clip& clip, const model::Take& take) {
    const double P = clip.length;
    const double content = contentLength(s, take);
    const bool wholeLoop = clip.loop.on && std::abs(clip.loop.start) <= 1e-9 * P &&
                           std::abs(clip.loop.length - content) <= 1e-9 * std::max(1.0, P);
    // A clip's fades shape every pass, and an item's only its outer edges.
    const bool fades = clip.fadeIn.length > 0 || clip.fadeOut.length > 0;
    return clip.mode != model::ClipMode::Once && take.startOffset == 0 && !fades &&
           std::abs(P - content) <= 1e-9 * std::max(1.0, P) && (!clip.loop.on || wholeLoop);
}

namespace {

// Points from 0 on: what lay before goes, its value at 0 kept as a point.
void fromZero(std::vector<model::EnvPoint>& pts) {
    std::stable_sort(
        pts.begin(), pts.end(),
        [](const model::EnvPoint& a, const model::EnvPoint& b) { return a.pos < b.pos; });
    const auto first =
        std::find_if(pts.begin(), pts.end(), [](const model::EnvPoint& p) { return p.pos >= 0; });
    if (first == pts.begin()) return;
    model::EnvPoint at0 = *(first - 1);
    if (first != pts.end() && first->pos > 0) {
        const model::EnvPoint& a = *(first - 1);
        const model::EnvPoint& b = *first;
        const double k = (0 - a.pos) / (b.pos - a.pos);
        at0.value = a.value + (b.value - a.value) * model::shapeCurve(a.shape, a.tension, k);
    }
    at0.pos = 0;
    const bool keep = first == pts.end() || first->pos > 0;
    pts.erase(pts.begin(), first);
    if (keep) pts.insert(pts.begin(), at0);
}

}  // namespace

FxEnvelopeMap fxEnvelopesToClip(const model::Session& s, model::ClipKind kind, double startBeat,
                                double startSec) {
    const auto map = s.timeMap;
    return [map, kind, startBeat, startSec](model::Envelope& env) {
        const bool time = env.timebase == model::Timebase::Time;
        for (auto& p : env.points)
            p.pos = kind == model::ClipKind::Midi
                        ? (time ? map->beatAt(p.pos) : p.pos) - startBeat
                        : (time ? p.pos : map->secondsAt(p.pos)) - startSec;
        env.timebase =
            kind == model::ClipKind::Midi ? model::Timebase::Beats : model::Timebase::Time;
        fromZero(env.points);
    };
}

FxEnvelopeMap fxEnvelopesFromClip(const model::Session& s, model::ClipKind kind, double pos,
                                  double phase, double period, double length) {
    const auto map = s.timeMap;
    const double startSec = map->secondsAt(pos);
    return [map, kind, pos, phase, period, length, startSec](model::Envelope& env) {
        // A span that ends on a boundary takes the next pass's start too:
        // its FX hears what follows within its latency, as the clip did.
        const double reach = phase + length;
        const double tolerance = 1e-9 * std::max(1.0, period);
        if (period > 0 && !env.points.empty() && reach >= period - tolerance) {
            // The passes the item spans, in clip time from the first pass's start.
            std::vector<model::EnvPoint> one = env.points;
            std::stable_sort(
                one.begin(), one.end(),
                [](const model::EnvPoint& a, const model::EnvPoint& b) { return a.pos < b.pos; });
            // The curve's value at the period, approached from before it.
            double atEnd = one.back().value;
            for (std::size_t k = 0; k + 1 < one.size(); ++k)
                if (one[k].pos < period && one[k + 1].pos >= period) {
                    const double t = (period - one[k].pos) / (one[k + 1].pos - one[k].pos);
                    atEnd = one[k].value + (one[k + 1].value - one[k].value) *
                                               model::shapeCurve(one[k].shape, one[k].tension, t);
                }
            std::vector<model::EnvPoint> out;
            for (int k = 0; k * period <= reach + tolerance; ++k) {
                const double base = k * period;
                const bool last = (k + 1) * period > reach + tolerance;
                if (k > 0 && one.front().pos > 0) {
                    model::EnvPoint first = one.front();
                    first.pos = base;
                    out.push_back(first);
                }
                for (const auto& p : one) {
                    if (!last && p.pos >= period) break;
                    model::EnvPoint q = p;
                    q.pos += base;
                    out.push_back(q);
                }
                if (!last) {
                    model::EnvPoint held{base + period, atEnd, model::PointShape::Linear, 0.0};
                    out.push_back(held);
                }
            }
            env.points = std::move(out);
        }
        for (auto& p : env.points)
            p.pos = kind == model::ClipKind::Midi ? pos + p.pos - phase
                                                  : map->beatAt(startSec + p.pos - phase);
        env.timebase = model::Timebase::Beats;
        fromZero(env.points);
    };
}

FxEnvelopeMap takeEnvelopesFromClip(const model::Session& s, model::ClipKind kind, double pos,
                                    double phase, double period, double length) {
    FxEnvelopeMap timeline = fxEnvelopesFromClip(s, kind, pos, phase, period, length);
    return [timeline, pos](model::Envelope& env) {
        const model::Timebase kept = env.timebase;
        timeline(env);  // timeline beats, pass after pass
        for (auto& p : env.points) p.pos -= pos;
        fromZero(env.points);  // from the item's start
        env.timebase = kept;
    };
}

void convertTakeFxEnvelopes(model::EditTxn& t, const model::Session& s, Id take,
                            const FxEnvelopeMap& map) {
    const model::Take* tk = s.takes.find(take);
    if (!tk) return;
    for (const auto& e : s.envelopes)
        if (std::find(tk->chain.begin(), tk->chain.end(), e.value->target.object) !=
            tk->chain.end())
            t.modify<model::Envelope>(e.id, [&](model::Envelope& env) { map(env); });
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
            if (const model::MidiSource* m = s.midi.find(*copy.source); m && !m->pooled)
                t.modify<model::MidiSource>(*copy.source,
                                            [](model::MidiSource& src) { src.pooled = true; });
        } else {
            unpoolCopiedSource(copy, s, t);
        }
        auto fresh = copyTake(s, t, old, std::move(copy));
        if (!fresh) return std::move(fresh).error();
        if (takeEnvelope) {
            const model::Session now = t.preview();
            for (const auto& e : now.envelopes)
                if (e.value->target.object == *fresh)
                    t.modify<model::Envelope>(e.id,
                                              [&](model::Envelope& env) { takeEnvelope(env); });
        } else if (envelopePos) {
            convertTakeEnvelopes(t, t.preview(), *fresh, envelopePos);
        }
        if (fxEnvelope) convertTakeFxEnvelopes(t, t.preview(), *fresh, fxEnvelope);
        out.push_back(*fresh);
    }
    return out;
}

Result<ClipItem> itemFromClip(const model::Session& s, const model::Clip& clip,
                              const model::Take& take, Id track, double pos,
                              const std::string& path) {
    ClipItem out;
    model::Item& item = out.item;
    item.track = track;
    item.gainDb = clip.gainDb;
    item.mute = clip.mute;
    item.color = clip.color;
    // One period from its start: the clip's fades at its edges.
    item.fadeIn = clip.fadeIn;
    item.fadeOut = clip.fadeOut;
    if (clip.loop.on) {
        const double content = contentLength(s, take);
        const double tolerance = 1e-9 * std::max(1.0, content);
        if (std::abs(clip.loop.start) > tolerance ||
            std::abs(clip.loop.length - content) > tolerance)
            return Error("clip.unsupported",
                         "the clip's loop window has no item equivalent: an item loops its whole "
                         "content",
                         path,
                         "set the clip's loop off, or to start 0 and length " +
                             json::formatDouble(content) + " (clip.set), first");
        item.loop = true;
    }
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
    out.fxEnvelope = fxEnvelopesFromClip(s, clip.kind, pos);
    return out;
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
                                 const std::string& path, bool* truncated) {
    const model::Item& it = *s.items.find(itemId);
    model::Clip clip;
    std::optional<model::ClipKind> kind;
    for (Id tk : it.takes) {
        SUPPLE_TRY(checkClipTakeUnwarped(s, tk, path));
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
    auto copied = copyTakesFor(t, s, it.takes, pooled, envelopePos, path,
                               fxEnvelopesToClip(s, clip.kind, span.startBeat, span.startSec));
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
            if (const double content = contentLength(s, *active); content > 0)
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

Result<std::vector<Id>> layClipOnTimeline(model::EditTxn& t, const model::Session& s,
                                          const model::Clip& clip, double startBeat, double endBeat,
                                          bool pooled, const std::string& path) {
    const std::string name = "a clip of " + s.tracks.find(clip.track)->name;
    if (clip.takes.empty() || !clip.activeTake)
        return Error("item.source", name + " has no take to lay on the timeline", path,
                     "give the clip a take first (take.add), or remove it");
    SUPPLE_TRY(checkItemTrack(s, clip.track, clip.takes, path));
    const model::Take* active = s.takes.find(*clip.activeTake);
    if (!active)
        return Error("item.take", clip.activeTake->str() + " is missing", path,
                     "use a current take id from take.list");
    auto shaped = itemFromClip(s, clip, *active, clip.track, startBeat, path);
    if (!shaped) return std::move(shaped).error();
    model::Item item = std::move(shaped->item);
    const auto map = s.timeMap;
    const double startSec = map->secondsAt(startBeat);
    const bool audio = clip.kind == model::ClipKind::Audio;
    const double span = audio ? map->secondsAt(endBeat) - startSec : endBeat - startBeat;
    const double tolerance = 1e-9 * std::max(1.0, span);
    // An audio clip with a fade that repeats within the span: one item per
    // pass, each faded as the pass is. A pass the span's end cuts inside its
    // fade-out plays that fade-out to the pass's end, past the span's end, as
    // launch.commit lays a clip still playing at a capture's end; cut before its
    // fade-out it ends at the cut, keeping its fade-in. Never a hard cut through
    // a fade.
    const bool fades = audio && (clip.fadeIn.length > 0 || clip.fadeOut.length > 0);
    const auto playsOut = [&](double secs) {
        return secs < clip.length - tolerance && clip.fadeOut.length > 0 &&
               secs > clip.length - clip.fadeOut.length + tolerance;
    };
    if (fades && clip.mode == model::ClipMode::Loop && clip.length < span - tolerance) {
        std::vector<Id> laid;
        for (std::int64_t k = 0; double(k) * clip.length < span - tolerance; ++k) {
            const double from = startSec + double(k) * clip.length;
            double secs = std::min(clip.length, span - double(k) * clip.length);
            if (playsOut(secs)) secs = clip.length;
            const double beat = map->beatAt(from);
            auto pass = itemFromClip(s, clip, *active, clip.track, beat, path);
            if (!pass) return std::move(pass).error();
            model::Item one = std::move(pass->item);
            if (secs < clip.length - tolerance) {
                SUPPLE_TRY(model::checkedBeat(s, map->beatAt(from + secs), path));
                model::placeItemSeconds(s, one, from, from + secs);
                one.fadeOut = {};
            }
            auto copied = copyTakesFor(t, s, clip.takes, pooled, pass->envelopePos, path,
                                       fxEnvelopesFromClip(s, clip.kind, beat, 0, clip.length,
                                                           std::min(secs, clip.length)));
            if (!copied) return std::move(copied).error();
            one.takes = *copied;
            for (std::size_t i = 0; i < clip.takes.size(); ++i)
                if (clip.activeTake == clip.takes[i]) one.activeTake = one.takes[i];
            nameItemFromClip(t, clip, one);
            laid.push_back(t.create(std::move(one)));
        }
        return laid;
    }
    // How long the item lasts, in the clip's unit (ADR-0097 "Scene <-> section").
    double length = clip.length;
    if (clip.mode == model::ClipMode::Once) {
        length = std::min(clip.length, span);
        if (audio && playsOut(length)) length = clip.length;
    } else if (clip.length >= span - tolerance) {
        length = audio && playsOut(span) ? clip.length : span;
    } else {
        // The clip repeats its period; one looping item reproduces that only when the
        // period is the content (loop off, length = content) or whole repeats of it (loop
        // on over the whole content).
        const double content = contentLength(s, *active);
        const double times = content > 0 ? clip.length / content : 0;
        const bool whole = times >= 1 - 1e-9 && std::abs(times - std::round(times)) < 1e-9;
        const bool repeats = item.loop ? whole : std::abs(times - 1) < 1e-9;
        if (!repeats)
            return Error("scene.insert.period",
                         "the clip of " + s.tracks.find(clip.track)->name + " repeats every " +
                             json::formatDouble(clip.length) + (audio ? " s" : " beats") +
                             " but its content is " + json::formatDouble(content) +
                             (audio ? " s" : " beats") +
                             ", which no single looping item "
                             "reproduces",
                         path,
                         "set the clip's length to its content (clip.set), or its loop on over "
                         "the whole content with a length of whole repeats, or ask for no more "
                         "bars than the clip is long");
        item.loop = true;
        length = span;
    }
    if (std::abs(length - clip.length) > tolerance) {
        // Cut short by the span before its fade-out: it ends at the cut.
        if (length < clip.length) item.fadeOut = {};
        if (audio) {
            SUPPLE_TRY(model::checkedBeat(s, map->beatAt(startSec + length), path));
            model::placeItemSeconds(s, item, startSec, startSec + length);
        } else {
            SUPPLE_TRY(model::checkedBeat(s, startBeat + length, path));
            model::placeItem(s, item, startBeat, length);
        }
    }
    // Over more than one period, the take's envelopes repeat as its FX's do.
    const bool passes = item.loop && length > clip.length + tolerance;
    auto copied =
        copyTakesFor(t, s, clip.takes, pooled, shaped->envelopePos, path,
                     fxEnvelopesFromClip(s, clip.kind, startBeat, 0, clip.length, length),
                     passes ? takeEnvelopesFromClip(s, clip.kind, startBeat, 0, clip.length, length)
                            : FxEnvelopeMap{});
    if (!copied) return std::move(copied).error();
    item.takes = *copied;
    for (std::size_t k = 0; k < clip.takes.size(); ++k)
        if (clip.activeTake == clip.takes[k]) item.activeTake = item.takes[k];
    nameItemFromClip(t, clip, item);
    return std::vector<Id>{t.create(std::move(item))};
}

}  // namespace supple::engine
