// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/clip_clipboard.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <utility>

#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::gui {

Status removeClips(UiCommands& commands, const std::vector<model::Id>& clips) {
    if (clips.empty()) return {};
    return commands.tryTransact(
        clips.size() == 1 ? "Delete clip" : "Delete clips", [&]() -> Status {
            for (model::Id id : clips)
                SUPPLE_TRY(
                    commands.tryRun("clip.remove", json::Value::object({{"clip", id.str()}})));
            return {};
        });
}

Result<std::vector<model::Id>> duplicateClips(UiCommands& commands,
                                              const std::vector<model::Id>& clips) {
    const model::Session& s = commands.app().head();
    const std::vector<model::Id> scenes = views::scenesInOrder(s);
    std::set<std::pair<model::Id, model::Id>> taken;
    for (const auto& e : s.clips) taken.insert({e.value->track, e.value->scene});
    std::vector<json::Value> copies;
    for (const model::Id id : clips) {
        const model::Clip* clip = s.clips.find(id);
        if (!clip) continue;
        const auto free =
            std::find_if(std::ranges::find(scenes, clip->scene), scenes.end(),
                         [&](model::Id scene) { return !taken.contains({clip->track, scene}); });
        if (free == scenes.end())
            return Error("clip.occupied", "no empty cell after this clip", "/scene",
                         "add a scene, or drag the clip with Ctrl");
        taken.insert({clip->track, *free});
        copies.push_back(json::Value::object(
            {{"clip", id.str()}, {"track", clip->track.str()}, {"scene", free->str()}}));
    }
    std::vector<model::Id> made;
    SUPPLE_TRY(commands.tryTransact(
        copies.size() == 1 ? "Duplicate clip" : "Duplicate clips", [&]() -> Status {
            for (json::Value& args : copies) {
                auto one = commands.tryRun("clip.duplicate", std::move(args));
                if (!one) return std::move(one).error();
                if (const auto clip = views::idIn(*one, "id")) made.push_back(*clip);
            }
            return {};
        }));
    return made;
}

void ClipClipboard::fill(std::vector<model::Id> ids, bool cutting, const engine::EngineApp& app) {
    clips = std::move(ids);
    now = noteIds(app);
    cut = cutting;
    generation = app.projectGeneration();
}

Result<std::vector<model::Id>> ClipClipboard::in(const engine::EngineApp& app) {
    if (app.projectGeneration() != generation) *this = {};
    std::vector<model::Id> here;
    for (const model::Id clip : clips) {
        const auto id = now(clip);
        if (!id)
            return Error("clip.paste", "a copied clip isn't in this branch", "",
                         "copy the clips again");
        here.push_back(*id);
    }
    return here;
}

Result<std::vector<model::Id>> pasteClips(UiCommands& commands, const std::vector<model::Id>& clips,
                                          const views::ArrangeView::Cell& cell,
                                          const std::vector<model::Id>& channels, bool move) {
    const model::Session s = commands.app().head();
    if (clips.empty())
        return Error("clip.paste", "no clips are copied", "", "select clips and copy them first");
    const std::vector<model::Id> scenes = views::scenesInOrder(s);
    auto indexIn = [](const std::vector<model::Id>& list,
                      model::Id id) -> std::optional<std::size_t> {
        const auto it = std::find(list.begin(), list.end(), id);
        if (it == list.end()) return std::nullopt;
        return static_cast<std::size_t>(it - list.begin());
    };
    struct Copy {
        model::Id clip;
        std::size_t row, column;
    };
    std::vector<Copy> copies;
    std::size_t top = SIZE_MAX, left = SIZE_MAX;
    for (model::Id id : clips) {
        const model::Clip* clip = s.clips.find(id);
        const auto row = clip ? indexIn(channels, clip->track) : std::nullopt;
        const auto column = clip ? indexIn(scenes, clip->scene) : std::nullopt;
        if (!row || !column)
            return Error("clip.paste", id.str() + " is gone", "", "copy the clips again");
        copies.push_back({id, *row, *column});
        top = std::min(top, *row);
        left = std::min(left, *column);
    }
    const auto row0 = indexIn(channels, cell.track);
    const auto column0 = indexIn(scenes, cell.scene);
    if (!row0 || !column0)
        return Error("clip.paste", "the cell is not a channel's cell of a scene", "",
                     "select an empty cell in the launcher");
    for (Copy& c : copies) {
        c.row = c.row - top + *row0;
        c.column = c.column - left + *column0;
        if (c.row >= channels.size())
            return Error("clip.paste", "the clips run past the last channel", "",
                         "select a cell on a higher row");
        if (c.column >= scenes.size())
            return Error("clip.paste", "the clips run past the last scene", "",
                         "select a cell further left, or add scenes");
    }
    // A move whose new cells overlap its old ones goes front first: the clip
    // furthest along the offset moves before the one landing in its cell.
    // The cells are the copied ones shifted by one offset, so that order
    // always exists.
    std::vector<std::size_t> order(copies.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    if (move) {
        const auto dr = static_cast<std::int64_t>(*row0) - static_cast<std::int64_t>(top);
        const auto dc = static_cast<std::int64_t>(*column0) - static_cast<std::int64_t>(left);
        auto along = [&](std::size_t i) {
            return dr * static_cast<std::int64_t>(copies[i].row) +
                   dc * static_cast<std::int64_t>(copies[i].column);
        };
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t a, std::size_t b) { return along(a) > along(b); });
    }
    std::vector<model::Id> made;
    const char* label = move ? (copies.size() == 1 ? "Move clip" : "Move clips")
                             : (copies.size() == 1 ? "Paste clip" : "Paste clips");
    SUPPLE_TRY(commands.tryTransact(label, [&]() -> Status {
        if (move)
            for (const Copy& c : copies) made.push_back(c.clip);
        for (std::size_t i : order) {
            const Copy& c = copies[i];
            auto args = json::Value::object({{"clip", c.clip.str()},
                                             {"track", channels[c.row].str()},
                                             {"scene", scenes[c.column].str()}});
            auto one = commands.tryRun(move ? "clip.move" : "clip.duplicate", std::move(args));
            if (!one) return std::move(one).error();
            if (move) continue;
            if (const auto clip = views::idIn(*one, "id")) made.push_back(*clip);
        }
        return {};
    }));
    return made;
}

}  // namespace supple::gui
