// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// autoitem.*: blocks of automation that replace their envelope where they lie.
#include <algorithm>
#include <limits>

#include "automation/automation_points.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

struct ItemPointArg {
    double beat = 0;  // from the item's start
    json::Value value;
    std::optional<model::PointShape> shape;
    std::optional<double> tension;
};

struct AutoItemAddArgs {
    std::string env;
    std::optional<double> position;
    std::optional<std::int64_t> bar;
    double length = 4;
    std::optional<std::vector<ItemPointArg>> points;
    std::optional<double> sourceLength;
    std::optional<bool> loop;
    std::optional<std::string> name;
};

struct AutoItemSetArgs {
    std::string item;
    std::optional<double> position, length, sourceLength, baseline, amplitude;
    std::optional<bool> loop;
    std::optional<std::vector<ItemPointArg>> points;
    std::optional<std::string> name;
};

struct AutoItemRef {
    std::string item;
};

struct AutoItemDupArgs {
    std::string item;
    std::optional<double> position;
    bool pooled = true;
};

struct AutoItemListArgs {
    std::optional<std::string> env;
};

schema::Schema<ItemPointArg> itemPointSchema() {
    return schema::object<ItemPointArg>("item_point")
        .field("beat", &ItemPointArg::beat, schema::number().min(0))
        .field("value", &ItemPointArg::value)
        .field("shape", &ItemPointArg::shape, model::schemaOf<model::PointShape>())
        .field("tension", &ItemPointArg::tension, schema::number().range(-1, 1))
        .build();
}

// An item's points in its envelope's units, in order.
Result<std::vector<model::EnvPoint>> itemPoints(EngineApp& app, const model::Session& s,
                                                Id envelope, const std::vector<ItemPointArg>& in) {
    auto domain = envDomain(app, s, s.envelopes.find(envelope)->target, "/points");
    if (!domain) return std::move(domain).error();
    std::vector<model::EnvPoint> out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        auto point = envPoint(*domain, in[i].beat, in[i].value, in[i].shape, in[i].tension,
                              "/points/" + std::to_string(i));
        if (!point) return std::move(point).error();
        out.push_back(*point);
    }
    sortPoints(out);
    return out;
}

json::Value itemJson(Id id, const model::AutomationItem& ai) {
    json::Value points = json::Value::array();
    for (const auto& p : ai.points) {
        // As autoitem.set takes them, so that a list that is read, changed and set keeps its
        // curves.
        auto point = json::Value::object({{"beat", p.pos}, {"value", p.value}});
        if (p.shape != model::PointShape::Linear)
            point["shape"] = model::schemaOf<model::PointShape>().encode(p.shape);
        if (p.tension != 0) point["tension"] = p.tension;
        points.push_back(std::move(point));
    }
    return json::Value::object({{"id", id.str()},
                                {"env", ai.envelope.str()},
                                {"position", ai.position},
                                {"length", ai.length},
                                {"source_length", ai.sourceLength},
                                {"loop", ai.loop},
                                {"pool", static_cast<std::int64_t>(ai.pool)},
                                {"baseline", ai.baseline},
                                {"amplitude", ai.amplitude},
                                {"name", ai.name},
                                {"points", std::move(points)}});
}

// Automation items are placed on the timeline, so takes' envelopes hold none.
Status checkTimeline(const model::Session& s, const model::Envelope& env) {
    if (env.target.object.kind == model::Kind::Take)
        return Error("autoitem.take", "automation items sit on track, route and plugin envelopes",
                     "/env", "edit the take envelope's points");
    if (clipKindOfFx(s, env.target.object))
        return Error("autoitem.take",
                     "automation items sit on the timeline; an envelope on a clip "
                     "take's FX is "
                     "in clip time",
                     "/env", "edit the envelope's points");
    return {};
}

