// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// transport.playrate.*: the master playrate, and folding it into the tempo.
#include "commands/command_helpers.h"
#include "supple/model/numeric.h"
#include "timeline/audio_at_tempo.h"

namespace supple::engine {
namespace {

struct PlayrateArgs {
    std::optional<double> rate;
    std::optional<bool> preservePitch;
};

struct PlayrateInfo {
    double requestedRate = 1, effectiveRate = 1;
    bool preservePitch = false;
    std::optional<std::string> envelope;
};

schema::Schema<PlayrateInfo> playrateSchema() {
    return schema::object<PlayrateInfo>("transport_playrate")
        .field("requested_rate", &PlayrateInfo::requestedRate)
        .field("effective_rate", &PlayrateInfo::effectiveRate)
        .field("preserve_pitch", &PlayrateInfo::preservePitch)
        .field("envelope", &PlayrateInfo::envelope)
        .build();
}

PlayrateInfo playrateInfo(const model::Session& session, const Engine* engine = nullptr) {
    PlayrateInfo out;
    out.requestedRate = session.project->playrate.rate;
    out.preservePitch = session.project->playrate.preservePitch;
    if (const auto envelope = model::activePlayrateEnvelope(session))
        out.envelope = envelope->str();
    // Consumption telemetry can lag requested settings at the render horizon
    // and through a compensated source transition (ADR-0045).
    out.effectiveRate = engine ? engine->effectivePlayrate() : 1.;
    return out;
}

void addPlayrateGet(cmd::Registry& registry) {
    Command<NoArgs, PlayrateInfo> c("transport.playrate.get", Kind::Query);
    c.summary = "Get requested/effective master playrate, pitch mode and active envelope.";
    c.description =
        "requested_rate is the saved project ratio; envelope names the active nonempty "
        "tr_0/playrate envelope, including automation items. No engine is required. "
        "effective_rate follows consumed output, including compensated source transitions "
        "and graph/backend output latency; it is 1.0 without a running engine. While the "
        "transport is stopped, a steady rate reads as the rate playing starts at (an "
        "envelope or a sync chase reads as last heard).";
    c.tags = {"transport", "automation"};
    c.result = playrateSchema();
    c.examples = {{"Factory settings", j("{}"),
                   j(R"({"requested_rate":1.0,"effective_rate":1.0,"preserve_pitch":false})"),
                   "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<PlayrateInfo> {
        return playrateInfo(app(ctx).view(), app(ctx).engine());
    };
    addChecked(registry, std::move(c));
}

Result<PlayrateInfo> setPlayrate(const PlayrateArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    // Refuse before recording an automation move into transient writer
    // state; a failed transaction must not leave a latch hold behind.
    if (app.engine() && app.engine()->recording() && a.rate && *a.rate != 1)
        return Error("record.playrate", "recording requires unity master playrate", "/rate",
                     "stop recording before changing master playrate");
    auto project = app.view().project;
    if (a.rate || a.preservePitch) {
        auto next = *project;
        if (a.rate) next.playrate.rate = *a.rate;
        if (a.preservePitch) next.playrate.preservePitch = *a.preservePitch;
        if (next.playrate != project->playrate) app.txn().setProject(std::move(next));
        if (a.rate) app.automation().record(model::kMaster, "playrate", *a.rate);
    }
    return playrateInfo(app.view(), app.engine());
}

void addPlayrateSet(cmd::Registry& registry) {
    Command<PlayrateArgs, PlayrateInfo> c("transport.playrate.set", Kind::Edit);
    c.summary = "Set the project's master playrate ratio and preserve-pitch flag.";
    c.description =
        "rate: finite 0.25..4.0 (default 1); preserve_pitch defaults false in a new project. "
        "Omitted fields keep their values. Updates during a drag use Origin.gesture like "
        "track faders, and write/touch/latch capture tr_0/playrate coarsely: unlike track "
        "levels, the curve keeps playing while it is written (no hold or touch "
        "return). Recording requires unity. "
        "Settings are saved/undoable. File sources convert before take FX and live input "
        "mixing; instruments retain their pitch. While playing, scalar edits ramp (while "
        "stopped, playing starts at the new rate) and converter changes "
        "crossfade for 10 ms after priming. Edits include the render horizon and compensated "
        "source lookahead; newer requests coalesce while a transition finishes. Long-latency "
        "take chains can exceed the usual 200 ms response. effective_rate follows audible "
        "output, independently of requested_rate.";
    c.tags = {"transport", "automation"};
    c.args = schema::object<PlayrateArgs>("transport_playrate_set_args")
                 .field("rate", &PlayrateArgs::rate,
                        schema::number().range(model::kMinPlayrate, model::kMaxPlayrate))
                 .field("preserve_pitch", &PlayrateArgs::preservePitch)
                 .build();
    c.result = playrateSchema();
    c.errors = {{"record.playrate", "recording requires unity master playrate",
                 "stop recording before changing rate or enabling a non-unity rate envelope"}};
    c.examples = {
        {"Store double speed with pitch preservation", j(R"({"rate":2,"preserve_pitch":true})"),
         j(R"({"requested_rate":2.0,"effective_rate":1.0,"preserve_pitch":true})"), "empty"}};
    c.run = setPlayrate;
    addChecked(registry, std::move(c));
}

struct ApplyToTempoArgs {
    AudioAtTempo audio = AudioAtTempo::Keep;
};

Result<Empty> applyPlayrateToTempo(const ApplyToTempoArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (const auto* engine = app.engine()) {
        if (engine->recording())
            return Error("record.playrate", "stop recording before applying playrate",
                         "/project/playrate",
                         "call transport.stop, then apply the playrate to tempo");
        if (engine->transport().playing || engine->transport().countingIn)
            return Error("playrate.playing", "stop playback before applying playrate",
                         "/transport/playing",
                         "call transport.stop, then apply the playrate to tempo");
    }
    const auto s = app.view();
    if (const auto env = model::activePlayrateEnvelope(s))
        return Error("playrate.envelope", "an active master playrate envelope exists",
                     "/envelopes/" + env->str(),
                     "disable the envelope with env.set {active: false} first");
    const double rate = s.project->playrate.rate;
    for (const auto& e : s.tempo) {
        const double bpm = e.value->bpm * rate;
        if (!std::isfinite(bpm) || bpm < 1 || bpm > 1000)
            return Error("tempo.range", "applying playrate puts BPM outside 1..1000",
                         "/tempo/points/" + e.id.str() + "/bpm",
                         "reduce master playrate or adjust this tempo point first");
    }
    if (rate != 1) {
        for (const auto& e : s.tempo)
            app.txn().modify<model::TempoPointObj>(e.id,
                                                   [rate](auto& point) { point.bpm *= rate; });
        auto project = *s.project;
        project.playrate.rate = 1;
        app.txn().setProject(std::move(project));
        followNewTempo(ctx, s, a.audio);
    }
    return Empty{};
}

void addPlayrateApplyToTempo(cmd::Registry& registry) {
    Command<ApplyToTempoArgs, Empty> c("transport.playrate.apply-to-tempo", Kind::Edit);
    c.summary = "Scale every tempo BPM by the master playrate, then reset it to 1.";
    c.description =
        "One version: multiply every BPM by the saved scalar rate, preserving beat "
        "positions, ramp flags and meter changes, and reset rate to 1. Require stopped "
        "transport, no recording and no active nonempty master playrate envelope. "
        "Reject resulting BPM outside 1..1000 before mutation. Existing item timebases "
        "still apply. audio: \"stretch\" keeps audio in beats sounding as fast as the playrate "
        "played it, pitch kept, as tempo.set does; \"keep\" (default) leaves it at its own "
        "speed. Audio placed in time is not made to sound the same by this tempo edit.";
    c.args = schema::object<ApplyToTempoArgs>("playrate_apply_args")
                 .field("audio", &ApplyToTempoArgs::audio, audioAtTempoSchema())
                 .defaultValue(AudioAtTempo::Keep)
                 .build();
    c.tags = {"transport", "tempo"};
    c.errors = {{"playrate.playing", "the transport is playing",
                 "transport.stop before applying playrate to tempo"},
                {"record.playrate", "a recording is active", "transport.stop first"},
                {"playrate.envelope", "an active nonempty master playrate envelope exists",
                 "disable it with env.set {active: false} before applying the scalar rate"},
                {"tempo.range", "a scaled BPM is outside 1..1000",
                 "reduce the master rate or adjust the tempo map first"}};
    c.examples = {{"Apply the factory unity rate", j("{}"), j("{}"), "empty"}};
    c.run = applyPlayrateToTempo;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerPlayrateCommands(cmd::Registry& registry) {
    addPlayrateGet(registry);
    addPlayrateSet(registry);
    addPlayrateApplyToTempo(registry);
}

}  // namespace supple::engine
