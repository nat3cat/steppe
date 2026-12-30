// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How a captured performance becomes items (ADR-0097, launcher.md). A
// launch at running frame f of a capture that began at song sample S lands at
// timeline sample S + f, whatever the transport loop did. What each clip played
// there is laid out as it was heard: its phase is the song position's, so a loop
// wrap restarts a piece at the phase the wrap gave it. The arrangement under a
// track's clip, stopped and held stretches is cleared, and the 5 ms switch
// crossfades become item fades. Where the controllers played there are not those
// the timeline would have, a piece writes them (performance_controls.h).
#include "launcher/performance_layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "commands/command_helpers.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/clip_player.h"
#include "launcher/follow_tables.h"
#include "launcher/laid_fades.h"
#include "launcher/performance_controls.h"
#include "playback/plan.h"
#include "project/spliced_takes.h"
#include "supple/engine/media_cache.h"
#include "supple/midi/parameter_order.h"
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
    model::Fade in, out;
    ClipSamples(const model::Clip& clip, double rate) {
        if (clip.kind == model::ClipKind::Midi) return;
        period = time::samplesAt(clip.length, rate);
        fadeIn = time::samplesAt(clip.fadeIn.length, rate);
        fadeOut = time::samplesAt(clip.fadeOut.length, rate);
        in = clip.fadeIn;
        out = clip.fadeOut;
    }
    bool fades() const { return period > 0 && (fadeIn > 0 || fadeOut > 0); }
    // Inside the pass's fade-out, its start and end excluded.
    bool fadingOut(std::int64_t phase) const {
        return fadeOut > 0 && phase > period - fadeOut && phase < period;
    }
    // Those of the pass that begins at timeline sample `start`.
    std::vector<LaidFade> of(double start) const {
        std::vector<LaidFade> all;
        if (fadeIn > 0) all.push_back({start, start + double(fadeIn), in, false});
        if (fadeOut > 0) {
            const double end = start + double(period);
            all.push_back({end - double(fadeOut), end, out, true});
        }
        return all;
    }
};

// Takes items, or their parts, off a track where its launcher played instead.
class ArrangementCutter {
  public:
    ArrangementCutter(Context& ctx, const PerformanceTrack& in)
        : ctx_(ctx), app_(app(ctx)), in_(in) {}

    // Clears [from, to) in running frames. Audio plays on for the switch
    // crossfade where the arrangement was left (fadeOut), and comes back over one;
    // MIDI is cut at the edges, where a take's own instrument has
    // faded out by then (ClipLayer::layMidi).
    Status clear(std::int64_t from, std::int64_t to, bool fadeOut) {
        const model::Session s = app_.view();
        std::vector<Id> items;
        for (const auto& e : s.items)
            if (e.value->track == in_.track) items.push_back(e.id);
        // (What begins where it comes back begins as it is.)
        const std::int64_t back = in_.clock.start() + to;
        const bool fadeIn = std::ranges::any_of(items, [&](Id id) {
            const model::Item& item = *s.items.find(id);
            if (item.mute || !playsAudio(s, item)) return false;
            const model::ItemSpan span = model::itemSpan(s, item);
            return time::samplesAt(span.startSec, in_.clock.rate()) < back &&
                   time::samplesAt(span.endSec, in_.clock.rate()) > back;
        });
        for (const Id id : items) SUPPLE_TRY(clearItem(id, from, to, fadeOut, fadeIn));
        return {};
    }
    // Whether audio lay within a converter's reach of a cut: under a loop
    // wherever it is, since the converter runs across the wrap.
    bool cutAudio() const { return cutAudio_; }

  private:
    static bool playsAudio(const model::Session& s, const model::Item& item) {
        const model::Take* take = model::activeTake(s, &item);
        return take && take->source && take->source->kind == model::Kind::Media;
    }

    Status clearItem(Id id, std::int64_t from, std::int64_t to, bool fadeOut, bool fadeIn) {
        const PerformanceClock& clock = in_.clock;
        std::optional<model::Session> view = app_.view();
        const model::Session& s = *view;
        const model::Item& item = *s.items.find(id);
        const model::Take* take = model::activeTake(s, &item);
        const bool audio = playsAudio(s, item);
        const bool rings = take && !audio && hasInstrument(app_, s, *take);
        const double cut0 =
            double(clock.start() + from + (audio && fadeOut ? clock.switchFade() : 0));
        const double cut1 = double(clock.start() + to);
        const model::ItemSpan span = model::itemSpan(s, item);
        const double start = span.startSec * clock.rate(), end = span.endSec * clock.rate();
        const double reach = double(in_.converterReach);
        cutAudio_ |= audio && (clock.looping() || (end > cut0 - reach && start < cut1 + reach));
        // What is left keeps its own fades beside those of the switches.
        std::vector<LaidFade> own, left, back;
        const double leaves = double(clock.start() + from), F = double(clock.switchFade());
        if (audio) {
            own = left = back = fadesOf(s, item, clock.rate());
            if (fadeOut) left.push_back({leaves, leaves + F, {}, true});
            if (fadeIn) back.push_back({cut1, cut1 + F, {}, false});
        }
        // (While it is held, a change copies all items of the project.)
        view.reset();
        const auto fadeLeft = [&]() -> Status {
            if (audio) return fade(id, left, own);
            if (rings && fadeOut)
                app_.txn().modify<model::Item>(
                    id, [&](model::Item& x) { x.fadeOut = {F / clock.rate(), {}, 0.0}; });
            return {};
        };
        constexpr double kHalf = 0.5;
        const bool before = start<std::min(cut0, cut1) - kHalf, after = end> cut1 + kHalf;
        if (!before && !after) return remove(id);
        if (!before) {
            if (start >= cut1 - kHalf)
                return fadeIn && start < cut1 + F - kHalf ? fade(id, back, own) : Status{};
            auto parts = split(id, cut1);
            if (!parts) return std::move(parts).error();
            SUPPLE_TRY(remove(id));
            return audio ? fade(parts->second, back, own) : Status{};
        }
        if (after) {
            auto parts = split(id, cut1);
            if (!parts) return std::move(parts).error();
            if (audio) SUPPLE_TRY(fade(parts->second, back, own));
        }
        if (after && cut0 > cut1 + kHalf) {
            // Given back before it was gone: the two lie over each other, as they were heard.
            const double until = std::min(cut0, end) / clock.rate();
            const model::Session now = app_.view();
            app_.txn().modify<model::Item>(
                id, [&](model::Item& x) { model::placeItemSeconds(now, x, span.startSec, until); });
        } else if (std::min(end, cut1) > cut0 + kHalf) {
            auto parts = split(id, cut0);
            if (!parts) return std::move(parts).error();
            SUPPLE_TRY(remove(parts->second));
        } else if (!after && end <= leaves + kHalf) {
            return {};
        }
        return fadeLeft();
    }

