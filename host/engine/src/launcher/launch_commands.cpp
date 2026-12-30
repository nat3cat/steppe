// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's transport commands (ADR-0097): launch.clip,
// launch.scene, launch.stop, launch.arrangement and launch.state. What a
// track plays is transport state, not an edit: these are actions and a
// query, outside history.
#include "commands/command_helpers.h"
#include "launcher/clip_follow.h"
#include "launcher/launch_commit.h"
#include "launcher/scene_launch.h"
#include "supple/json/write.h"
#include "supple/model/launcher.h"
#include "supple/model/schemas.h"
#include "supple/time/timeline.h"

namespace supple::engine {

namespace {

struct LaunchTarget {
    std::string track;
    std::optional<std::string> clip;
};
struct LaunchDone {
    std::string action;
    std::vector<LaunchTarget> tracks;
    std::optional<double> beat, seconds;
    std::optional<bool> placing;
    bool started = false;
};
struct ClipArg {
    std::string clip;
};
struct SceneArg {
    std::string scene;
};
struct TrackArg {
    std::optional<std::string> track;
};
struct LaunchQueued {
    std::string action;
    std::optional<std::string> clip;
    std::optional<double> beat, seconds;
    std::optional<bool> placing;
};
struct LaunchTrackState {
    std::string track, plays;
    std::optional<std::string> clip;
    std::optional<double> position;
    std::optional<LaunchQueued> queued;
    std::optional<TrackLaunch::Followed> followed;
    std::optional<bool> followBudget;
};
struct LaunchStateResult {
    bool playing = false, capturing = false;
    std::optional<double> captureEnds;
    std::optional<bool> captureKept;
    std::optional<std::int64_t> captureVersion;
    bool unlogged = false;
    std::vector<LaunchTrackState> tracks;
};
struct CaptureArg {
    bool on = true;
    std::optional<model::LaunchQuantize> quantize;
};
struct CaptureDone {
    bool on = false;
    std::optional<double> from, to, endsAt;
    std::optional<std::int64_t> version;
    std::optional<std::vector<std::string>> warnings;
};
struct CommitArgs {
    bool pooled = false;
    std::optional<CapturedPerformance> performance;
    bool fromCapture = false;  // resolve filled it from the capture (not in the schema)
};

using Action = LaunchLogEntry::Action;
using TL = TrackLaunch;

Result<Engine*> runningEngine(EngineApp& app) {
    if (!app.engine())
        return Error("engine.stopped", "the real-time engine is not running", {},
                     "engine.start first");
    return app.engine();
}

model::LaunchQuantize quantizeOf(const model::Session& s, const model::Clip* clip) {
    if (clip && clip->quantize) return *clip->quantize;
    return s.project->launchQuantize;
}

// launch.follow_budget for a clip just launched whose follow the budget
// forced: the running plan's outcome for it.
void warnFollowBudget(EngineApp& app, model::Id track, model::Id clip, Context& ctx,
                      const std::string& path) {
    const Engine* engine = app.engine();
    const auto followed = engine ? engine->clipFollowed(track, clip) : std::nullopt;
    if (!followed || !followed->budget) return;
    ctx.warn(
        "launch.follow_budget",
        clip.str() + "'s context and the project's make too many pairs of places to follow " +
            (followed->followed == TrackLaunch::Followed::Key ? "the chords; it follows the key"
                                                              : "live; it plays as written"),
        path);
}

// What `ask` answers once it is known where the transport goes. Only a loop
// change leaves that open, until the callback's next cycle: then it is waited
// for and asked again, so that no caller has to win a race it cannot see.
template <class Ask>
auto onceSettled(Engine& engine, Ask&& ask) {
    auto answer = ask();
    if (answer || answer.error().code != "launch.later" || !engine.awaitTransport()) return answer;
    return ask();
}

// Where it applies, or that this is not known yet.
template <class Answer>
void say(Answer& out, const LaunchPlaced& placed, double rate) {
    if (placed.placing) {
        out.placing = true;
        return;
    }
    out.beat = placed.anchorBeat;
    out.seconds = double(placed.anchorSample) / rate;
}

// Places the requests on one target and, for a clip launched while
// stopped, starts the transport (it applies at the play start).
Result<LaunchDone> launchNow(EngineApp& app, Action action,
                             const std::vector<LaunchRequest>& requests,
                             model::LaunchQuantize quantize, const std::string& path) {
    auto engine = runningEngine(app);
    if (!engine) return std::move(engine).error();
    LaunchDone out;
    out.action = actionName(action);
    if (requests.empty()) return out;
    auto placed = onceSettled(**engine, [&] { return (*engine)->launch(requests, quantize); });
    if (!placed) {
        Error e = std::move(placed).error();
        e.path = path;
        return e;
    }
    for (const auto& r : requests)
        out.tracks.push_back({r.track.str(), r.action == Action::Clip
                                                 ? std::optional<std::string>(r.clip.str())
                                                 : std::nullopt});
    const double rate = (*engine)->config().sampleRate;
    say(out, *placed, rate);
    if (action == Action::Clip && !(*engine)->transport().playing) {
        auto played = app.transport().play();
        if (!played) return std::move(played).error();
        out.started = true;
    }
    return out;
}

Status refuseFrozen(const model::Session& s, Id track, const std::string& path) {
    if (s.tracks.find(track)->freeze) return trackFrozen(track, path);
    return {};
}

// launch.stop and launch.arrangement: one track, or every track the
// running plan gives clips that `wanted` selects.
Result<LaunchDone> toAll(EngineApp& app, Context&, Action action, const TrackArg& a,
                         const std::function<bool(const TrackLaunch&)>& wanted) {
    auto engine = runningEngine(app);
    if (!engine) return std::move(engine).error();
    const model::Session s = app.view();
    std::vector<LaunchRequest> requests;
    if (a.track) {
        auto id = existing<model::Track>(s, *a.track, "/track");
        if (!id) return std::move(id).error();
        const model::Track& tr = *s.tracks.find(*id);
        // A frozen track already follows the arrangement.
        if (tr.freeze) return LaunchDone{std::string(actionName(action)), {}, {}, {}, false};
        const auto state = (*engine)->launchState();
        const bool hasClips =
            std::any_of(state.begin(), state.end(), [&](const auto& t) { return t.track == *id; });
        if (!hasClips) {
            if (action == Action::Arrangement)  // it follows it already
                return LaunchDone{std::string(actionName(action)), {}, {}, {}, false};
            return Error("launch.track", id->str() + " has no clips in the running plan", "/track",
                         "a track without clips follows the arrangement; mute it to silence it");
        }
        requests.push_back({*id, action, {}, {}});
    } else {
        for (const TrackLaunch& t : (*engine)->launchState())
            if (wanted(t)) requests.push_back({t.track, action, {}, {}});
    }
    const model::LaunchQuantize q = quantizeOf(s, nullptr);
    return launchNow(app, action, requests, q, a.track ? "/track" : "");
}

// The capture's span on the timeline, laid out linearly, in beats.
CaptureDone captureDone(EngineApp& app, Engine& engine) {
    CaptureDone out;
    const auto capture = engine.launchCapture();
    if (!capture) return out;
    out.on = capture->on;
    const double rate = engine.config().sampleRate;
    const time::TimeMap& tm = capture->heardIn ? *capture->heardIn->timeMap : *app.view().timeMap;
    out.from = tm.beatAt(double(capture->startSample) / rate);
    out.to = tm.beatAt(double(capture->startSample + capture->frames) / rate);
    out.endsAt = capture->endsBeat;
    if (capture->placed) out.version = static_cast<std::int64_t>(capture->version);
    return out;
}

schema::Schema<CommitArgs> commitArgsSchema() {
    return schema::object<CommitArgs>("launch_commit_args")
        .field("pooled", &CommitArgs::pooled,
               schema::boolean().doc("Share the clips' MIDI with the items (pooled) instead of "
                                     "copying it; an item that needs controllers of its own "
                                     "still gets a copy"))
        .defaultValue(false)
        .omitIfDefault()
        .field("performance", &CommitArgs::performance,
               capturedPerformanceSchema().doc(
                   "What history records; launch.commit fills it from the capture"))
        .build();
}

std::string playsName(TrackLaunch::Plays p) {
    using P = TrackLaunch::Plays;
    return p == P::Clip      ? "clip"
           : p == P::Held    ? "held"
           : p == P::Stopped ? "stopped"
                             : "arrangement";
}

schema::Schema<LaunchDone> launchDoneSchema() {
    auto target = schema::object<LaunchTarget>("launch_target")
                      .field("track", &LaunchTarget::track)
                      .field("clip", &LaunchTarget::clip)
                      .build();
    return schema::object<LaunchDone>("launch_done")
        .field("action", &LaunchDone::action)
        .field("tracks", &LaunchDone::tracks, schema::arrayOf(target))
        .field("beat", &LaunchDone::beat)
        .field("seconds", &LaunchDone::seconds)
        .field("placing", &LaunchDone::placing)
        .field("started", &LaunchDone::started)
        .build();
}

const char* kWhen =
    "It applies at the next quantize boundary (the clip's quantize, else the project's "
    "launch_quantize) at or after the earliest moment every track can still take it: about "
    "one device block ahead for a track the audio callback runs, about the render-ahead "
    "(0.2 s) for one the renderer runs. beat and seconds give that song position. A computer "
    "too busy to reach the boundary takes the next one: until that is found, placing is true "
    "instead, and launch.state gives beat and seconds afterwards. While the "
    "transport is stopped it applies at the play position when playing starts.";

std::vector<cmd::ErrorSpec> commonErrors() {
    return {{"engine.stopped", "the engine is not running", "engine.start first"},
            {"launch.clip", "the running plan has no player for the clip",
             "wait for the edit to reach the engine, then launch again"},
            {"launch.queue", "too many launches are waiting", "wait for them to play"},
            {"launch.later", "it is not known yet where playback goes: the device does not run",
             "launch again in a moment"}};
}

Result<LaunchDone> launchClip(const ClipArg& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Clip>(s, a.clip, "/clip");
    if (!id) return std::move(id).error();
    const model::Clip& clip = *s.clips.find(*id);
    SUPPLE_TRY(refuseFrozen(s, clip.track, "/clip"));
    auto done = launchNow(app, Action::Clip, {{clip.track, Action::Clip, *id, {}}},
                          quantizeOf(s, &clip), "/clip");
    if (done) warnFollowBudget(app, clip.track, *id, ctx, "/clip");
    return done;
}

void addLaunchClip(cmd::Registry& registry) {
    Command<ClipArg, LaunchDone> c("launch.clip", Kind::Action);
    c.summary = "Play a clip on its track from the next quantize boundary.";
    c.description =
        std::string(kWhen) +
        " Launching while stopped starts the transport. The track leaves the "
        "arrangement (or the clip it played) there: its sounding notes end and "
        "audio crossfades over 5 ms. A clip whose follow is not none follows the project's "
        "key or chords live, as it would laid there (launch.state says how); "
        "launch.follow_budget warns when its context and the project's are too varied to "
        "follow fully (a chords clip then follows its key, else it plays as written).";
    c.tags = {"clip launcher", "transport"};
    c.args = schema::object<ClipArg>("launch_clip_args")
                 .field("clip", &ClipArg::clip, idArg("cl", "Clip"))
                 .build();
    c.result = launchDoneSchema();
    c.errors = commonErrors();
    c.errors.push_back({"track.frozen", "the clip's track is frozen", "track.unfreeze first"});
    c.examples = {{"While stopped", j(R"({"clip": "cl_1"})"),
                   j(R"({"action": "clip", "tracks": [{"track": "tr_1", "clip": "cl_1"}],
                            "beat": 0, "seconds": 0, "started": true})"),
                   "song_with_clip_running"}};
    c.run = launchClip;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<LaunchDone> launchScene(const SceneArg& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto scene = existing<model::Scene>(s, a.scene, "/scene");
    if (!scene) return std::move(scene).error();
    auto engine = runningEngine(app);
    if (!engine) return std::move(engine).error();
    const SceneLaunch selection = sceneLaunchRequests(s, *scene);
    for (const SceneLaunch::Frozen& left : selection.frozen)
        ctx.warn("track.frozen",
                 left.track.str() + " is frozen; its clip " + left.clip.str() + " was not launched",
                 "/scene");
    const auto& requests = selection.requests;
    if (requests.empty()) return sceneHasNoClip(*scene);
    auto done = launchNow(app, Action::Clip, requests, quantizeOf(s, nullptr), "/scene");
    if (done)
        for (const auto& r : requests) warnFollowBudget(app, r.track, r.clip, ctx, "/scene");
    return done;
}

void addLaunchScene(cmd::Registry& registry) {
    Command<SceneArg, LaunchDone> c("launch.scene", Kind::Action);
    c.summary = "Play every clip of a scene together at one boundary.";
    c.description =
        std::string(kWhen) +
        " All the scene's tracks switch at the same boundary, the project's launch_quantize. "
        "Tracks with no clip in the scene keep playing what they play. A frozen track is "
        "skipped with a track.frozen warning. Clips whose follow is not none follow live, with "
        "launch.follow_budget for each one the follow budget holds back.";
    c.tags = {"clip launcher", "transport", "scene"};
    c.args = schema::object<SceneArg>("launch_scene_args")
                 .field("scene", &SceneArg::scene, idArg("sc", "Scene"))
                 .build();
    c.result = launchDoneSchema();
    c.errors = commonErrors();
    c.errors.push_back({"launch.scene", "the scene has no clip that can play",
                        "add clips to the scene, or unfreeze their tracks"});
    c.examples = {{"While stopped", j(R"({"scene": "sc_1"})"),
                   j(R"({"action": "clip", "tracks": [{"track": "tr_1", "clip": "cl_1"}],
                            "beat": 0, "seconds": 0, "started": true})"),
                   "song_with_clip_running"}};
    c.run = launchScene;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<LaunchStateResult> launchState(const NoArgs&, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    // The engine's own capture, armed or running, may have a kept one beside it.
    const bool kept = app.captures().kept();
    const auto capture = app.captures().current();
    auto engine = runningEngine(app);
    if (!engine && !kept) return std::move(engine).error();
    LaunchStateResult out;
    if (capture) out.captureKept = kept;
    if (capture && capture->capture.placed)
        out.captureVersion = static_cast<std::int64_t>(capture->capture.version);
    if (!engine) return out;  // stopped: the kept capture alone
    out.capturing = (*engine)->launchCapturing();
    out.unlogged = (*engine)->launchesUnlogged();
    if (const auto own = (*engine)->launchCapture(); own && own->on)
        out.captureEnds = own->endsBeat;
    const double rate = (*engine)->config().sampleRate;
    out.playing = (*engine)->transport().playing;
    for (const TL& t : (*engine)->launchState()) {
        LaunchTrackState e;
        e.track = t.track.str();
        e.plays = playsName(t.plays);
        if (t.plays == TL::Plays::Clip || t.plays == TL::Plays::Held) e.clip = t.clip.str();
        e.position = t.position;
        if (t.queued) {
            LaunchQueued q;
            q.action = actionName(t.queued->request.action);
            if (t.queued->request.action == Action::Clip) q.clip = t.queued->request.clip.str();
            say(q, t.queued->placed, rate);
            e.queued = q;
        }
        e.followed = t.followed;
        if (t.followBudget) e.followBudget = true;
        out.tracks.push_back(std::move(e));
    }
    return out;
}

void addLaunchState(cmd::Registry& registry) {
    Command<NoArgs, LaunchStateResult> c("launch.state", Kind::Query);
    c.summary = "What each track with clips plays, and what it has queued.";
    c.description =
        "plays is arrangement, clip, held (a once clip past its length, silent) or stopped, "
        "as heard. position is the playing clip's place in its period, in beats for a MIDI "
        "clip and seconds for an audio clip. queued is a launch not heard yet, with the "
        "song position it applies at, or placing: true while that is being found. followed (none, "
        "key or chords) is what the clip it "
        "plays, else the one it has queued, follows by in the running plan; "
        "follow_budget: true when the follow budget forced that (a chords clip by its key, "
        "or any as written). Tracks without clips always follow the arrangement and are not "
        "listed. capturing: launch.capture is on; capture_ends: the beat a quantized "
        "end (launch.capture {on: false, quantize}) ends it on, until it does; capturing is "
        "true from launch.capture {on: true}, armed or running. capture_kept (when there is "
        "a capture): true while one is kept beside the engine's, from before an engine "
        "stop or a device restart, or the one a newer capture replaces once that hears a "
        "frame: both can hold at once. capture_version: the session version the capture "
        "launch.commit and render {performance: \"captured\"} take began on (its default "
        "version to render). unlogged: false until this engine has lost a launch's report "
        "from the audio path (a full queue), then true for the engine's life: the tracks' "
        "entries may then be stale, and no capture running then or begun since is as heard; "
        "restarting the audio clears it. With the engine stopped it answers for a kept capture "
        "(no tracks).";
    c.tags = {"clip launcher", "transport"};
    auto queued = schema::object<LaunchQueued>("launch_queued")
                      .field("action", &LaunchQueued::action)
                      .field("clip", &LaunchQueued::clip)
                      .field("beat", &LaunchQueued::beat)
                      .field("seconds", &LaunchQueued::seconds)
                      .field("placing", &LaunchQueued::placing)
                      .build();
    auto track = schema::object<LaunchTrackState>("launch_track_state")
                     .field("track", &LaunchTrackState::track)
                     .field("plays", &LaunchTrackState::plays)
                     .field("clip", &LaunchTrackState::clip)
                     .field("position", &LaunchTrackState::position)
                     .field("queued", &LaunchTrackState::queued, queued)
                     .field("followed", &LaunchTrackState::followed,
                            schema::enumeration<TrackLaunch::Followed>(
                                {{TrackLaunch::Followed::None, "none"},
                                 {TrackLaunch::Followed::Key, "key"},
                                 {TrackLaunch::Followed::Chords, "chords"}}))
                     .field("follow_budget", &LaunchTrackState::followBudget)
                     .build();
    c.result =
        schema::object<LaunchStateResult>("launch_state")
            .field("playing", &LaunchStateResult::playing)
            .field("capturing", &LaunchStateResult::capturing)
            .field("capture_ends", &LaunchStateResult::captureEnds)
            .field("capture_kept", &LaunchStateResult::captureKept)
            .field("capture_version", &LaunchStateResult::captureVersion, schema::integer().min(0))
            .field("unlogged", &LaunchStateResult::unlogged)
            .field("tracks", &LaunchStateResult::tracks, schema::arrayOf(track))
            .build();
    c.errors = {{"engine.stopped", "the engine is not running", "engine.start first"}};
    c.examples = {{"Before any launch", j("{}"), j(R"({"playing": false, "capturing": false,
                    "unlogged": false, "tracks": [{"track": "tr_1", "plays": "arrangement"}]})"),
                   "song_with_clip_running"}};
    c.run = launchState;
    addChecked(registry, std::move(c));
}

Result<CaptureDone> launchCapture(const CaptureArg& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    auto engine = runningEngine(app);
    if (!engine) return std::move(engine).error();
    std::optional<std::string> replaced;
    if (a.on && !(*engine)->launchCapturing()) {
        // A capture is a buffer until committed: a newer one replaces
        // it once it begins, said here (captureReplaceWarning, as a
        // client in-process reads it); the app keeps it until then.
        replaced = app.captures().replaceWarning();
        app.captures().keepRunning();
    }
    SUPPLE_TRY(onceSettled(**engine, [&] {
        return (*engine)->captureLaunches(a.on, a.on ? std::nullopt : a.quantize);
    }));
    CaptureDone out = captureDone(app, **engine);
    if (replaced) out.warnings = std::vector<std::string>{*replaced};
    return out;
}

void addLaunchCapture(cmd::Registry& registry) {
    Command<CaptureArg, CaptureDone> c("launch.capture", Kind::Action);
    c.summary = "Start or end capturing launches for the timeline.";
    c.description =
        "While on, every applied launch is kept with the running time it applied at (song "
        "time: under a master playrate, the song samples played), and what each track "
        "played when the capture began. on: true begins at the position "
        "heard now (stopped: where playing starts); on: false ends it there, or with "
        "quantize (other than none, while playing) at that quantize's next boundary, where "
        "a launch of every track with clips (a scene launch) made now would land; one "
        "track's launch can land a boundary earlier, and is then in the capture. It "
        "captures until it hears that boundary, and "
        "launches from there on are not in it. ends_at (launch.state's capture_ends): the "
        "beat of the sample it ends on, which launch.commit's to will be, unless the "
        "transport loop wrapped meanwhile (then the song's beat in the loop, while to runs "
        "on by running time). "
        "on: true before then cancels the end; another on: false replaces it. A stop, a "
        "seek or a loop change ends a capture that has run, ending or not; one that has "
        "not run begins again at the new position. launch.commit writes the capture onto "
        "the timeline. from and to: its span on the timeline in beats so far, laid out by "
        "running time. It runs through master playrate edits: the committed arrangement plays "
        "the same song positions, not the same durations, at another rate. While the pitch is "
        "kept it runs over launched audio and switches that cut arrangement audio too: its "
        "render (performance: \"captured\") is as heard, and launch.commit warns "
        "launch.commit.stretched where its items cannot play that audio back bit for bit.";
    c.tags = {"clip launcher", "transport", "recording"};
    c.args = schema::object<CaptureArg>("launch_capture_args")
                 .field("on", &CaptureArg::on)
                 .field("quantize", &CaptureArg::quantize,
                        model::launchQuantizeSchema().doc(
                            "on: false only: end at this quantize's next boundary (none, or "
                            "left out: now)"))
                 .build();
    c.result = schema::object<CaptureDone>("launch_capture")
                   .field("on", &CaptureDone::on)
                   .field("from", &CaptureDone::from)
                   .field("to", &CaptureDone::to)
                   .field("ends_at", &CaptureDone::endsAt)
                   .field("version", &CaptureDone::version, schema::integer().min(0))
                   .field("warnings", &CaptureDone::warnings)
                   .build();
    c.errors = {{"engine.stopped", "the engine is not running", "engine.start first"},
                {"launch.later", "it is not known yet where playback goes: the device does not run",
                 "end the capture again in a moment"}};
    c.examples = {{"While stopped", j(R"({"on": true})"),
                   j(R"({"on": true, "from": 0, "to": 0, "version": "<any>"})"),
                   "song_with_clip_running"}};
    c.run = launchCapture;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<CommitDone> launchCommit(const CommitArgs& a, Context& ctx) {
    if (!a.performance)
        return Error("launch.capture", "no performance has been captured", "/performance",
                     "launch.capture {on: true}, play and launch clips, then "
                     "launch.commit");
    // Played under a plan that kept the pitch: the capture says so;
    // a performance given is judged by the session's playrate.
    EngineApp& app = engine::app(ctx);
    const model::Session& s = app.view();
    bool stretched =
        s.project->playrate.preservePitch &&
        (s.project->playrate.rate != 1 || model::activePlayrateEnvelope(s).has_value());
    if (a.fromCapture)
        if (const auto kept = app.captures().current()) stretched = kept->capture.facts.stretched;
    auto done = commitPerformance(ctx, *a.performance, a.pooled, stretched);
    // Committed in this transaction's version: an undo of it makes
    // the capture uncommitted again.
    if (done && a.fromCapture)
        engine::app(ctx).captures().markCommitted(engine::app(ctx).txn().version());
    // The item commands it ran recorded their own resolved arguments
    // (item.split); history records this command's.
    ctx.setResolvedArgs(commitArgsSchema().encode(a));
    return done;
}

// Fills in the performance the caller left out: the engine's capture, or the one kept across an
// engine stop or a newer capture not yet begun (LaunchCaptures::current). A running one ends.
Status capturedPerformance(CommitArgs& a, Context& ctx) {
    if (a.performance) return {};
    EngineApp& app = engine::app(ctx);
    auto capture = app.captures().current();
    if (capture && !capture->kept && capture->capture.on) {
        if (capture->capture.endsBeat)
            return Error("launch.capture.ending",
                         "the capture ends at beat " +
                             json::formatDouble(*capture->capture.endsBeat) +
                             ", which has not been heard yet",
                         "",
                         "commit once launch.state says capturing is false, or "
                         "launch.capture {on: false} to end it now");
        (void)app.engine()->captureLaunches(false);
        capture = app.captures().current();
    }
    if (!capture || capture->capture.frames <= 0)
        return Error("launch.capture", "no performance has been captured", "",
                     "launch.capture {on: true}, play and launch clips, then "
                     "launch.commit");
    a.performance = performanceOf(capture->capture, capture->sampleRate, app.view());
    a.fromCapture = true;
    return {};
}

void addLaunchCommit(cmd::Registry& registry) {
    Command<CommitArgs, CommitDone> c("launch.commit", Kind::Edit);
    c.summary = "Write the captured performance onto the timeline as items.";
    c.description =
        "One undo step. The capture (launch.capture), or one kept across an engine stop or a "
        "device restart (with the engine stopped or started again), is laid out linearly "
        "from where it began, by running time, whatever the transport loop did: a launch heard "
        "s seconds "
        "into the capture lands s seconds after its start (under a master playrate, s "
        "seconds of song: the same song positions, not the same durations). On each track that "
        "left the "
        "arrangement, its clip, stopped and held stretches replace the arrangement there "
        "(its items are split, trimmed or removed); each clip becomes copies of its takes "
        "at the phase it was heard, its MIDI copied unless pooled, and the 5 ms switch "
        "crossfades become item fades; an audio clip's own fades go on its pieces' pass "
        "edges, standing in for a switch's as they did live; where an item needs more than "
        "one fade at an edge, or a part of one, the volume envelope of its take gets it "
        "(launch.commit.fade warns, naming the item, where that envelope is turned off or has "
        "automation items); a clip still fading out at the "
        "capture's end is laid to its pass's end, the track's items under that tail removed "
        "and the next one split with a 5 ms fade-in, and to says where it ends. Tracks that "
        "followed the "
        "arrangement are untouched, "
        "and so is the arrangement a loop repeated. A scene launched whole (launch.scene: "
        "every clip that could play started on one boundary) also writes a section named "
        "after it, from that boundary until one of its tracks is launched again or the "
        "capture ends, as scene.insert does; clips launched singly write none. The notes are "
        "laid as written; each laid MIDI take carries its clip's context and the follow the "
        "plan used for that clip (none, key or chords, after the per-clip budget), so the "
        "committed timeline sounds as the performance did and moves with the context track "
        "as a launched clip does (take.bake writes the sounding pitches). A clip played as "
        "written warns context.mismatch once, when its key (or, in the same "
        "key, chord) is not the project's under it, however many periods it is laid as. "
        "item.locked, clip.passes and clip.unsupported name the launch whose stretch "
        "met them (path /performance/launches/N). Under a master playrate that kept the "
        "pitch (the capture's, else the project's now), launched audio and arrangement audio "
        "a switch cut were read through stretch converters live, which the items do not "
        "share: it warns launch.commit.stretched naming those tracks, and the capture's "
        "render (performance: \"captured\", as_heard) is the exact one; so it is for a clip "
        "that repeats and has stretch markers, or that its take's playrate or pitch stretches "
        "unless its period is its whole content, once or more often, in whole samples: its items "
        "are stretched from their own start. A running "
        "capture ends first, unless a quantized end is pending (launch.capture.ending); the "
        "capture stays, so committing again writes it again over itself. performance is "
        "what history records: leave it out and launch.commit fills it from the capture.";
    c.tags = {"clip launcher", "recording", "item"};
    c.args = commitArgsSchema();
    auto section = schema::object<CommittedSection>("committed_section")
                       .field("scene", &CommittedSection::scene)
                       .field("region", &CommittedSection::region)
                       .field("start", &CommittedSection::start)
                       .field("end", &CommittedSection::end)
                       .build();
    auto mismatch = schema::object<CommittedMismatch>("committed_mismatch")
                        .field("clip", &CommittedMismatch::clip);
    detail::contextMismatchFields(mismatch);
    c.result = schema::object<CommitDone>("launch_commit")
                   .field("tracks", &CommitDone::tracks)
                   .field("items", &CommitDone::items)
                   .field("sections", &CommitDone::sections, schema::arrayOf(section))
                   .field("mismatches", &CommitDone::mismatches,
                          schema::arrayOf(mismatch.build())
                              .doc("Each launched stretch of a MIDI clip copied under a key that "
                                   "is not the clip's, as its context.mismatch warning says it."))
                   .field("stretched", &CommitDone::stretched,
                          schema::arrayOf(schema::string())
                              .doc("The tracks where it laid launched audio or cut "
                                   "arrangement audio played under a master playrate that "
                                   "kept the pitch, or a stretched clip that repeats, as its "
                                   "launch.commit.stretched warning says: those items do not play "
                                   "it back bit for bit."))
                   .field("from", &CommitDone::from)
                   .field("to", &CommitDone::to,
                          schema::number().doc(
                              "The capture's end, or later where a clip still fading out at "
                              "it plays out to its pass's end."))
                   .build();
    c.errors = {
        {"launch.capture", "nothing has been captured",
         "launch.capture {on: true}, play and launch clips, then launch.commit"},
        {"launch.capture.ending", "the capture ends on a boundary not heard yet",
         "commit once launch.state says capturing is false, or launch.capture {on: false} to "
         "end it now"},
        {"launch.commit", "a captured track or clip is gone",
         "undo the change, or capture the performance again"},
        {"item.locked", "a locked item is in the way", "unlock it with item.set first"},
        {"clip.passes", "a clip repeats a part of its content more often than there may be items",
         "give it a longer loop with clip.set"},
        {"clip.unsupported", "a take's or its effect's envelope has automation items",
         "remove its automation items (autoitem.remove) first"}};
    c.examples = {
        {"A captured bar of cl_1",
         j(R"({"performance": {"sample_rate": 48000, "start": 0, "frames": 96000,
                            "launches": [{"frame": 0, "track": "tr_1", "action": "clip",
                                          "clip": "cl_1", "scene": "sc_1", "anchor": 0,
                                          "anchor_beat": 0}]}})"),
         j(R"({"tracks": ["tr_1"], "items": ["<any>"], "sections": [{"scene": "sc_1", "region": "<any>", "start": 0, "end": 4}], "from": 0, "to": 4})"),
         "song_with_clip"}};
    c.resolve = capturedPerformance;
    c.run = launchCommit;
    addChecked(registry, std::move(c),
               {.frozen = EditPolicy::Frozen::Allow, .copies = "performance"});
}

}  // namespace

