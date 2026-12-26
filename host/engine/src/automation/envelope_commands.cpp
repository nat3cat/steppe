// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// env.*: automation envelopes and their points.
#include <algorithm>
#include <iterator>
#include <limits>

#include "automation/automation_points.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/schemas.h"
#include "supple/params/params.h"

namespace supple::engine {
namespace {

struct EnvAddArgs {
    std::optional<std::string> track, fx, route, take, group, module;
    std::string param;
    std::optional<std::vector<EnvPointArg>> points;
};

struct EnvAddResult {
    std::string env;
    std::int64_t points = 0;
    // A plug-in parameter's canonical reference and display name.
    std::optional<std::string> param, param_name;
    // The points were given in the plain values of an id or name and stored
    // in the semantic key's physical units.
    std::optional<bool> converted;
};

struct EnvPointsSetArgs {
    std::string env;
    std::vector<EnvPointArg> points;
    std::optional<double> fromBeat, toBeat;
};

struct EnvCount {
    std::int64_t points = 0;
};

struct EnvRef {
    std::string env;
};

struct EnvSetArgs {
    std::string env;
    std::optional<bool> active, visible;
    std::optional<model::EnvMode> mode;
};

struct EnvListArgs {
    std::optional<std::string> object;
};

struct EnvEntry {
    std::string env, target, param, mode;
    std::int64_t points = 0;
    bool active = true, visible = true;
    std::optional<std::string> param_name;  // a plug-in parameter's display name
};

struct EnvList {
    std::vector<EnvEntry> envelopes;
};

// Anything with an automatable parameter: a strip, a route, a take, a VCA, a
// plug-in or a rack module.
Result<Id> automated(const model::Session& s, const std::string& text, const std::string& path) {
    const auto id = Id::parse(text);
    switch (id ? id->kind : model::Kind::Item) {
        case model::Kind::Track:
            return existing<model::Track>(s, text, path);
        case model::Kind::Route:
            return existing<model::Route>(s, text, path);
        case model::Kind::Take:
            return existing<model::Take>(s, text, path);
        case model::Kind::Group:
            return existing<model::TrackGroup>(s, text, path);
        case model::Kind::Fx:
            return existing<model::FxInstance>(s, text, path);
        case model::Kind::Module:
            return existing<model::RackModule>(s, text, path);
        default:
            return Error("env.target", text + " has no parameters to automate", path,
                         "give the id of a track, route, take, VCA group, plug-in or "
                         "rack module");
    }
}

// A take's envelopes shape its audio, which a MIDI take has only through an
// instrument in its FX.
Status checkTakeSounds(EngineApp& app, const model::Session& s, const model::Take& take) {
    if (!take.source || take.source->kind != model::Kind::Midi) return {};
    for (Id fx : take.chain)
        if (const auto info = app.plugins().find(s.fx.find(fx)->plugin.id);
            info && info->instrument)
            return {};
    return Error("env.take_midi", "a MIDI take's envelope needs an instrument in its take FX",
                 "/take", "fx.add {take, plugin: an instrument} first, or automate the track");
}

// The one of track, fx, route, take, group and module that env.add was given.
Result<Id> envTarget(EngineApp& app, const model::Session& s, const EnvAddArgs& a) {
    const std::pair<const std::optional<std::string>*, const char*> given[] = {
        {&a.track, "/track"}, {&a.fx, "/fx"},       {&a.route, "/route"},
        {&a.take, "/take"},   {&a.group, "/group"}, {&a.module, "/module"}};
    if (std::count_if(std::begin(given), std::end(given),
                      [](const auto& g) { return g.first->has_value(); }) != 1)
        return Error("env.target", "give one of track, fx, route, take, group or module", "",
                     "e.g. {\"fx\": \"fx_1\", \"param\": \"filter1.cutoff\"}");
    const auto one = std::find_if(std::begin(given), std::end(given),
                                  [](const auto& g) { return g.first->has_value(); });
    auto id = automated(s, **one->first, one->second);
    if (!id) return id;
    if (a.take) SUPPLE_TRY(checkTakeSounds(app, s, *s.takes.find(*id)));
    if (a.group && (!s.groups.find(*id)->vca || (a.param != "volume" && a.param != "mute")))
        return Error("env.target", "VCA target must be volume or mute", "/group",
                     "add a VCA with vca.add and choose volume or mute");
    return id;
}

// The plug-in may refuse automation of a parameter, in the state this instance
// has.
Status checkAutomatable(EngineApp& app, const model::Session& s, Id fx, const EnvDomain& domain) {
    if (!domain.paramId) return {};
    const auto params = app.fx().stateParams(fx, *s.fx.find(fx));
    if (!params) return {};
    for (const host::ParamInfo& p : *params)
        if (p.id == *domain.paramId && !(p.flags & CLAP_PARAM_IS_AUTOMATABLE))
            return Error("env.param",
                         domain.paramName +
                             " is not automatable: the plug-in does "
                             "not let a host automate it",
                         "/param", "set its value with fx.param.set {fx, values}");
    return {};
}

// A parameter has one envelope, whatever the spellings of its name.
Status checkNotAutomated(EngineApp& app, const model::Session& s, const model::EnvTarget& target,
                         const EnvDomain& domain) {
    for (const auto& e : s.envelopes) {
        if (e.value->target.object != target.object) continue;
        bool same = e.value->target.param == target.param;
        if (!same && domain.paramId)
            if (auto other = envDomain(app, s, e.value->target, "/param"))
                same = other->paramId == domain.paramId;
        if (same)
            return Error("env.exists",
                         e.id.str() + " already automates " +
                             (domain.paramName.empty() ? target.param : domain.paramName),
                         "/param", "edit its points with env.points.set " + e.id.str());
    }
    return {};
}

Result<EnvAddResult> envAdd(const EnvAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto object = envTarget(app, s, a);
    if (!object) return std::move(object).error();
    model::Envelope env;
    env.target = {*object, a.param};
    const bool plugin = object->kind == model::Kind::Fx;
    auto domain = envDomain(app, s, env.target, "/param", detail::Ambiguity::Refuse);
    if (!domain) return std::move(domain).error();
    if (plugin) {
        env.target.param = domain->canonical;
        SUPPLE_TRY(checkAutomatable(app, s, *object, *domain));
    }
    SUPPLE_TRY(checkNotAutomated(app, s, env.target, *domain));
    if (clipKindOfFx(s, *object) == model::ClipKind::Audio) env.timebase = model::Timebase::Time;
    if (a.points) {
        auto points = envPoints(s, *domain, pointUnit(s, env), *a.points, "/points");
        if (!points) return std::move(points).error();
        env.points = std::move(*points);
    }
    // Named by id or name, stored by its key: the plain values become the key's
    // physical ones.
    if (domain->storedAs)
        for (model::EnvPoint& point : env.points)
            point.value = params::fromClap(domain->storedAs->spec, point.value);
    EnvAddResult out;
    out.points = static_cast<std::int64_t>(env.points.size());
    if (plugin) {
        out.param = env.target.param;
        out.param_name = domain->paramName;
        if (domain->storedAs) out.converted = true;
    }
    const auto why = model::unheardAutomation(s, env.target);
    out.env = app.txn().create(std::move(env)).str();
    if (!why.empty()) ctx.warn("automation.ignored", why, "/envelopes/" + out.env);
    return out;
}

void addEnvAdd(cmd::Registry& registry) {
    Command<EnvAddArgs, EnvAddResult> c("env.add", Kind::Edit, cmd::Exposure::McpTool);
    c.summary =
        "Automate a parameter: a track's or route's mixer control, or a "
        "plugin's.";
    c.mcpHint =
        "Give one target and its parameter. Optional points use the "
        "parameter's units.";
    c.description =
        "Target one of track (param volume|pan|mute; "
        "width|pan_left|pan_right|pan_boost on "
        "channels/busses; playrate only on tr_0), route "
        "(volume|pan|mute), group (VCA volume|mute), or "
        "fx (a semantic key such as \"gain\" or \"filter1.cutoff\", "
        "or for other plugins a "
        "CLAP id or parameter name; a semantic plugin's parameter "
        "named by id or name is "
        "stored by its key, its plain points converted to the key's "
        "units: converted; host.wet, 0..100 percent, and host.bypass, on at 0.5, are "
        "what fx.set sets as wet and bypass), or "
        "module (a rack module's knob by key, values in its "
        "unit, a choice by its key; module.describe). points: "
        "[{beat|bar|seconds, value, "
        "shape?, tension?}]; "
        "values in the parameter's unit (dB, %, Hz… — text like "
        "\"800 Hz\" works for "
        "plugins); shapes linear, square, slow, fast_start, "
        "fast_end, bezier. Plugin values "
        "move along the parameter's curve (a log cutoff sweeps "
        "evenly in pitch). take (param "
        "volume|pan|mute): a take envelope, its points in beats from "
        "the item's start (it "
        "moves with the item), or on a clip's take from the clip's "
        "start in beats (MIDI) or "
        "seconds (audio); it shapes the take after its take FX (a "
        "MIDI take needs an "
        "instrument in its take FX). Master playrate points are "
        "finite numeric ratios "
        "0.25..4.0; an active nonempty master curve replaces the "
        "saved scalar during "
        "playback and rendering. Audio sources convert before take "
        "FX/live mixing; MIDI "
        "and automation follow the same timeline clock. Width and "
        "dual pans use -100..100 "
        "percent; pan_boost uses 0..1 (on at 0.5), overriding the "
        "effective law's "
        "boost while the envelope is active and nonempty. With one "
        "point the envelope is a level that the control goes on "
        "setting; from two on it plays instead of the control.";
    c.tags = {"automation"};
    c.args = schema::object<EnvAddArgs>("env_add_args")
                 .field("track", &EnvAddArgs::track, idArg("tr", "Track"))
                 .field("module", &EnvAddArgs::module, idArg("mo", "Rack module"))
                 .field("take", &EnvAddArgs::take, idArg("tk", "Take"))
                 .field("group", &EnvAddArgs::group, idArg("gr", "VCA group"))
                 .field("fx", &EnvAddArgs::fx, idArg("fx", "Plugin instance"))
                 .field("route", &EnvAddArgs::route, idArg("sd", "Route"))
                 .field("param", &EnvAddArgs::param)
                 .field("points", &EnvAddArgs::points, schema::arrayOf(envPointSchema()))
                 .build();
    c.result = schema::object<EnvAddResult>("env_add")
                   .field("env", &EnvAddResult::env)
                   .field("points", &EnvAddResult::points)
                   .field("param", &EnvAddResult::param,
                          schema::string().doc("A plug-in parameter's canonical reference: "
                                               "its semantic key or decimal id."))
                   .field("param_name", &EnvAddResult::param_name,
                          schema::string().doc("A plug-in parameter's display name."))
                   .field("converted", &EnvAddResult::converted,
                          schema::boolean().doc(
                              "True when a semantic plugin's parameter was named by id or "
                              "name: the points were plain values, stored converted to the "
                              "key's units (env.list shows those)."))
                   .build();
    c.examples = {
        {"Fade a track out over bar 2",
         j(R"({"track": "tr_1", "param": "volume", "points": [{"bar": 2, "value": 0}, {"bar": 3, "value": "-60 dB"}]})"),
         j(R"({"env": "en_1", "points": 2})"), "song"},
        {"Sweep a plugin parameter",
         j(R"({"fx": "fx_2", "param": "gain", "points": [{"beat": 0, "value": "-12 dB", "shape": "slow"}, {"beat": 4, "value": 0}]})"),
         j(R"({"env": "en_1", "points": 2, "param": "gain", "param_name": "<any>"})"),
         "song_with_fx"},
        {"An effect that is heard in bar 2 only",
         j(R"({"fx": "fx_2", "param": "host.bypass", "points": [{"bar": 1, "value": true, "shape": "square"}, {"bar": 2, "value": false, "shape": "square"}, {"bar": 3, "value": true}]})"),
         j(R"({"env": "en_1", "points": 3, "param": "host.bypass", "param_name": "Bypass"})"),
         "song_with_fx"},
        {"Duck a take halfway through its item",
         j(R"({"take": "tk_1", "param": "volume", "points": [{"beat": 0, "value": 0}, {"beat": 2, "value": "-12 dB"}]})"),
         j(R"({"env": "en_1", "points": 2})"), "song_with_audio"},
        {"A rack module's knob: a VCA opening over a bar",
         j(R"({"module": "mo_3", "param": "level", "points": [{"beat": 0, "value": -40}, {"beat": 4, "value": 0}]})"),
         j(R"({"env": "en_1", "points": 2})"), "song_with_rack"},
        {"Master rate envelope",
         j(R"({"track":"tr_0","param":"playrate","points":[{"beat":0,"value":1},{"beat":4,"value":2}]})"),
         j(R"({"env":"en_1","points":2})"), "empty"}};
    c.run = envAdd;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

void addEnvWriteCommit(cmd::Registry& registry) {
    struct WritePoint {
        double pos = 0, value = 0;
        std::optional<model::PointShape> shape;  // linear, unless a cut curve goes on from here
        std::optional<double> tension;
    };
    struct WriteArgs {
        std::string env;
        double after = 0, through = 0;
        std::vector<WritePoint> points;
    };
    Command<WriteArgs, Empty> c("env.write.commit", Kind::Edit, cmd::Exposure::Internal);
    c.summary = "Record what a write pass wrote into an envelope as a replayable edit.";
    c.description =
        "Points with after < pos <= through go and the given points come in, in "
        "the "
        "envelope's own units (beats or seconds by its timebase, stored values).";
    c.args = schema::object<WriteArgs>("env_write_commit_args")
                 .field("env", &WriteArgs::env, idArg("en", "Envelope"))
                 .field("after", &WriteArgs::after)
                 .field("through", &WriteArgs::through)
                 .field("points", &WriteArgs::points,
                        schema::arrayOf(schema::object<WritePoint>("env_write_point")
                                            .field("pos", &WritePoint::pos)
                                            .field("value", &WritePoint::value)
                                            .field("shape", &WritePoint::shape,
                                                   model::schemaOf<model::PointShape>())
                                            .field("tension", &WritePoint::tension)
                                            .build()))
                 .build();
    c.run = [](const WriteArgs& a, Context& ctx) -> Result<Empty> {
        EngineApp& engine = app(ctx);
        auto id = existing<model::Envelope>(engine.view(), a.env, "/env");
        if (!id) return std::move(id).error();
        std::vector<model::EnvPoint> points;
        for (const auto& p : a.points)
            points.push_back({p.pos, p.value, p.shape.value_or(model::PointShape::Linear),
                              p.tension.value_or(0)});
        engine.automation().write(*id, a.after, a.through, points);
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

Result<EnvCount> envPointsSet(const EnvPointsSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Envelope>(s, a.env, "/env");
    if (!id) return std::move(id).error();
    const model::Envelope& env = *s.envelopes.find(*id);
    auto domain = envDomain(app, s, env.target, "/env");
    if (!domain) return std::move(domain).error();
    const PointUnit unit = pointUnit(s, env);
    auto points = envPoints(s, *domain, unit, a.points, "/points");
    if (!points) return std::move(points).error();
    if (a.fromBeat || a.toBeat) {
        const auto position = [&](double beat) {
            return unit == PointUnit::SongSeconds ? s.timeMap->secondsAt(beat) : beat;
        };
        const double from = a.fromBeat ? position(*a.fromBeat) : 0.0;
        const double to = a.toBeat ? position(*a.toBeat) : std::numeric_limits<double>::infinity();
        std::vector<model::EnvPoint> kept;
        for (const auto& point : env.points)
            if (point.pos < from || point.pos >= to) kept.push_back(point);
        points->insert(points->begin(), kept.begin(), kept.end());
        sortPoints(*points);
    }
    const auto count = static_cast<std::int64_t>(points->size());
    app.txn().modify<model::Envelope>(*id,
                                      [&](model::Envelope& e) { e.points = std::move(*points); });
    return EnvCount{count};
}

void addEnvPointsSet(cmd::Registry& registry) {
    Command<EnvPointsSetArgs, EnvCount> c("env.points.set", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Replace an envelope's points (all of them, or those in a beat range).";
    c.description =
        "from_beat/to_beat: replace only points with from_beat <= "
        "beat < to_beat. On a "
        "clip's take or take FX they are in the clip's unit from its "
        "start (beats, or "
        "seconds on an audio clip).";
    c.tags = {"automation"};
    c.args = schema::object<EnvPointsSetArgs>("env_points_set_args")
                 .field("env", &EnvPointsSetArgs::env, idArg("en", "Envelope"))
                 .field("points", &EnvPointsSetArgs::points, schema::arrayOf(envPointSchema()))
                 .field("from_beat", &EnvPointsSetArgs::fromBeat, schema::number().min(0))
                 .field("to_beat", &EnvPointsSetArgs::toBeat, schema::number().min(0))
                 .build();
    c.result = schema::object<EnvCount>("env_count").field("points", &EnvCount::points).build();
    c.examples = {
        {"Three points",
         j(R"({"env": "en_1", "points": [{"beat": 0, "value": -6}, {"beat": 2, "value": 0, "shape": "square"}, {"beat": 3, "value": "-3 dB"}]})"),
         j(R"({"points": 3})"), "song_with_env"}};
    c.run = envPointsSet;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

Result<Empty> envSet(const EnvSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Envelope>(s, a.env, "/env");
    if (!id) return std::move(id).error();
    // A saved step from before this rule still replays: its pass writes nothing.
    if (a.mode && model::writes(*a.mode) && !app.history().replaying() &&
        !model::recordable(s, s.envelopes.find(*id)->target))
        return Error("env.mode",
                     "moves are not recorded into the envelopes of takes and clip take FX", "/mode",
                     "keep mode read and edit its points with env.points.set");
    app.txn().modify<model::Envelope>(*id, [&](model::Envelope& e) {
        if (a.active) e.active = *a.active;
        if (a.visible) e.visible = *a.visible;
        if (a.mode) e.mode = *a.mode;
    });
    return Empty{};
}

void addEnvSet(cmd::Registry& registry) {
    Command<EnvSetArgs, Empty> c("env.set", Kind::Edit);
    c.summary = "Set an envelope's active flag and mode (read, touch, latch, write).";
    c.description =
        "visible shows or hides the envelope's lane in the arrange "
        "view (a hidden envelope "
        "still plays while active).";
    c.tags = {"automation"};
    c.args = schema::object<EnvSetArgs>("env_set_args")
                 .field("env", &EnvSetArgs::env, idArg("en", "Envelope"))
                 .field("active", &EnvSetArgs::active)
                 .field("visible", &EnvSetArgs::visible)
                 .field("mode", &EnvSetArgs::mode, model::schemaOf<model::EnvMode>())
                 .build();
    c.examples = {{"Mute the automation", j(R"({"env": "en_1", "active": false})"), j("{}"),
                   "song_with_env"}};
    c.run = envSet;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

void addEnvRemove(cmd::Registry& registry) {
    Command<EnvRef, Empty> c("env.remove", Kind::Edit);
    c.summary = "Remove an envelope (the parameter returns to its set value).";
    c.tags = {"automation"};
    c.args = schema::object<EnvRef>("env_ref")
                 .field("env", &EnvRef::env, idArg("en", "Envelope"))
                 .build();
    c.examples = {{"Remove", j(R"({"env": "en_1"})"), j("{}"), "song_with_env"}};
    c.run = [](const EnvRef& a, Context& ctx) -> Result<Empty> {
        EngineApp& app = engine::app(ctx);
        auto id = existing<model::Envelope>(app.view(), a.env, "/env");
        if (!id) return std::move(id).error();
        app.txn().remove<model::Envelope>(*id);
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Strip});
}

Result<EnvList> envList(const EnvListArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    if (a.object)
        if (auto id = automated(s, *a.object, "/object"); !id) return std::move(id).error();
    EnvList out;
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        if (a.object && env.target.object.str() != *a.object) continue;
        EnvEntry row{e.id.str(),
                     env.target.object.str(),
                     env.target.param,
                     model::schemaOf<model::EnvMode>().encode(env.mode).asString(),
                     static_cast<std::int64_t>(env.points.size()),
                     env.active,
                     env.visible,
                     std::nullopt};
        if (env.target.object.kind == model::Kind::Fx)
            if (auto domain = envDomain(app(ctx), s, env.target, "/object"))
                row.param_name = domain->paramName;
        out.envelopes.push_back(std::move(row));
    }
    return out;
}

void addEnvList(cmd::Registry& registry) {
    Command<EnvListArgs, EnvList> c("env.list", Kind::Query);
    c.summary = "List envelopes, all or those of one object.";
    c.tags = {"automation"};
    c.args =
        schema::object<EnvListArgs>("env_list_args")
            .elsewhere("track", "pass the track id as object")
            .elsewhere("fx", "pass the effect id as object")
            .field(
                "object", &EnvListArgs::object,
                schema::string().doc("Id of a track, route, take, VCA group, plug-in or module."))
            .build();
    auto entry = schema::object<EnvEntry>("env_entry")
                     .field("env", &EnvEntry::env)
                     .field("target", &EnvEntry::target)
                     .field("param", &EnvEntry::param)
                     .field("points", &EnvEntry::points)
                     .field("active", &EnvEntry::active)
                     .field("visible", &EnvEntry::visible)
                     .field("param_name", &EnvEntry::param_name,
                            schema::string().doc("A plug-in parameter's display name."))
                     .field("mode", &EnvEntry::mode)
                     .build();
    c.result = schema::object<EnvList>("env_list")
                   .field("envelopes", &EnvList::envelopes, schema::arrayOf(entry))
                   .build();
    c.examples = {
        {"All", j("{}"),
         j(R"({"envelopes": [{"env": "en_1", "target": "fx_2", "param": "gain", "points": 2, "active": true, "visible": true, "mode": "read", "param_name": "<any>"}]})"),
         "song_with_env"}};
    c.run = envList;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerEnvelopeCommands(cmd::Registry& registry) {
    addEnvAdd(registry);
    addEnvWriteCommit(registry);
    addEnvPointsSet(registry);
    addEnvSet(registry);
    addEnvRemove(registry);
    addEnvList(registry);
}

}  // namespace supple::engine
