// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "commands/command_helpers.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <utility>

#include "automation/env_domain.h"
#include "commands/owner_args.h"
#include "supple/commands/dsp.h"
#include "supple/engine/plugin_layout.h"
#include "supple/engine/racks.h"
#include "supple/model/automation_move.h"
#include "supple/time/timeline.h"

namespace supple::engine {

schema::Schema<std::string> idArg(const char* kindPrefix, const char* what) {
    return schema::string()
        .pattern(std::string("^") + kindPrefix + "_[0-9]+$", std::string(what) + " id")
        .doc(std::string(what) + " id, e.g. \"" + kindPrefix + "_1\".");
}

// model::kRouteWarningReasons as a string enum.
schema::Schema<model::RouteWarningReason> routeWarningReasonSchema() {
    return schema::enumeration<model::RouteWarningReason>(model::kRouteWarningReasons);
}

schema::Schema<RecordingWarning> recordingWarningSchema() {
    static const auto result =
        schema::object<RecordingWarning>("recording_warning")
            .field("code", &RecordingWarning::code)
            .field("message", &RecordingWarning::message)
            .field("path", &RecordingWarning::path)
            .field("hint", &RecordingWarning::hint)
            .field("track", &RecordingWarning::track)
            .field("file", &RecordingWarning::file)
            .field("reason", &RecordingWarning::reason, routeWarningReasonSchema())
            .build();

    return result;
}

schema::Schema<RecordedInfo> recordedSchema() {
    static const auto result =
        schema::object<RecordedInfo>("recorded_take")
            .field("track", &RecordedInfo::track)
            .field("item", &RecordedInfo::item)
            .field("take", &RecordedInfo::take)
            .field("file", &RecordedInfo::file)
            .field("seconds", &RecordedInfo::seconds)
            .field("lost_frames", &RecordedInfo::lostFrames)
            .field("takes", &RecordedInfo::takes)
            .field("stacked", &RecordedInfo::stacked,
                   schema::boolean().doc("The takes went into an existing item."))
            .field("warnings", &RecordedInfo::warnings, schema::arrayOf(recordingWarningSchema()))
            .defaultValue(json::Value::array())
            .omitIfDefault()
            .build();

    return result;
}

// A mixer parameter's unit, or none when `param` is not one.
static std::optional<units::Unit> mixerUnit(model::Kind kind, const std::string& param) {
    if (param == "volume") return units::Unit::dB;
    if (param == "pan" || (kind == model::Kind::Track &&
                           (param == "width" || param == "pan_left" || param == "pan_right")))
        return units::Unit::percent;
    if (kind == model::Kind::Track && param == "pan_boost") return units::Unit::none;
    if (param == "mute") return units::Unit::none;
    return std::nullopt;
}

bool mixesDry(EngineApp& app, Id id, const model::FxInstance& fx) {
    const auto ports = app.fx().ports(id, fx);
    return !ports || mixesDry(*ports);
}

// The wet level or the bypass of a plug-in.
static Result<EnvDomain> hostDomain(EngineApp& app, const model::Session& s,
                                    const model::EnvTarget& t, const char* path) {
    const model::FxInstance& fx = *s.fx.find(t.object);
    const bool wet = t.param == model::kWetParam;
    if (clipKindOfFx(s, t.object))
        return Error("clip.unsupported",
                     "the wet level and the bypass of a clip's take FX follow no envelope", path,
                     "automate a parameter of the plug-in, or put the plug-in on the track");
    if (wet && !mixesDry(app, t.object, fx))
        return Error("env.param", "an instrument has no dry sound to mix with", path,
                     "automate its level, or its host.bypass");
    if (const auto notes = wet ? Result<bool>(false) : app.fx().outputsNotes(t.object, fx);
        notes && *notes)
        return Error("env.param", "the bypass of a plug-in that sends notes follows no envelope",
                     path, "automate a parameter of the plug-in, or mute its MIDI send");
    EnvDomain d;
    d.mixer = wet ? units::Unit::percent : units::Unit::none;
    d.range = wet ? std::pair{0.0, 100.0} : std::pair{0.0, 1.0};
    d.canonical = t.param;
    d.paramName = wet ? "Wet level" : "Bypass";
    return d;
}

Result<EnvDomain> envDomain(EngineApp& app, const model::Session& s, const model::EnvTarget& t,
                            const char* path, detail::Ambiguity ambiguity) {
    EnvDomain d;
    if (t.object.kind == model::Kind::Track && (t.param == "width" || t.param == "pan_left" ||
                                                t.param == "pan_right" || t.param == "pan_boost")) {
        const auto* track = s.tracks.find(t.object);
        if (track && track->type == model::StripType::Master)
            return Error("track.strip_type", "a master's pan is a balance", path,
                         "automate pan modes and gain compensation on channels or busses");
    }
    if (t.param == "playrate" && t.object.kind != model::Kind::Fx) {
        if (t.object != model::kMaster)
            return Error("env.target", "master playrate belongs to tr_0", path,
                         "use env.add {track: tr_0, param: playrate}");
        d.playrate = true;
        return d;
    }
    if (t.object.kind == model::Kind::Module) {
        const model::RackModule* m = s.modules.find(t.object);
        if (!m) return Error("module.unknown", "no module " + t.object.str(), path, "rack.get");
        if (m->fx)
            return Error("env.param", "a plugin module's knobs are its plug-in's", path,
                         "env.add {fx: \"" + m->fx->str() + "\", param}");
        const auto* type = app.modules()->find(m->type);
        if (!type)
            return Error("rack.unknown_type", "the type of " + t.object.str() + " is not installed",
                         path, "module.list shows what is");
        std::string keys;
        for (const auto& p : type->type->params()) {
            if (p.output || p.hidden) continue;
            if (p.key == t.param) {
                d.knob = p;
                return d;
            }
            keys += (keys.empty() ? "" : ", ") + p.key;
        }
        return Error("env.param", type->type->id() + " has no knob \"" + t.param + "\"", path,
                     keys.empty() ? "it has no knobs" : "knobs: " + keys);
    }
    if (t.object.kind == model::Kind::Route && t.param == "pan")
        if (const auto* route = s.routes.find(t.object); route && model::rackSendHome(s, *route))
            return Error("route.rack_send", "a rack send has level and mute only", path,
                         "automate volume or mute; pan in the rack or on the buss");
    if (t.object.kind != model::Kind::Fx) {
        d.mixer = mixerUnit(t.object.kind, t.param);
        if (!d.mixer)
            return Error(t.object.kind == model::Kind::Track ? "track.strip_type" : "env.param",
                         "no automatable parameter \"" + t.param + "\" on " + t.object.str(), path,
                         t.object.kind == model::Kind::Track
                             ? "automate volume, pan, mute, width, pan_left, pan_right or pan_boost"
                             : "volume, pan, mute");
        return d;
    }
    if (model::hostControl(t)) return hostDomain(app, s, t, path);
    const model::FxInstance& fx = *s.fx.find(t.object);
    auto schema = app.fx().schema(fx);
    if (!schema) return std::move(schema).error();
    auto list = app.fx().params(fx);
    if (!list) return std::move(list).error();
    auto info = app.plugins().find(fx.plugin.id);
    const std::string plugin = info && !info->name.empty() ? info->name : fx.plugin.id;
    // The one resolver.
    auto ref = detail::resolveParam(*list, schema->isObject() ? &*schema : nullptr, t.param, plugin,
                                    ambiguity);
    if (!ref) {
        Error e = detail::recodeParamError(std::move(ref).error(), "env.param");
        if (e.code == "param.unknown") {
            e.code = "env.param";
            std::string keys;
            if (const json::Value* ps = schema->isObject() ? schema->find("params") : nullptr)
                for (const auto& m : ps->asObject()) keys += (keys.empty() ? "" : ", ") + m.key;
            e.hint = keys.empty()
                         ? "use a parameter id or name from fx.describe"
                         : "keys: " + keys + "; or a parameter id or name from fx.describe";
        }
        e.path = path;
        return e;
    }
    d.canonical = ref->canonical;
    d.paramId = ref->id;
    d.paramName = ref->name();
    if (ref->semantic) {
        auto spec = params::fromDescription(ref->canonical, *ref->semantic);
        if (!spec) return std::move(spec).error();
        if ((*spec)->spec.flags & params::kReadonly)
            return Error("env.param", t.param + " is read-only", path,
                         "choose a writable parameter from fx.describe instead of automating a "
                         "read-only output");
        d.semantic = std::move(*spec);
        return d;
    }
    d.clapRange = std::pair{ref->info->min, ref->info->max};
    if (ref->respelled()) {
        auto spec = params::fromDescription(ref->canonical, *ref->described);
        if (!spec) return std::move(spec).error();
        d.storedAs = std::move(*spec);
    }
    return d;
}

Status checkAutomatable(EngineApp& app, const model::Session& s, Id fx, const EnvDomain& domain,
                        const std::string& path) {
    if (!domain.paramId) return {};
    const auto params = app.fx().stateParams(fx, *s.fx.find(fx));
    if (!params) return {};
    for (const host::ParamInfo& p : *params)
        if (p.id == *domain.paramId && !(p.flags & CLAP_PARAM_IS_AUTOMATABLE))
            return Error("env.param",
                         domain.paramName +
                             " is not automatable: the plug-in does not let a host automate it",
                         path, "set its value with fx.param.set {fx, values}");
    return {};
}

Result<double> envValue(const EnvDomain& d, const json::Value& v, const std::string& path) {
    if (d.playrate) {
        if (!v.isNumber() || !std::isfinite(v.asDouble()) || v.asDouble() < model::kMinPlayrate ||
            v.asDouble() > model::kMaxPlayrate)
            return Error("playrate.range", "master playrate needs a ratio in 0.25..4.0", path,
                         "provide a finite numeric playback ratio from 0.25 to 4.0");
        return v.asDouble();
    }
    auto located = [&](Result<double> r) -> Result<double> {
        if (r) return r;
        Error e = std::move(r).error();
        if (e.path.empty()) e.path = path;
        return e;
    };
    if (d.semantic) return located(params::fromJson(d.semantic->spec, v, true));
    if (d.knob) {
        using K = script::detail::ParamModel::Kind;
        const script::detail::ParamModel& p = *d.knob;
        if (p.kind == K::Choice && v.isString()) {
            if (const auto k = script::detail::findChoice(p, v.asString()))
                return static_cast<double>(*k);
        } else if (p.kind == K::Toggle && v.isBool()) {
            return v.asBool() ? 1.0 : 0.0;
        } else if (v.isNumber() && std::isfinite(v.asDouble())) {
            const double x = std::clamp(v.asDouble(), p.min, p.max);
            return p.kind == K::Continuous ? x : std::round(x);
        }
        return Error("env.value",
                     p.kind == K::Choice   ? "one of the knob's choices (its key) or an index"
                     : p.kind == K::Toggle ? "true, false, 0 or 1"
                                           : "a number in the knob's unit",
                     path, "module.describe lists the knob's range, unit and choices");
    }
    if (d.mixer) {
        if (v.isBool()) return v.asBool() ? 1.0 : 0.0;
        const auto given =
            v.isNumber() ? std::optional(Result<double>(v.asDouble()))
            : v.isString() && *d.mixer != units::Unit::none
                ? std::optional(located(units::parseQuantity(v.asString(), *d.mixer)))
                : std::nullopt;
        if (given && *given && d.range &&
            !(**given >= d.range->first && **given <= d.range->second))
            return Error(
                "env.value", "out of range", path,
                *d.mixer == units::Unit::percent ? "0 to 100 percent" : "true, false, 0 or 1");
        if (given) return *given;
        return Error(
            "env.value", "a number (or text with a unit)", path,
            "provide a number in the parameter's physical unit, or unit text such as \"-6 dB\"");
    }
    if (!v.isNumber())
        return Error(
            "env.value", "a CLAP value (number)", path,
            "provide a numeric CLAP value within the parameter range shown by fx.describe");
    return std::clamp(v.asDouble(), d.clapRange->first, d.clapRange->second);
}

std::function<midi::Meter(int)> meterContext(const model::Session& s, double atBeat) {
    const auto map = s.timeMap;
    const int first = map->barBeat(std::max(0.0, atBeat)).bar;
    return [map, first](int bar) {
        const auto absolute = std::clamp<std::int64_t>(std::int64_t(first) + bar - 1, 1, INT_MAX);
        const auto meter = map->meterAt(static_cast<int>(absolute));
        return midi::Meter{meter.numerator, meter.denominator};
    };
}

Result<NotationCompiled> compileNotationFull(const model::Session& s, const std::string& text,
                                             double atBeat) {
    notation::CompileContext cc;
    cc.ppq = s.project->ppq;
    cc.meterAt = meterContext(s, atBeat);
    auto compiled = notation::compile(text, cc);
    if (!compiled) {
        Error e = std::move(compiled).error();
        if (e.path.empty() || e.path.front() != '/') e.path = "/notation";
        return e;
    }
    NotationCompiled out;
    out.source.sequence = std::move(compiled->sequence);
    out.beats = static_cast<double>(out.source.sequence.length) / out.source.sequence.ppq;
    out.chords = std::move(compiled->chords);
    return out;
}

Result<std::pair<model::MidiSource, double>> compileNotation(const model::Session& s,
                                                             const std::string& text,
                                                             double atBeat) {
    auto full = compileNotationFull(s, text, atBeat);
    if (!full) return std::move(full).error();
    return std::pair{std::move(full->source), full->beats};
}

void recordMove(Context& ctx, const model::EnvTarget& target, double value) {
    const auto envelope = app(ctx).automation().record(target, value);
    if (!envelope) return;
    const std::string id = envelope->str();
    ctx.warn("automation.overrides",
             id + " plays the " + target.param + " of " + target.object.str() +
                 ", so the value set here is not heard; play in touch mode (env.set) to write the "
                 "move into it, or set it active: false",
             "/envelopes/" + id);
}

void recordSettings(Context& ctx, const model::Session& before, Id fx,
                    const std::function<std::optional<double>(const EnvDomain&)>& now) {
    EngineApp& e = app(ctx);
    if (e.history().replaying()) return;
    const model::Session s = e.view();
    std::set<std::string> played;
    for (const auto& lane : s.envelopes)
        if (lane.value->target.object == fx && !model::hostControl(lane.value->target))
            played.insert(lane.value->target.param);
    for (const std::string& param : played) {
        const model::EnvTarget target{fx, param};
        const auto domain = envDomain(e, s, target, "");
        const auto value = domain ? now(*domain) : std::nullopt;
        if (!value) continue;
        // A plug-in may keep its values with less precision than it is told them.
        const auto differs = [&](double other) {
            return std::abs(other - *value) > 1e-6 * std::max(1.0, std::abs(*value));
        };
        const auto lane = model::playingEnvelope(s, target);
        const bool level = lane && model::levelEnvelope(s, *lane);
        const auto was =
            level ? s.envelopes.find(*lane)->points.front().value : e.controlValue(before, target);
        if (!was || differs(*was)) recordMove(ctx, target, *value);
    }
}

void recordPatch(Context& ctx, const model::Session& before, Id fx, const json::Value& patch) {
    const json::Value* params = patch.find("params");
    if (!params || !params->isObject()) return;
    recordSettings(ctx, before, fx, [&](const EnvDomain& domain) -> std::optional<double> {
        const json::Value* given = params->find(domain.canonical);
        if (!given) return std::nullopt;
        const auto value = envValue(domain, *given, "");
        return value ? std::optional(*value) : std::nullopt;
    });
}

void carryTakeLanes(EngineApp& app, const model::Session& from, const model::Item& item,
                    const std::vector<Id>& takes, double to) {
    const bool effects = std::any_of(item.takes.begin(), item.takes.end(), [&](Id id) {
        const model::Take* take = from.takes.find(id);
        return take && !take->chain.empty();
    });
    if (!effects) return;
    const EditHistory& history = app.history();
    if (history.replaying() && !model::lanesAsNow(history.replayed()->minor)) return;
    const model::Session s = app.txn().preview();
    const auto keeps = model::itemTimebase(from, item) == model::Timebase::Beats
                           ? model::Timebase::Beats
                           : model::Timebase::Time;
    model::moveTakeLanes(app.txn(), s, takes, model::itemSpan(from, item).startBeat, to, keeps,
                         *from.timeMap, scalesOf(app, s));
}

model::ScaleOf scalesOf(EngineApp& app, const model::Session& s) {
    // Kept, as a plug-in answers with the text of all its parameters.
    auto known = std::make_shared<std::map<std::pair<model::Id, std::string>, model::EvenScale>>();
    return [&app, &s, known](const model::EnvTarget& target) {
        const auto [at, fresh] = known->try_emplace({target.object, target.param});
        if (fresh) at->second = app.evenScale(s, target);
        return at->second;
    };
}

model::Track newStrip(EngineApp& app, model::StripType type) {
    model::Track strip;
    strip.type = type;
    if (type == model::StripType::Master) return strip;
    strip.parent = model::kMaster;
    strip.color = model::nextTrackColor(app.view());
    if (type == model::StripType::Channel) strip.record.monitor = app.defaultMonitor();
    return strip;
}

schema::Schema<IdResult> idResultSchema() {
    static const auto result =
        schema::object<IdResult>("created_id").field("id", &IdResult::id).build();

    return result;
}

std::string cycleText(const model::Session& s, const std::vector<Id>& path, bool ids) {
    std::string out;
    for (Id at : path) {
        const bool rack = at.kind == model::Kind::Rack;
        out += out.empty() ? "" : " -> ";
        out += rack ? model::rackLabel(s, at) : model::trackLabel(s, at);
        if (ids || rack) out += " (" + (ids ? at.str() : std::string("rack")) + ")";
    }
    return out;
}

dsp_commands::Host dspHost(EngineApp& app, double sampleRate) {
    auto ofProject = app.plugins().scriptFolders();
    if (!ofProject.empty()) ofProject.erase(ofProject.begin());  // the library
    return {.scriptDir = app.scriptDir(),
            .outputDir = app.rendersDir(),
            .settings = {.sampleRate = sampleRate},
            .identity = app.options().identity,
            .findPlugin = [&app](std::string_view id) { return app.plugins().find(id); },
            .rescan = [&app] { return app.plugins().catalogue(host::Rescan::Changed); },
            .projectScripts = std::move(ofProject)};
}

}  // namespace supple::engine
