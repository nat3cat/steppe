// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The ids that a window holds on to while the project goes to another branch,
// or takes one over: the same objects may have other ids there, and other
// objects these.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "supple/engine/app.h"

namespace supple::gui {

class NotedIds {
  public:
    explicit NotedIds(const engine::EngineApp& app) : app_(app) {}

    // Whether an id may mean something else than at the last call: then every one that was noted
    // is to be asked for with now(). Not in another project, where none means anything.
    bool moved();
    // What is noted from here on is of the head.
    void restart() {
        kept_.reset();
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

}  // namespace supple::gui
