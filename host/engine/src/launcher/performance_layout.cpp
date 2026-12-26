// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How a captured performance becomes items (ADR-0097, launcher.md). A
// launch at running frame f of a capture that began at song sample S lands at
// timeline sample S + f, whatever the transport loop did. What each clip played
// there is laid out as it was heard: its phase is the song position's, so a loop
// wrap restarts a piece at the phase the wrap gave it. The arrangement under a
// track's clip, stopped and held stretches is cleared, and the 5 ms switch
// crossfades become item fades.
#include "launcher/performance_layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include "commands/command_helpers.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/follow_tables.h"
#include "playback/plan.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/model/follow.h"
#include "supple/time/timeline.h"

namespace supple::engine {

PerformanceClock::PerformanceClock(const CapturedPerformance& perf,
                                   std::shared_ptr<const time::TimeMap> map)
    : map_(std::move(map)),
      rate_(perf.sampleRate),
      start_(perf.start),
      switchFade_(
          std::max<std::int64_t>(1, time::samplesAt(detail::kLaunchFadeSeconds, perf.sampleRate))),
      looping_(perf.loop && perf.loop->end > perf.loop->start && perf.start < perf.loop->end) {
    if (!looping_) return;
    loopStart_ = perf.loop->start;
    loopLength_ = perf.loop->end - perf.loop->start;
    firstWrap_ = perf.loop->end - perf.start;
}

std::int64_t PerformanceClock::song(std::int64_t f) const {
    return f >= firstWrap_ ? loopStart_ + (f - firstWrap_) % loopLength_ : start_ + f;
}

std::int64_t PerformanceClock::nextWrap(std::int64_t f) const {
    if (f < firstWrap_) return firstWrap_;
    return firstWrap_ + ((f - firstWrap_) / loopLength_ + 1) * loopLength_;
}

double PerformanceClock::beatOfLaunch(const CapturedLaunch& launch) const {
    return launch.frame < firstWrap_ && start_ + launch.frame == launch.anchor
               ? launch.anchorBeat
               : beatOfFrame(launch.frame);
}

std::string launchPath(const CapturedPerformance& perf, const CapturedLaunch& launch) {
    return "/performance/launches/" + std::to_string(&launch - perf.launches.data());
}

namespace {

double positiveMod(double x, double m) { return x - std::floor(x / m) * m; }
std::int64_t positiveMod(std::int64_t x, std::int64_t m) { return ((x % m) + m) % m; }

// One stretch of a track: from a launch to the next, or the capture's end.
struct Stretch {
    std::int64_t from = 0, to = 0;
    const CapturedLaunch* launch = nullptr;  // null: the arrangement
    bool playsClip() const { return launch && launch->action == "clip"; }
    Id clip() const { return *Id::parse(*launch->clip); }
};

// The arrangement first unless a launch is at 0.
std::vector<Stretch> stretchesOf(const PerformanceTrack& in) {
    std::vector<Stretch> out;
    std::int64_t from = 0;
    const CapturedLaunch* state = nullptr;
    for (const CapturedLaunch* launch : in.launches) {
        if (launch->frame > from) out.push_back({from, launch->frame, state});
        from = launch->frame;
        state = launch->action == "arrangement" ? nullptr : launch;
    }
    out.push_back({from, in.perf.frames, state});
    return out;
}

// A clip's length and its own fades in song samples, as its player has them;
// zero for MIDI, which has no fades.
struct ClipSamples {
    std::int64_t period = 0, fadeIn = 0, fadeOut = 0;
    ClipSamples(const model::Clip& clip, double rate) {
        if (clip.kind == model::ClipKind::Midi) return;
        period = time::samplesAt(clip.length, rate);
        fadeIn = time::samplesAt(clip.fadeIn.length, rate);
        fadeOut = time::samplesAt(clip.fadeOut.length, rate);
    }
    bool fades() const { return period > 0 && (fadeIn > 0 || fadeOut > 0); }
    // Inside the pass's fade-out, its start and end excluded.
    bool fadingOut(std::int64_t phase) const {
        return fadeOut > 0 && phase > period - fadeOut && phase < period;
    }
};

// Takes items, or their parts, off a track where its launcher played instead.
class ArrangementCutter {
  public:
    ArrangementCutter(EngineApp& app, const PerformanceTrack& in) : app_(app), in_(in) {}

