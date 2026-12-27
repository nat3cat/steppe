// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/automation_writer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

#include "app/song_place.h"
#include "supple/engine/realtime.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"

namespace supple::engine {

using model::Id;

namespace {

// A touch nobody ends (a learned control's, a command's) ends this long after its last move.
constexpr std::uint64_t kTouchReleaseMs = 500;
// Moves further apart than this are steps of a hand that rested in between.
constexpr double kRestSeconds = 0.1;
// A curve gets to the control's value, and back to its own, in this much of the song.
constexpr double kEdgeBeats = 1e-3;
// Positions this close are the same.
constexpr double kSame = 1e-9;
// So are places of the transport, in seconds: a seek or another tempo puts it on a whole frame.
constexpr double kFrame = 1e-4;

double envelopePosition(const model::Session& s, const model::Envelope& env, double seconds) {
    return env.timebase == model::Timebase::Time ? seconds : s.timeMap->beatAt(seconds);
}

// `seconds`, later by some beats.
double later(const model::Session& s, double seconds, double beats) {
    return s.timeMap->secondsAt(std::max(0.0, s.timeMap->beatAt(seconds) + beats));
}

template <class Points>
auto firstAfter(Points& pts, double position) {
    return std::upper_bound(pts.begin(), pts.end(), position,
                            [](double b, const model::EnvPoint& q) { return b < q.pos; });
}

// Cutting one of these leaves both halves what they were.
bool cutsAsItIs(model::PointShape shape) {
    return shape == model::PointShape::Linear || shape == model::PointShape::Square;
}

// A plug-in's or a rack module's own parameter: the session says neither its value nor its kind.
bool clientKnows(const model::EnvTarget& t) {
    return t.object.kind == model::Kind::Module ||
           (t.object.kind == model::Kind::Fx && !model::hostControl(t));
}

// What a freeze has printed, or locked in a rack, plays on as it is: nothing is written there.
bool locked(const model::FrozenObjects& frozen, Id envelope) {
    return frozen.owner(envelope) || frozen.rackHome(envelope);
}

bool sameGesture(const cmd::Origin& a, const cmd::Origin& b) {
    return std::tie(a.type, a.client, a.agent, a.gesture) ==
           std::tie(b.type, b.client, b.agent, b.gesture);
}

}  // namespace

AutomationWriter::AutomationWriter(const AppEnv& env, EditHistory& history, Client& client)
    : env_(env), history_(history), client_(client) {
    history.follow(*this);
}

// The control's own value, in its envelope's unit.
std::optional<double> AutomationWriter::controlValue(const model::Session& s,
                                                     const model::EnvTarget& t) const {
    return clientKnows(t) ? client_.ownValue(s, t) : model::mixerValue(s, t);
}

bool AutomationWriter::stepped(const model::Session& s, const model::EnvTarget& t) const {
    if (clientKnows(t)) return client_.stepped(s, t);
    return model::switchEnvelope(t);
}

bool AutomationWriter::playing() const { return engine_ && engine_->transport().playing; }

double AutomationWriter::now() const { return client_.shown(engine_->transport().seconds); }

AutomationWriter::Place AutomationWriter::place() const {
    if (ended_) return *ended_;
    const TransportState at = engine_->transport();
    const double rate = engine_->config().sampleRate;
    const auto shown = [&](std::int64_t sample) { return client_.shown(double(sample) / rate); };
    return {client_.shown(at.seconds), at.loop.active(), shown(at.loop.start), shown(at.loop.end)};
}

bool AutomationWriter::passRuns() const {
    return !pass_.empty() && playing() && !engine_->transport().countingIn;
}

void AutomationWriter::engineStopping() {
    retime();
    ended_.reset();
    if (passRuns())
        ended_ = place();
    else
        dropPass();
    engine_ = nullptr;
}

void AutomationWriter::engineStopped() {
    if (!ended_) return;
    const Status written = finishPass(ended_->seconds);
    ended_.reset();
    if (written) return;
    const Error& why = written.error();
    env_.emit("engine.error",
              cmd::encodeError(Error(why.code,
                                     "the audio stopped, and the automation of this pass could not "
                                     "be written: " +
                                         why.message,
                                     why.path, why.hint)));
}

void AutomationWriter::renumbered(const std::map<Id, Id>& ids) {
    const auto now = [&](Id id) {
        const auto it = ids.find(id);
        return it == ids.end() ? id : it->second;
    };
    std::map<Id, Written> pass;
    for (auto& [id, w] : pass_) {
        if (w.before) {
            auto before = std::make_shared<model::Envelope>(*w.before);
            before->target.object = now(before->target.object);
            w.before = std::move(before);
        }
        pass.emplace(now(id), std::move(w));
    }
    pass_ = std::move(pass);
}

std::function<void()> AutomationWriter::saved() {
    return [this, pass = pass_, start = start_, followed = followed_, under = under_] {
        pass_ = pass;
        start_ = start;
        followed_ = followed;
        under_ = under;
    };
}

void AutomationWriter::beginPass(double seconds) {
    pass_.clear();
    followed_ = start_ = seconds;
    const model::Session s = history_.view();
    under_ = s.timeMap;
    const model::FrozenObjects frozen(s);
    for (const auto& e : s.envelopes) {
        const model::EnvTarget& target = e.value->target;
        if (!e.value->active || e.value->mode != model::EnvMode::Write ||
            !model::recordable(s, target) || locked(frozen, e.id))
            continue;
        const auto value = controlValue(s, target);
        if (!value) continue;  // a plug-in that is not there: nothing plays, nothing is written
        pass_[e.id] = {.seconds = seconds,
                       .value = *value,
                       .beforeValue = *value,
                       .stepped = stepped(s, target)};
        client_.takeBack(s, target);
    }
}

// The transport is at `seconds` now. Counts the loop's wraps for what the pass writes.
double AutomationWriter::follow(double seconds) {
    if (seconds < followed_ - kFrame && place().loops)
        for (auto& [id, written] : pass_) ++written.wraps;
    followedMs_ = env_.serviceMs();
    return followed_ = seconds;
}

std::optional<std::uint64_t> AutomationWriter::nextRound() const {
    if (!engine_ || pass_.empty() || !playing()) return {};
    const LoopRange loop = engine_->transport().loop;
    if (!loop.active()) return {};
    // Two looks in each round: from one to the next the song never gets as far as it was.
    const double round = static_cast<double>(loop.end - loop.start) /
                         (engine_->config().sampleRate * engine_->effectivePlayrate());
    return followedMs_ + static_cast<std::uint64_t>(std::max(10., round * 500));
}

std::optional<Id> AutomationWriter::record(const model::EnvTarget& target, double value) {
    // A replayed step's writes come from its logged env.write.commit, not
    // from where the live transport is now (nor into the live pass).
    if (history_.replaying() || !history_.open()) return std::nullopt;
    retime();
    if (playing() && move(target, value, follow(now()), true)) return std::nullopt;
    const auto envelope = model::playingEnvelope(history_.view(), target);
    return envelope && setLevel(*envelope, value) ? std::nullopt : envelope;
}

void AutomationWriter::recordAt(const model::EnvTarget& target, double value, double seconds) {
    retime();
    move(target, value, seconds, false);
}

bool AutomationWriter::setLevel(Id envelope, double value) {
    const model::Session s = history_.view();
    if (!model::levelEnvelope(s, envelope)) return false;
    model::EnvPoint point = s.envelopes.find(envelope)->points.front();
    if (std::exchange(point.value, value) != value)
        writeStep(envelope, point.pos - kSame, point.pos, {point});
    return true;
}

bool AutomationWriter::move(const model::EnvTarget& target, double value, double seconds,
                            bool now) {
    const model::Session s = history_.view();
    if (!model::recordable(s, target)) return false;
    std::optional<model::Id> envId;
    for (const auto& e : s.envelopes)
        if (e.value->target == target && e.value->active && model::writes(e.value->mode))
            envId = e.id;
    if (!envId) return false;
    const auto [entry, fresh] = pass_.try_emplace(*envId);
    Written& w = entry->second;
    // A move heard a while ago: the wraps counted since then came after it.
    if (!now) w.wraps = seconds < w.seconds - kFrame ? 1 : 0;
    if (fresh) {
        w.beforeValue = controlValue(history_.head(), target).value_or(value);
        w.stepped = stepped(s, target);
        begin(w, seconds);
    }
    if (fresh ? std::abs(seconds - start_) <= kFrame : waits(w, seconds)) {
        // The song has yet to move, as while it is counted in: the last value is what it starts
        // with, if the control is still held then. A level follows as while nothing plays.
        w.value = value;
        setLevel(*envId, value);
    } else if (fresh) {
        w.value = value;
        enter(*envId, w);
    } else {
        const bool back = w.wraps || seconds < w.seconds - kFrame;
        const double until = later(s, seconds, -kEdgeBeats);
        if (back || !w.entered || (!w.stepped && seconds - w.seconds > kRestSeconds))
            rest(*envId, w, back ? until : std::max(until, w.seconds));
        w.value = value;
        fill(*envId, w, std::max(seconds, w.seconds));
    }
    w.touched = true;
    w.lastMs = env_.serviceMs();
    w.origin = history_.origin();
    w.hand = w.origin.type == cmd::Origin::Type::Ui && !w.origin.gesture.empty() && hand();
    return true;
}

// --- stretches --------------------------------------------------------------------------------

void AutomationWriter::begin(Written& w, double seconds) {
    w.seconds = seconds;
    w.entered = false;
}

// No time has gone by since the stretch was to begin, so there is nothing to write.
bool AutomationWriter::waits(const Written& w, double seconds) {
    return !w.entered && !w.wraps && std::abs(seconds - w.seconds) <= kFrame;
}

// The curve up to here stays, and is at the control's value from here on.
void AutomationWriter::enter(Id id, Written& w) {
    const model::Session s = history_.view();
    w.before = s.envelopes.entry(id)->value;
    w.entered = true;
    const model::Envelope& env = *w.before;
    const double pos = envelopePosition(s, env, w.seconds);
    const auto shape = w.stepped ? model::PointShape::Square : model::PointShape::Linear;
    double after = pos - kSame;
    std::vector<model::EnvPoint> points;
    if (s.timeMap->beatAt(w.seconds) > kEdgeBeats) {
        const model::EnvCurve curve(env.points, *s.timeMap, env.timebase,
                                    client_.evenScale(s, env.target));
        const double edge = envelopePosition(s, env, later(s, w.seconds, -kEdgeBeats));
        // The curve's last point before the edge, whose segment the edge cuts.
        const auto next = firstAfter(env.points, edge - kSame);
        const bool cut = next != env.points.end() && next->pos <= edge + kSame;
        if (next != env.points.begin() && next != env.points.end() && !cut &&
            !cutsAsItIs(std::prev(next)->shape)) {
            const auto last = std::prev(next);
            after = std::nextafter(last->pos, -std::numeric_limits<double>::infinity());
            points.assign(firstAfter(env.points, after), last);
            const auto piece = curve.piece(last->pos, edge);
            points.insert(points.end(), piece.begin(), piece.end());
            points.back().shape = shape;
        } else if (!cut) {
            points.push_back({edge, curve.at(edge, w.beforeValue), shape});
        }
    }
    points.push_back({pos, w.value, shape});
    writeStep(id, after, pos + kSame, points);
}

// Whether the curve where the stretch ends is as the pass left it: nobody has drawn there since.
bool AutomationWriter::intact(const model::Session& s, Id id, const Written& w) {
    constexpr double kNear = 1e-6;  // further than a place strays between beats and seconds
    const auto& points = s.envelopes.find(id)->points;
    const auto& before = w.before->points;
    const double pos = envelopePosition(s, *w.before, w.seconds);
    const auto next = firstAfter(points, pos + kNear), was = firstAfter(before, pos + kNear);
    if (next == points.begin() || std::prev(next)->pos < pos - kNear) return false;
    if (next == points.end() || was == before.end())
        return next == points.end() && was == before.end();
    return *next == *was;
}

// The value the control has at the end of the stretch, from where it was written to `seconds`.
void AutomationWriter::fill(Id id, Written& w, double seconds) {
    model::Session s = history_.view();
    if (!w.entered || !intact(s, id, w)) {  // else another stretch begins on what is there now
        enter(id, w);
        s = history_.view();
    }
    const model::Envelope& env = *s.envelopes.find(id);
    const double pos = envelopePosition(s, env, seconds);
    double after = envelopePosition(s, env, w.seconds);
    if (seconds <= w.seconds) {  // no time went by: another value for the same moment
        if (std::prev(firstAfter(env.points, pos + kSame))->value == w.value) return;
        after -= kSame;
    }
    writeStep(id, after, pos + kSame,
              {{pos, w.value, w.stepped ? model::PointShape::Square : model::PointShape::Linear}});
    w.seconds = seconds;
}

// The control stayed where it was up to `seconds`, which may be past the loop's end.
void AutomationWriter::rest(Id id, Written& w, double seconds) {
    const Place loop = place();
    const double start = loop.loopStart, end = loop.loopEnd;
    const double from = w.seconds;
    const int wraps = std::max(std::exchange(w.wraps, 0), seconds < from - kFrame ? 1 : 0);
    if (wraps > 0 && loop.loops && from <= end + kSame) {
        fill(id, w, std::max(from, end));
        leave(id, w);
        begin(w, start);
        if (wraps > 1) {  // it played all of the loop at this value
            fill(id, w, end);
            leave(id, w);
            begin(w, start);
        }
    } else if (seconds < from - kFrame) {
        leave(id, w);
        begin(w, seconds);
    }
    fill(id, w, std::max(seconds, w.seconds));
}

// From here on the curve that was there before the stretch, or that was drawn meanwhile.
void AutomationWriter::leave(Id id, const Written& w) {
    const model::Session s = history_.view();
    if (!w.entered || !intact(s, id, w)) return;
    const model::Envelope& env = *w.before;
    const double pos = envelopePosition(s, env, w.seconds);
    const double edge = envelopePosition(s, env, later(s, w.seconds, kEdgeBeats));
    const model::EnvCurve curve(env.points, *s.timeMap, env.timebase,
                                client_.evenScale(s, env.target));
    const auto next = firstAfter(env.points, pos + kSame);
    std::vector<model::EnvPoint> points;
    if (next == env.points.end()) {
        points.push_back({edge, curve.at(edge, w.beforeValue)});
        if (points.back().value == w.value) return;
    } else {
        if (next->pos <= edge) return;  // the curve's own point is as near
        points = curve.piece(edge, next->pos);
        points.pop_back();
    }
    writeStep(id, pos, pos, points);
}

// --- how it ends -------------------------------------------------------------------------------

void AutomationWriter::letGo(Id envelope, double seconds) {
    retime();
    const auto entry = pass_.find(envelope);
    if (entry == pass_.end()) return;
    Written& w = entry->second;
    w.wraps = seconds < w.seconds - kFrame ? 1 : 0;
    if (!waits(w, seconds)) {
        rest(envelope, w, seconds);
        leave(envelope, w);
    }
    pass_.erase(entry);
}

// Runs `each` on `envelopes` in one step for all that no drag moved, and for a drag's in its own.
// One that is refused takes no other with it: the first refusal is the answer.
Status AutomationWriter::finish(std::vector<Id> envelopes,
                                const std::function<void(Id, Written&)>& each) {
    if (envelopes.empty()) return {};
    const model::FrozenObjects frozen(history_.head());  // since the pass began
    std::erase_if(envelopes, [&](Id id) { return locked(frozen, id); });
    Status refused;
    const auto write = [&](const cmd::Origin& origin, std::span<const Id> ids) -> Status {
        auto step = history_.beginEnd(origin, "Automation written");
        if (!step) return std::move(step).error();
        for (const Id id : ids) each(id, pass_.at(id));
        return history_.commit(*step);
    };
    while (!envelopes.empty()) {
        cmd::Origin origin = pass_.at(envelopes.front()).origin;
        const auto rest = std::stable_partition(envelopes.begin(), envelopes.end(), [&](Id id) {
            const cmd::Origin& other = pass_.at(id).origin;
            return (origin.gesture.empty() && other.gesture.empty()) || sameGesture(origin, other);
        });
        if (origin.gesture.empty()) origin = {cmd::Origin::Type::Internal, "engine", ""};
        const std::span<const Id> together(envelopes.begin(), rest);
        Status written = write(origin, together);
        for (std::size_t i = 0; !written && together.size() > 1 && i < together.size(); ++i)
            (void)write(origin, together.subspan(i, 1));
        if (!written && refused) refused = std::move(written);
        envelopes.erase(envelopes.begin(), rest);
    }
    return refused;
}

// What the pass still writes: an envelope may be gone since, or play now.
std::vector<Id> AutomationWriter::written() {
    const model::Session& s = history_.head();
    std::erase_if(pass_, [&](const auto& entry) {
        const model::Envelope* env = s.envelopes.find(entry.first);
        return !env || !env->active || !model::writes(env->mode);
    });
    std::vector<Id> out;
    for (const auto& [id, w] : pass_) out.push_back(id);
    return out;
}

std::vector<Id> AutomationWriter::played(double seconds) {
    retime();
    follow(seconds);
    auto envelopes = written();
    std::erase_if(envelopes, [&](Id id) { return waits(pass_.at(id), seconds); });
    return envelopes;
}

Status AutomationWriter::finishPass(double seconds) {
    if (!engine_ && !ended_) return {};
    const Status finished = finish(played(seconds), [&](Id id, Written& w) {
        rest(id, w, seconds);
        leave(id, w);
    });
    pass_.clear();
    return finished;
}

Status AutomationWriter::relocated(double from, double to) {
    const Status finished = finish(played(from), [&](Id id, Written& w) {
        rest(id, w, from);
        leave(id, w);
    });
    for (auto& [id, w] : pass_) begin(w, to);
    followed_ = start_ = to;
    return finished;
}

void AutomationWriter::retime() {
    const model::Session session = history_.view();
    const auto from = std::exchange(under_, session.timeMap);
    if (!from || from == session.timeMap || !engine_ || !client_.keepsBeat()) return;
    const auto kept = [&](double seconds) { return detail::keptPlace(seconds, *from, session); };
    for (auto& [id, w] : pass_) {
        const auto* env = session.envelopes.find(id);
        // A lane in seconds stays where it is: what is written of it goes on elsewhere.
        if (env && env->timebase == model::Timebase::Time)
            begin(w, kept(w.seconds));
        else
            w.seconds = kept(w.seconds);
    }
    followed_ = kept(followed_);
    start_ = kept(start_);
}

bool AutomationWriter::held(const Written& w) const {
    return w.hand ? hand() : env_.serviceMs() < w.lastMs + kTouchReleaseMs;
}

void AutomationWriter::service() {
    if (!engine_ || pass_.empty() || !playing()) return;
    retime();
    const double now = follow(this->now());
    auto envelopes = written();
    std::erase_if(envelopes, [&](Id id) {
        const Written& w = pass_.at(id);
        return !w.touched || held(w) ||
               history_.head().envelopes.find(id)->mode != model::EnvMode::Touch;
    });
    const Status ended = finish(envelopes, [&](Id id, Written& w) {
        if (waits(w, now)) return;  // let go before the song moved
        rest(id, w, now);
        leave(id, w);
    });
    for (const Id id : envelopes) pass_.erase(id);
    if (!ended) env_.emit("engine.error", cmd::encodeError(ended.error()));
}

std::vector<model::EnvTarget> AutomationWriter::holds() const {
    // What the pass writes: it begins and ends with the transport.
    std::vector<model::EnvTarget> holds;
    for (const auto& [id, w] : pass_) {
        const model::Envelope* env = history_.head().envelopes.find(id);
        if (!env || !env->active || !model::writes(env->mode)) continue;
        // The plug-in's own gesture also holds its parameter in the engine.
        if (env->target.object.kind == model::Kind::Fx || model::holdsControl(env->target))
            holds.push_back(env->target);
    }
    return holds;
}

bool AutomationWriter::updateHolds(bool compile) {
    return engine_ && engine_->setWriteHolds(holds(), compile);
}

void AutomationWriter::write(Id env, double after, double through,
                             const std::vector<model::EnvPoint>& points) {
    history_.txn().modify<model::Envelope>(env, [&](model::Envelope& e) {
        // Only what follows the write moves: a lane may hold a million points.
        if (after < through)
            e.points.erase(firstAfter(e.points, after), firstAfter(e.points, through));
        for (const auto& p : points) e.points.insert(firstAfter(e.points, p.pos), p);
    });
}

void AutomationWriter::writeStep(Id env, double after, double through,
                                 const std::vector<model::EnvPoint>& points) {
    write(env, after, through, points);
    auto args = json::Value::object({{"env", env.str()}, {"after", after}, {"through", through}});
    json::Value list = json::Value::array();
    for (const auto& p : points) {
        auto point = json::Value::object({{"pos", p.pos}, {"value", p.value}});
        if (p.shape != model::PointShape::Linear)
            point["shape"] = model::schemaOf<model::PointShape>().encode(p.shape);
        if (p.tension != 0) point["tension"] = p.tension;
        list.push_back(std::move(point));
    }
    args["points"] = std::move(list);
    history_.record("env.write.commit", std::move(args));
}

void AutomationWriter::restartPass() {
    if (playing())
        beginPass(now());
    else
        dropPass();
}

void AutomationWriter::releaseFx(const std::function<bool(Id fx)>& lost) {
    std::erase_if(pass_, [&](auto& entry) {
        const auto* env = history_.head().envelopes.find(entry.first);
        if (!env || env->target.object.kind != model::Kind::Fx || !lost(env->target.object))
            return false;
        entry.second.hand = false;
        entry.second.lastMs = 0;  // a touch ends in the next service(), which gives its curve back
        return env->mode != model::EnvMode::Touch;
    });
}

std::optional<std::uint64_t> AutomationWriter::nextRelease() const {
    std::optional<std::uint64_t> next;
    if (!playing()) return next;
    for (const auto& [id, w] : pass_)
        if (const auto* env = history_.head().envelopes.find(id);
            w.touched && env && env->mode == model::EnvMode::Touch && !(w.hand && hand()))
            next = std::min(next.value_or(UINT64_MAX), w.hand ? 0 : w.lastMs + kTouchReleaseMs);
    return next;
}

}  // namespace supple::engine