    // `own`: those of the item it was a part of.
    Status fade(Id item, const std::vector<LaidFade>& fades, const std::vector<LaidFade>& own) {
        SUPPLE_TRY(checkUnlocked(app_.view(), item));
        if (layFades(app_.txn(), item, fades, in_.clock.rate())) return {};
        ctx_.warn("launch.commit.fade",
                  item.str() + " on " + in_.track.str() +
                      " fades where the launcher took over or gave back the track, and the volume "
                      "of its take is an envelope with automation items or one that is turned off: "
                      "so it has only " +
                      (own.empty() ? "a part of the switch's fade" : "one of the two fades") +
                      " there",
                  "/performance");
        return {};
    }

    Result<std::pair<Id, Id>> split(Id item, double sample) {
        SUPPLE_TRY(checkUnlocked(app_.view(), item));
        return model::splitItem(app_.txn(), item, in_.clock.beatAt(sample));
    }
    Status remove(Id item) {
        {
            const model::Session s = app_.view();
            SUPPLE_TRY(checkUnlocked(s, item));
            SUPPLE_TRY(checkTakesLeave(s, s.items.find(item)->takes, "/take"));
        }
        model::removeItem(app_.txn(), item);
        return {};
    }
    Context& ctx_;
    EngineApp& app_;
    const PerformanceTrack& in_;
    bool cutAudio_ = false;
};

// What the track's next stretch (null: the arrangement after the capture) needs changed at running
// frame `at`, before it begins.
std::vector<midi::Control> leaving(const ControlTrail& trail, ControlTrail::Place& place,
                                   const Stretch* next, std::int64_t at) {
    if (!next || !next->launch) return trail.returning(place, at);
    if (next->playsClip()) return {};  // it begins with that itself
    rest(place.played);
    return ControlTrail::lacking(place);
}

// Lays, over a stretch without a MIDI clip that the track's instrument hears, the controllers that
// change in it: an item without notes, or none where nothing does.
class ControlLayer {
  public:
    ControlLayer(EngineApp& app, const PerformanceTrack& in, ControlTrail& trail, CommitDone& done)
        : app_(app), in_(in), trail_(trail), done_(done) {}

    // Running frames [from, to), then `next`.
    void lay(std::int64_t from, std::int64_t to, const Stretch* next) {
        const PerformanceClock& clock = in_.clock;
        const double start = clock.beatOfFrame(from), span = clock.beatOfFrame(to) - start;
        midi::Sequence seq;
        const auto length = static_cast<std::int64_t>(std::ceil(span * seq.ppq));
        std::int64_t end = length - 1;  // the last tick that plays
        while (end > 0 && !clock.playsBefore(start + double(end) / seq.ppq, start + span)) --end;
        ControlTrail::Place& now = trail_.now;
        const auto put = [&](const std::vector<midi::Control>& controls, std::int64_t tick) {
            for (midi::Control c : controls) {
                now.laid.hear(c);
                c.tick = std::clamp<std::int64_t>(tick + c.tick, 0, end);
                seq.controls.push_back(c);
            }
        };
        put(ControlTrail::lacking(now), 0);
        // What the first wrap puts to rest stays there.
        if (const std::int64_t wrap = clock.nextWrap(from); wrap < to) {
            rest(now.played);
            put(ControlTrail::lacking(now),
                std::llround((clock.beatOfFrame(wrap) - start) * seq.ppq));
        }
        const auto left = leaving(trail_, now, next, to);
        put(left, end - lastTick(left));
        if (seq.controls.empty()) return;
        seq.length = length;
        midi::spreadParameters(seq.controls);
        seq.canonicalize();
        model::EditTxn& t = app_.txn();
        model::Take take;
        take.name = "Controllers";
        take.source = t.create(model::MidiSource{std::move(seq), false});
        model::Item item;
        item.track = in_.track;
        item.takes = {t.create(std::move(take))};
        item.activeTake = item.takes.front();
        model::placeItem(app_.view(), item, start, span);
        done_.items.push_back(t.create(std::move(item)).str());
    }

    static std::int64_t lastTick(const std::vector<midi::Control>& controls) {
        std::int64_t last = 0;
        for (const midi::Control& c : controls) last = std::max(last, c.tick);
        return last;
    }

  private:
    EngineApp& app_;
    const PerformanceTrack& in_;
    ControlTrail& trail_;
    CommitDone& done_;
};

// What the plug-ins of a clip's take hold, from its launch on through relaunches of the same clip.
struct TakeControls {
    std::optional<Id> clip;
    ControlTrail::Place now;
};