    // Clears [from, to) in running frames. Audio plays on for the switch
    // crossfade where the arrangement was left (fadeOut), and comes back over one
    // (fadeIn); MIDI is cut at the edges.
    Status clear(std::int64_t from, std::int64_t to, bool fadeOut, bool fadeIn) {
        std::vector<Id> items;
        for (const auto& e : app_.view().items)
            if (e.value->track == in_.track) items.push_back(e.id);
        for (const Id id : items) SUPPLE_TRY(clearItem(id, from, to, fadeOut, fadeIn));
        return {};
    }
    // Whether audio lay within a converter's reach of a cut: under a loop
    // wherever it is, since the converter runs across the wrap.
    bool cutAudio() const { return cutAudio_; }

  private:
    Status clearItem(Id id, std::int64_t from, std::int64_t to, bool fadeOut, bool fadeIn) {
        const PerformanceClock& clock = in_.clock;
        const model::Session s = app_.view();
        const model::Item& item = *s.items.find(id);
        const model::Take* take = model::activeTake(s, &item);
        const bool audio = take && take->source && take->source->kind == model::Kind::Media;
        const double cut0 =
            double(clock.start() + from + (audio && fadeOut ? clock.switchFade() : 0));
        const double cut1 = double(clock.start() + to);
        if (!(cut1 > cut0)) return {};
        const model::ItemSpan span = model::itemSpan(s, item);
        const double start = span.startSec * clock.rate(), end = span.endSec * clock.rate();
        const double reach = double(in_.converterReach);
        cutAudio_ |= audio && (clock.looping() || (end > cut0 - reach && start < cut1 + reach));
        constexpr double kHalf = 0.5;
        if (end <= cut0 + kHalf || start >= cut1 - kHalf) return {};
        const bool before = start<cut0 - kHalf, after = end> cut1 + kHalf;
        Id middle = id;
        if (after) {
            auto parts = split(id, cut1);
            if (!parts) return std::move(parts).error();
            if (audio && fadeIn) fade(parts->second, &model::Item::fadeIn);
        }
        if (before) {
            auto parts = split(id, cut0);
            if (!parts) return std::move(parts).error();
            if (audio && fadeOut) fade(id, &model::Item::fadeOut);
            middle = parts->second;
        }
        return remove(middle);
    }

    Result<std::pair<Id, Id>> split(Id item, double sample) {
        SUPPLE_TRY(checkUnlocked(app_.view(), item));
        return model::splitItem(app_.txn(), item, in_.clock.beatAt(sample));
    }
    Status remove(Id item) {
        const model::Session s = app_.view();
        SUPPLE_TRY(checkUnlocked(s, item));
        SUPPLE_TRY(checkTakesLeave(s, s.items.find(item)->takes, "/take"));
        model::removeItem(app_.txn(), item);
        return {};
    }
    void fade(Id item, model::Fade model::Item::* edge) {
        app_.txn().modify<model::Item>(item, [&](model::Item& x) {
            x.*edge = model::Fade{double(in_.clock.switchFade()) / in_.clock.rate(),
                                  model::FadeShape::Linear, 0.0};
        });
    }

    EngineApp& app_;
    const PerformanceTrack& in_;
    bool cutAudio_ = false;
};

// Lays one stretch of a launched clip as copies of its takes.
class ClipLayer {
  public:
    struct Edges {
        bool fadeIn = false;   // the switch crossfades in, from the arrangement or a clip
        bool fadeOut = false;  // it crossfades out into the next stretch
    };

    ClipLayer(Context& ctx, const PerformanceTrack& in, const std::vector<Stretch>& stretches,
              std::size_t index, const Edges& edges, CommitDone& done)
        : ctx_(ctx),
          app_(app(ctx)),
          in_(in),
          clock_(in.clock),
          stretches_(stretches),
          index_(index),
          edges_(edges),
          done_(done),
          s_(app_.view()),
          clipId_(stretch().clip()),
          clip_(*s_.clips.find(clipId_)),
          take_(*s_.takes.find(*clip_.activeTake)),
          midi_(clip_.kind == model::ClipKind::Midi),
          once_(clip_.mode == model::ClipMode::Once),
          samples_(clip_, clock_.rate()),
          path_(launchPath(in.perf, *stretch().launch)) {}