void registerLaunchCommands(cmd::Registry& registry) {
    addLaunchClip(registry);
    addLaunchScene(registry);
    for (const Action action : {Action::Stop, Action::Arrangement}) {
        const bool stop = action == Action::Stop;
        Command<TrackArg, LaunchDone> c(stop ? "launch.stop" : "launch.arrangement", Kind::Action);
        c.summary = stop ? "Stop a track's clip, or all clips, at the next boundary."
                         : "Return tracks to the arrangement at the next boundary.";
        c.description =
            std::string(kWhen) +
            (stop ? " A stopped track is silent until a clip is launched or it returns to the "
                    "arrangement. Without track: every track a clip holds or is queued to hold."
                  : " The arrangement goes on with the notes it holds there and its "
                    "controllers' values. Without track: every track not following the "
                    "arrangement, or queued to leave it.") +
            " A frozen track already follows the arrangement: nothing changes.";
        c.tags = {"clip launcher", "transport"};
        c.args = schema::object<TrackArg>(stop ? "launch_stop_args" : "launch_arrangement_args")
                     .field("track", &TrackArg::track, idArg("tr", "Track"))
                     .build();
        c.result = launchDoneSchema();
        c.errors = commonErrors();
        if (stop)
            c.errors.push_back({"launch.track", "the track has no clips in the running plan",
                                "mute the track to silence it"});
        c.examples = {
            stop ? cmd::Example{"One track, while stopped", j(R"({"track": "tr_1"})"),
                                j(R"({"action": "stop", "tracks": [{"track": "tr_1"}], "beat": 0,
                                     "seconds": 0, "started": false})"),
                                "song_with_clip_running"}
                 : cmd::Example{"Nothing left the arrangement", j("{}"),
                                j(R"({"action": "arrangement", "tracks": [], "started": false})"),
                                "song_with_clip_running"}};
        c.run = [action, stop](const TrackArg& a, Context& ctx) -> Result<LaunchDone> {
            return toAll(engine::app(ctx), ctx, action, a, [stop](const TL& t) {
                if (stop)
                    return t.plays == TL::Plays::Clip || t.plays == TL::Plays::Held ||
                           (t.queued && t.queued->request.action == Action::Clip);
                return t.plays != TL::Plays::Arrangement ||
                       (t.queued && t.queued->request.action != Action::Arrangement);
            });
        };
        addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
    }
    addLaunchState(registry);
    addLaunchCapture(registry);
    addLaunchCommit(registry);
}

}  // namespace supple::engine
