// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The launcher's menus and name prompts: a clip's and a scene's
// (docs/specs/gui-arrange.md#clip-launcher).
#include <algorithm>
#include <cctype>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

#include "launcher_internal.h"
#include "supple/model/launcher.h"
#include "supple/time/timeline.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/arrange.h"
#include "supple/views/launcher.h"
#include "supple/views/scene_laying.h"

namespace supple::views {

namespace {

std::string capitalized(std::string_view name) {
    std::string label(name);
    if (!label.empty())
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    return label;
}

// The track colours and None.
std::vector<ui::MenuItem> colorItems(const ui::Theme& theme, const std::string& current,
                                     const std::function<void(std::string)>& pick) {
    std::vector<ui::MenuItem> items;
    for (std::string_view name : model::kTrackColors)
        items.push_back({.label = capitalized(name),
                         .run = [pick, color = std::string(name)] { pick(color); },
                         .checked = current == name,
                         .swatch = theme.trackColor(name)});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "None", .run = [pick] { pick(""); }, .checked = current.empty()});
    return items;
}

// Menus and prompts open at the pointer, as the track and item menus do.
ui::Rect at(ui::Point p) { return {p.x, p.y, 1, 1}; }

}  // namespace

void LauncherPane::setClip(model::Id clip, const char* field, json::Value value) {
    auto args = json::Value::object({{"clip", clip.str()}});
    args[field] = std::move(value);
    (void)view_.runLauncher("clip.set", std::move(args));
}

void LauncherPane::renameClip(model::Id clip, ui::Point p) {
    const model::Clip* c = view_.session().clips.find(clip);
    if (!root() || !c) return;
    ui::openTextPrompt(
        *root(), {.id = "launcher-name",
                  .text = c->name,
                  .anchor = at(p),
                  .submit = view_.about(clip, [this](model::Id to, const std::string& text) {
                      auto args = json::Value::object({{"clip", to.str()}, {"name", text}});
                      return static_cast<bool>(view_.runLauncher("clip.set", std::move(args)));
                  })});
}