// Lays one stretch of a launched clip as copies of its takes.
class ClipLayer {
  public:
    struct Edges {
        bool fadeIn = false;   // the switch crossfades in, from the arrangement or a clip
        bool fadeOut = false;  // it crossfades out into the next stretch
    };

    ClipLayer(Context& ctx, const PerformanceTrack& in, const std::vector<Stretch>& stretches,
              std::size_t index, const Edges& edges, ControlTrail& trail, TakeControls& own,
              CommitDone& done)
        : ctx_(ctx),
          app_(app(ctx)),
          in_(in),
          clock_(in.clock),
          stretches_(stretches),
          index_(index),
          edges_(edges),
          trail_(trail),
          own_(own),
          done_(done),
          s_(app_.view()),
          scales_(scalesOf(app_, s_)),
          clipId_(stretch().clip()),
          clip_(*s_.clips.find(clipId_)),
          take_(*s_.takes.find(*clip_.activeTake)),
          midi_(clip_.kind == model::ClipKind::Midi),
          once_(clip_.mode == model::ClipMode::Once),
          samples_(clip_, clock_.rate()),
          path_(launchPath(in.perf, *stretch().launch)) {}

    // In spans of continuous song time, split at the transport loop's wraps.
    Status run() {
        const Stretch& x = stretch();
        if (midi_ && !clip_.mute) events_ = detail::clipEvents(s_, clipId_);
        ownPlugins_ = !events_.empty() && hasInstrument(app_, s_, take_);
        if (!ownPlugins_ || own_.clip != clipId_) own_ = {};
        if (ownPlugins_) own_.clip = clipId_;
        ControlLayer silent(app_, in_, trail_, done_);
        if (!heard()) silent.lay(x.from, x.to, next());
        if (!(clip_.length > 0) || (!midi_ && samples_.period <= 0)) return {};
        single_ = clipLaysAsOneItem(s_, clip_, take_, clock_.rate());
        content_ = model::contentLength(s_, take_);
        window_ = model::clipWindow(s_, clip_, take_);
        loopsContent_ = window_.begins.has_value();
        if (passes()) SUPPLE_TRY(checkPasses());
        if (!midi_) playsOut_ = playsOutBefore(s_, clip_, take_, clock_.rate());
        if (midi_) follow_ = followed();
        if (!events_.empty()) {
            const midi::Sequence& written = s_.midi.find(*take_.source)->sequence;
            controls_.ppq = written.ppq;
            controls_.length = written.length;
            controls_.controls = written.controls;
        }
        for (std::int64_t from = x.from; from < x.to;) {
            const std::int64_t to = std::min(x.to, clock_.nextWrap(from));
            SUPPLE_TRY(midi_ ? laySpanMidi(from, to) : laySpanAudio(from, to));
            if (once_) break;  // silent after its pass, or held after the wrap
            from = to;
        }
        if (once_ && heard() && playedTo_ < x.to) {
            if (ended_) endPeriod(trail_.now.played);
            silent.lay(playedTo_, x.to, next());
        }
        return {};
    }

  private:
    // Whether the track's instrument hears its events.
    bool heard() const { return !events_.empty() && !ownPlugins_; }
    const Stretch& stretch() const { return stretches_[index_]; }
    const Stretch* next() const {
        return index_ + 1 < stretches_.size() ? &stretches_[index_ + 1] : nullptr;
    }

    // Whether its loop repeats a part of its content, which an item can't: each pass is one.
    bool passes() const { return window_.looping && !window_.begins; }
    Status checkPasses() const {
        const std::int64_t frames = stretch().to - stretch().from;
        const double lasts =
            midi_ ? clock_.beatOfFrame(stretch().to) - clock_.beatOfFrame(stretch().from)
                  : double(frames) / clock_.rate();
        if (lasts / window_.length <= kMaxLaidPasses &&
            (midi_ || time::samplesAt(window_.length, clock_.rate()) > 0))
            return {};
        return tooManyPasses(clipId_.str(), path_);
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
        playedTo_ = from;
        // The next launch's own beat where it is exact.
        double end = clock_.beatAt(double(songEnd));
        if (to == stretch().to && next() && next()->launch && next()->launch->anchor == songEnd)
            end = next()->launch->anchorBeat;
        if (once_) {
            if (played < -kBeatSlack || played >= clip_.length - kBeatSlack) return {};
            if (const double over = launch.anchorBeat + clip_.length; over < end - kBeatSlack) {
                end = over;
                ended_ = true;
                to = from + clock_.samplesBetween(start, over);
            }
        }
        playedTo_ = to;
        // Of a pass that begins less than a sample before the end, nothing was heard.
        if (const double pass = launch.anchorBeat +
                                std::floor((end - launch.anchorBeat) / clip_.length) * clip_.length;
            pass > start && !clock_.playsBefore(pass, end))
            end = pass;
        double phase = positiveMod(played, clip_.length);
        double pass = std::floor(played / clip_.length);
        if (clip_.length - phase <= kBeatSlack) phase = 0, ++pass;
        // What its passes left by here, as a start of its player finds it (launcher.md).
        detail::HeardControls& held = place().played;
        rest(held);
        if (pass != 0) {
            play(held, 0, clip_.length);
            endPeriod(held);
        }
        play(held, 0, phase);
        const double landed = clock_.timelineBeat(from, start);
        if (single_) return layPart({landed, landed + (end - start), phase, true}, to);
        for (double beat = start; beat < end - kBeatSlack; phase = 0) {
            const double until = std::min(end, beat + (clip_.length - phase));
            const double at = landed + (beat - start);
            const bool last = once_ || until >= end - kBeatSlack;
            SUPPLE_TRY(layPeriod({at, at + (until - beat), phase, loopsContent_},
                                 last ? std::optional(to) : std::nullopt));
            beat = until;
            if (last) break;
            endPeriod(held);
        }
        return {};
    }

