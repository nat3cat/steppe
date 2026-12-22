// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The launcher's menus and name prompts: a clip's and a scene's (gui.md §4.15).
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>

#include "launcher_internal.h"
#include "supple/time/timeline.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/arrange.h"
#include "supple/views/launcher.h"

namespace supple::views {

std::vector<ui::MenuItem> colorItems(const ui::Theme& theme, const std::string& current,
                                     std::function<void(std::string)> pick) {
    std::vector<ui::MenuItem> items;
    for (std::string_view name : model::kTrackColors) {
        ui::MenuItem m;
        m.label = std::string(name);
        m.label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(m.label[0])));
        m.checked = current == name;
        m.swatch = theme.trackColor(name);
        m.run = [pick, colour = std::string(name)] { pick(colour); };
        items.push_back(std::move(m));
    }
    items.push_back(ui::MenuItem::divider());
    ui::MenuItem none;
    none.label = "None";
    none.checked = current.empty();
    none.run = [pick] { pick(""); };
    items.push_back(std::move(none));
    return items;
}

void LauncherPane::renameClip(model::Id clip, ui::Point at) {
    const model::Clip* c = view_.session().clips.find(clip);
    if (!root() || !c) return;
    ui::openTextPrompt(
        *root(), {.id = "launcher-name",
                  .text = c->name,
                  .anchor = {at.x, at.y, 1, 1},
                  .submit = [this, clip](const std::string& text) {
                      auto args = json::Value::object({{"clip", clip.str()}, {"name", text}});
                      return static_cast<bool>(view_.runLauncher("clip.set", std::move(args)));
                  }});
}

void LauncherPane::openClipMenu(model::Id clip, ui::Point at) {
    const model::Session& s = view_.session();
    const model::Clip* c = s.clips.find(clip);
    if (!root() || !c) return;
    // At the pointer, as the track and item menus open: the menu, its
    // Colour… and Quantize… menus and the Rename field (gui.md §4.15).
    const ui::Rect anchor{at.x, at.y, 1, 1};
    auto set = [this, clip](const char* field, json::Value value) {
        json::Value args = json::Value::object();
        args["clip"] = clip.str();
        args[field] = std::move(value);
        (void)view_.runLauncher("clip.set", std::move(args));
    };
    std::vector<ui::MenuItem> items;
    items.push_back({"Rename\u2026", "", [this, clip, at] { renameClip(clip, at); }});
    items.push_back({"Colour\u2026", "", [this, set, anchor, current = c->color] {
                         auto rows =
                             colorItems(root()->theme(), current,
                                        [set](std::string colour) { set("color", colour); });
                         ui::openMenu(*this, "launcher.clip.color", std::move(rows), anchor);
                     }});
    items.push_back(ui::MenuItem::divider());
    for (const auto& [label, mode] : {std::pair{"Mode: Loop", model::ClipMode::Loop},
                                      std::pair{"Mode: Once", model::ClipMode::Once}}) {
        ui::MenuItem m;
        m.label = label;
        m.checked = c->mode == mode;
        m.run = [set, mode] { set("mode", mode == model::ClipMode::Loop ? "loop" : "once"); };
        items.push_back(std::move(m));
    }
    items.push_back(
        {"Quantize\u2026", "", [this, set, anchor, current = c->quantize] {
             std::vector<ui::MenuItem> rows;
             ui::MenuItem project;
             project.label = "Project";
             project.checked = !current;
             project.run = [set] { set("quantize", json::Value()); };
             rows.push_back(std::move(project));
             static constexpr std::pair<const char*, model::LaunchQuantize> kChoices[] = {
                 {"bar", model::LaunchQuantize::Bar},
                 {"beat", model::LaunchQuantize::Beat},
                 {"1/2", model::LaunchQuantize::Half},
                 {"1/4", model::LaunchQuantize::Quarter},
                 {"1/8", model::LaunchQuantize::Eighth},
                 {"1/16", model::LaunchQuantize::Sixteenth},
                 {"1/32", model::LaunchQuantize::ThirtySecond},
                 {"none", model::LaunchQuantize::None}};
             for (const auto& [name, q] : kChoices) {
                 ui::MenuItem m;
                 m.label = name;
                 m.label[0] =
                     static_cast<char>(std::toupper(static_cast<unsigned char>(m.label[0])));
                 m.checked = current && *current == q;
                 m.run = [set, value = std::string(name)] { set("quantize", value); };
                 rows.push_back(std::move(m));
             }
             ui::openMenu(*this, "launcher.clip.quantize", std::move(rows), anchor);
         }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Duplicate", "", [this, clip] {
                         // Into the next empty cell to its right on its track.
                         const model::Session& now = view_.session();
                         const model::Clip* cc = now.clips.find(clip);
                         if (!cc) return;
                         const LauncherColumns cols = launcherColumns(now);
                         auto it = std::find(cols.scenes.begin(), cols.scenes.end(), cc->scene);
                         for (; it != cols.scenes.end(); ++it)
                             if (!clipIn(now, cc->track, *it)) break;
                         if (it == cols.scenes.end()) {
                             if (view_.launcherCallbacks().onError)
                                 view_.launcherCallbacks().onError(
                                     Error("clip.occupied", "no empty cell after this clip",
                                           "/scene", "add a scene, or drag the clip with Ctrl"));
                             return;
                         }
                         auto args = json::Value::object({{"clip", clip.str()},
                                                          {"track", cc->track.str()},
                                                          {"scene", it->str()}});
                         (void)view_.runLauncher("clip.duplicate", std::move(args));
                     }});
    items.push_back({"Lay on timeline at playhead", "", [this, clip] {
                         const model::Session& now = view_.session();
                         const model::Clip* cc = now.clips.find(clip);
                         if (!cc) return;
                         auto args = json::Value::object(
                             {{"track", cc->track.str()},
                              {"clip", clip.str()},
                              {"position", now.timeMap->beatAt(view_.playhead())}});
                         (void)view_.runLauncher("item.add", std::move(args));
                     }});
    // The active take's chain, in the FX window, as an item's take menu has.
    if (c->activeTake && view_.launcherCallbacks().takeFx)
        items.push_back({"Take FX\u2026", "", [this, take = *c->activeTake] {
                             view_.launcherCallbacks().takeFx(take);
                         }});
    items.push_back({"Delete", "", [this] {
                         const std::vector<model::Id> clips = view_.selectedClips();
                         view_.selectClips({});
                         if (view_.launcherCallbacks().remove) {
                             view_.launcherCallbacks().remove(clips);
                             return;
                         }
                         for (model::Id id : clips) {
                             auto args = json::Value::object({{"clip", id.str()}});
                             if (!view_.runLauncher("clip.remove", std::move(args))) break;
                         }
                     }});
    ui::openMenu(*this, "launcher.clip.menu", std::move(items), anchor);
}