    // In spans of continuous song time, split at the transport loop's wraps.
    Status run() {
        if (!(clip_.length > 0) || (!midi_ && samples_.period <= 0)) return {};
        single_ = clipLaysAsOneItem(s_, clip_, take_);
        const double content = model::contentLength(s_, take_);
        loopsContent_ = clip_.loop.on && std::abs(clip_.loop.start) <= 1e-9 * clip_.length &&
                        std::abs(clip_.loop.length - content) <= 1e-9 * std::max(1.0, clip_.length);
        if (midi_) follow_ = followed();
        const Stretch& x = stretch();
        for (std::int64_t from = x.from; from < x.to;) {
            const std::int64_t to = std::min(x.to, clock_.nextWrap(from));
            SUPPLE_TRY(midi_ ? laySpanMidi(from, to) : laySpanAudio(from, to));
            if (once_) break;  // silent after its pass, or held after the wrap
            from = to;
        }
        return {};
    }

  private:
    const Stretch& stretch() const { return stretches_[index_]; }
    const Stretch* next() const {
        return index_ + 1 < stretches_.size() ? &stretches_[index_ + 1] : nullptr;
    }

    // How the plan played this clip, after its budget (follow_tables.h): what
    // each laid take follows. A drum-only clip and one with no readable key
    // follow nothing. A clip's pairs are counted before the pool's
    // deduplication, so this pool's contents do not matter.
    model::ClipFollow followed() const {
        detail::ProjectFollow tables = detail::projectFollow(s_);
        const bool pitched = detail::clipPlaysPitched(s_, clipId_);
        switch (detail::buildClipFollow(clip_, pitched, tables).outcome) {
            case detail::FollowOutcome::Chords:
                return model::ClipFollow::Chords;
            case detail::FollowOutcome::Key:
                return model::ClipFollow::Key;
            default:
                return model::ClipFollow::None;
        }
    }

    // One looped item when the clip's period is its content's pass, else one per
    // period (as the player reads each period alone on a playrate plan), looped
    // within it when the clip loops its whole content.
    Status laySpanMidi(std::int64_t from, std::int64_t to) {
        const CapturedLaunch& launch = *stretch().launch;
        const std::int64_t song = clock_.song(from), songEnd = song + (to - from);
        const double start =
            song == launch.anchor ? launch.anchorBeat : clock_.beatAt(double(song));
        const double played = start - launch.anchorBeat;
        // The next launch's own beat where it is exact.
        double end = clock_.beatAt(double(songEnd));
        if (to == stretch().to && next() && next()->launch && next()->launch->anchor == songEnd)
            end = next()->launch->anchorBeat;
        if (once_) {
            if (played < -1e-9 || played >= clip_.length - 1e-9) return {};
            end = std::min(end, launch.anchorBeat + clip_.length);
        }
        double phase = positiveMod(played, clip_.length);
        if (clip_.length - phase <= 1e-9) phase = 0;
        const double landed = clock_.timelineBeat(from, start);
        if (single_) return layMidi(landed, landed + (end - start), phase, true);
        for (double beat = start; beat < end - 1e-9; phase = 0) {
            const double until = std::min(end, beat + (clip_.length - phase));
            const double at = landed + (beat - start);
            SUPPLE_TRY(layMidi(at, at + (until - beat), phase, loopsContent_));
            beat = until;
            if (once_) break;
        }
        return {};
    }

    Status laySpanAudio(std::int64_t from, std::int64_t to) {
        const std::int64_t played = clock_.song(from) - stretch().launch->anchor;
        if (once_) {
            if (played < 0 || played >= samples_.period) return {};
            to = std::min(to, from + (samples_.period - played));
        }
        std::int64_t phase = positiveMod(played, samples_.period);
        if (single_)
            return layAudio(from, to, phase, true, from == stretch().from, to == stretch().to);
        for (std::int64_t f = from; f < to; phase = 0) {
            const std::int64_t end = std::min(to, f + (samples_.period - phase));
            const bool last = end == stretch().to;
            SUPPLE_TRY(layAudio(f, end, phase, loopsContent_, f == stretch().from, last));
            // Switched on its pass's end, a clip with fades has begun its next
            // pass: the crossfade long, from its fade-in.
            if (samples_.fades() && !once_ && edges_.fadeOut && last &&
                phase + (end - f) == samples_.period)
                SUPPLE_TRY(layAudio(end, end, 0, loopsContent_, false, true));
            f = end;
            if (once_) break;
        }
        return {};
    }

    // One piece: where its content is, and what of the clip it plays. In beats
    // for MIDI, in seconds for audio.
    struct Piece {
        model::Item item;
        double position = 0;  // on the timeline, in beats
        double phase = 0;     // into the clip's period at its start
        double span = 0;
        std::function<double(double)> envelopePos;
    };

