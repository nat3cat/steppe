// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// scene.*: the launcher's columns (ADR-0097).
#include <algorithm>

#include "commands/command_helpers.h"
#include "launcher/clip_checks.h"
#include "launcher/launcher_args.h"
#include "supple/model/launcher.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

struct SceneAddArgs {
    std::optional<std::string> name, color;
    std::optional<std::int64_t> at;
};

struct SceneSetArgs {
    std::string scene;
    std::optional<std::string> name, color;
};

struct SceneRef {
    std::string scene;
};

struct SceneMoveArgs {
    std::string scene;
    std::int64_t to = 0;
};

struct SceneEntry {
    std::string id, name;
    std::optional<std::string> color;
    std::int64_t order = 0, clips = 0;
};

struct SceneList {
    std::vector<SceneEntry> scenes;
};

// Gives the scenes in `ordered` the orders 0 .. n-1, touching only those
// whose order changes.
void renumber(model::EditTxn& t, const model::Session& s, const std::vector<Id>& ordered) {
    for (std::size_t k = 0; k < ordered.size(); ++k)
        if (s.scenes.find(ordered[k])->order != static_cast<int>(k))
            t.modify<model::Scene>(ordered[k],
                                   [k](model::Scene& sc) { sc.order = static_cast<int>(k); });
}

Result<IdResult> sceneAdd(const SceneAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    if (s.scenes.size() >= model::kMaxScenes)
        return Error("scene.limit",
                     "the project has " + std::to_string(model::kMaxScenes) + " scenes", {},
                     "remove a scene first (scene.remove)");
    auto order = scenesInOrder(s);
    const auto at = static_cast<std::size_t>(a.at.value_or(std::int64_t(order.size())));
    if (at > order.size())
        return Error("scene.index", "at " + std::to_string(at) + " is past the last column", "/at",
                     "use 0 to " + std::to_string(order.size()));
    model::EditTxn& t = app.txn();
    model::Scene scene;
    scene.name = a.name.value_or("");
    scene.color = a.color.value_or("");
    scene.order = static_cast<int>(at);
    // Make room first, so no two scenes ever share an order.
    for (std::size_t k = at; k < order.size(); ++k)
        t.modify<model::Scene>(order[k],
                               [k](model::Scene& sc) { sc.order = static_cast<int>(k) + 1; });
    return IdResult{t.create(std::move(scene)).str()};
}