void LauncherHeader::renameScene(model::Id scene, ui::Point at) {
    const model::Scene* sc = view_.session().scenes.find(scene);
    if (!root() || !sc) return;
    ui::openTextPrompt(
        *root(), {.id = "launcher-name",
                  .text = sc->name,
                  .anchor = {at.x, at.y, 1, 1},
                  .submit = [this, scene](const std::string& text) {
                      auto args = json::Value::object({{"scene", scene.str()}, {"name", text}});
                      return static_cast<bool>(view_.runLauncher("scene.set", std::move(args)));
                  }});
}

void LauncherHeader::openSceneMenu(model::Id scene, ui::Point at) {
    const model::Scene* sc = view_.session().scenes.find(scene);
    if (!root() || !sc) return;
    ui::Root* r = root();
    // At the pointer, as the track and item menus open: the menu, its
    // Colour… and Quantize… menus and the Rename field (gui.md §4.15).
    const ui::Rect anchor{at.x, at.y, 1, 1};
    std::vector<ui::MenuItem> items;
    items.push_back({"Rename\u2026", "", [this, scene, at] { renameScene(scene, at); }});
    items.push_back(
        {"Colour\u2026", "", [this, r, scene, anchor, current = sc->color] {
             auto rows = colorItems(r->theme(), current, [this, scene](std::string colour) {
                 auto args = json::Value::object({{"scene", scene.str()}, {"color", colour}});
                 (void)view_.runLauncher("scene.set", std::move(args));
             });
             ui::openMenu(*this, "launcher.scene.color", std::move(rows), anchor);
         }});
    // Laid on the timeline for its longest clip's whole bars: from the
    // first bar line at or after the playhead, or after the arrangement.
    items.push_back({"Insert at playhead", "", [this, scene] {
                         const model::Session& s = view_.session();
                         (void)insertScene(
                             scene, barAtOrAfter(*s.timeMap, s.timeMap->beatAt(view_.playhead())));
                     }});
    items.push_back({"Insert at end", "", [this, scene] {
                         (void)insertScene(scene, barAfterArrangement(view_.session()));
                     }});
    // How Insert, a drop and Lay out scenes… lay the clips (SceneLaying).
    const SceneLaying laying = view_.sceneLaying();
    items.push_back({"Follow the song's key and chords", "",
                     [this, laying] {
                         SceneLaying next = laying;
                         next.followSong = !laying.followSong;
                         view_.setSceneLaying(next);
                     },
                     true, false, laying.followSong});
    items.push_back({"Write harmony to the context track", "",
                     [this, laying] {
                         SceneLaying next = laying;
                         next.writeContext = !laying.writeContext;
                         view_.setSceneLaying(next);
                     },
                     true, false, laying.writeContext});
    items.push_back({"Lay out scenes\u2026", "", [this] { openLayOut(); }});
    items.push_back(ui::MenuItem::divider());
    items.push_back({"Delete", "", [this, scene] {
                         auto args = json::Value::object({{"scene", scene.str()}});
                         (void)view_.runLauncher("scene.remove", std::move(args));
                     }});
    ui::openMenu(*this, "launcher.scene.menu", std::move(items), anchor);
}

}  // namespace supple::views
