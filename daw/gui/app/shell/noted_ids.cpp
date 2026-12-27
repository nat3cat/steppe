// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/noted_ids.h"

#include <utility>

namespace supple::gui {

bool NotedIds::moved() {
    const std::uint64_t project = app_.projectGeneration(), version = app_.head().version;
    if (project == project_ && version == version_) return false;
    const auto& versions = app_.versions();
    const bool same = std::exchange(project_, project) == project;
    const std::uint64_t before = std::exchange(version_, version);
    const auto was = std::exchange(kept_, versions.pin(version));
    if (!same || !was) return false;
    if (versions.sameIds(before)) return false;
    ids_ = versions.correspondence(before);
    return true;
}

std::optional<model::Id> NotedIds::now(model::Id noted) const {
    return ids_.now(app_.head(), noted);
}

void NotedIds::follow(std::set<model::Id>& noted) const {
    std::set<model::Id> out;
    for (const model::Id id : noted)
        if (const auto here = now(id)) out.insert(*here);
    noted = std::move(out);
}

void NotedIds::follow(std::vector<model::Id>& noted) const {
    std::vector<model::Id> out;
    for (const model::Id id : noted)
        if (const auto here = now(id)) out.push_back(*here);
    noted = std::move(out);
}

}  // namespace supple::gui
