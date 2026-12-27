// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The ids that a window holds on to while the project goes to another branch,
// or takes one over: the same objects may have other ids there, and other
// objects these. A window that shows an object is told (HeldIds) and goes on
// with it. What asks once, later, notes the ids when it begins (noteIds): a
// dialog, a prompt, a clipboard, a file the user picks.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "supple/engine/app.h"
#include "supple/views/selection.h"

namespace supple::gui {

class NotedIds {
  public:
    explicit NotedIds(const engine::EngineApp& app) : app_(app) {}

    // Whether an id may mean something else than at the last call: then every one that was noted
    // is to be asked for with now(). Not in another project, where none means anything.
    bool moved();
    // What is noted from here on is of the head.
    void restart() {
        project_ = ~std::uint64_t{0};
        (void)moved();
    }
    // What the object is called now. None for one that isn't here while something else has its id.
    // One that is gone keeps its id: an undo brings it back.
    std::optional<model::Id> now(model::Id noted) const;
    // The same in place: an id that nothing has for one that isn't here.
    void follow(model::Id& noted) const { noted = now(noted).value_or(model::Id{noted.kind, ~0u}); }
    // Without those that aren't here.
    void follow(std::optional<model::Id>& noted) const {
        if (noted) noted = now(*noted);
    }
    void follow(std::set<model::Id>& noted) const;
    void follow(std::vector<model::Id>& noted) const;

  private:
    const engine::EngineApp& app_;
    std::uint64_t project_ = ~std::uint64_t{0}, version_ = 0;
    std::shared_ptr<const model::Session> kept_;  // that version, which the history has to keep
    model::VersionStore::Correspondence ids_;
};

// Tells the windows, all at once and before the next of them shows the head. It asks once for all
// of them, so one that is closed costs nothing. UiCommands::heldIds() is the app's.
class HeldIds {
  public:
    using Follow = std::function<void(const NotedIds& ids)>;
    explicit HeldIds(const engine::EngineApp& app) : ids_(app) { ids_.restart(); }
    // Calls `follow` when ids have moved, for as long as the caller keeps what it is given. What
    // is held is to be renamed first: a field that loses the focus then writes to its object.
    [[nodiscard]] std::shared_ptr<void> add(Follow follow);
    // Before anything that is held is used: each pass and each event. True when ids had moved.
    bool check();

  private:
    NotedIds ids_;
    std::vector<std::weak_ptr<Follow>> followers_;
};

// What an id of now is called by the time it is asked for. None for an object that isn't here while
// something else has its id, and none in another project.
views::Selection::Renamed noteIds(const engine::EngineApp& app);

// Those of `noted` that are here, as they are called by then.
std::vector<model::Id> here(const views::Selection::Renamed& now,
                            const std::vector<model::Id>& noted);

}  // namespace supple::gui
