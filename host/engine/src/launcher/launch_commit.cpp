// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_commit.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "app/song_place.h"
#include "commands/command_helpers.h"
#include "launcher/performance_layout.h"
#include "supple/model/audio_warp.h"

namespace supple::engine {

namespace {

// Gives the launches of `p`, which stays at its seconds, their beats in `now` for those in `was`.
void atSeconds(CapturedPerformance& p, const std::shared_ptr<const time::TimeMap>& was,
               const std::shared_ptr<const time::TimeMap>& now) {
    const PerformanceClock then(p, was), clock(p, now);
    for (CapturedLaunch& e : p.launches) {
        const std::int64_t song = clock.song(e.frame);
        if (song != e.anchor)
            e.anchorBeat += clock.beatAt(double(song)) - then.beatAt(double(song));
        else if (time::samplesAt(now->secondsAt(e.anchorBeat), p.sampleRate) != e.anchor)
            e.anchorBeat = clock.beatAt(double(song));
    }
}

// A performance on the beats it was heard on, in another tempo.
class OnBeats {
  public:
    OnBeats(const CapturedPerformance& perf, const model::Session& was, const model::Session& now)
        : perf_(perf), was_(was), now_(now), clock_(perf, was.timeMap) {
        for (const CapturedLaunch& e : perf.launches)
            if (samplesAt(*was.timeMap, e.anchorBeat) == e.anchor) exact_[e.anchor] = e.anchorBeat;
    }

    CapturedPerformance moved() const {
        CapturedPerformance p = perf_;
        p.start = start();
        p.frames = std::max<std::int64_t>(1, frame(perf_.frames));
        if (p.loop) p.loop = CapturedLoop{sample(p.loop->start), sample(p.loop->end)};
        for (CapturedLaunch& e : p.launches) {
            const std::int64_t song = clock_.song(e.frame);
            const std::int64_t into = song - e.anchor;
            e.frame = std::min(frame(e.frame), p.frames - 1);
            if (into != 0 && playsOn(e)) {
                // Audio at its own speed is as far into the clip as it was where it is first heard.
                e.anchor = sample(song) - into;
                e.anchorBeat = now_.timeMap->beatAt(double(e.anchor) / p.sampleRate);
            } else {
                e.anchor = samplesAt(*now_.timeMap, e.anchorBeat);
            }
        }
        return p;
    }

  private:
    std::int64_t samplesAt(const time::TimeMap& map, double beat) const {
        return time::samplesAt(map.secondsAt(beat), perf_.sampleRate);
    }
    // Where a song sample goes. One that a launch is anchored at has that launch's beat, which its
    // rounding to a sample would lose.
    std::int64_t sample(std::int64_t song) const {
        const auto it = exact_.find(song);
        return samplesAt(*now_.timeMap,
                         it != exact_.end() ? it->second : clock_.beatAt(double(song)));
    }
    std::int64_t start() const { return sample(perf_.start); }
    std::int64_t frame(std::int64_t f) const {
        const std::int64_t wrap = clock_.nextWrap(0);
        if (f < wrap) return sample(perf_.start + f) - start();
        const std::int64_t from = sample(perf_.loop->start), to = sample(perf_.loop->end);
        const std::int64_t passes = (f - wrap) / (perf_.loop->end - perf_.loop->start);
        return to - start() + passes * (to - from) + sample(clock_.song(f)) - from;
    }
    // Whether `e` plays audio that the new tempo did not stretch.
    bool playsOn(const CapturedLaunch& e) const {
        const auto id = e.clip ? Id::parse(*e.clip) : std::nullopt;
        const model::Clip* then = id ? was_.clips.find(*id) : nullptr;
        const model::Clip* clip = id ? now_.clips.find(*id) : nullptr;
        return then && clip && clip->kind == model::ClipKind::Audio && then->length == clip->length;
    }

