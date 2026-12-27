// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/freeze_commands.h"
#include <algorithm>
#include <set>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "project/media_files.h"
#include "project/new_media.h"
#include "render/made_from.h"
#include "render/render_view.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/model/active_take.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using model::Id;
struct Args {
    Id track;
    bool job = false;
};
struct State {
    Id fx;
    model::FxInstance value;
    std::optional<std::string> blob;
};
struct Commit {
    Id track;
    std::string expected;
    model::MediaSource media;
    model::TrackFreeze freeze;
    std::vector<State> states;
};
auto stateSchema() {
    return schema::object<State>("freeze_fx_state")
        .field("fx", &State::fx, model::idSchema())
        .field("value", &State::value, model::schemaOf<model::FxInstance>())
        .field("blob", &State::blob)
        .build();
}
auto commitSchema() {
    return schema::object<Commit>("track_freeze_commit")
        .field("track", &Commit::track, model::idSchema())
        .field("expected", &Commit::expected)
        .field("media", &Commit::media, model::schemaOf<model::MediaSource>())
        .field("freeze", &Commit::freeze, model::trackFreezeSchema())
        .field("states", &Commit::states, schema::arrayOf(stateSchema()))
        .build();
}
Error stale() {
    return Error("freeze.stale_target", "the track's sound dependencies changed during rendering",
                 "/track", "retry track.freeze with the current track state");
}
json::Value result(Id track, bool frozen) {
    return json::Value::object({{"track", track.str()}, {"frozen", frozen}});
}
struct Work {
    model::Session snapshot;
    MadeFrom from;
    Commit commit;
    OfflineSettings settings;
    std::set<Id> feeds;  // the tracks heard in the print, itself among them
    std::set<Id> takes;  // the track's
    std::int64_t shift = 0;
    std::uint64_t scheduled = 0;  // the head whose schedule is the print's
    int checks = 0;
    NewMedia media;
    InputFiles inputs;
};

// A track that feeds the print may be armed, but not play what a device sends: that is in no print.
Status checkFeeds(const model::Session& s, Id track, const std::set<Id>& feeds) {
    for (Id id : feeds) {
        const model::Track* t = s.tracks.find(id);
        if (id == track || !t || !t->record.armed || t->record.monitor == model::Monitor::Off)
            continue;
        const auto* input = t->record.input ? s.routes.find(*t->record.input) : nullptr;
        if (!(input && input->from.hwChannels) && !model::midiInputRoute(s, id)) continue;
        return Error("freeze.unsupported",
                     model::trackLabel(s, id) + " (" + id.str() +
                         ") feeds this track and monitors a live input",
                     "/track", "disarm it, or turn its monitoring off, with track.set");
    }
    return {};
}

Result<Work> prepare(EngineApp& app, Id track) {
    const auto s = app.view();
    SUPPLE_TRY(model::validateFreezeInput(s, track));
    if (app.engine() && app.engine()->recording())
        return Error("freeze.recording", "stop recording before freezing", "/track",
                     "use transport.stop");
    Work work{.from = MadeFrom(s,
                               [track](const model::Session& read) {
                                   return model::freezeDependencyHash(read, track);
                               }),
              .media = NewMedia(app)};
    work.scheduled = s.version;
    work.commit.track = track;
    work.settings.freezeTrack = track;
    work.settings.tap = model::Tap::PreFader;
    work.settings.freezeTail = true;
    work.settings.threads = 1;
    work.feeds = tracksInto(s, track);
    SUPPLE_TRY(checkFeeds(s, track, work.feeds));
    double end = 0;
    for (const auto& e : s.items) {
        if (!work.feeds.contains(e.value->track)) continue;
        end = std::max(end, model::itemSpan(s, *e.value).endSec);
        if (e.value->track == track)
            work.takes.insert(e.value->takes.begin(), e.value->takes.end());
    }
    if (end <= 0)
        return Error("freeze.empty", "no items play on this track or into it", "/track",
                     "add an audio or MIDI item first");
    work.settings.endSeconds = end;
    model::EditTxn capture(s, s.version);
    for (Id fx : model::freezeFxIds(s, track)) {
        State state{fx, *s.fx.find(fx), {}};
        std::shared_ptr<const model::Blob> blob;
        SUPPLE_TRY(detail::captureLiveState(app, fx, state.value, blob));
        if (blob) {
            state.blob = base64Encode(blob->data);
            capture.putBlob(*state.value.state, std::move(blob));
        }
        capture.put<model::FxInstance>(fx, state.value);
        work.commit.states.push_back(std::move(state));
    }
    auto snapshot = capture.commit();
    if (!snapshot) return snapshot.error();
    work.snapshot = std::move(*snapshot);
    return work;
}