void LauncherPane::openClipMenu(model::Id clip, ui::Point p) {
    const model::Clip* c = view_.session().clips.find(clip);
    if (!root() || !c) return;
    std::vector<ui::MenuItem> items;
    items.push_back({.label = "Rename…", .run = [this, clip, p] { renameClip(clip, p); }});
    items.push_back({.label = "Colour…", .run = [this, clip, p, color = c->color] {
                         ui::openMenu(*this, "launcher.clip.color",
                                      colorItems(root()->theme(), color,
                                                 [this, clip](std::string picked) {
                                                     setClip(clip, "color", std::move(picked));
                                                 }),
                                      at(p));
                     }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Mode: Loop",
                     .run = [this, clip] { setClip(clip, "mode", "loop"); },
                     .checked = c->mode == model::ClipMode::Loop});
    items.push_back({.label = "Mode: Once",
                     .run = [this, clip] { setClip(clip, "mode", "once"); },
                     .checked = c->mode == model::ClipMode::Once});
    items.push_back(
        {.label = "Quantize…", .run = [this, clip, p, current = c->quantize] {
             std::vector<ui::MenuItem> rows;
             rows.push_back({.label = "Project",
                             .run = [this, clip] { setClip(clip, "quantize", json::Value()); },
                             .checked = !current});
             for (const auto& [q, name] : model::kLaunchQuantizeNames)
                 rows.push_back(
                     {.label = capitalized(name),
                      .run = [this, clip,
                              value = std::string(name)] { setClip(clip, "quantize", value); },
                      .checked = current == q});
             ui::openMenu(*this, "launcher.clip.quantize", std::move(rows), at(p));
         }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Duplicate", .run = [this, clip] { duplicateClip(clip); }});
    items.push_back(
        {.label = "Lay on timeline at playhead", .run = [this, clip] {
             const model::Session& now = view_.session();
             const model::Clip* laid = now.clips.find(clip);
             if (!laid) return;
             (void)view_.runLauncher(
                 "item.add",
                 json::Value::object({{"track", laid->track.str()},
                                      {"clip", clip.str()},
                                      {"position", now.timeMap->beatAt(view_.playhead())}}));
         }});
    // Clips played together are one performance: those selected with it.
    std::vector<model::Id> clips = view_.selection().clips();
    if (std::ranges::find(clips, clip) == clips.end()) clips = {clip};
    if (auto edits = view_.gestures().clipAudioEdits(clips); !edits.empty()) {
        items.push_back(ui::MenuItem::divider());
        std::ranges::move(edits, std::back_inserter(items));
        items.push_back(ui::MenuItem::divider());
    }
    // The active take's chain, in the FX window, as an item's take menu has.
    if (c->activeTake && view_.launcherCallbacks().takeFx)
        items.push_back({.label = "Take FX…", .run = [this, take = *c->activeTake] {
                             view_.launcherCallbacks().takeFx(take);
                         }});
    items.push_back({.label = "Delete", .run = [this] {
                         const std::vector<model::Id> gone = view_.selection().clips();
                         view_.selectClips({});
                         if (view_.launcherCallbacks().remove)
                             view_.launcherCallbacks().remove(gone);
                     }});
    ui::openMenu(*this, "launcher.clip.menu", std::move(items), at(p));
}

// Into the next empty cell to its right on its track.
void LauncherPane::duplicateClip(model::Id clip) {
    const model::Clip* c = view_.session().clips.find(clip);
    if (!c) return;
    const LauncherGrid& grid = view_.launcherGrid();
    const auto& scenes = grid.scenes();
    for (std::size_t i = grid.columnOf(c->scene).value_or(scenes.size()); i < scenes.size(); ++i) {
        if (grid.clip(c->track, scenes[i])) continue;
        (void)view_.runLauncher(
            "clip.duplicate",
            json::Value::object(
                {{"clip", clip.str()}, {"track", c->track.str()}, {"scene", scenes[i].str()}}));
        return;
    }
    if (view_.launcherCallbacks().onError)
        view_.launcherCallbacks().onError(Error("clip.occupied", "no empty cell after this clip",
                                                "/scene",
                                                "add a scene, or drag the clip with Ctrl"));
}

void LauncherHeader::renameScene(model::Id scene, ui::Point p) {
    const model::Scene* sc = view_.session().scenes.find(scene);
    if (!root() || !sc) return;
    ui::openTextPrompt(
        *root(), {.id = "launcher-name",
                  .text = sc->name,
                  .anchor = at(p),
                  .submit = view_.about(scene, [this](model::Id to, const std::string& text) {
                      auto args = json::Value::object({{"scene", to.str()}, {"name", text}});
                      return static_cast<bool>(view_.runLauncher("scene.set", std::move(args)));
                  })});
}

void LauncherHeader::openSceneMenu(model::Id scene, ui::Point p) {
    const model::Scene* sc = view_.session().scenes.find(scene);
    if (!root() || !sc) return;
    std::vector<ui::MenuItem> items;
    items.push_back({.label = "Rename…", .run = [this, scene, p] { renameScene(scene, p); }});
    items.push_back({.label = "Colour…", .run = [this, scene, p, color = sc->color] {
                         ui::openMenu(*this, "launcher.scene.color",
                                      colorItems(root()->theme(), color,
                                                 [this, scene](const std::string& picked) {
                                                     (void)view_.runLauncher(
                                                         "scene.set", json::Value::object(
                                                                          {{"scene", scene.str()},
                                                                           {"color", picked}}));
                                                 }),
                                      at(p));
                     }});
    items.push_back({.label = "Insert at playhead", .run = [this, scene] {
                         const time::TimeMap& map = *view_.session().timeMap;
                         insertScene(scene, barAtOrAfter(map, map.beatAt(view_.playhead())));
                     }});
    items.push_back({.label = "Insert at end", .run = [this, scene] {
                         insertScene(scene, barAfterArrangement(view_.session()));
                     }});
    // How Insert, a drop and Lay out scenes… lay the clips.
    const auto laying = [&](const char* label, bool SceneLaying::* choice) {
        const bool on = view_.sceneLaying().*choice;
        items.push_back({.label = label,
                         .run =
                             [this, choice, on] {
                                 SceneLaying next = view_.sceneLaying();
                                 next.*choice = !on;
                                 view_.setSceneLaying(next);
                             },
                         .checked = on});
    };
    laying("Follow the song's key and chords", &SceneLaying::followSong);
    laying("Write harmony to the context track", &SceneLaying::writeContext);
    items.push_back(
        {.label = "Lay out scenes…", .run = [this] { openLayOutDialog(*this, view_); }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({.label = "Delete", .run = [this, scene] {
                         (void)view_.runLauncher("scene.remove",
                                                 json::Value::object({{"scene", scene.str()}}));
                     }});
    ui::openMenu(*this, "launcher.scene.menu", std::move(items), at(p));
}

}  // namespace supple::views
