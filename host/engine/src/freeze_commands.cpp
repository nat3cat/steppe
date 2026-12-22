// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "freeze_commands.h"
#include <algorithm>
#include <set>

#include "background_job.h"
#include "command_validation.h"
#include "fx_presets.h"
#include "new_media.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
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
    Commit commit;
    OfflineSettings settings;
    std::set<Id> takes;  // the track's
    std::int64_t shift = 0;
    NewMedia media;
    InputFiles inputs;
};

Result<Work> prepare(EngineApp& app, Id track) {
    const auto s = app.view();
    SUPPLE_TRY(model::validateFreezeInput(s, track));
    if (app.engine() && app.engine()->recording())
        return Error("freeze.recording", "stop recording before freezing", "/track",
                     "use transport.stop");
    Work work{{}, {}, {}, {}, 0, NewMedia(app), {}};
    work.commit.track = track;
    work.commit.expected = model::freezeDependencyHash(s, track);
    work.settings.freezeTrack = track;
    work.settings.tap = model::Tap::PreFader;
    work.settings.freezeTail = true;
    work.settings.threads = 1;
    double end = 0;
    for (const auto& e : s.items) {
        if (e.value->track != track) continue;
        end = std::max(end, model::itemSpan(s, *e.value).endSec);
        work.takes.insert(e.value->takes.begin(), e.value->takes.end());
    }
    if (end <= 0)
        return Error("freeze.empty", "track has no items", "/track",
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
    auto rendered = host.render(work.snapshot, work.settings);
    while (!rendered && rendered.error().code == "freeze.tail_pending" &&
           work.settings.freezeTailLimitSeconds < 600.) {
        work.settings.freezeTailLimitSeconds =
            std::min(600., work.settings.freezeTailLimitSeconds * 2.);
        rendered = host.render(work.snapshot, work.settings);
    }
    if (!rendered) return rendered.error();
    if (!rendered->warnings.empty())
        return Error("freeze.render", rendered->warnings.front(), "/track",
                     "resolve render warnings before freezing");
    SUPPLE_TRY(work.media.add(rendered->audio,
                              model::trackLabel(work.snapshot, work.commit.track) + " frozen"));
    auto& c = work.commit;
    c.freeze.source = Id{model::Kind::Media, 0};  // assigned atomically by commit
    c.freeze.tailFrames = rendered->freezeTailFrames;
    c.freeze.contentFrames =
        static_cast<std::int64_t>(rendered->audio.frames()) - c.freeze.tailFrames;
    c.freeze.latencyFrames = rendered->freezeLatency;
    c.freeze.dependencyHash = model::freezeDependencyHash(work.snapshot, c.track);
    work.shift = rendered->freezeShift;
    return std::move(work);
}

Result<json::Value> publish(EngineApp& app, cmd::Dispatcher& dispatcher, Work& work,
                            const cmd::Origin& origin) {
    const auto head = app.view();
    if (!head.tracks.contains(work.commit.track) || head.tracks.find(work.commit.track)->freeze ||
        model::freezeDependencyHash(head, work.commit.track) != work.commit.expected)
        return stale();
    SUPPLE_TRY(model::validateFreezeInput(head, work.commit.track));
    if (!work.inputs.unchanged())
        return Error("freeze.stale_target", "input media changed during rendering", "/track",
                     "reimport the changed audio and retry track.freeze");
    // Downstream latency can change this target's transport/automation grid even
    // without changing its own objects. Compare the prepared scheduling quantities.
    auto settings = work.settings;
    settings.freezeProbe = true;
    settings.freezeTail = false;
    settings.cancelFlag.reset();
    settings.progress = {};
    model::EditTxn prepared(head, head.version);
    for (const auto& state : work.commit.states) {
        prepared.put<model::FxInstance>(state.fx, state.value);
        if (state.value.state) {
            const auto blob = work.snapshot.blobs.find(*state.value.state);
            if (blob != work.snapshot.blobs.end()) prepared.putBlob(blob->first, blob->second);
        }
    }
    auto preparedHead = prepared.commit();
    if (!preparedHead) return preparedHead.error();
    auto probe = app.renderSession(*preparedHead, settings);
    if (!probe) return probe.error();
    if (probe->freezeShift != work.shift ||
        probe->freezeLatency != work.commit.freeze.latencyFrames)
        return Error("freeze.stale_target", "the track's latency schedule changed during rendering",
                     "/track", "retry track.freeze after latency or routing changes");
    return work.media.attach(app, [&](std::vector<model::MediaSource> made) {
        work.commit.media = std::move(made.front());
        return dispatcher.execute(
            {"track.freeze.commit", commitSchema().encode(work.commit), origin});
    });
}
}  // namespace