// Fills `ai` with what its envelope plays over its first source period.
Status capturePlayed(EngineApp& app, const model::Session& s, model::AutomationItem& ai) {
    const model::EnvTarget& target = s.envelopes.find(ai.envelope)->target;
    if (model::effectivePoints(s, ai.envelope).empty()) {
        const double own = app.controlValue(s, target).value_or(0.0);
        ai.points = {{0.0, own}, {ai.sourceLength, own}};
        return {};
    }
    if (model::mixerEnvelope(target)) return captureMixer(s, ai);
    ai.points = model::playedPiece(s, ai.envelope, ai.position, ai.position + ai.sourceLength,
                                   app.evenScale(s, target));
    return {};
}

Result<json::Value> autoItemAdd(const AutoItemAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto env = existing<model::Envelope>(s, a.env, "/env");
    if (!env) return std::move(env).error();
    SUPPLE_TRY(checkTimeline(s, *s.envelopes.find(*env)));
    if (a.position && a.bar)
        return Error("autoitem.position", "give position or bar", "/position",
                     "provide either position in beats or bar, not both");
    model::AutomationItem ai;
    ai.envelope = *env;
    ai.position = beatsOf(s, a.position, a.bar);
    ai.length = a.length;
    ai.sourceLength = a.sourceLength.value_or(a.length);
    ai.loop = a.loop.value_or(true);
    ai.name = a.name.value_or("");
    if (a.points) {
        auto points = itemPoints(app, s, *env, *a.points);
        if (!points) return std::move(points).error();
        ai.points = std::move(*points);
    } else {
        SUPPLE_TRY(capturePlayed(app, s, ai));
    }
    const Id id = app.txn().create(ai);
    return itemJson(id, ai);
}

void addAutoItemAdd(cmd::Registry& registry) {
    Command<AutoItemAddArgs, json::Value> c("autoitem.add", Kind::Edit);
    c.summary = "Put an automation item on an envelope: a block that replaces it there.";
    c.description =
        "position (beat) or bar, length in beats. points (beats from the item's "
        "start, "
        "values in the envelope's units) over source_length beats (default: "
        "length), "
        "repeated while loop (default true) and the item is longer; without "
        "points it "
        "captures what the envelope plays over that range. Duplicate it pooled "
        "(autoitem.duplicate) to edit several at once. Track, route and plugin "
        "envelopes.";
    c.tags = {"automation"};
    c.args = schema::object<AutoItemAddArgs>("autoitem_add_args")
                 .field("env", &AutoItemAddArgs::env, idArg("en", "Envelope"))
                 .field("position", &AutoItemAddArgs::position, schema::number().min(0))
                 .field("bar", &AutoItemAddArgs::bar,
                        schema::integer().range(1, std::numeric_limits<int>::max()))
                 .field("length", &AutoItemAddArgs::length, schema::number().exclusiveMin(0))
                 .defaultValue(4.0)
                 .field("points", &AutoItemAddArgs::points, schema::arrayOf(itemPointSchema()))
                 .field("source_length", &AutoItemAddArgs::sourceLength,
                        schema::number().exclusiveMin(0))
                 .field("loop", &AutoItemAddArgs::loop)
                 .field("name", &AutoItemAddArgs::name)
                 .build();
    c.examples = {
        {"A one-bar swell, looped over two bars",
         j(R"({"env": "en_1", "bar": 1, "length": 8, "source_length": 4, "points": [{"beat": 0, "value": -12}, {"beat": 4, "value": 0}]})"),
         j(R"({"id": "ai_1", "env": "en_1", "position": 0.0, "length": 8.0,
                               "source_length": 4.0, "loop": true, "pool": 0,
                               "baseline": 0.0, "amplitude": 1.0, "name": "",
                               "points": [{"beat": 0.0, "value": -12.0},
                                          {"beat": 4.0, "value": 0.0}]})"),
         "song_with_env"}};
    c.run = autoItemAdd;
    addChecked(registry, std::move(c));
}