Result<Work> render(const RenderHost& host, Work work, const JobRun& run) {
    run.follow(work.settings, "Freezing track");
    auto inputs = InputFiles::read(work.snapshot, work.takes, host.projectDir,
                                   [&run] { return run.cancelled(); });
    if (!inputs) return inputs.error();
    work.inputs = std::move(*inputs);
    auto& c = work.commit;
    auto rendered = host.render(work.snapshot, work.settings, work.media,
                                model::trackLabel(work.snapshot, c.track) + " frozen");
    if (!rendered) return rendered.error();
    // What a track that isn't heard here lacks is not in this print, and what a
    // send leaves out is left out of the live sound too.
    std::set<Id> heard;
    for (Id feed : work.feeds) heard.merge(model::freezeObjects(work.snapshot, feed));
    std::erase_if(heard, [](Id id) { return id.kind == model::Kind::Route; });
    if (const auto lack = warningAbout(rendered->warnings, heard))
        return Error("freeze.render", *lack, "/track", "resolve render warnings before freezing");
    c.freeze.source = Id{model::Kind::Media, 0};  // assigned atomically by commit
    c.freeze.tailFrames = rendered->freezeTailFrames;
    c.freeze.contentFrames = rendered->frames - c.freeze.tailFrames;
    c.freeze.latencyFrames = rendered->freezeLatency;
    work.shift = rendered->freezeShift;
    return work;
}

// Whether the track still stands where it was printed in the schedule of `head`:
// latency behind it moves its transport and automation grid without changing its
// own objects.
Status checkSchedule(const RenderHost& host, const model::Session& head, const Work& work,
                     const JobRun& run) {
    OfflineSettings settings = work.settings;
    run.follow(settings, "Freezing track");
    settings.freezeProbe = true;
    settings.freezeTail = false;
    auto probe = host.render(head, settings);
    if (!probe) return std::move(probe).error();
    if (probe->freezeShift != work.shift ||
        probe->freezeLatency != work.commit.freeze.latencyFrames)
        return Error("freeze.stale_target", "the track's latency schedule changed during rendering",
                     "/track", "retry track.freeze after latency or routing changes");
    return {};
}

// `head` with the settings the print was made with.
Result<model::Session> withPrintedStates(const model::Session& head, const Work& work) {
    model::EditTxn prepared(head, head.version);
    for (const auto& state : work.commit.states) {
        prepared.put<model::FxInstance>(state.fx, state.value);
        if (state.value.state) {
            const auto blob = work.snapshot.blobs.find(*state.value.state);
            if (blob != work.snapshot.blobs.end()) prepared.putBlob(blob->first, blob->second);
        }
    }
    return prepared.commit();
}

// Writes into the commit what the track was printed from, as the head has it.
Status checkStillTrue(EngineApp& app, Work& work) {
    const auto head = app.view();
    const auto* track = head.tracks.find(work.commit.track);
    const auto expected = work.from.in(head);
    if (!track || track->freeze || !expected) return stale();
    work.commit.expected = *expected;
    work.snapshot.media = model::withKnownHashes(std::move(work.snapshot.media), head.media);
    work.commit.freeze.dependencyHash =
        model::freezeDependencyHash(work.snapshot, work.commit.track);
    SUPPLE_TRY(model::validateFreezeInput(head, work.commit.track));
    if (!work.inputs.unchanged())
        return Error("freeze.stale_target", "input media changed during rendering", "/track",
                     "reimport the changed audio and retry track.freeze");
    return {};
}

