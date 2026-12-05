// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation writing during playback (ADR-0061).
#include "app_internal.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "file_platform.h"
#include "launch_commit.h"
#include "media_files.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "suspects.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

#include "supple/audio/audio_file.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/closest.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/diagnostics/reports.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/jack.h"
#include "supple/model/env_shape.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/product.h"

#include "../../dsp-commands/script_library.h"
#include "meters.h"
#include "recording.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

namespace {

double envelopePosition(const model::Session& s, const model::Envelope& env, double seconds) {
    return env.timebase == model::Timebase::Time ? seconds : s.timeMap->beatAt(seconds);
}

bool writingMode(model::EnvMode m) {
    return m == model::EnvMode::Touch || m == model::EnvMode::Latch ||
           m == model::EnvMode::LatchPreview || m == model::EnvMode::Write;
}

// All point arithmetic uses the envelope's own coordinate domain.
double envelopeAt(const std::vector<model::EnvPoint>& pts, double position, double fallback) {
    if (pts.empty()) return fallback;
    if (position <= pts.front().pos) return pts.front().value;
    if (position >= pts.back().pos) return pts.back().value;
    const auto next =
        std::upper_bound(pts.begin(), pts.end(), position,
                         [](double b, const model::EnvPoint& p) { return b < p.pos; });
    const model::EnvPoint& b = *next;
    const model::EnvPoint& a = *(next - 1);
    if (b.pos <= a.pos) return b.value;
    return a.value + (b.value - a.value) * model::shapeCurve(a.shape, a.tension,
                                                             (position - a.pos) / (b.pos - a.pos));
}

void insertPoint(std::vector<model::EnvPoint>& pts, double position, double value) {
    model::EnvPoint p;
    p.pos = position;
    p.value = value;
    const auto at = std::upper_bound(pts.begin(), pts.end(), position,
                                     [](double b, const model::EnvPoint& q) { return b < q.pos; });
    pts.insert(at, p);
}

// A strip's static value for an envelope's parameter (a write pass that never
// moved the control flattens to it).
double staticValue(const model::Session& s, const model::EnvTarget& t) {
    if (t.object == model::kMaster && t.param == "playrate") return s.project->playrate.rate;
    if (const model::Track* tr = s.tracks.find(t.object))
        return t.param == "volume"      ? tr->volumeDb
               : t.param == "pan"       ? tr->pan
               : t.param == "width"     ? tr->width
               : t.param == "pan_left"  ? tr->panLeft
               : t.param == "pan_right" ? tr->panRight
               : t.param == "pan_boost" ? (model::panLawOf(*s.project, *tr).boost ? 1.0 : 0.0)
                                        : (tr->mute ? 1.0 : 0.0);
    if (const auto* g = s.groups.find(t.object); g && g->vca)
        return t.param == "volume" ? g->vca->volumeDb : (g->vca->mute ? 1.0 : 0.0);
    if (const model::Route* r = s.routes.find(t.object))
        return t.param == "volume" ? r->volumeDb
               : t.param == "pan"  ? r->pan.percent.value_or(0.0)
                                   : (r->mute ? 1.0 : 0.0);
    return 0.0;
}

}  // namespace

void EngineApp::beginAutomationPass(double seconds) {
    autoWrite_.clear();
    const model::Session s = view();
    for (const auto& e : s.envelopes)
        if (e.value->active && e.value->mode == model::EnvMode::Write &&
            e.value->target.object.kind != model::Kind::Fx) {
            AutoWrite w;
            w.startSeconds = w.lastSeconds = seconds;
            w.lastValue = staticValue(s, e.value->target);
            autoWrite_[e.id] = w;
        }
}

bool EngineApp::writesAutomation(model::Id object, const std::string& param) const {
    if (!engine_ || !txn_ || !engine_->transport().playing) return false;
    const model::Session s = view();
    if (clipKindOfFx(s, object)) return false;  // in clip time: no write pass (C2)
    for (const auto& e : s.envelopes)
        if (e.value->target.object == object && e.value->target.param == param && e.value->active &&
            writingMode(e.value->mode))
            return true;
    return false;
}

void EngineApp::recordAutomation(model::Id object, const std::string& param, double value) {
    // A replayed step's writes come from its logged env.write.commit, not
    // from where the live transport is now (nor into the live pass).
    if (replaying_ || !engine_ || !txn_ || !engine_->transport().playing) return;
    recordAutomationAt(object, param, value, engine_->transport().seconds);
}