    Result<Piece> piece(const model::Session& now, double position) const {
        auto shaped = itemFromClip(now, clip_, take_, in_.track, position, path_);
        if (!shaped) return std::move(shaped).error();
        Piece p{std::move(shaped->item), position, 0, 0, {}};
        p.item.fadeIn = p.item.fadeOut = {};  // each piece has its own
        return p;
    }

    Status layMidi(double from, double to, double phase, bool loop) {
        const model::Session now = app_.view();
        auto p = piece(now, from);
        if (!p) return std::move(p).error();
        model::placeItem(now, p->item, from, to - from);
        p->phase = phase;
        p->span = to - from;
        if (phase != 0) p->envelopePos = [phase](double beat) { return beat - phase; };
        p->item.loop |= loop;
        SUPPLE_TRY(lay(now, *p, clip_.length));
        warnMismatch(now, *p);
        return {};
    }

    // Running frames [from, to), its content starting `phase` samples in.
    Status layAudio(std::int64_t from, std::int64_t to, std::int64_t phase, bool loop, bool first,
                    bool last) {
        const std::int64_t endPhase = phase + (to - from);
        const bool switched = last && edges_.fadeOut;
        const Ending ending = endingOf(to, endPhase, switched, last);
        if (samples_.fades()) SUPPLE_TRY(checkFades(from, to, phase, ending, switched));

        const double rate = clock_.rate();
        const double position = clock_.beatOfFrame(from);
        std::int64_t end = to;
        if (ending == Ending::ClipFade) end = from + (samples_.period - phase);
        if (ending == Ending::Crossfade) end += fade();

        const model::Session now = app_.view();
        auto p = piece(now, position);
        if (!p) return std::move(p).error();
        const double startSec = double(clock_.start() + from) / rate;
        model::placeItemSeconds(now, p->item, startSec, double(clock_.start() + end) / rate);
        p->phase = double(phase) / rate;
        p->span = double(end - from) / rate;
        p->envelopePos = [map = clock_.map(), startSec, position, at = p->phase](double seconds) {
            return map->beatAt(startSec + seconds - at) - position;
        };
        const model::Fade crossfade{double(fade()) / rate, model::FadeShape::Linear, 0.0};
        // On a pass's start its own fade-in stands in for the switch's.
        if (phase == 0 && samples_.fadeIn > 0)
            p->item.fadeIn = clip_.fadeIn;
        else if (first && edges_.fadeIn)
            p->item.fadeIn = crossfade;
        if (ending == Ending::Crossfade)
            p->item.fadeOut = crossfade;
        else if (samples_.fadeOut > 0 &&
                 (ending == Ending::ClipFade || endPhase == samples_.period))
            p->item.fadeOut = clip_.fadeOut;
        p->item.loop |= loop;
        return lay(now, *p, double(samples_.period) / rate);
    }

    std::int64_t fade() const { return clock_.switchFade(); }

    enum class Ending { Cut, Crossfade, ClipFade };
    // A switch whose crossfade would reach the pass's fade-out lets that fade
    // stand in, to the pass's end; one on a pass's end goes out in the next pass,
    // laid by the caller; else it crossfades. The capture's end inside the
    // fade-out plays it out.
    Ending endingOf(std::int64_t to, std::int64_t endPhase, bool switched, bool last) const {
        if (!samples_.fades()) return switched ? Ending::Crossfade : Ending::Cut;
        if (!switched)
            return last && to == in_.perf.frames && samples_.fadingOut(endPhase) ? Ending::ClipFade
                                                                                 : Ending::Cut;
        if (samples_.fadeOut > 0 && endPhase > 0 && endPhase < samples_.period &&
            endPhase + fade() > samples_.period - samples_.fadeOut)
            return Ending::ClipFade;
        return endPhase == samples_.period ? Ending::Cut : Ending::Crossfade;
    }