Result<json::Value> attach(EngineApp& app, cmd::Dispatcher& dispatcher, Work& work,
                           const cmd::Origin& origin) {
    return work.media.attach(app, [&](std::vector<model::MediaSource> made) {
        work.commit.media = std::move(made.front());
        return dispatcher.execute(
            {"track.freeze.commit", commitSchema().encode(work.commit), origin});
    });
}

// Attaches the print once the schedule it was made in is the head's. After other
// edits that is found out on a worker, since it starts every plug-in; someone who
// goes on editing gets the last of those checks here, so that the job ends.
Result<std::optional<json::Value>> publish(const Job& job, const RenderHost& host, Work work,
                                           const cmd::Origin& origin) {
    SUPPLE_TRY(checkStillTrue(job.app, work));
    const std::uint64_t version = job.app.view().version;
    if (version != work.scheduled) {
        auto head = withPrintedStates(job.app.view(), work);
        if (!head) return std::move(head).error();
        if (work.checks < 3) {
            ++work.checks;
            runJob(
                job,
                [host, version, head = std::move(*head),
                 work = std::move(work)](const JobRun& run) mutable -> Result<Work> {
                    SUPPLE_TRY(checkSchedule(host, head, work, run));
                    work.scheduled = version;
                    return std::move(work);
                },
                [job, host, origin](Work checked) {
                    return publish(job, host, std::move(checked), origin);
                },
                stale());
            return std::optional<json::Value>{};
        }
        SUPPLE_TRY(checkSchedule(host, *head, work, {}));
    }
    auto done = attach(job.app, job.dispatcher, work, origin);
    if (!done) return std::move(done).error();
    return std::optional(std::move(*done));
}
Result<json::Value> trackFreezeCommit(const Commit& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    auto s = app.view();
    SUPPLE_TRY(model::validateFreezeInput(s, a.track));
    const auto described = [](const model::Session& session, const std::vector<Id>& track) {
        return model::freezeDependencyHash(session, track.front());
    };
    if (s.tracks.find(a.track)->freeze || !stillAsRendered(app, a.expected, {a.track}, described))
        return Error("freeze.stale_target", "freeze dependencies changed", "/track",
                     "render the current track again");
    const auto owned = model::freezeFxIds(s, a.track);
    if (a.states.size() != owned.size())
        return Error("freeze.state", "incomplete saved FX states", "/states",
                     "use track.freeze to capture the whole chain");
    auto path = checkedMedia(app, a.media);
    if (!path) return path.error();
    for (std::size_t i = 0; i < owned.size(); ++i) {
        const auto& state = a.states[i];
        if (state.fx != owned[i])
            return Error("freeze.state", "FX ownership changed", "/states",
                         "freeze the current track again");
        if (state.blob) {
            auto bytes = base64Decode(*state.blob);
            if (!bytes) return bytes.error();
            if (state.value.state != "sha256:" + sha256Hex(*bytes))
                return Error("freeze.state", "state blob hash mismatch", "/states",
                             "capture plugin state again");
            app.txn().putBlob(*state.value.state,
                              std::make_shared<const model::Blob>(model::Blob{*bytes}));
        }
        app.txn().put<model::FxInstance>(state.fx, state.value);
    }
    auto freeze = a.freeze;
    freeze.dependencyHash = model::freezeDependencyHash(app.view(), a.track);
    // A build that puts one of them otherwise puts both so.
    if (freeze.dependencyHash != a.freeze.dependencyHash &&
        model::freezeDependencyHash(s, a.track) == a.expected)
        return Error("freeze.state", "captured dependency hash mismatch", "/states",
                     "use track.freeze again");
    freeze.source = app.txn().create(a.media);
    app.txn().modify<model::Track>(a.track, [&](auto& t) { t.freeze = freeze; });
    auto out = result(a.track, true);
    out["source"] = freeze.source.str();
    out["path"] = path->string();
    out["frames"] = a.media.frames;
    out["tail_frames"] = freeze.tailFrames;
    return out;
}