    // One MIDI item to be: the timeline's beats it covers, where in the clip's period it begins,
    // whether it repeats its content, the controllers it needs beside its own, at its start and at
    // its end, and whether a switch ends it there.
    struct Part {
        double from, to, phase;
        bool loop;
        std::vector<midi::Control> starts = {}, leaves = {};
        bool switched = false;
        double span() const { return to - from; }
    };

    // Lays `part`, which is of one period: as one item, or as one for each pass in it.
    Status layPeriod(Part part, std::optional<std::int64_t> end) {
        const double length = window_.length;
        for (const Part all = part; passes() && part.from < all.to - kBeatSlack;) {
            const double next = (std::floor((part.phase + kBeatSlack) / length) + 1) * length;
            part.to = part.from + (next - part.phase);
            if (part.to >= all.to - kBeatSlack) {
                part.to = all.to;
                break;
            }
            SUPPLE_TRY(layPart(part));
            part = {part.to, all.to, next, false};
        }
        return layPart(part, end);
    }
    // Where in the content, from where its take begins, the clip is at `phase` of its period.
    double contentAt(double phase) const {
        if (!passes()) return phase;
        const double pass = std::floor((phase + kBeatSlack) / window_.length);
        return window_.from + std::max(0., phase - pass * window_.length);
    }

    // Lays `part`, and what has to change at its end where that is the stretch's or a one-shot's at
    // running frame `end`. An item that repeats would play those controllers in every pass: its
    // first or its last then becomes an item of its own.
    Status layPart(Part part, std::optional<std::int64_t> end = {}) {
        part.switched = edges_.fadeOut && end == stretch().to;
        double pass = part.loop ? content_ - contentPhase(part.phase) : part.span();
        const auto repeats = [&] { return clock_.playsBefore(part.from + pass, part.to); };
        for (;; pass = content_) {
            part.starts = lacking(part);
            if (part.starts.empty() || !repeats() || recurs(part)) break;
            SUPPLE_TRY(layHead(part, pass));
        }
        if (!end || !heard()) {
            goThrough(place(), part);
            return layMidi(part);
        }
        ControlTrail::Place after = trail_.now;
        goThrough(after, part);
        part.leaves = leavingAt(after, *end);
        if (!part.leaves.empty() && repeats()) {
            part.leaves.clear();
            double head = pass;
            while (clock_.playsBefore(part.from + head + content_, part.to)) head += content_;
            SUPPLE_TRY(layHead(part, head));
            return layPart(part, end);
        }
        for (const midi::Control& c : part.leaves) after.laid.hear(c);
        trail_.now = std::move(after);
        return layMidi(part);
    }
    // Lays the first `span` beats of `part`, which keeps the rest.
    Status layHead(Part& part, double span) {
        Part head = part;
        head.to = part.from + span;
        head.switched = false;
        goThrough(place(), head);
        part.from = head.to;
        part.phase = positiveMod(part.phase + span, clip_.length);
        if (clip_.length - part.phase <= kBeatSlack) part.phase = 0;
        if (part.phase <= kBeatSlack) endPeriod(place().played);
        part.starts.clear();
        return layMidi(head);
    }

    // The place in the content, in clip beats, at `phase` of the period.
    double contentPhase(double phase) const {
        const double at = positiveMod(take_.startOffset / playrate() + phase, content_);
        return content_ - at <= kBeatSlack ? 0 : at;
    }
    double playrate() const { return take_.playrate > 0 ? take_.playrate : 1.0; }

    ControlTrail::Place& place() { return ownPlugins_ ? own_.now : trail_.now; }

    // What the clip plays over `span` beats of its passes from `phase` on.
    void play(detail::HeardControls& held, double phase, double span) const {
        bool whole = false;
        while (span > kBeatSlack) {
            const double part = std::min(span, clip_.length - phase);
            const bool all = part >= clip_.length - kBeatSlack;
            if (!all || !whole)  // one whole pass leaves what the next one does
                hear(held, phase, phase + part);
            whole = whole || all;
            span -= part;
            phase = 0;
            if (span > kBeatSlack) endPeriod(held);
        }
    }
    // What goes back to rest where a pass has come to its end.
    void endPeriod(detail::HeardControls& held) const {
        hear(held, clip_.length, std::numeric_limits<double>::infinity());
    }
    void hear(detail::HeardControls& held, double from, double to) const {
        for (const detail::ClipEvent& e : events_)
            if (e.beat >= from - kBeatSlack && e.beat < to - kBeatSlack &&
                e.event.kind == host::Event::Kind::Midi)
                held.hear(detail::controlOf(e.event.midi));
    }

    // `part` is played, and laid as it is.
    void goThrough(ControlTrail::Place& at, const Part& part) const {
        play(at.played, part.phase, part.span());
        hearItem(at.laid, part, false);
    }
    // What the item that `part` is laid as plays, or only at its start.
    void hearItem(detail::HeardControls& laid, const Part& part, bool start) const {
        if (ownPlugins_) laid = {};  // each item has plug-ins of its own
        if (events_.empty()) return;
        const Written item = written(part);
        detail::placeControls(
            item.controls,
            {item.offset, playrate(), double(item.controls.length) / item.controls.ppq}, part.loop,
            part.span(), [&](double beat, const midi::Control& c, detail::Moves moves) {
                if (start && beat > kBeatSlack) return detail::Placed::Enough;
                if (beat >= part.span() - kBeatSlack && moves != detail::Moves::End)
                    return detail::Placed::Past;
                laid.hear(c);
                return detail::Placed::Within;
            });
    }