void EngineApp::recordAutomationAt(model::Id object, const std::string& param, double value,
                                   double seconds) {
    const model::Session s = view();
    if (clipKindOfFx(s, object)) return;  // in clip time: no write pass (C2)
    std::optional<model::Id> envId;
    for (const auto& e : s.envelopes)
        if (e.value->target.object == object && e.value->target.param == param && e.value->active &&
            writingMode(e.value->mode))
            envId = e.id;
    if (!envId) return;
    auto it = autoWrite_.find(*envId);
    const bool first = it == autoWrite_.end() || !it->second.touched;
    // Keep capture times in seconds, even if the tempo changes during a pass.
    // A loop wrap restarts the erase window at the current write.
    const double fromSeconds =
        !first && it->second.lastSeconds < seconds ? it->second.lastSeconds : seconds;
    const double startSeconds = it == autoWrite_.end() ? seconds : it->second.startSeconds;
    {
        const model::Envelope& env = *s.envelopes.find(*envId);
        const double pos = envelopePosition(s, env, seconds);
        const double from = envelopePosition(s, env, fromSeconds);
        const double before = envelopeAt(env.points, pos, staticValue(s, env.target));
        std::vector<model::EnvPoint> points;
        // Preserve the existing 0.001-beat entry guard, converted into the
        // envelope's domain just like the write position and erase window.
        const double beat = s.timeMap->beatAt(seconds);
        if (first && beat > 1e-3)
            points.push_back({envelopePosition(s, env, s.timeMap->secondsAt(beat - 1e-3)), before});
        points.push_back({pos, value});
        // The first write replaces only a point at its own position.
        writeEnvelope(*envId, first ? pos - 1e-9 : from, pos + 1e-9, points, true);
    }
    AutoWrite w;
    w.startSeconds = startSeconds;
    w.lastSeconds = seconds;
    w.lastValue = value;
    w.touched = true;
    w.lastMs = serviceClockMs();
    autoWrite_[*envId] = w;
}

std::vector<model::EnvTarget> EngineApp::writeHolds() const {
    std::vector<model::EnvTarget> holds;
    // Holds belong to a playing pass: a stopped engine holds nothing (a halt
    // also ends the pass that was playing).
    if (!engine_ || !engine_->transport().playing) return holds;
    const std::uint64_t now = serviceClockMs();
    for (const auto& [id, w] : autoWrite_) {
        const model::Envelope* env = head().envelopes.find(id);
        if (!w.touched || !env || !env->active || !writingMode(env->mode)) continue;
        if (env->mode == model::EnvMode::Touch && now >= w.lastMs + kTouchReleaseMs) continue;
        const auto kind = env->target.object.kind;
        const std::string& param = env->target.param;
        // A plug-in parameter's lane is held too (ADR-0061, amended
        // 2026-11-20); the plug-in's own gesture holds it in the engine.
        if ((kind == model::Kind::Track || kind == model::Kind::Route)
                ? param == "volume" || param == "pan" ||
                      (kind == model::Kind::Track && (param == "width" || param == "pan_left" ||
                                                      param == "pan_right" || param == "pan_boost"))
                : (kind == model::Kind::Group && param == "volume") || kind == model::Kind::Fx)
            holds.push_back(env->target);
    }
    return holds;
}

void EngineApp::updateWriteHolds() {
    if (engine_ && engine_->setWriteHolds(writeHolds())) headChanged();
}

Status EngineApp::finishAutomationPass(double stopSeconds) {
    std::map<model::Id, AutoWrite> pass;
    pass.swap(autoWrite_);
    const model::Session s = head();
    std::vector<std::pair<model::Id, AutoWrite>> work;
    for (const auto& [id, w] : pass) {
        const model::Envelope* env = s.envelopes.find(id);
        if (!env || stopSeconds <= w.lastSeconds) continue;
        const bool holds = env->mode == model::EnvMode::Latch ||
                           env->mode == model::EnvMode::LatchPreview ||
                           env->mode == model::EnvMode::Write;
        if (holds) work.emplace_back(id, w);
    }
    if (work.empty()) return {};
    auto txnId =
        beginTransaction({cmd::Origin::Type::Internal, "engine", ""}, "Automation written");
    if (!txnId) return std::move(txnId).error();
    for (const auto& [id, w] : work) {
        const model::Envelope& env = *s.envelopes.find(id);
        const double start = envelopePosition(s, env, w.startSeconds);
        const double stop = envelopePosition(s, env, stopSeconds);
        const double from = w.touched ? envelopePosition(s, env, w.lastSeconds) : start - 1e-9;
        std::vector<model::EnvPoint> points;
        if (!w.touched) points.push_back({start, w.lastValue});
        points.push_back({stop, w.lastValue});
        writeEnvelope(id, from, stop + 1e-9, points, true);
    }
    return commitTransaction(*txnId);
}

void EngineApp::writeEnvelope(model::Id env, double after, double through,
                              const std::vector<model::EnvPoint>& points, bool log) {
    txn().modify<model::Envelope>(env, [&](model::Envelope& e) {
        std::erase_if(e.points,
                      [&](const model::EnvPoint& p) { return p.pos > after && p.pos <= through; });
        for (const auto& p : points) insertPoint(e.points, p.pos, p.value);
    });
    if (!log) return;
    json::Value args = json::Value::object();
    args["env"] = env.str();
    args["after"] = after;
    args["through"] = through;
    json::Value list = json::Value::array();
    for (const auto& p : points) {
        json::Value point = json::Value::object();
        point["pos"] = p.pos;
        point["value"] = p.value;
        list.push_back(std::move(point));
    }
    args["points"] = std::move(list);
    record_.invocations.push_back({"env.write.commit", std::move(args)});
}

}  // namespace supple::engine