Result<json::Value> autoItemSet(const AutoItemSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::AutomationItem>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    model::AutomationItem ai = *s.autoItems.find(*id);
    if (a.position) ai.position = *a.position;
    if (a.length) ai.length = *a.length;
    if (a.sourceLength) ai.sourceLength = *a.sourceLength;
    if (a.loop) ai.loop = *a.loop;
    if (a.baseline) ai.baseline = *a.baseline;
    if (a.amplitude) ai.amplitude = *a.amplitude;
    if (a.name) ai.name = *a.name;
    if (a.points) {
        auto points = itemPoints(app, s, ai.envelope, *a.points);
        if (!points) return std::move(points).error();
        ai.points = std::move(*points);
    }
    auto& t = app.txn();
    t.put<model::AutomationItem>(*id, ai);
    // What a pool shares.
    if (ai.pool > 0 && (a.points || a.sourceLength))
        for (const auto& e : s.autoItems)
            if (e.id != *id && e.value->pool == ai.pool)
                t.modify<model::AutomationItem>(e.id, [&](model::AutomationItem& x) {
                    x.points = ai.points;
                    x.sourceLength = ai.sourceLength;
                });
    return itemJson(*id, ai);
}

void addAutoItemSet(cmd::Registry& registry) {
    Command<AutoItemSetArgs, json::Value> c("autoitem.set", Kind::Edit);
    c.summary = "Move, resize, loop, scale or rewrite an automation item.";
    c.description =
        "points and source_length reach every item of its pool; "
        "position, length, loop, "
        "baseline, amplitude (values play as baseline + amplitude x "
        "(value - baseline)) "
        "and name are the item's own.";
    c.tags = {"automation"};
    c.args = schema::object<AutoItemSetArgs>("autoitem_set_args")
                 .field("item", &AutoItemSetArgs::item, idArg("ai", "Automation item"))
                 .field("position", &AutoItemSetArgs::position, schema::number().min(0))
                 .field("length", &AutoItemSetArgs::length, schema::number().exclusiveMin(0))
                 .field("source_length", &AutoItemSetArgs::sourceLength,
                        schema::number().exclusiveMin(0))
                 .field("loop", &AutoItemSetArgs::loop)
                 .field("baseline", &AutoItemSetArgs::baseline)
                 .field("amplitude", &AutoItemSetArgs::amplitude, schema::number().range(-2, 2))
                 .field("points", &AutoItemSetArgs::points, schema::arrayOf(itemPointSchema()))
                 .field("name", &AutoItemSetArgs::name)
                 .build();
    c.examples = {{"Two beats later", j(R"({"item": "ai_1", "position": 2})"), j(R"("<any>")"),
                   "song_with_autoitem"}};
    c.sets = cmd::Sets::Values;
    c.run = autoItemSet;
    addChecked(registry, std::move(c));
}

Result<json::Value> autoItemDuplicate(const AutoItemDupArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::AutomationItem>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    model::AutomationItem copy = *s.autoItems.find(*id);
    auto& t = app.txn();
    if (!a.pooled) {
        copy.pool = 0;
    } else if (copy.pool == 0) {  // a new pool for the two
        int top = 0;
        for (const auto& e : s.autoItems) top = std::max(top, e.value->pool);
        if (top == std::numeric_limits<int>::max())
            return Error("autoitem.pool", "pool id space is exhausted", "/pooled",
                         "duplicate unpooled or remove the highest pool");
        copy.pool = top + 1;
        t.modify<model::AutomationItem>(*id, [&](model::AutomationItem& x) { x.pool = copy.pool; });
    }
    copy.position = a.position.value_or(copy.position + copy.length);
    const Id fresh = t.create(copy);
    return itemJson(fresh, copy);
}

