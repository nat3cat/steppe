// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation uses the ordinary lane and automation item model. Lua is run
// only while preparing a drawing, never while committing or replaying it.
#include "music_automation.h"

#include <algorithm>
#include <cmath>

#include "supple/base/sha256.h"
#include "supple/model/automation_item.h"
#include "supple/model/env_shape.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"

namespace supple::engine::music_code {
namespace {
using json::Value;
using model::AutomationItem;
using model::Envelope;
using model::EnvPoint;
using model::Session;

Error staleCurve() {
    return Error("music.stale", "the lane or automation item changed", "/env",
                 "inspect the current curve and run music.automate again");
}

double native(const Session& s, const Envelope& env, double beat) {
    return env.timebase == model::Timebase::Time ? s.timeMap->secondsAt(beat) : beat;
}

double underlying(const Session& s, const Envelope& env, double beat) {
    return model::mixerValueAt(env.points, *s.timeMap, env.timebase, s.project->sampleRate, beat,
                               0);
}

// A ramp can cross the span even if no control point lies inside it.
bool varies(const Session& s, const Envelope& env, double start, double end) {
    const double a = native(s, env, start), b = native(s, env, end);
    const auto value = model::pointsValueAt(env.points, a, 0);
    // A square step right at the end is outside this half-open span.
    if (model::pointsValueAt(env.points, std::nextafter(b, a), 0) != value) return true;
    return std::any_of(env.points.begin(), env.points.end(),
                       [&](const auto& p) { return p.pos > a && p.pos < b && p.value != value; });
}

std::string hash(const AutomationItem& ai) {
    auto points = Value::array();
    for (const auto& pt : ai.points) {
        auto row = Value::array();
        row.push_back(pt.pos);
        row.push_back(pt.value);
        row.push_back(model::toJson(pt.shape));
        row.push_back(pt.tension);
        points.push_back(std::move(row));
    }
    return "sha256:" + sha256Hex(json::writeCompact(Value::object(
                           {{"source_length", ai.sourceLength}, {"points", std::move(points)}})));
}

// Hash just the data a score can read from its lane. Branch replay can
// renumber IDs, change visibility or add points unrelated to this span.
std::string baseHash(const Session& s, const Lane& lane, double start, double length) {
    const auto& env = *s.envelopes.find(lane.env);
    const auto& pts = env.points;
    auto first = std::upper_bound(pts.begin(), pts.end(), native(s, env, start),
                                  [](double pos, const auto& p) { return pos < p.pos; });
    if (first != pts.begin()) --first;
    auto last = std::upper_bound(first, pts.end(), native(s, env, start + length),
                                 [](double pos, const auto& p) { return pos < p.pos; });
    if (last != pts.end()) ++last;
    AutomationItem base;
    base.sourceLength = length;
    base.points.assign(first, last);
    return "sha256:" + sha256Hex(json::writeCompact(
                           Value::object({{"param", env.target.param},
                                          {"unit", lane.unit},
                                          {"min", lane.minimum},
                                          {"max", lane.maximum},
                                          {"time", env.timebase == model::Timebase::Time},
                                          {"base", hash(base)}})));
}

Status writable(const Session& s, const Lane& lane, double position, double length) {
    const auto& env = *s.envelopes.find(lane.env);
    if (!env.active || (env.mode != model::EnvMode::Read && env.mode != model::EnvMode::Trim))
        return Error("music.mode", "the lane is disabled or in a writing mode", "/env",
                     "enable the lane in read mode first");
    if (const auto* t = s.tracks.find(env.target.object); t && t->locked)
        return Error("track.locked", "the automation track is locked", "/env",
                     "unlock the track first");
    if (auto owner = model::frozenOwner(s, lane.env)) return model::frozenError(s, *owner, "/env");
    if (lane.item) {
        const auto& ai = *s.autoItems.find(*lane.item);
        if (ai.pool)
            return Error("music.pooled", "this automation item shares points with a pool",
                         "/automation_item",
                         "unpool it before regenerating, or draw on a free span");
        if (ai.sourceLength != ai.music->length || hash(ai) != ai.music->outputHash)
            return Error("music.modified", "the automation points have been edited",
                         "/automation_item", "keep the edits and draw another item on a free span");
    }
    for (const auto& entry : s.autoItems) {
        const auto& other = *entry.value;
        if (other.envelope != lane.env || lane.item == entry.id) continue;
        // Permit endpoints such as .1 + .2 and .3 to meet at the same beat.
        constexpr double epsilon = 1e-10;
        if (position + epsilon < other.position + other.length &&
            other.position + epsilon < position + length)
            return Error("music.overlap", "the drawing would overlap " + entry.id.str(), "/env",
                         "pick a free span on this lane");
    }
    // Replacing the points in an existing block cannot expand its span.
    if (!lane.item && lane.covers && !lane.cover)
        return Error("music.cover", "the drawing would cover an existing curve", "/env",
                     "check the curve first. Set cover true to keep the points underneath");
    return {};
}

Result<Lane> laneFor(const Session& s, Id envId, std::optional<Id> item, double position,
                     double length, bool cover) {
    const auto* env = s.envelopes.find(envId);
    if (!env) return staleCurve();
    Lane lane;
    lane.env = envId;
    lane.item = item;
    lane.cover = cover;
    const auto kind = env->target.object.kind;
    const auto& param = env->target.param;
    if ((kind == model::Kind::Track || kind == model::Kind::Route || kind == model::Kind::Group) &&
        param == "volume") {
        lane.minimum = model::kSilenceDb;
        lane.maximum = 12;
        lane.unit = "dB";
    } else if ((kind == model::Kind::Route && param == "pan") ||
               (kind == model::Kind::Track && (param == "pan" || param == "width" ||
                                               param == "pan_left" || param == "pan_right"))) {
        lane.minimum = -100;
        lane.maximum = 100;
        lane.unit = "%";
    } else
        return Error("music.lane", "this lane cannot take a music gesture", "/env",
                     "choose volume, pan, stereo width or a dual pan position");
    if (env->points.empty())
        return Error("music.base", "the automation lane has no underlying value", "/env",
                     "add a point at the current control value first");
    double visible = length;
    if (item) {
        const auto* ai = s.autoItems.find(*item);
        if (!ai || ai->envelope != envId || ai->position != position || !ai->music)
            return staleCurve();
        visible = ai->length;
    }
    lane.covers = varies(s, *env, position, position + visible);
    if (auto status = writable(s, lane, position, visible); !status) lane.blocked = status.error();
    return lane;
}

const auto& editSchema() {
    static const auto schema =
        schema::object<CurveCommit>("music_automation_commit")
            .field("drawing", &CurveCommit::drawing, model::schemaOf<AutomationItem>())
            .field("automation_item", &CurveCommit::existing, model::idSchema())
            .field("base_hash", &CurveCommit::baseHash)
            .field("cover", &CurveCommit::cover)
            .defaultValue(false)
            .build();
    return schema;
}

Result<Value> attachCurve(const CurveCommit& edit, Context& ctx) {
    auto& host = app(ctx);
    auto s = host.view();
    const auto& ai = edit.drawing;
    auto invalid = [] {
        return Error("music.material", "the automation drawing does not match its recipe",
                     "/drawing", "restore the original drawing or make a fresh one");
    };
    if (ai.envelope.kind != model::Kind::Envelope ||
        (edit.existing && edit.existing->kind != model::Kind::AutoItem) || !ai.music ||
        ai.music->length != ai.sourceLength || ai.sourceLength != ai.length || !ai.loop ||
        ai.pool || ai.baseline != 0 || ai.amplitude != 1 || ai.name.size() > 256 ||
        ai.points.empty() || ai.points.size() > music::kCurveLimit || !ai.music->tempo.empty() ||
        ai.music->origin != 0 || ai.music->outputHash != hash(ai))
        return invalid();
    SUPPLE_TRY(model::checkedBeat(s, ai.position, "/position"));
    SUPPLE_TRY(model::checkedBeat(s, ai.position + ai.length, "/length"));
    auto lane = laneFor(s, ai.envelope, edit.existing, ai.position, ai.length, edit.cover);
    if (!lane) return lane.error();
    if (lane->blocked) return *lane->blocked;
    // A flat value on the receiving branch is safe under a cached drawing.
    // A different moving curve was never cleared to be covered.
    if (lane->covers && baseHash(s, *lane, ai.position, ai.length) != edit.baseHash)
        return staleCurve();
    const auto* old = edit.existing ? s.autoItems.find(*edit.existing) : nullptr;
    if (old && old->sourceLength != ai.sourceLength) return staleCurve();
    double previous = -1;
    for (const auto& p : ai.points) {
        const double played =
            old ? old->baseline + old->amplitude * (p.value - old->baseline) : p.value;
        if (p.pos < 0 || p.pos <= previous || p.pos > ai.sourceLength || p.value < lane->minimum ||
            p.value > lane->maximum || !std::isfinite(played) || played < lane->minimum ||
            played > lane->maximum)
            return invalid();
        previous = p.pos;
    }
    const Id id = putCurve(host.txn(), edit);

    return Value::object({{"automation_item", id.str()},
                          {"env", ai.envelope.str()},
                          {"kind", "automation"},
                          {"recipe_hash", recipeHash(*ai.music)},
                          {"position", ai.position},
                          {"length", old ? old->length : ai.length},
                          {"source_length", ai.sourceLength},
                          {"points", static_cast<std::int64_t>(ai.points.size())}});
}
}  // namespace

Id putCurve(model::EditTxn& txn, const CurveCommit& edit) {
    if (!edit.existing) return txn.create(edit.drawing);
    txn.modify<AutomationItem>(*edit.existing, [&](auto& dest) {
        dest.points = edit.drawing.points;
        dest.music = edit.drawing.music;
    });
    return *edit.existing;
}

std::string recipeHash(const model::MusicRecipe& recipe) {
    return "sha256:" + sha256Hex(json::writeCompact(model::toJson(recipe)));
}

Result<Id> generatedCurve(const Session& s, const std::string& item) {
    auto id = existing<AutomationItem>(s, item, "/automation_item");
    if (!id) return id.error();
    if (!s.autoItems.find(*id)->music)
        return Error("music.missing", "this automation item has no music code", "/automation_item",
                     "choose an item made with music.automate");
    return *id;
}

Result<Value> readCurve(const Session& s, const std::string& item) {
    auto id = generatedCurve(s, item);
    if (!id) return id.error();
    const auto& ai = *s.autoItems.find(*id);
    return Value::object(
        {{"kind", "automation"},
         {"automation_item", id->str()},
         {"env", ai.envelope.str()},
         {"name", ai.name},
         {"position", ai.position},
         {"length", ai.length},
         {"source_length", ai.sourceLength},
         {"recipe", model::toJson(*ai.music)},
         {"recipe_hash", recipeHash(*ai.music)},
         {"modified", ai.sourceLength != ai.music->length || hash(ai) != ai.music->outputHash}});
}

Status detachCurve(EngineApp& host, const std::string& item) {
    const auto s = host.view();
    auto id = generatedCurve(s, item);
    if (!id) return id.error();
    if (auto owner = model::frozenOwner(s, *id))
        return model::frozenError(s, *owner, "/automation_item");
    host.txn().modify<AutomationItem>(*id, [](auto& ai) { ai.music.reset(); });
    return {};
}

Status bindLane(Request& work, Id env, std::optional<Id> existing, bool writing, bool cover) {
    auto target = laneFor(work.snapshot, env, existing, work.position, work.recipe.length, cover);
    if (!target) return target.error();
    if (writing && target->blocked) return *target->blocked;
    work.lane = std::move(*target);
    return {};
}

std::optional<music::Automation> laneContext(const Request& work) {
    if (!work.lane) return {};
    const auto& lane = *work.lane;
    const auto* env = work.snapshot.envelopes.find(lane.env);
    return music::Automation{lane.minimum, lane.maximum, lane.unit, [&work, env](double relative) {
                                 return underlying(work.snapshot, *env, work.position + relative);
                             }};
}

void describeCurve(Value& result, const Request& work, const music::Score& score,
                   std::optional<double> at, bool outline) {
    const auto& lane = *work.lane;
    const auto& env = *work.snapshot.envelopes.find(lane.env);
    result["kind"] = "automation";
    result["env"] = lane.env.str();
    if (lane.item) result["automation_item"] = lane.item->str();
    auto target = laneContext(work).value();
    result["lane"] = Value::object({{"param", env.target.param},
                                    {"object", env.target.object.str()},
                                    {"minimum", lane.minimum},
                                    {"maximum", lane.maximum},
                                    {"unit", lane.unit},
                                    {"covers", lane.covers},
                                    {"start", target.base(0)},
                                    {"end", target.base(work.recipe.length)}});
    const auto* ai = lane.item ? work.snapshot.autoItems.find(*lane.item) : nullptr;
    if (ai) {
        result["item_length"] = ai->length;
        result["loop"] = ai->loop;
        result["baseline"] = ai->baseline;
        result["amplitude"] = ai->amplitude;
    }
    if (outline) {
        auto profile = Value::array();
        for (int i = 0; i <= 256; ++i) profile.push_back(target.base(work.recipe.length * i / 256));
        result["lane"]["profile"] = std::move(profile);
    }
    if (lane.blocked) {
        const auto& error = *lane.blocked;
        result["blocked"] =
            Value::object({{"code", error.code}, {"message", error.message}, {"hint", error.hint}});
    }
    result["points"] = Value::array();
    const auto scale = [ai](double v) {
        return ai ? ai->baseline + ai->amplitude * (v - ai->baseline) : v;
    };
    for (const auto& p : score.curve) {
        const double scaled = scale(p.value);
        if (!lane.blocked &&
            (!std::isfinite(scaled) || scaled < lane.minimum || scaled > lane.maximum))
            result["blocked"] =
                Value::object({{"code", "music.automation"},
                               {"message", "the scaled point would exceed the lane range"},
                               {"hint", "reduce the item's amplitude or this point's value"},
                               {"line", p.line}});
        result["points"].push_back(
            Value::object({{"beat", p.beat},
                           {"scaled", std::isfinite(scaled) ? Value(scaled) : Value()},
                           {"value", p.value},
                           {"shape", p.shape},
                           {"tension", p.tension},
                           {"line", p.line},
                           {"base", target.base(p.beat)}}));
    }
    if (at && !score.curve.empty()) {
        const double local =
            ai && ai->loop ? std::fmod(*at, work.recipe.length) : std::min(*at, work.recipe.length);
        auto upper = std::upper_bound(score.curve.begin(), score.curve.end(), local,
                                      [](double b, const auto& p) { return b < p.beat; });
        const auto& start = upper == score.curve.begin() ? score.curve.front() : *std::prev(upper);
        const auto pass = ai && ai->loop ? *at - local : 0.;
        const auto span = ai ? ai->length - pass : work.recipe.length;
        const auto end = ai && ai->loop ? std::min(span, work.recipe.length) : span;
        const auto frame = [&](double b) {
            const auto time = work.snapshot.timeMap->secondsAt(work.position + pass + b);
            return static_cast<double>(time::samplesAt(time, work.snapshot.project->sampleRate));
        };
        std::vector<EnvPoint> pts;
        pts.reserve(score.curve.size());
        for (const auto& p : score.curve)
            pts.push_back({p.beat, p.value,
                           model::schemaOf<model::PointShape>().decode(Value(p.shape)).value(),
                           p.tension});
        const auto value = model::automationPassValueAt(
            pts, work.recipe.length, end, 0., *at - pass, [](double v) { return v; }, frame);
        result["at"] = Value::object(
            {{"beat", *at},
             {"source_beat", local},
             {"base", target.base(*at)},
             {"value", value},
             {"line", start.line},
             {"scaled", std::isfinite(scale(value)) ? Value(scale(value)) : Value()}});
    }
}

Result<CurveCommit> drawCurve(const Request& work, const music::Score& score) {
    CurveCommit edit;
    auto& ai = edit.drawing;
    const auto& lane = *work.lane;
    edit.existing = lane.item;
    edit.cover = lane.cover;
    ai.envelope = lane.env;
    ai.position = work.position;
    ai.length = ai.sourceLength = work.recipe.length;
    ai.name = work.name.empty() ? "Music" : work.name;
    ai.music = work.recipe;
    for (const auto& ctl : score.controls)
        ai.music->controls.push_back(
            {ctl.name, ctl.initial, ctl.minimum, ctl.maximum, ctl.value, ctl.signal});
    const auto* old = lane.item ? work.snapshot.autoItems.find(*lane.item) : nullptr;
    for (const auto& p : score.curve) {
        auto shape = model::schemaOf<model::PointShape>().decode(Value(p.shape));
        if (!shape) return shape.error();
        if (old) {
            const double v = old->baseline + old->amplitude * (p.value - old->baseline);
            if (!std::isfinite(v) || v < lane.minimum || v > lane.maximum)
                return Error("music.automation", "the scaled point would exceed the lane range",
                             "/source", "reduce the item's amplitude or the value at this point")
                    .withLoc({p.line, 1});
        }
        ai.points.push_back({p.beat, p.value, *shape, p.tension});
    }
    ai.music->outputHash = hash(ai);
    edit.baseHash = baseHash(work.snapshot, lane, ai.position, ai.sourceLength);
    return edit;
}

Result<Value> publishCurve(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                           const Request& work, const CurveCommit& edit) {
    SUPPLE_TRY(current(host, work));
    const auto& lane = *work.lane;
    const auto now = host.view();
    if (now.envelopes.find(lane.env) != work.snapshot.envelopes.find(lane.env) ||
        (lane.item && now.autoItems.find(*lane.item) != work.snapshot.autoItems.find(*lane.item)))
        return staleCurve();
    // Another drawing may have arrived on the same lane during this job.
    // The edit rechecks admission against the current collection on replay too.
    return dispatcher.execute({"music.automation.commit", editSchema().encode(edit), origin});
}

void registerCurveCommit(cmd::Registry& registry) {
    Command<CurveCommit, Value> command("music.automation.commit", Kind::Edit,
                                        cmd::Exposure::Internal);
    command.summary = "Attach verified automation points and their source without running it.";
    command.args = editSchema();
    command.run = attachCurve;
    addChecked(registry, std::move(command));
}
}  // namespace supple::engine::music_code