void addTrackFreezeCommit(cmd::Registry& registry) {
    cmd::Command<Commit, json::Value> c("track.freeze.commit", cmd::Kind::Edit,
                                        cmd::Exposure::Internal);
    c.summary = "Attach a verified freeze artifact as one replayable edit.";
    c.args = commitSchema();
    c.run = trackFreezeCommit;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

// Says which tracks the print holds as they were.
void warnOfSources(const model::Session& s, Id track, cmd::Context& ctx) {
    std::set<std::string> names;
    for (Id id : model::freezeObjects(s, track)) {
        const model::Route* r = id.kind == model::Kind::Route ? s.routes.find(id) : nullptr;
        if (!r) continue;
        const Id from = r->from.track.value_or(r->from.module.value_or(id));
        names.insert(r->from.track ? model::trackLabel(s, from) + " (" + from.str() + ")"
                                   : from.str());
    }
    if (names.empty()) return;
    std::string list;
    for (const std::string& name : names) list += (list.empty() ? "" : ", ") + name;
    ctx.warn("freeze.sources",
             "the print keeps what " + list +
                 " sends this track now; for later changes there, unfreeze and freeze again",
             "/track");
}

Result<json::Value> trackFreeze(const Args& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    if (const auto* t = app.view().tracks.find(a.track); t && t->freeze)
        return result(a.track, true);
    auto work = prepare(app, a.track);
    if (!work) return work.error();
    warnOfSources(work->snapshot, a.track, ctx);
    // Frozen, the chain no longer runs: post-FX MIDI sends carry the
    // timeline's MIDI, not a note-output plug-in's (ADR-0068).
    {
        const model::Session s = app.view();
        const model::Track& t = *s.tracks.find(a.track);
        const bool postSends = t.chainMidi == model::ChainMidi::Bus &&
                               std::any_of(s.routes.begin(), s.routes.end(), [&](auto& r) {
                                   return r.value->midi && r.value->from.track == a.track &&
                                          r.value->tap != model::Tap::PreFx;
                               });
        for (model::Id fx : t.chain)
            if (auto notes =
                    postSends ? app.fx().outputsNotes(fx, *s.fx.find(fx)) : Result<bool>(false);
                notes && *notes) {
                ctx.warn("freeze.midi_output",
                         fx.str() +
                             " sends notes: frozen, the channel's post-FX MIDI "
                             "sends carry its timeline MIDI instead",
                         "/track");
                break;
            }
    }
    auto host = RenderHost::of(app, !work->snapshot.fx.empty());
    if (!host) return host.error();
    if (!a.job && !ctx.canAnswerLater()) {
        auto made = render(*host, std::move(*work), {});
        if (!made) return made.error();
        SUPPLE_TRY(checkStillTrue(app, *made));
        return attach(app, ctx.service<cmd::Dispatcher>(), *made, ctx.origin());
    }
    const Job job = Job::create(ctx);
    runJob(
        job,
        [host = *host, work = std::move(*work)](const JobRun& run) mutable {
            return render(host, std::move(work), run);
        },
        [job, host = *host, origin = ctx.origin()](Work made) {
            return publish(job, host, std::move(made), origin);
        },
        stale());
    if (!a.job) return ctx.answerLater({.job = job.id});
    return json::Value::object({{"job", job.id}, {"status", "running"}});
}

void addTrackFreeze(cmd::Registry& registry) {
    cmd::Command<Args, json::Value> c("track.freeze", cmd::Kind::Action);
    c.summary = "Freeze a channel's items and FX to pre-fader audio and release its plugins.";
    c.errors = {{"freeze.unsupported", "the channel has unsupported live dependencies",
                 "disarm it and what feeds it; use a master playrate of 1"},
                {"freeze.stale_target", "sound dependencies changed during rendering",
                 "retry track.freeze with the current sound"},
                {"freeze.tail_limit", "the channel does not fall silent after its last item",
                 "disable continuous sound or infinite feedback before freezing"}};
    c.description =
        "One undo step after rendering; job:true reports progress through job.get. "
        "Fader, pan and outgoing sends remain live. Keys and notes that other tracks send it "
        "are in the print as they are now. Unfreeze to edit the captured sound.";
    c.args = schema::object<Args>("track_freeze_args")
                 .field("track", &Args::track, model::idSchema())
                 .field("job", &Args::job)
                 .defaultValue(false)
                 .build();
    c.examples = {
        {"Freeze the channel", *json::parse(R"({"track":"tr_1"})"),
         *json::parse(
             R"({"track":"tr_1","frozen":true,"source":"<any>","path":"<any>","frames":"<any>","tail_frames":"<any>"})"),
         "song_with_fx"}};
    c.run = trackFreeze;
    // Its own completion changes the head; it is deliberately not an Edit.
    registry.add(std::move(c));
}

Result<json::Value> trackUnfreeze(const Args& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto t = dangling<model::Track>(s, a.track, "/track");
    if (!t) return std::move(t).error();
    if (!(*t)->freeze) return result(a.track, false);
    model::EditTxn restored(s, s.version);
    restored.modify<model::Track>(a.track, [](auto& track) { track.freeze.reset(); });
    auto snapshot = restored.commit();
    if (!snapshot) return snapshot.error();
    for (const auto& entry : s.items) {
        const model::Take* take = model::activeTake(s, entry.value.get());
        if (entry.value->track != a.track || !take || !take->source) continue;
        const auto* source = s.media.find(*take->source);
        std::error_code ec;
        if (const auto file =
                source ? detail::mediaFile(s, *source, app.projectDir()) : std::filesystem::path();
            source && !std::filesystem::exists(file, ec))
            return Error("freeze.restore", file.string() + " is missing", "/track",
                         "restore the file before unfreezing");
    }
    // The channel alone: what other channels lack does not keep it frozen.
    OfflineSettings settings;
    settings.endSeconds = 1. / s.project->sampleRate;
    settings.track = settings.freezeTrack = a.track;
    settings.tap = model::Tap::PreFader;
    settings.freezeProbe = true;
    auto probe = app.renderSession(*snapshot, settings);
    if (!probe) return probe.error();
    const auto fx = model::freezeFxIds(s, a.track);
    if (const auto lack = warningAbout(probe->warnings, {fx.begin(), fx.end()}))
        return Error("freeze.restore", *lack, "/track",
                     "install or repair the saved plugins before unfreezing");
    app.txn().modify<model::Track>(a.track, [](auto& track) { track.freeze.reset(); });
    return result(a.track, false);
}

void addTrackUnfreeze(cmd::Registry& registry) {
    cmd::Command<Args, json::Value> c("track.unfreeze", cmd::Kind::Edit);
    c.summary = "Restore a frozen channel's original items and plugin state.";
    c.errors = {{"freeze.restore", "a saved plugin or a source file is missing",
                 "install or repair the plugins, or restore the file, before unfreezing"}};
    c.args = schema::object<Args>("track_unfreeze_args")
                 .field("track", &Args::track, model::idSchema())
                 .build();
    c.examples = {{"Unfreeze the channel", *json::parse(R"({"track":"tr_1"})"),
                   *json::parse(R"({"track":"tr_1","frozen":false})"), "song_frozen"}};
    c.run = trackUnfreeze;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

}  // namespace

void registerFreezeCommands(cmd::Registry& registry) {
    addTrackFreezeCommit(registry);
    addTrackFreeze(registry);
    addTrackUnfreeze(registry);
}
}  // namespace supple::engine
