// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "automation/automation_points.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

// A point on a clip counts from the clip's start in the clip's own unit.
Result<double> clipPosition(const EnvPointArg& a, bool audio, const std::string& path) {
    if (audio ? !a.seconds || a.beat || a.bar : !a.beat || a.seconds || a.bar)
        return Error("clip.unsupported",
                     audio ? "an audio clip's take and take FX envelopes take seconds "
                             "from its start"
                           : "a MIDI clip's take and take FX envelopes take beats from "
                             "its start",
                     path,
                     audio ? "e.g. {\"seconds\": 0.5, \"value\": -6}; a clip has no bars"
                           : "e.g. {\"beat\": 2, \"value\": -6}; a clip has no bars");
    const double pos = audio ? *a.seconds : *a.beat;
    if (!std::isfinite(pos) || std::abs(pos) > 1e9)
        return Error("env.position", "a point's position must be finite", path,
                     "give a position within the clip");
    return pos;
}

Result<double> position(const model::Session& s, PointUnit unit, const EnvPointArg& a,
                        const std::string& path) {
    if (unit == PointUnit::ClipBeats || unit == PointUnit::ClipSeconds)
        return clipPosition(a, unit == PointUnit::ClipSeconds, path);
    if (unit == PointUnit::ItemBeats && !a.beat)
        return Error("env.position", "a take's envelope takes beats from the item's start", path,
                     "e.g. {\"beat\": 0, \"value\": -6} at the item's start");
    if (a.beat.has_value() + a.bar.has_value() + a.seconds.has_value() != 1)
        return Error("env.position", "give one of beat, bar or seconds", path,
                     "provide exactly one of beat, bar or seconds for each point");
    const double beat = beatsOf(s, a.beat, a.bar, a.seconds);
    SUPPLE_TRY(model::checkedBeat(s, unit == PointUnit::ItemBeats ? std::abs(beat) : beat,
                                  path + (a.seconds ? "/seconds"
                                          : a.bar   ? "/bar"
                                                    : "/beat")));
    if (unit == PointUnit::SongSeconds) return a.seconds.value_or(s.timeMap->secondsAt(beat));
    return beat;
}

}  // namespace

schema::Schema<EnvPointArg> envPointSchema() {
    return schema::object<EnvPointArg>("env_point_arg")
        .field("beat", &EnvPointArg::beat,
               schema::number().doc("Below 0 only on a take: before its item's start."))
        .field("bar", &EnvPointArg::bar,
               schema::integer().range(1, std::numeric_limits<int>::max()))
        .field("seconds", &EnvPointArg::seconds, schema::number())
        .field("value", &EnvPointArg::value)
        .field("shape", &EnvPointArg::shape, model::schemaOf<model::PointShape>())
        .field("tension", &EnvPointArg::tension, schema::number().range(-1, 1))
        .build();
}

PointUnit pointUnit(const model::Session& s, const model::Envelope& env) {
    const Id object = env.target.object;
    const bool take = object.kind == model::Kind::Take;
    if (const auto clip = take ? clipKindOfTake(s, object) : clipKindOfFx(s, object))
        return *clip == model::ClipKind::Audio ? PointUnit::ClipSeconds : PointUnit::ClipBeats;
    if (take) return PointUnit::ItemBeats;
    return env.timebase == model::Timebase::Time ? PointUnit::SongSeconds : PointUnit::SongBeats;
}

Result<model::EnvPoint> envPoint(const EnvDomain& domain, double pos, const json::Value& value,
                                 std::optional<model::PointShape> shape,
                                 std::optional<double> tension, const std::string& path) {
    auto stored = envValue(domain, value, path + "/value");
    if (!stored) return std::move(stored).error();
    model::EnvPoint point;
    point.pos = pos;
    point.value = *stored;
    point.shape = shape.value_or(model::PointShape::Linear);
    point.tension = tension.value_or(0.0);
    return point;
}

void sortPoints(std::vector<model::EnvPoint>& points) {
    std::stable_sort(points.begin(), points.end(),
                     [](const auto& a, const auto& b) { return a.pos < b.pos; });
}

Result<std::vector<model::EnvPoint>> envPoints(const model::Session& s, const EnvDomain& domain,
                                               const model::Envelope& env,
                                               const std::vector<EnvPointArg>& in,
                                               const std::string& path) {
    const PointUnit unit = pointUnit(s, env);
    const bool early = env.target.object.kind == model::Kind::Take;
    std::vector<model::EnvPoint> out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const std::string at = path + "/" + std::to_string(i);
        if (!early && (in[i].beat.value_or(0) < 0 || in[i].seconds.value_or(0) < 0))
            return Error("env.position", "a point lies before the start of the song or the clip",
                         at,
                         "give 0 or more: only what is drawn on a take reaches before its item");
        auto pos = position(s, unit, in[i], at);
        if (!pos) return std::move(pos).error();
        auto point = envPoint(domain, *pos, in[i].value, in[i].shape, in[i].tension, at);
        if (!point) return std::move(point).error();
        out.push_back(*point);
    }
    sortPoints(out);
    return out;
}

}  // namespace supple::engine
