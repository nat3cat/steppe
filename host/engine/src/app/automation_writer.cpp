// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/automation_writer.h"

#include <algorithm>
#include <utility>
#include "supple/engine/realtime.h"

namespace supple::engine {

using model::Id;

namespace {

// A touch envelope's hold ends this long after its last write: nothing
// reports a strip control's release.
constexpr std::uint64_t kTouchReleaseMs = 500;

double envelopePosition(const model::Session& s, const model::Envelope& env, double seconds) {
    return env.timebase == model::Timebase::Time ? seconds : s.timeMap->beatAt(seconds);
}

auto firstAfter(std::vector<model::EnvPoint>& pts, double position) {
    return std::upper_bound(pts.begin(), pts.end(), position,
                            [](double b, const model::EnvPoint& q) { return b < q.pos; });
}

void insertPoint(std::vector<model::EnvPoint>& pts, double position, double value) {
    model::EnvPoint p;
    p.pos = position;
    p.value = value;
    pts.insert(firstAfter(pts, position), p);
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

AutomationWriter::AutomationWriter(const AppEnv& env, EditHistory& history)
    : env_(env), history_(history) {
    history.follow(*this);
}

bool AutomationWriter::playing() const { return engine_ && engine_->transport().playing; }

void AutomationWriter::engineStopping() {
    pass_.clear();
    engine_ = nullptr;
}

std::function<void()> AutomationWriter::saved() {
    return [this, pass = pass_] { pass_ = pass; };
}

void AutomationWriter::beginPass(double seconds) {
    pass_.clear();
    const model::Session s = history_.view();
    for (const auto& e : s.envelopes)
        if (e.value->active && e.value->mode == model::EnvMode::Write &&
            e.value->target.object.kind != model::Kind::Fx &&
            model::recordable(s, e.value->target)) {
            const double value = staticValue(s, e.value->target);
            pass_[e.id] = {.startSeconds = seconds, .lastSeconds = seconds, .lastValue = value};
        }
}

bool AutomationWriter::writes(Id object, const std::string& param) const {
    if (!history_.open() || !playing()) return false;
    const model::Session s = history_.view();
    if (!model::recordable(s, {object, param})) return false;
    for (const auto& e : s.envelopes)
        if (e.value->target.object == object && e.value->target.param == param && e.value->active &&
            model::writes(e.value->mode))
            return true;
    return false;
}

void AutomationWriter::record(Id object, const std::string& param, double value) {
    // A replayed step's writes come from its logged env.write.commit, not
    // from where the live transport is now (nor into the live pass).
    if (history_.replaying() || !history_.open() || !playing()) return;
    recordAt(object, param, value, engine_->transport().seconds);
}

void AutomationWriter::recordAt(Id object, const std::string& param, double value, double seconds) {
    const model::Session s = history_.view();
    if (!model::recordable(s, {object, param})) return;
    std::optional<model::Id> envId;
    for (const auto& e : s.envelopes)
        if (e.value->target.object == object && e.value->target.param == param && e.value->active &&
            model::writes(e.value->mode))
            envId = e.id;
    if (!envId) return;
    auto it = pass_.find(*envId);
    const bool first = it == pass_.end() || !it->second.touched;
    // Keep capture times in seconds, even if the tempo changes during a pass.
    // A loop wrap restarts the erase window at the current write.
    const double fromSeconds =
        !first && it->second.lastSeconds < seconds ? it->second.lastSeconds : seconds;
    const double startSeconds = it == pass_.end() ? seconds : it->second.startSeconds;
    {
        const model::Envelope& env = *s.envelopes.find(*envId);
        const double pos = envelopePosition(s, env, seconds);
        const double from = envelopePosition(s, env, fromSeconds);
        const double before = model::pointsValueAt(env.points, pos, staticValue(s, env.target));
        std::vector<model::EnvPoint> points;
        // Preserve the existing 0.001-beat entry guard, converted into the
        // envelope's domain just like the write position and erase window.
        const double beat = s.timeMap->beatAt(seconds);
        if (first && beat > 1e-3)
            points.push_back({envelopePosition(s, env, s.timeMap->secondsAt(beat - 1e-3)), before});
        points.push_back({pos, value});
        // The first write replaces only a point at its own position.
        writeStep(*envId, first ? pos - 1e-9 : from, pos + 1e-9, points);
    }
    pass_[*envId] = {startSeconds, seconds, value, true, env_.serviceMs()};
}

std::vector<model::EnvTarget> AutomationWriter::holds() const {
    std::vector<model::EnvTarget> holds;
    // Holds belong to a playing pass: a stopped engine holds nothing (a halt
    // also ends the pass that was playing).
    if (!playing()) return holds;
    const std::uint64_t now = env_.serviceMs();
    for (const auto& [id, w] : pass_) {
        const model::Envelope* env = history_.head().envelopes.find(id);
        if (!w.touched || !env || !env->active || !model::writes(env->mode)) continue;
        if (env->mode == model::EnvMode::Touch && now >= w.lastMs + kTouchReleaseMs) continue;
        const auto kind = env->target.object.kind;
        const std::string& param = env->target.param;
        // A plug-in parameter is held too; the plug-in's own gesture also
        // holds it in the engine.
        if ((kind == model::Kind::Track || kind == model::Kind::Route)
                ? param == "volume" || param == "pan" ||
                      (kind == model::Kind::Track && (param == "width" || param == "pan_left" ||
                                                      param == "pan_right" || param == "pan_boost"))
                : (kind == model::Kind::Group && param == "volume") || kind == model::Kind::Fx)
            holds.push_back(env->target);
    }
    return holds;
}

bool AutomationWriter::updateHolds(bool compile) {
    return engine_ && engine_->setWriteHolds(holds(), compile);
}

Status AutomationWriter::finishPass(double stopSeconds) {
    const auto pass = std::exchange(pass_, {});
    const model::Session s = history_.head();
    std::vector<std::pair<Id, Written>> work;
    for (const auto& [id, w] : pass) {
        const model::Envelope* env = s.envelopes.find(id);
        if (!env || stopSeconds <= w.lastSeconds) continue;
        if (env->mode == model::EnvMode::Latch || env->mode == model::EnvMode::Write)
            work.emplace_back(id, w);
    }
    if (work.empty()) return {};
    auto txnId = history_.begin({cmd::Origin::Type::Internal, "engine", ""}, "Automation written");
    if (!txnId) return std::move(txnId).error();
    for (const auto& [id, w] : work) {
        const model::Envelope& env = *s.envelopes.find(id);
        const double start = envelopePosition(s, env, w.startSeconds);
        const double stop = envelopePosition(s, env, stopSeconds);
        const double from = w.touched ? envelopePosition(s, env, w.lastSeconds) : start - 1e-9;
        std::vector<model::EnvPoint> points;
        if (!w.touched) points.push_back({start, w.lastValue});
        points.push_back({stop, w.lastValue});
        writeStep(id, from, stop + 1e-9, points);
    }
    return history_.commit(*txnId);
}

void AutomationWriter::write(Id env, double after, double through,
                             const std::vector<model::EnvPoint>& points) {
    history_.txn().modify<model::Envelope>(env, [&](model::Envelope& e) {
        // Only what follows the write moves: a lane may hold a million points.
        if (after < through)
            e.points.erase(firstAfter(e.points, after), firstAfter(e.points, through));
        for (const auto& p : points) insertPoint(e.points, p.pos, p.value);
    });
}

void AutomationWriter::writeStep(Id env, double after, double through,
                                 const std::vector<model::EnvPoint>& points) {
    write(env, after, through, points);
    auto args = json::Value::object({{"env", env.str()}, {"after", after}, {"through", through}});
    json::Value list = json::Value::array();
    for (const auto& p : points) {
        list.push_back(json::Value::object({{"pos", p.pos}, {"value", p.value}}));
    }
    args["points"] = std::move(list);
    history_.record("env.write.commit", std::move(args));
}

void AutomationWriter::restartPass() {
    if (playing())
        beginPass(engine_->transport().seconds);
    else
        pass_.clear();
}

void AutomationWriter::releaseFx(const std::function<bool(Id fx)>& lost) {
    std::erase_if(pass_, [&](const auto& entry) {
        const auto* env = history_.head().envelopes.find(entry.first);
        return env && env->target.object.kind == model::Kind::Fx && lost(env->target.object);
    });
}

std::optional<std::uint64_t> AutomationWriter::nextRelease() const {
    std::optional<std::uint64_t> next;
    if (!engine_) return next;
    const auto& held = engine_->writeHolds();
    for (const auto& [id, w] : pass_)
        if (const auto* env = history_.head().envelopes.find(id);
            w.touched && env && env->mode == model::EnvMode::Touch &&
            std::find(held.begin(), held.end(), env->target) != held.end())
            next = std::min(next.value_or(UINT64_MAX), w.lastMs + kTouchReleaseMs);
    return next;
}

}  // namespace supple::engine