    // The controllers that `part` needs at its start beside those that its item has there itself.
    std::vector<midi::Control> lacking(const Part& part) {
        if (events_.empty()) return {};
        ControlTrail::Place start = place();
        hearItem(start.laid, part, true);
        hear(start.played, part.phase, part.phase + 2 * kBeatSlack);
        return ControlTrail::lacking(start);
    }

    // Whether each later pass of `part`'s content comes to its start with what `starts` says: it
    // may repeat them. A program isn't sent again, which would cut notes in some instruments.
    bool recurs(const Part& part) {
        if (std::any_of(part.starts.begin(), part.starts.end(), [](const midi::Control& c) {
                return c.kind == midi::ControlKind::ProgramChange;
            }))
            return false;
        detail::HeardControls now = place().played, later = now;
        play(later, part.phase, content_);
        const auto a = now.held(), b = later.held();
        return detail::changed(a, b).empty() && detail::changed(b, a).empty();
    }

    // What has to change at running frame `end`, where a piece ends: before the next stretch, and
    // where a wrap silences a one-shot.
    std::vector<midi::Control> leavingAt(ControlTrail::Place& after, std::int64_t end) const {
        if (end == stretch().to) return leaving(trail_, after, next(), end);
        if (!once_ || end != clock_.nextWrap(stretch().from)) return {};
        rest(after.played);
        return ControlTrail::lacking(after);
    }

