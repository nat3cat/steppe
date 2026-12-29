// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The version of the project that the render dialog shows and renders, and what is ticked in it
// (docs/specs/gui-dialogs.md#render-dialog). No widgets.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "render/render_settings.h"
#include "supple/engine/app.h"
#include "supple/json/value.h"
#include "supple/views/selection.h"

namespace supple::gui {

class RenderVersion {
  public:
    // `settings` are the project's, with the ids of the head.
    RenderVersion(const engine::EngineApp& app, RenderSettings& settings)
        : app_(app), settings_(settings) {}

    void open();   // the head, and nothing is ticked otherwise in another version
    void close();  // no version is held any more
    // "current", "branch:<name>" or "version:<n>"; one that isn't there changes nothing.
    void choose(const std::string& choice);
    const std::string& choice() const { return choice_; }
    // The branch that the chosen version was the last of, once the branch is gone.
    const std::string& wasBranch() const { return wasBranch_; }
    // Whatever is chosen, this version is rendered: the one that the last capture played on.
    void play(std::optional<std::uint64_t> version);

    // For as long as the model doesn't change. Another version than the head is held.
    const model::Session& session() const { return held_ ? *held_ : app_.head(); }
    // The head as such: what is ticked in it is the project's, and goes with it.
    bool isHead() const { return !held_; }

    // Goes on with a head or a branch that has moved: a few comparisons when none has.
    enum class Moved {
        No,
        Inside,  // it is another version, with the same objects to choose from
        Outline  // the page has other things to list
    };
    Moved follow();

    // What is ticked. Null is the usual: the main master, every track on it, every region, and
    // nothing in the matrix. In another version it is what is ticked in the head, by the names
    // the same objects have there, until something is changed: that is for the one version, and
    // not saved. The regions of the head aren't saved either.
    enum class Ticks { Masters, Stems, Regions, Matrix };
    json::Value ticked(Ticks of) const;
    void tick(Ticks of, json::Value value);
    // What the object of version `from` is called in the one shown; none if it isn't there.
    std::optional<model::Id> here(std::uint64_t from, model::Id id) const;
    // The objects of the head are called otherwise now.
    void rename(const views::Selection::Renamed& now);

  private:
    // What was ticked in a version that isn't the head.
    struct Own {
        std::shared_ptr<const model::Session> of;  // the ids are its
        std::map<Ticks, json::Value> ticks;
    };
    // What the page lists of a version.
    struct Outline {
        struct Entry {
            model::Id id;
            std::string name;
            bool operator==(const Entry&) const = default;
        };
        std::vector<Entry> masters, tracks, regions;
        std::shared_ptr<const time::TimeMap> tempo;
        double lastBeat = 0, sampleRate = 0;
        bool operator==(const Outline&) const = default;
    };
    static Outline outlineOf(const model::Session& s);

    void settle();
    json::Value ofHead(Ticks of) const;
    json::Value translated(const json::Value& ticks, std::uint64_t from) const;

    const engine::EngineApp& app_;
    RenderSettings& settings_;
    std::string choice_ = "current", wasBranch_;
    std::optional<std::uint64_t> played_;
    // The chosen version unless that is "current", and the shown one unless that is the head.
    std::shared_ptr<const model::Session> chosen_, held_;
    std::string key_;  // of held_ in own_
    std::map<std::string, Own> own_;
    json::Value regions_;  // the head's
    // As the last look found them.
    std::uint64_t head_ = 0;
    std::vector<std::string> branches_;
    std::string branch_;
    Outline outline_;
    // The names that were asked for last.
    struct Names {
        std::uint64_t from = 0, to = 0;
        model::VersionStore::Correspondence ids;
    };
    mutable std::optional<Names> names_;
};

}  // namespace supple::gui