    // What an item's fades, each running from its own edge, cannot write.
    Status checkFades(std::int64_t from, std::int64_t to, std::int64_t phase, Ending ending,
                      bool switched) const {
        const std::int64_t endPhase = phase + (to - from);
        if (phase > 0 && phase < samples_.fadeIn)
            return refuseFade(from, "would start inside its fade-in");
        if (ending == Ending::Cut && samples_.fadingOut(endPhase)) {
            const std::int64_t into = endPhase - (samples_.period - samples_.fadeOut);
            const double ms = std::round(double(into) * 100000.0 / clock_.rate()) / 100.0;
            return refuseFade(to, "would end inside its fade-out at a loop wrap, " +
                                      std::to_string(into) +
                                      (into == 1 ? " sample (" : " samples (") +
                                      json::formatDouble(ms) + " ms) into it,");
        }
        if (ending != Ending::ClipFade || !switched) return {};
        const std::int64_t passEnd = from + (samples_.period - phase);
        if (next() && next()->to < passEnd && next()->to < in_.perf.frames)
            return refuseFade(next()->to, "would be cut while its fade-out stands in");
        if (clock_.nextWrap(to) < passEnd)
            return refuseFade(clock_.nextWrap(to), "would wrap while its fade-out stands in");
        return {};
    }
    Error refuseFade(std::int64_t frame, const std::string& what) const {
        return Error("launch.commit.fade",
                     clipId_.str() + " on " + in_.track.str() + " " + what + " at beat " +
                         json::formatDouble(clock_.beatOfFrame(frame)) +
                         ", which an item's fades, each running from its own edge, cannot write",
                     path_,
                     "start the capture outside the clip's fade-in, keep the transport loop's wrap "
                     "off its fades (end the loop on a pass's end of the clip), or keep a switch "
                     "from cutting a fade-out that is playing out, or set the clip's fades to 0 "
                     "(clip.set) first; the performance is kept");
    }

    // The item's takes with their envelopes. On an item a take's envelopes run
    // once, so a piece that passes the clip's period, or starts inside it, takes
    // them windowed from the phase heard, pass after pass; its take FX's always.
    Status lay(const model::Session& now, Piece& p, double period) {
        const double tolerance = 1e-9 * std::max(1.0, period);
        const bool passes =
            (p.item.loop && p.phase + p.span > period + tolerance) || p.phase > tolerance;
        auto copied = copyTakesFor(
            app_.txn(), now, clip_.takes, in_.pooled, p.envelopePos, path_,
            fxEnvelopesFromClip(now, clip_.kind, p.position, p.phase, period, p.span),
            passes ? takeEnvelopesFromClip(now, clip_.kind, p.position, p.phase, period, p.span)
                   : FxEnvelopeMap{});
        if (!copied) return std::move(copied).error();
        const double shift = p.phase * (take_.playrate > 0 ? take_.playrate : 1.0);
        const double audio = model::loopSeconds(now, clip_, take_);
        for (const Id id : *copied)
            app_.txn().modify<model::Take>(id, [&](model::Take& take) {
                if (model::activeWarp(take))
                    model::rebaseAudioTake(take, p.phase, audio);
                else
                    take.startOffset += shift;
                // The notes are laid as written; the take carries the clip's context
                // and the follow the plan used, so the timeline sounds as the
                // performance did.
                if (midi_)
                    for (const auto& n : model::takeContextFromClip(take, clip_, p.phase, follow_))
                        if (fitGiven_.insert(n.message).second)
                            ctx_.warn(n.code, n.message, "/items");
            });
        p.item.takes = *copied;
        for (std::size_t k = 0; k < clip_.takes.size(); ++k)
            if (clip_.activeTake == clip_.takes[k]) p.item.activeTake = p.item.takes[k];
        nameItemFromClip(app_.txn(), clip_, p.item);
        done_.items.push_back(app_.txn().create(std::move(p.item)).str());
        return {};
    }

    // A clip played as written says when its key is not the project's under the
    // item, once for the stretch however many items it is laid as.
    void warnMismatch(const model::Session& now, const Piece& p) {
        if (follow_ != model::ClipFollow::None || mismatchGiven_) return;
        detail::ContextMismatch what;
        const auto note =
            detail::mismatchNote(now, clipId_, clip_, p.position, p.span, p.phase, path_, &what);
        if (!note) return;
        mismatchGiven_ = true;
        ctx_.warn(note->code, note->message, note->path);
        if (what.kind.empty()) return;
        if (!done_.mismatches) done_.mismatches.emplace();
        done_.mismatches->push_back({std::move(what), clipId_.str()});
    }