void addSceneAdd(cmd::Registry& registry) {
    Command<SceneAddArgs, IdResult> c("scene.add", Kind::Edit);
    c.summary = "Add a scene (launcher column) at the end or an index.";
    c.description =
        "at is the column (0-based, default: after the last); the scenes from there on "
        "move one column right. A project holds at most 1024 scenes.";
    c.tags = {"clip launcher", "scene"};
    c.args = schema::object<SceneAddArgs>("scene_add_args")
                 .field("name", &SceneAddArgs::name)
                 .field("color", &SceneAddArgs::color)
                 .field("at", &SceneAddArgs::at,
                        schema::integer().range(0, model::kMaxScenes).doc("Column, 0-based."))
                 .build();
    c.result = idResultSchema();
    c.errors = {{"scene.limit", "the project has 1024 scenes", "remove a scene first"},
                {"scene.index", "at is past the last column", "use 0 to the scene count"}};
    c.examples = {{"A verse", j(R"({"name": "Verse"})"), j(R"({"id": "sc_1"})"), "song"}};
    c.run = sceneAdd;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

void addSceneSet(cmd::Registry& registry) {
    Command<SceneSetArgs, Empty> c("scene.set", Kind::Edit);
    c.summary = "Rename or recolour a scene.";
    c.tags = {"clip launcher", "scene"};
    c.args = schema::object<SceneSetArgs>("scene_set_args")
                 .field("scene", &SceneSetArgs::scene, sceneIdArg())
                 .field("name", &SceneSetArgs::name)
                 .field("color", &SceneSetArgs::color)
                 .build();
    c.examples = {
        {"Rename", j(R"({"scene": "sc_1", "name": "Verse 1"})"), j("{}"), "song_with_clip"}};
    c.sets = cmd::Sets::Values;
    c.run = [](const SceneSetArgs& a, Context& ctx) -> Result<Empty> {
        EngineApp& app = engine::app(ctx);
        const model::Session s = app.view();
        auto id = sceneArg(s, a.scene, "/scene");
        if (!id) return std::move(id).error();
        app.txn().modify<model::Scene>(*id, [&](model::Scene& sc) {
            if (a.name) sc.name = *a.name;
            if (a.color) sc.color = *a.color;
        });
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<Empty> sceneRemove(const SceneRef& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = sceneArg(s, a.scene, "/scene");
    if (!id) return std::move(id).error();
    model::EditTxn& t = app.txn();
    std::vector<Id> removed;
    for (const auto& e : s.clips)
        if (e.value->scene == *id) removed.push_back(e.id);
    for (const Id clip : removed) {
        SUPPLE_TRY(checkTakesLeave(s, s.clips.find(clip)->takes, "/scene"));
        model::removeClip(t, clip);
    }
    t.remove<model::Scene>(*id);
    auto order = scenesInOrder(s);
    std::erase(order, *id);
    renumber(t, s, order);
    warnClipsRemoved(ctx, removed, "/scene");
    return Empty{};
}

void addSceneRemove(cmd::Registry& registry) {
    Command<SceneRef, Empty> c("scene.remove", Kind::Edit);
    c.summary = "Remove a scene with its clips and their takes.";
    c.description =
        "The scenes after it move one column left. A clip.removed warning names the clips "
        "removed with it.";
    c.tags = {"clip launcher", "scene"};
    c.args = schema::object<SceneRef>("scene_ref")
                 .field("scene", &SceneRef::scene, sceneIdArg())
                 .build();
    c.examples = {{"An empty scene", j(R"({"scene": "sc_2"})"), j("{}"), "song_with_clip"}};
    c.run = sceneRemove;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<Empty> sceneMove(const SceneMoveArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = sceneArg(s, a.scene, "/scene");
    if (!id) return std::move(id).error();
    auto order = scenesInOrder(s);
    if (a.to < 0 || static_cast<std::size_t>(a.to) >= order.size())
        return Error("scene.index", "to " + std::to_string(a.to) + " is past the last column",
                     "/to", "use 0 to " + std::to_string(order.size() - 1));
    std::erase(order, *id);
    order.insert(order.begin() + a.to, *id);
    renumber(app.txn(), s, order);
    return Empty{};
}

void addSceneMove(cmd::Registry& registry) {
    Command<SceneMoveArgs, Empty> c("scene.move", Kind::Edit);
    c.summary = "Move a scene to another column.";
    c.description = "to is the column it ends up in (0-based); the others close up around it.";
    c.tags = {"clip launcher", "scene"};
    c.args = schema::object<SceneMoveArgs>("scene_move_args")
                 .field("scene", &SceneMoveArgs::scene, sceneIdArg())
                 .field("to", &SceneMoveArgs::to,
                        schema::integer().range(0, model::kMaxScenes - 1).doc("Column."))
                 .build();
    c.errors = {{"scene.index", "to is past the last column", "use 0 to the count minus 1"}};
    c.examples = {{"Chorus first", j(R"({"scene": "sc_2", "to": 0})"), j("{}"), "song_with_clip"}};
    c.sets = cmd::Sets::Together;
    c.run = sceneMove;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<SceneList> sceneList(const NoArgs&, Context& ctx) {
    const model::Session s = engine::app(ctx).view();
    SceneList out;
    for (Id id : scenesInOrder(s)) {
        const model::Scene& sc = *s.scenes.find(id);
        SceneEntry e{id.str(), sc.name, std::nullopt, sc.order, 0};
        if (!sc.color.empty()) e.color = sc.color;
        for (const auto& cl : s.clips)
            if (cl.value->scene == id) ++e.clips;
        out.scenes.push_back(std::move(e));
    }
    return out;
}

void addSceneList(cmd::Registry& registry) {
    Command<NoArgs, SceneList> c("scene.list", Kind::Query);
    c.summary = "List scenes in column order with clip counts.";
    c.tags = {"clip launcher", "scene"};
    auto entry = schema::object<SceneEntry>("scene_entry")
                     .field("id", &SceneEntry::id)
                     .field("name", &SceneEntry::name)
                     .field("color", &SceneEntry::color)
                     .field("order", &SceneEntry::order)
                     .field("clips", &SceneEntry::clips)
                     .build();
    c.result = schema::object<SceneList>("scene_list")
                   .field("scenes", &SceneList::scenes, schema::arrayOf(entry))
                   .build();
    c.examples = {{"Two scenes", j("{}"),
                   j(R"({"scenes": [{"id": "sc_1", "name": "Verse", "order": 0, "clips": 1},
                                         {"id": "sc_2", "name": "Chorus", "order": 1, "clips": 0}]})"),
                   "song_with_clip"}};
    c.run = sceneList;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerSceneCommands(cmd::Registry& registry) {
    addSceneAdd(registry);
    addSceneSet(registry);
    addSceneRemove(registry);
    addSceneMove(registry);
    addSceneList(registry);
}

}  // namespace supple::engine