    const CapturedPerformance& perf_;
    const model::Session &was_, &now_;
    PerformanceClock clock_;
    std::map<std::int64_t, double> exact_;
};

}  // namespace

CapturedPerformance performanceOf(const LaunchCapture& c, double rate, const model::Session& in) {
    CapturedPerformance p;
    p.sampleRate = rate;
    p.start = c.startSample;
    p.frames = c.frames;
    if (c.loop.active()) p.loop = CapturedLoop{c.loop.start, c.loop.end};
    for (const LaunchLogEntry& e : c.launches) {
        CapturedLaunch l;
        l.frame = e.runningFrame;
        l.track = e.track.str();
        l.action = actionName(e.action);
        if (e.action == LaunchLogEntry::Action::Clip) l.clip = e.clip.str();
        if (e.scene) l.scene = e.scene->str();
        l.anchor = e.anchorSample;
        l.anchorBeat = e.anchorBeat;
        p.launches.push_back(std::move(l));
    }
    if (!c.heardIn) return p;
    const auto& was = c.heardIn->timeMap;
    // A tempo that came in while it ran left the song at its seconds.
    atSeconds(p, was, was);
    if (was == in.timeMap) return p;
    if (detail::keepsBeats(in)) return OnBeats(p, *c.heardIn, in).moved();
    atSeconds(p, was, in.timeMap);
    return p;
}

std::vector<const CapturedLaunch*> heldLaunches(const CapturedPerformance& perf) {
    std::map<std::pair<std::string, std::int64_t>, const CapturedLaunch*> last;
    for (const CapturedLaunch& e : perf.launches) last[{e.track, e.frame}] = &e;
    std::vector<const CapturedLaunch*> out;
    for (const auto& [at, e] : last)
        if (at.second != 0 || e->action != "arrangement") out.push_back(e);
    return out;
}

bool holdsLaunches(const CapturedPerformance& perf) {
    const auto held = heldLaunches(perf);
    return std::any_of(held.begin(), held.end(),
                       [](const CapturedLaunch* e) { return e->action != "arrangement"; });
}

schema::Schema<CapturedPerformance> capturedPerformanceSchema() {
    constexpr double kFurthest = 140737488355328.0;  // 2^47
    const auto sample = schema::integer().range(0, kFurthest);
    auto launch =
        schema::object<CapturedLaunch>("captured_launch")
            .field("frame", &CapturedLaunch::frame, sample)
            .field("track", &CapturedLaunch::track, idArg("tr", "Track"))
            .field("action", &CapturedLaunch::action,
                   schema::enumeration<std::string>(
                       {{"clip", "clip"}, {"arrangement", "arrangement"}, {"stop", "stop"}}))
            .field("clip", &CapturedLaunch::clip, idArg("cl", "Clip"))
            .field("scene", &CapturedLaunch::scene, idArg("sc", "Scene"))
            // Before the song's start where a tempo came in that audio did not follow.
            .field("anchor", &CapturedLaunch::anchor,
                   schema::integer().range(-kFurthest, kFurthest))
            .field("anchor_beat", &CapturedLaunch::anchorBeat, schema::number())
            .build();
    auto loop = schema::object<CapturedLoop>("captured_loop")
                    .field("start", &CapturedLoop::start, sample)
                    .field("end", &CapturedLoop::end, sample)
                    .build();
    return schema::object<CapturedPerformance>("captured_performance")
        .field("sample_rate", &CapturedPerformance::sampleRate,
               schema::number().exclusiveMin(0).max(1536000))
        .field("start", &CapturedPerformance::start, sample)
        .field("frames", &CapturedPerformance::frames, sample)
        .field("loop", &CapturedPerformance::loop, loop)
        .field("launches", &CapturedPerformance::launches, schema::arrayOf(launch))
        .build();
}

namespace {

using TrackLaunches = std::map<Id, std::vector<const CapturedLaunch*>>;

// Every launch against the session as it is now.
Status checkLaunches(const model::Session& s, const CapturedPerformance& perf) {
    for (const CapturedLaunch& launch : perf.launches) {
        const std::string path = launchPath(perf, launch);
        const auto stale = [&](const std::string& what, const char* field) {
            return Error("launch.commit", what, path + field,
                         "the project changed since the performance was captured; undo the change, "
                         "or capture it again");
        };
        if (launch.frame >= perf.frames)
            return Error("launch.commit", "a launch after the capture's end", path + "/frame",
                         "frames run from 0 to the capture's frames");
        const auto track = Id::parse(launch.track);
        const model::Track* strip = track ? s.tracks.find(*track) : nullptr;
        if (!strip) return stale(launch.track + " no longer exists", "/track");
        if (strip->type != model::StripType::Channel)
            return stale(launch.track + " is no longer a channel", "/track");
        if (launch.action != "clip") continue;
        const auto id = launch.clip ? Id::parse(*launch.clip) : std::nullopt;
        const model::Clip* clip = id ? s.clips.find(*id) : nullptr;
        if (!clip) return stale(launch.clip.value_or("its clip") + " no longer exists", "/clip");
        if (clip->track != *track)
            return stale(*launch.clip + " is no longer " + launch.track + "'s", "/clip");
        if (!clip->activeTake || !s.takes.find(*clip->activeTake))
            return stale(*launch.clip + " has no take to lay down", "/clip");
    }
    return {};
}

// How far a stretch converter reads around a place, its history and lookahead:
// 0.25 s of song at most rate 1, scaled by the fastest rate above it.
std::int64_t converterReach(const model::Session& s, double sampleRate) {
    double fastest = std::max(1.0, s.project->playrate.rate);
    if (const auto envelope = model::activePlayrateEnvelope(s))
        for (const auto& point : model::effectivePoints(s, *envelope))
            fastest = std::max(fastest, point.value);
    return static_cast<std::int64_t>(
        std::ceil(0.25 * std::min(fastest, model::kMaxPlayrate) * sampleRate));
}

// A scene's launch: its clips started on one frame.
struct SceneStart {
    std::int64_t frame = 0;
    Id scene;
    auto operator<=>(const SceneStart&) const = default;
};
std::optional<SceneStart> sceneStart(const CapturedLaunch& launch) {
    const auto scene = launch.scene ? Id::parse(*launch.scene) : std::nullopt;
    if (!scene) return std::nullopt;
    return SceneStart{launch.frame, *scene};
}

// The section, created unless committing again writes it over itself.
Id writeSection(model::EditTxn& t, model::Region region) {
    const model::Session s = t.preview();
    for (const auto& e : s.regions)
        if (const model::Region& r = *e.value;
            r.section && r.timebase == region.timebase && r.name == region.name &&
            std::abs(r.start - region.start) <= 1e-9 && std::abs(r.end - region.end) <= 1e-9)
            return e.id;
    return t.create(std::move(region));
}

// A section for each scene launched whole: every clip launch.scene started,
// on one frame, still held there (a later launch of a track at that frame takes
// it over). It runs until one of its tracks is launched again, else to `end`.
// Clips launched one by one write none, however they line up.
std::vector<CommittedSection> writeSections(model::EditTxn& t, const CapturedPerformance& perf,
                                            const PerformanceClock& clock,
                                            const TrackLaunches& byTrack, double end) {
    std::map<SceneStart, std::size_t> given;
    for (const CapturedLaunch& launch : perf.launches)
        if (const auto key = sceneStart(launch)) ++given[*key];
    std::map<SceneStart, std::vector<const CapturedLaunch*>> holding;
    for (const auto& [track, launches] : byTrack)
        for (const CapturedLaunch* launch : launches)
            if (const auto key = sceneStart(*launch); key && launch->action == "clip")
                holding[*key].push_back(launch);
    const model::Session s = t.preview();
    std::vector<CommittedSection> sections;
    for (const auto& [key, started] : holding) {
        const model::Scene* scene = s.scenes.find(key.scene);
        if (!scene || started.size() != given[key]) continue;
        const CapturedLaunch* next = nullptr;
        for (const CapturedLaunch* launch : started)
            for (const CapturedLaunch* later : byTrack.at(*Id::parse(launch->track)))
                if (later->frame > key.frame && (!next || later->frame < next->frame)) next = later;
        model::Region region;
        region.start = clock.beatOfLaunch(*started.front());
        region.end = next ? clock.beatOfLaunch(*next) : end;
        if (!(region.end > region.start)) continue;
        region.name = scene->name;
        region.color = scene->color;
        region.section = true;
        const double from = region.start, to = region.end;
        sections.push_back({key.scene.str(), writeSection(t, std::move(region)).str(), from, to});
    }
    return sections;
}

// Whether a track launched a warped clip that repeats.
bool repeatsWarped(const model::Session& s, const std::vector<const CapturedLaunch*>& launches) {
    return std::ranges::any_of(launches, [&](const CapturedLaunch* launch) {
        if (launch->action != "clip") return false;
        const model::Clip& clip = *s.clips.find(*Id::parse(*launch->clip));
        return clip.mode == model::ClipMode::Loop &&
               model::activeWarp(*s.takes.find(*clip.activeTake));
    });
}

}  // namespace

Result<CommitDone> commitPerformance(Context& ctx, const CapturedPerformance& perf, bool pooled,
                                     bool stretched) {
    EngineApp& app = engine::app(ctx);
    if (perf.frames <= 0)
        return Error("launch.capture", "the capture holds no running time", "/performance/frames",
                     "launch.capture {on: true}, play and launch clips, then launch.commit");
    SUPPLE_TRY(checkLaunches(app.view(), perf));
    const PerformanceClock clock(perf, app.view().timeMap);  // a commit changes no tempo
    CommitDone done;
    done.from = clock.beatOfFrame(0);
    done.to = clock.beatOfFrame(perf.frames);
    if (!holdsLaunches(perf)) return done;

    TrackLaunches byTrack;
    for (const CapturedLaunch* launch : heldLaunches(perf))
        byTrack[*Id::parse(launch->track)].push_back(launch);
    done.sections = writeSections(app.txn(), perf, clock, byTrack, done.to);

    // Under a plan that kept the pitch, the audio laid or cut was read live
    // through stretch converters whose history the items' reading does not share.
    const std::int64_t reach = stretched ? converterReach(app.view(), perf.sampleRate) : 0;
    std::vector<std::string> audioTracks;
    for (const auto& [track, launches] : byTrack) {
        const bool warps = repeatsWarped(app.view(), launches);
        auto audio = layPerformanceTrack(ctx, {perf, clock, track, launches, pooled, reach}, done);
        if (!audio) return std::move(audio).error();
        if (stretched ? *audio : warps) audioTracks.push_back(track.str());
    }
    if (audioTracks.empty()) return done;
    std::string names;
    for (const std::string& track : audioTracks) names += (names.empty() ? "" : ", ") + track;
    ctx.warn(
        "launch.commit.stretched",
        (stretched ? "the master playrate kept the pitch during the performance: the audio laid or "
                     "cut on " +
                         names + " was read through stretch converters live"
                   : "a warped clip goes round without a break when it is launched, and an item is "
                     "stretched from its own start: so it is on " +
                         names) +
            ", so the committed items do not play it back bit for bit (render the capture with "
            "as_heard for that)",
        "/performance");
    done.stretched = std::move(audioTracks);
    return done;
}

}  // namespace supple::engine