    Context& ctx_;
    EngineApp& app_;
    const PerformanceTrack& in_;
    const PerformanceClock& clock_;
    const std::vector<Stretch>& stretches_;
    const std::size_t index_;
    const Edges edges_;
    CommitDone& done_;
    const model::Session s_;
    const Id clipId_;
    const model::Clip& clip_;
    const model::Take& take_;
    const bool midi_, once_;
    const ClipSamples samples_;
    const std::string path_;
    bool single_ = false, loopsContent_ = false, mismatchGiven_ = false;
    model::ClipFollow follow_ = model::ClipFollow::None;
    std::set<std::string> fitGiven_;  // one note per kind of change the take's grid made
};

class TrackLayer {
  public:
    TrackLayer(Context& ctx, const PerformanceTrack& in, CommitDone& done)
        : ctx_(ctx),
          app_(app(ctx)),
          in_(in),
          done_(done),
          stretches_(stretchesOf(in)),
          cutter_(app_, in) {}

    Result<bool> run() {
        if (std::none_of(stretches_.begin(), stretches_.end(),
                         [](const Stretch& x) { return x.launch != nullptr; }))
            return false;
        done_.tracks.push_back(in_.track.str());
        SUPPLE_TRY(clearArrangement());
        bool laidAudio = false;
        for (std::size_t i = 0; i < stretches_.size(); ++i) {
            const Stretch& x = stretches_[i];
            if (!x.playsClip()) continue;
            const Stretch* before = i ? &stretches_[i - 1] : nullptr;
            const bool silence =
                before && before->launch && (!before->playsClip() || heldAt(*before, x.from));
            const ClipLayer::Edges edges{.fadeIn = before && !silence,
                                         .fadeOut = x.to < in_.perf.frames && !heldAt(x, x.to)};
            SUPPLE_TRY(ClipLayer(ctx_, in_, stretches_, i, edges, done_).run());
            laidAudio |= clipOf(x).kind != model::ClipKind::Midi;
        }
        return laidAudio || cutter_.cutAudio();
    }

  private:
    const model::Clip& clipOf(const Stretch& x) const { return *app_.view().clips.find(x.clip()); }

    // A once clip falls silent at the first wrap after its launch.
    bool heldAt(const Stretch& x, std::int64_t frame) const {
        return x.playsClip() && clipOf(x).mode == model::ClipMode::Once &&
               in_.clock.nextWrap(x.from) <= frame;
    }

    // Where the stretch ends, in running frames: a clip still playing at the
    // capture's end inside its pass's fade-out played on live, so its piece runs
    // to the pass's end.
    std::int64_t playsOutTo(const Stretch& x) const {
        if (!x.playsClip() || x.to != in_.perf.frames) return x.to;
        const model::Clip& clip = clipOf(x);
        const ClipSamples samples(clip, in_.clock.rate());
        if (samples.period <= 0 || samples.fadeOut <= 0) return x.to;
        std::int64_t last = x.from;  // the start of its last span of song time
        while (in_.clock.nextWrap(last) < x.to) last = in_.clock.nextWrap(last);
        const std::int64_t played = in_.clock.song(last) + (x.to - last) - x.launch->anchor;
        if (clip.mode == model::ClipMode::Once && (played <= 0 || played >= samples.period))
            return x.to;
        const std::int64_t phase = positiveMod(played, samples.period);
        return samples.fadingOut(phase) ? x.to + (samples.period - phase) : x.to;
    }

    // Each run of stretches away from the arrangement clears it, under a
    // played-out tail too.
    Status clearArrangement() {
        for (auto it = stretches_.begin(); it != stretches_.end();) {
            if (!it->launch) {
                ++it;
                continue;
            }
            const Stretch& first = *it;
            it = std::find_if(it, stretches_.end(), [](const Stretch& x) { return !x.launch; });
            const Stretch& last = *(it - 1);
            const std::int64_t to = playsOutTo(last);
            const bool fadeIn = to > last.to || (last.to < in_.perf.frames && last.playsClip() &&
                                                 !heldAt(last, last.to));
            // An item in the way names the launch that left the arrangement there.
            if (Status cleared = cutter_.clear(first.from, to, first.from > 0, fadeIn); !cleared) {
                Error error = std::move(cleared).error();
                error.path = launchPath(in_.perf, *first.launch);
                return error;
            }
            done_.to = std::max(done_.to, in_.clock.beatOfFrame(to));
        }
        return {};
    }

    Context& ctx_;
    EngineApp& app_;
    const PerformanceTrack& in_;
    CommitDone& done_;
    const std::vector<Stretch> stretches_;
    ArrangementCutter cutter_;
};

}  // namespace

Result<bool> layPerformanceTrack(Context& ctx, const PerformanceTrack& in, CommitDone& done) {
    return TrackLayer(ctx, in, done).run();
}

}  // namespace supple::engine