    Status laySpanAudio(std::int64_t from, std::int64_t to) {
        const std::int64_t played = clock_.song(from) - stretch().launch->anchor;
        // A one-shot falls silent where a loop wraps, by the same fade as at a switch.
        const std::int64_t wrap = clock_.nextWrap(from);
        const bool silenced = once_ && to == wrap && wrap < in_.perf.frames;
        if (once_) {
            if (played < 0 || played >= samples_.period) return {};
            to = std::min(to, from + (samples_.period - played));
        }
        const auto leaves = [&](std::int64_t end) {
            return (end == stretch().to && edges_.fadeOut) || (silenced && end == wrap);
        };
        std::int64_t phase = positiveMod(played, samples_.period);
        if (single_) return layAudio(from, to, phase, true, from == stretch().from, leaves(to));
        for (std::int64_t f = from; f < to; phase = 0) {
            const std::int64_t end = std::min(to, f + (samples_.period - phase));
            const bool switched = leaves(end);
            // Switched just before its pass's end it plays on to it (playsOutBefore), and then, as
            // one with fades that is switched on that end, it has begun its next pass: the
            // crossfade long, from its fade-in.
            const std::int64_t left = samples_.period - (phase + (end - f));
            const bool plays = switched && left < playsOut_;
            const std::int64_t until = plays ? end + left : end;
            SUPPLE_TRY(
                layAudio(f, until, phase, loopsContent_, f == stretch().from, switched && !plays));
            if (!once_ && (plays || (switched && left == 0 && samples_.fades())))
                SUPPLE_TRY(layAudio(until, until, 0, loopsContent_, false, true));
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
        double startSec = 0;  // the same
        double phase = 0;     // into the clip's period at its start
        double span = 0;
        std::function<double(double)> envelopePos;
        const Part* part = nullptr;              // MIDI: what it is laid for
        std::optional<std::int64_t> frame = {};  // layPiece's
    };

    Result<Piece> piece(double position) const {
        auto shaped = itemFromClip(s_, clip_, take_, in_.track, position, path_, scales_);
        if (!shaped) return std::move(shaped).error();
        Piece p{std::move(shaped->item),
                position,
                s_.timeMap->secondsAt(position),
                0,
                0,
                {},
                nullptr,
                {}};
        p.item.fadeIn = p.item.fadeOut = {};  // each piece has its own
        // It was heard stretched as a loop, which only an item that loops is by itself.
        p.item.loop |= detail::SplicedTakes::loops(s_, clip_, in_.perf.sampleRate);
        return p;
    }

    Status layMidi(const Part& part) {
        auto p = piece(part.from);
        if (!p) return std::move(p).error();
        model::placeItem(s_, p->item, part.from, part.span());
        p->phase = part.phase;
        p->span = part.span();
        if (part.phase != 0)
            p->envelopePos = [phase = part.phase](double beat) { return beat - phase; };
        // Past its end an item's instrument isn't heard, so it fades out ahead of it.
        if (ownPlugins_ && part.switched) p->item.fadeOut = crossfade();
        p->item.loop |= part.loop;
        p->part = &part;
        SUPPLE_TRY(lay(*p, clip_.length));
        warnMismatch(*p);
        return {};
    }

    // The controllers of the item that `part` is laid as, and where in its source it begins.
    struct Written {
        midi::Sequence controls;
        double offset;  // source beats
    };
    Written written(const Part& part) const {
        Written w{controls_, take_.startOffset + contentAt(part.phase) * playrate()};
        if (part.starts.empty() && part.leaves.empty()) return w;
        midi::Sequence& seq = w.controls;
        // The ticks it plays: from the first at its start or after it to the last before its end.
        constexpr double kTickSlack = 1e-4;
        const double length = double(seq.length) / seq.ppq, perBeat = playrate() * seq.ppq;
        double whole = part.loop ? std::floor(w.offset / length) * length : 0;
        const double begins = (w.offset - whole) * seq.ppq;
        auto first = static_cast<std::int64_t>(std::ceil(begins - kTickSlack));
        auto last = static_cast<std::int64_t>(std::ceil(begins + part.span() * perBeat)) - 1;
        while (last > first &&
               !clock_.playsBefore(part.from + (double(last) - begins) / perBeat, part.to))
            --last;
        last = std::max(first, last);
        const bool onTick = std::abs(begins - double(first)) <= kTickSlack;
        if (part.loop && first >= seq.length) {
            first = 0;
            last -= seq.length;
            whole += length;
        }
        if (onTick) w.offset = whole + double(first) / seq.ppq;
        // At its start before what the clip itself plays there, at its end after it: of one tick's
        // values the last one counts.
        std::vector<midi::Control> controls;
        for (midi::Control c : part.starts) {
            c.tick += first;
            controls.push_back(c);
        }
        controls.insert(controls.end(), seq.controls.begin(), seq.controls.end());
        if (!part.leaves.empty()) {
            const std::int64_t at = std::max(first, last - ControlLayer::lastTick(part.leaves));
            // It ends with these, wherever its clip would have moved them later: an item lets go of
            // what its source moves behind its end.
            std::erase_if(controls, [&](const midi::Control& c) {
                return c.tick > at && std::any_of(part.leaves.begin(), part.leaves.end(),
                                                  [&](const midi::Control& left) {
                                                      return detail::sameController(left, c);
                                                  });
            });
            for (midi::Control c : part.leaves) {
                c.tick += at;
                controls.push_back(c);
            }
        }
        midi::spreadParameters(controls);
        seq.controls = std::move(controls);
        if (!part.loop) seq.length = std::max(seq.length, seq.controls.back().tick + 1);
        seq.canonicalize();
        return w;
    }

    // Those into the notes of the take laid for `part`: into a copy where clips or other items
    // share them.
    void writeControls(Id laid, const Part& part) {
        model::EditTxn& t = app_.txn();
        Written item = written(part);
        Id source = *app_.view().takes.find(laid)->source;
        model::MidiSource notes = *app_.view().midi.find(source);
        notes.sequence.controls = std::move(item.controls.controls);
        notes.sequence.length = item.controls.length;
        if (std::exchange(notes.pooled, false))
            source = t.create(std::move(notes));
        else
            t.modify<model::MidiSource>(source,
                                        [&](model::MidiSource& x) { x = std::move(notes); });
        t.modify<model::Take>(laid, [&](model::Take& x) {
            x.source = source;
            x.startOffset = item.offset;
        });
    }

    // Running frames [from, to), its content starting `phase` samples in. `first`: the stretch
    // begins with it. `switched`: a switch ends it.
    Status layAudio(std::int64_t from, std::int64_t to, std::int64_t phase, bool loop, bool first,
                    bool switched) {
        const std::int64_t endPhase = phase + (to - from), start = clock_.start();
        const Ending ending = endingOf(to, endPhase, switched);
        std::int64_t end = to;
        std::vector<LaidFade> fades = samples_.of(double(start + from - phase));
        const auto fadesOut = [&](std::int64_t at) {
            fades.push_back({double(start + at), double(start + at + fade()), {}, true});
            end = at + fade();
        };
        if (ending == Ending::ClipFade) end = from + (samples_.period - phase);
        // What fades out by itself after a switch does so until another one, or a wrap.
        if (const std::int64_t gone = goneAfter(to);
            ending == Ending::ClipFade && switched && gone < end - fade())
            fadesOut(gone);
        if (ending == Ending::Crossfade) fadesOut(to);
        // On a pass's start its own fade-in stands in for the switch's.
        if (first && edges_.fadeIn && !(phase == 0 && samples_.fadeIn > 0))
            fades.push_back({double(start + from), double(start + from + fade()), {}, false});
        if (!passes()) return layPiece(from, end, phase, {}, loop, fades);
        const std::int64_t pass = time::samplesAt(window_.length, clock_.rate());
        const std::int64_t begins = time::samplesAt(window_.from, clock_.rate());
        while (from < end) {
            const std::int64_t in = phase % pass, next = std::min(end, from + (pass - in));
            SUPPLE_TRY(layPiece(from, next, phase, begins + in, false, fades,
                                next == from + (pass - in) ? window_.length : 0));
            phase += next - from;
            from = next;
        }
        return {};
    }

    // `frame`: how many frames into its audio, as it is played, it begins, if its period doesn't
    // tell. `pass`: how long the pass of the clip's loop lasts that ends with it, if one does.
    Status layPiece(std::int64_t from, std::int64_t end, std::int64_t phase,
                    std::optional<std::int64_t> frame, bool loop,
                    const std::vector<LaidFade>& fades, double pass = 0) {
        const double rate = clock_.rate();
        const double position = clock_.beatOfFrame(from);
        auto p = piece(position);
        if (!p) return std::move(p).error();
        const double startSec = double(clock_.start() + from) / rate;
        double endSec = double(clock_.start() + end) / rate;
        const bool ends = phase + (end - from) == samples_.period;
        if (ends || pass > 0) {
            // By less than a frame, where the period or the pass really ends: from there its audio
            // goes back. (Half way between two it ends just on the side that the clip did. A pass
            // is no longer than its frames, as SplicedTakes::playedOnce has it.)
            const double period =
                ends ? startSec + clip_.length - double(phase) / rate
                     : endSec + std::min(0., pass - double(time::samplesAt(pass, rate)) / rate);
            for (const double by : {0., -1e-5, 1e-5})
                if (time::samplesAt(period + by / rate, rate) == clock_.start() + end) {
                    endSec = period + by / rate;
                    break;
                }
        }
        model::placeItemSeconds(s_, p->item, startSec, endSec);
        p->startSec = startSec;
        p->phase = double(phase) / rate;
        p->span = double(end - from) / rate;
        p->envelopePos = [map = clock_.map(), startSec, position, at = p->phase](double seconds) {
            return map->beatAt(startSec + seconds - at) - position;
        };
        p->item.loop |= loop;
        p->frame = frame;
        SUPPLE_TRY(lay(*p, double(samples_.period) / rate));
        if (!layFades(app_.txn(), *Id::parse(done_.items.back()), fades, rate) &&
            !std::exchange(fadeGiven_, true))
            ctx_.warn("launch.commit.fade",
                      clipId_.str() + " on " + in_.track.str() +
                          " fades in more ways than an item can at a switch, and the volume "
                          "envelope of its take is turned off: so its items have only a part of "
                          "those fades",
                      path_);
        return {};
    }

    std::int64_t fade() const { return clock_.switchFade(); }
    model::Fade crossfade() const {
        return {double(fade()) / clock_.rate(), model::FadeShape::Linear, 0.0};
    }

    // Where what still goes out after running frame `at` is over at the latest: at the next wrap,
    // or at the next switch that changes something.
    std::int64_t goneAfter(std::int64_t at) const {
        std::int64_t gone = clock_.nextWrap(at);
        const auto rests = [](const Stretch& x) { return !x.playsClip(); };
        for (std::size_t i = index_ + 1; i < stretches_.size(); ++i) {
            const Stretch &before = stretches_[i - 1], &x = stretches_[i];
            if (x.from <= at || (rests(before) && rests(x) && !before.launch == !x.launch))
                continue;
            gone = std::min(gone, x.from);
            break;
        }
        return gone < in_.perf.frames ? gone : std::numeric_limits<std::int64_t>::max();
    }

    enum class Ending { Cut, Crossfade, ClipFade };
    // A switch whose crossfade would reach the pass's fade-out lets that fade
    // stand in, to the pass's end; one on a pass's end goes out in the next pass,
    // laid by the caller; else it crossfades. The capture's end inside the
    // fade-out plays it out.
    Ending endingOf(std::int64_t to, std::int64_t endPhase, bool switched) const {
        if (!samples_.fades()) return switched ? Ending::Crossfade : Ending::Cut;
        if (!switched)
            return to == stretch().to && to == in_.perf.frames && samples_.fadingOut(endPhase)
                       ? Ending::ClipFade
                       : Ending::Cut;
        if (samples_.fadeOut > 0 && endPhase > 0 && endPhase < samples_.period &&
            endPhase + fade() > samples_.period - samples_.fadeOut)
            return Ending::ClipFade;
        return endPhase == samples_.period ? Ending::Cut : Ending::Crossfade;
    }

    // The item's takes with their envelopes. On an item a take's envelopes run
    // once, so a piece that passes the clip's period, or starts inside it, takes
    // them windowed from the phase heard, pass after pass; its take FX's always.
    Status lay(Piece& p, double period) {
        const double tolerance = 1e-9 * std::max(1.0, period);
        const bool passes =
            (p.item.loop && p.phase + p.span > period + tolerance) || p.phase > tolerance;
        auto copied = copyTakesFor(
            app_.txn(), s_, clip_.takes, in_.pooled, p.envelopePos, path_,
            fxEnvelopesFromClip(s_, scales_, clip_.kind, p.position, p.phase, period, p.span),
            passes ? takeEnvelopesFromClip(s_, clip_.kind, p.position, p.phase, period, p.span)
                   : FxEnvelopeMap{});
        if (!copied) return std::move(copied).error();
        // (Of passes in seconds, as those of the player are, each a whole number of frames long.)
        double content = midi_ ? contentAt(p.phase) : p.phase;
        if (p.frame)
            content =
                window_.from +
                double(*p.frame - time::samplesAt(window_.from, clock_.rate())) / clock_.rate();
        const double audio = model::loopSeconds(s_, clip_, take_);
        for (const Id id : *copied)
            app_.txn().modify<model::Take>(id, [&](model::Take& take) {
                if (model::activeWarp(take))
                    model::rebaseAudioTake(take, content, audio);
                else
                    moveInto(take, p, content);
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
        if (p.part && !(p.part->starts.empty() && p.part->leaves.empty()))
            writeControls(*p.item.activeTake, *p.part);
        nameItemFromClip(app_.txn(), clip_, p.item);
        done_.items.push_back(app_.txn().create(std::move(p.item), clipId_).str());
        return {};
    }

    // Moves a take to where the piece starts in it, `content` on. An item hears the frame before a
    // half or the one after by where it lies, and the player rounds where the take begins and how
    // far into it the piece does each for itself: this one hears the frame that the clip did.
    void moveInto(model::Take& take, const Piece& p, double content) const {
        const double rate = clock_.rate(), frame = variantOf(take).speed() / rate;
        const auto heard =
            detail::firstFrame(take, 0, rate) + (p.frame ? *p.frame : std::llround(p.phase * rate));
        take.startOffset += content * (take.playrate > 0 ? take.playrate : 1.0);
        if (midi_) return;
        const auto off = [&] { return heard - detail::firstFrame(take, p.startSec, rate); };
        const std::int64_t by = off();
        if (by == 0) return;
        take.startOffset += double(by) * 1e-5 * frame;
        if (off() != 0) take.startOffset = double(heard) * frame;
    }

    // A clip played as written says when its key is not the project's under the
    // item, once for the stretch however many items it is laid as.
    void warnMismatch(const Piece& p) {
        if (follow_ != model::ClipFollow::None || mismatchGiven_) return;
        detail::ContextMismatch what;
        const auto note =
            detail::mismatchNote(s_, clipId_, clip_, p.position, p.span, p.phase, path_, &what);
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
    ControlTrail& trail_;
    TakeControls& own_;
    CommitDone& done_;
    const model::Session s_;  // (once: a view held at a change copies all it holds)
    const model::ScaleOf scales_;
    const Id clipId_;
    const model::Clip& clip_;
    const model::Take& take_;
    const bool midi_, once_;
    const ClipSamples samples_;
    const std::string path_;
    static constexpr double kBeatSlack = 1e-9;
    model::ClipWindow window_;
    bool single_ = false, loopsContent_ = false, mismatchGiven_ = false;
    std::int64_t playsOut_ = 0;              // playsOutBefore
    double content_ = 0;                     // contentLength
    midi::Sequence controls_;                // of its take, without the notes
    std::vector<detail::ClipEvent> events_;  // of its period; none for a muted clip or audio
    bool ownPlugins_ = false;                // they go to an instrument of its take
    std::int64_t playedTo_ = 0;              // the running frame its last span ends on
    bool ended_ = false;                     // a one-shot's pass came to its end there
    bool fadeGiven_ = false;                 // it was said that a fade is missing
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
          cutter_(ctx, in) {}

    Result<bool> run() {
        if (std::none_of(stretches_.begin(), stretches_.end(),
                         [](const Stretch& x) { return x.launch != nullptr; }))
            return false;
        done_.tracks.push_back(in_.track.str());
        ControlTrail trail(app_, in_);
        TakeControls own;
        const auto rounds = roundsOf(app_.view());
        SUPPLE_TRY(clearArrangement());
        keepRounds(rounds);
        trail.cleared();
        bool laidAudio = false;
        for (std::size_t i = 0; i < stretches_.size(); ++i) {
            const Stretch& x = stretches_[i];
            if (!x.playsClip()) own = {};
            if (!x.launch) {
                trail.arrangement(x.from, x.to);
                continue;
            }
            trail.reach(trail.now, x.from);
            // Whatever is launched, and a stop, begins with nothing of what was played before.
            rest(trail.now.played);
            rest(own.now.played);
            if (!x.playsClip()) {
                ControlLayer(app_, in_, trail, done_)
                    .lay(x.from, x.to, i + 1 < stretches_.size() ? &stretches_[i + 1] : nullptr);
                continue;
            }
            const Stretch* before = i ? &stretches_[i - 1] : nullptr;
            const bool silence =
                before && before->launch && (!before->playsClip() || heldAt(*before, x.from));
            const ClipLayer::Edges edges{.fadeIn = before && !silence,
                                         .fadeOut = x.to < in_.perf.frames && !heldAt(x, x.to)};
            SUPPLE_TRY(ClipLayer(ctx_, in_, stretches_, i, edges, trail, own, done_).run());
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

    // An item of the track that is stretched as a part of a round (SplicedTakes::goesRound): where
    // it lies, and where in the round it begins.
    struct Round {
        model::ItemSpan span;
        model::Take take;
        double from = 0;
        bool whole = false;  // each pass of it is the same (SplicedTakes::loops)
    };
    std::map<Id, Round> roundsOf(const model::Session& s) const {
        std::map<Id, Round> out;
        std::optional<model::TakeOwners> owners;
        std::optional<detail::SplicedTakes> spliced;
        for (const auto& e : s.items) {
            if (e.value->track != in_.track || !e.value->activeTake) continue;
            const Id take = *e.value->activeTake;
            if (!spliced) spliced.emplace(s, owners.emplace(s), in_.clock.rate());
            if (const auto from = spliced->goesRound(take))
                out[e.id] = {model::itemSpan(s, *e.value), *s.takes.find(take), *from,
                             spliced->loops(take)};
        }
        return out;
    }
    // Copies of a loop, one after the other, are stretched as one that goes round. What is left of
    // such a row goes on doing so by itself, from where in it it was: it sounds as before. One that
    // is longer than its audio ends with that, for as a loop it would begin again there.
    void keepRounds(const std::map<Id, Round>& before) {
        if (before.empty()) return;
        const model::Session s = app_.view();
        const auto now = roundsOf(s);
        for (const auto& e : s.items) {
            if (e.value->track != in_.track || !e.value->activeTake) continue;
            const model::Take& take = *s.takes.find(*e.value->activeTake);
            const auto is = now.find(e.id);
            if (is != now.end() && is->second.from != take.startOffset) continue;  // by a row
            const model::ItemSpan at = model::itemSpan(s, *e.value);
            const auto was = std::ranges::find_if(before, [&](const auto& entry) {
                const Round& round = entry.second;
                return round.take.source == take.source && model::sameSpeed(round.take, take) &&
                       at.startSec > round.span.startSec - 1e-6 &&
                       at.endSec < round.span.endSec + 1e-6;
            });
            if (was == before.end()) continue;
            const Round& round = was->second;
            const double loop = model::sourceSeconds(s, take), own = take.startOffset,
                         to = own + (at.endSec - at.startSec) * take.playrate,
                         from = round.from + (at.startSec - round.span.startSec) * take.playrate;
            const bool moved = !round.whole && std::abs(from - own) > 1e-9;
            if (is != now.end() && !moved) continue;
            const bool ends = !e.value->loop && to > loop + 1e-6;  // its audio, before it does
            const double silent = at.startSec + (loop - own) / take.playrate;
            if (ends && own > loop - 1e-6) continue;
            app_.txn().modify<model::Item>(e.id, [&](model::Item& x) {
                x.loop = true;
                if (ends) model::placeItemSeconds(s, x, at.startSec, silent);
            });
            if (const auto fades = fadesOf(s, *e.value, in_.clock.rate()); ends && !fades.empty())
                layFades(app_.txn(), e.id, fades, in_.clock.rate());
            if (moved)
                app_.txn().modify<model::Take>(*e.value->activeTake,
                                               [&](model::Take& x) { x.startOffset = from; });
        }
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
            // An item in the way names the launch that left the arrangement there.
            if (Status cleared = cutter_.clear(first.from, to, first.from > 0); !cleared) {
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