void registerFreezeCommands(cmd::Registry& registry) {
    {
        cmd::Command<Commit, json::Value> c("track.freeze.commit", cmd::Kind::Edit,
                                            cmd::Exposure::Internal);
        c.summary = "Attach a verified freeze artifact as one replayable edit.";
        c.args = commitSchema();
        c.run = [](const Commit& a, cmd::Context& ctx) -> Result<json::Value> {
            auto& app = ctx.service<EngineApp>();
            auto s = app.view();
            SUPPLE_TRY(model::validateFreezeInput(s, a.track));
            if (s.tracks.find(a.track)->freeze ||
                model::freezeDependencyHash(s, a.track) != a.expected)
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
            if (model::freezeDependencyHash(app.view(), a.track) != a.freeze.dependencyHash)
                return Error("freeze.state", "captured dependency hash mismatch", "/states",
                             "use track.freeze again");
            auto freeze = a.freeze;
            freeze.source = app.txn().create(a.media);
            app.txn().modify<model::Track>(a.track, [&](auto& t) { t.freeze = freeze; });
            auto out = result(a.track, true);
            out["source"] = freeze.source.str();
            out["path"] = path->string();
            out["frames"] = a.media.frames;
            out["tail_frames"] = freeze.tailFrames;
            return out;
        };
        addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
    }
    {
        cmd::Command<Args, json::Value> c("track.freeze", cmd::Kind::Action);
        c.summary = "Freeze a channel's items and FX to pre-fader audio and release its plugins.";
        c.errors = {{"freeze.unsupported", "the channel has unsupported live dependencies",
                     "disarm it and remove external inputs; use unity master playrate"},
                    {"freeze.stale_target", "sound dependencies changed during rendering",
                     "retry track.freeze with the current sound"},
                    {"freeze.tail_limit", "the tail is infinite or did not settle",
                     "disable continuous sound or infinite feedback before freezing"}};
        c.description =
            "One undo step after rendering; job:true reports progress through job.get. "
            "Fader, pan and outgoing sends remain live. Unfreeze to edit the captured sound.";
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
        c.run = [](const Args& a, cmd::Context& ctx) -> Result<json::Value> {
            auto& app = ctx.service<EngineApp>();
            if (const auto* t = app.view().tracks.find(a.track); t && t->freeze)
                return result(a.track, true);
            auto work = prepare(app, a.track);
            if (!work) return work.error();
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
                    if (auto notes = postSends ? app.fxOutputsNotes(fx, *s.fx.find(fx))
                                               : Result<bool>(false);
                        notes && *notes) {
                        ctx.warn("freeze.midi_output",
                                 fx.str() +
                                     " sends notes: frozen, the channel's post-FX MIDI "
                                     "sends carry its timeline MIDI instead",
                                 "/track");
                        break;
                    }
            }
            auto host = RenderHost::of(app);
            if (!host) return host.error();
            auto& dispatcher = ctx.service<cmd::Dispatcher>();
            if (!a.job) {
                auto made = render(*host, std::move(*work), {});
                if (!made) return made.error();
                return publish(app, dispatcher, *made, ctx.origin());
            }
            const auto job = startJob(
                ctx,
                [host = std::move(*host), work = std::move(*work)](const JobRun& run) mutable {
                    return render(host, std::move(work), run);
                },
                [&app, &dispatcher, origin = ctx.origin()](Work made) {
                    return publish(app, dispatcher, made, origin);
                },
                stale());
            return json::Value::object({{"job", job}, {"status", "running"}});
        };
        // Its own completion changes the head; it is deliberately not an Edit.
        registry.add(std::move(c));
    }
    {
        cmd::Command<Args, json::Value> c("track.unfreeze", cmd::Kind::Edit);
        c.summary = "Restore a frozen channel's original items and plugin state.";
        c.errors = {{"freeze.restore", "saved plugins could not be restored",
                     "install or repair the saved plugins before unfreezing"}};
        c.args = schema::object<Args>("track_unfreeze_args")
                     .field("track", &Args::track, model::idSchema())
                     .build();
        c.examples = {{"Unfreeze the channel", *json::parse(R"({"track":"tr_1"})"),
                       *json::parse(R"({"track":"tr_1","frozen":false})"), "song_frozen"}};
        c.run = [](const Args& a, cmd::Context& ctx) -> Result<json::Value> {
            auto& app = ctx.service<EngineApp>();
            const auto s = app.view();
            const auto* t = s.tracks.find(a.track);
            if (!t)
                return Error("track.unknown", "track does not exist", "/track", "use track.list");
            if (!t->freeze) return result(a.track, false);
            model::EditTxn restored(s, s.version);
            restored.modify<model::Track>(a.track, [](auto& track) { track.freeze.reset(); });
            auto snapshot = restored.commit();
            if (!snapshot) return snapshot.error();
            OfflineSettings settings;
            settings.endSeconds = 1. / s.project->sampleRate;
            settings.freezeTrack = a.track;
            settings.tap = model::Tap::PreFader;
            settings.freezeProbe = true;
            auto probe = app.renderSession(*snapshot, settings);
            if (!probe) return probe.error();
            if (!probe->warnings.empty())
                return Error("freeze.restore", probe->warnings.front(), "/track",
                             "install or repair the saved plugins before unfreezing");
            app.txn().modify<model::Track>(a.track, [](auto& track) { track.freeze.reset(); });
            return result(a.track, false);
        };
        addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
    }
}
}  // namespace supple::engine