void addAutoItemDuplicate(cmd::Registry& registry) {
    Command<AutoItemDupArgs, json::Value> c("autoitem.duplicate", Kind::Edit);
    c.summary =
        "Copy an automation item (pooled by default: edits to either "
        "reach both).";
    c.description = "position: where the copy starts (default: right after the item).";
    c.tags = {"automation"};
    c.args = schema::object<AutoItemDupArgs>("autoitem_duplicate_args")
                 .field("item", &AutoItemDupArgs::item, idArg("ai", "Automation item"))
                 .field("position", &AutoItemDupArgs::position, schema::number().min(0))
                 .field("pooled", &AutoItemDupArgs::pooled)
                 .defaultValue(true)
                 .build();
    c.examples = {{"A pooled copy right after it", j(R"({"item": "ai_1"})"), j(R"("<any>")"),
                   "song_with_autoitem"}};
    c.run = autoItemDuplicate;
    addChecked(registry, std::move(c));
}

Command<AutoItemRef, Empty> itemRefCommand(const char* name, const char* args) {
    Command<AutoItemRef, Empty> c(name, Kind::Edit);
    c.tags = {"automation"};
    c.args = schema::object<AutoItemRef>(args)
                 .field("item", &AutoItemRef::item, idArg("ai", "Automation item"))
                 .build();
    return c;
}

void addAutoItemRemove(cmd::Registry& registry) {
    auto c = itemRefCommand("autoitem.remove", "autoitem_remove");
    c.summary = "Remove an automation item (the envelope under it plays again).";
    c.examples = {{"Remove", j(R"({"item": "ai_1"})"), j("{}"), "song_with_autoitem"}};
    c.run = [](const AutoItemRef& a, Context& ctx) -> Result<Empty> {
        auto id = existing<model::AutomationItem>(app(ctx).view(), a.item, "/item");
        if (!id) return std::move(id).error();
        app(ctx).txn().remove<model::AutomationItem>(*id);
        return Empty{};
    };
    addChecked(registry, std::move(c));
}

void addAutoItemUnpool(cmd::Registry& registry) {
    auto c = itemRefCommand("autoitem.unpool", "autoitem_unpool");
    c.summary = "Take an automation item out of its pool (its points stay).";
    c.examples = {{"Unpool", j(R"({"item": "ai_1"})"), j("{}"), "song_with_autoitem"}};
    c.run = [](const AutoItemRef& a, Context& ctx) -> Result<Empty> {
        auto id = existing<model::AutomationItem>(app(ctx).view(), a.item, "/item");
        if (!id) return std::move(id).error();
        app(ctx).txn().modify<model::AutomationItem>(*id,
                                                     [](model::AutomationItem& x) { x.pool = 0; });
        return Empty{};
    };
    addChecked(registry, std::move(c));
}

Result<json::Value> autoItemList(const AutoItemListArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    std::optional<Id> env;
    if (a.env) {
        auto id = existing<model::Envelope>(s, *a.env, "/env");
        if (!id) return std::move(id).error();
        env = *id;
    }
    json::Value items = json::Value::array();
    for (const auto& e : s.autoItems)
        if (!env || e.value->envelope == *env) items.push_back(itemJson(e.id, *e.value));
    return json::Value::object({{"items", std::move(items)}});
}

void addAutoItemList(cmd::Registry& registry) {
    Command<AutoItemListArgs, json::Value> c("autoitem.list", Kind::Query);
    c.summary = "List automation items (all, or one envelope's), with their points.";
    c.tags = {"automation"};
    c.args = schema::object<AutoItemListArgs>("autoitem_list_args")
                 .field("env", &AutoItemListArgs::env, idArg("en", "Envelope"))
                 .build();
    c.examples = {{"None yet", j("{}"), j(R"({"items": []})"), "empty"}};
    c.run = autoItemList;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerAutomationItemCommands(cmd::Registry& registry) {
    addAutoItemAdd(registry);
    addAutoItemSet(registry);
    addAutoItemDuplicate(registry);
    addAutoItemRemove(registry);
    addAutoItemUnpool(registry);
    addAutoItemList(registry);
}

}  // namespace supple::engine
