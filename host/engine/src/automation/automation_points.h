// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The points env.* takes, and where they lie.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "automation/env_domain.h"
#include "supple/base/result.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {

struct EnvPointArg {
    std::optional<double> beat, seconds;
    std::optional<std::int64_t> bar;
    json::Value value;
    std::optional<model::PointShape> shape;
    std::optional<double> tension;
};
schema::Schema<EnvPointArg> envPointSchema();

// What an envelope's positions count: beats or seconds of the song, beats from
// the start of the item its take is in, or, on a clip's take or take FX, beats
// (MIDI) or seconds (audio) from the clip's start (ADR-0097).
enum class PointUnit { SongBeats, SongSeconds, ItemBeats, ClipBeats, ClipSeconds };
PointUnit pointUnit(const model::Session& s, const model::Envelope& env);

// One point: a value in the envelope's domain, linear unless shaped.
Result<model::EnvPoint> envPoint(const EnvDomain& domain, double pos, const json::Value& value,
                                 std::optional<model::PointShape> shape,
                                 std::optional<double> tension, const std::string& path);

// The points as `env` stores them, in order. Each says its place once, in a way its unit can hold:
// what is drawn on a take also before its start, on what its item leaves out there.
Result<std::vector<model::EnvPoint>> envPoints(const model::Session& s, const EnvDomain& domain,
                                               const model::Envelope& env,
                                               const std::vector<EnvPointArg>& in,
                                               const std::string& path);

void sortPoints(std::vector<model::EnvPoint>& points);

}  // namespace supple::engine
