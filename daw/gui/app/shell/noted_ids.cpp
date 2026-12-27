// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/noted_ids.h"

#include <algorithm>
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

std::shared_ptr<void> HeldIds::add(Follow follow) {
    auto held = std::make_shared<Follow>(std::move(follow));
    followers_.push_back(held);
    return held;
}

bool HeldIds::check() {
    if (!ids_.moved()) return false;
    std::erase_if(followers_, [](const auto& follower) { return follower.expired(); });
    // One may close another, or write what was typed in it.
    const auto followers = followers_;
    for (const auto& follower : followers)
        if (const auto follow = follower.lock()) (*follow)(ids_);
    return true;
}

namespace {

// The history keeps the version while somebody may ask.
struct Note {
    const engine::EngineApp& app;
    const std::uint64_t project = app.projectGeneration(), version = app.head().version;
    const std::shared_ptr<const model::Session> kept = app.versions().pin(version);
    std::uint64_t asked = version;  // the head that `ids` is for
    model::VersionStore::Correspondence ids = {};

    std::optional<model::Id> now(model::Id id) {
        if (app.projectGeneration() != project) return std::nullopt;
        const model::Session& head = app.head();
        if (head.version == version) return id;
        if (std::exchange(asked, head.version) != head.version)
            ids = app.versions().correspondence(version);
        return ids.now(head, id);
    }
};

}  // namespace

views::Selection::Renamed noteIds(const engine::EngineApp& app) {
    return [note = std::make_shared<Note>(app)](model::Id id) { return note->now(id); };
}

std::vector<model::Id> here(const views::Selection::Renamed& now,
                            const std::vector<model::Id>& noted) {
    std::vector<model::Id> out;
    for (const model::Id id : noted)
        if (const auto to = now(id)) out.push_back(*to);
    return out;
}

}  // namespace supple::gui
