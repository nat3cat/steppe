// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "command_helpers.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <utility>

#include "env_domain.h"
#include "supple/engine/racks.h"
#include "supple/time/timeline.h"

namespace supple::engine {

schema::Schema<std::string> idArg(const char* kindPrefix, const char* what) {
    return schema::string()
        .pattern(std::string("^") + kindPrefix + "_[0-9]+$", std::string(what) + " id")
        .doc(std::string(what) + " id, e.g. \"" + kindPrefix + "_1\".");
}

schema::Schema<Empty> emptySchema() {
    static const auto result = schema::object<Empty>("empty").build();
    return result;
}

schema::Schema<model::FadeShape> fadeShapeSchema() {
    static const auto result =
        schema::enumeration<model::FadeShape>({{model::FadeShape::Linear, "linear"},
                                               {model::FadeShape::Slow, "slow"},
                                               {model::FadeShape::Fast, "fast"},
                                               {model::FadeShape::SlowFast, "slow_fast"},
                                               {model::FadeShape::FastSlow, "fast_slow"},
                                               {model::FadeShape::Cos, "cos"},
                                               {model::FadeShape::Exp, "exp"}});

    return result;
}

// model::kRouteWarningReasons as a string enum (review round 195 F4).
schema::Schema<model::RouteWarningReason> routeWarningReasonSchema() {
    using R = model::RouteWarningReason;
    const auto w = [](R r) { return std::pair{r, model::reasonWord(r)}; };
    return schema::enumeration<R>({w(R::Source), w(R::Cycle), w(R::Limit), w(R::SourceRemoved),
                                   w(R::TargetRemoved), w(R::SourceUnfit), w(R::TargetUnfit)});
}

schema::Schema<RecordingWarning> recordingWarningSchema() {
    static const auto result =
        schema::object<RecordingWarning>("recording_warning")
            .field("code", &RecordingWarning::code, schema::string())
            .field("message", &RecordingWarning::message, schema::string())
            .field("path", &RecordingWarning::path, schema::string())
            .field("hint", &RecordingWarning::hint, schema::string())
            .field("track", &RecordingWarning::track, schema::string())
            .field("file", &RecordingWarning::file, schema::string())
            .field("reason", &RecordingWarning::reason, routeWarningReasonSchema())
            .build();

    return result;
}

schema::Schema<RecordedInfo> recordedSchema() {
    static const auto result =
        schema::object<RecordedInfo>("recorded_take")
            .field("track", &RecordedInfo::track, schema::string())
            .field("item", &RecordedInfo::item, schema::string())
            .field("take", &RecordedInfo::take, schema::string())
            .field("file", &RecordedInfo::file, schema::string())
            .field("seconds", &RecordedInfo::seconds, schema::number())
            .field("lost_frames", &RecordedInfo::lostFrames, schema::integer())
            .field("takes", &RecordedInfo::takes, schema::arrayOf(schema::string()))
            .field("stacked", &RecordedInfo::stacked,
                   schema::boolean().doc("The takes went into an existing item (ADR-0103)."))
            .field("warnings", &RecordedInfo::warnings, schema::arrayOf(recordingWarningSchema()))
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
        if (!m)
            return Error("rack.unknown_module", "no module " + t.object.str(), path, "rack.get");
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
    const model::FxInstance& fx = *s.fx.find(t.object);
    auto schema = app.fxSchema(fx);
    if (!schema) return std::move(schema).error();
    auto list = app.fxParams(fx);
    if (!list) return std::move(list).error();
    auto info = app.findPlugin(fx.plugin.id);
    const std::string plugin = info && !info->name.empty() ? info->name : fx.plugin.id;
    // The one resolver (session-model "Plug-in parameter references").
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
            for (std::size_t k = 0; k < p.choices.size(); ++k)
                if (script::detail::choiceKey(p, k) == v.asString() || p.choices[k] == v.asString())
                    return static_cast<double>(k);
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
        if (v.isNumber()) return v.asDouble();
        if (v.isString() && *d.mixer != units::Unit::none)
            return located(units::parseQuantity(v.asString(), *d.mixer));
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

schema::Schema<IdResult> idResultSchema() {
    static const auto result =
        schema::object<IdResult>("created_id").field("id", &IdResult::id, schema::string()).build();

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

}  // namespace supple::engine
