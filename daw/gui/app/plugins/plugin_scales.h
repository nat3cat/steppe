// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation lanes for plugin parameters: a parameter's range, curve and units
// come from the effect's description (fx.describe). Cached per effect and
// parameter, and asked again when the effect holds another plug-in; a parameter
// the plugin does not describe is remembered as having no lane. An effect that
// can't describe any now, since it is frozen, disabled or not installed, is asked
// again after the next change. A rack module's knobs (ADR-0062) take theirs from
// the module type.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "shell/ui_commands.h"
#include "supple/model/freeze.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {

class PluginScales {
  public:
    explicit PluginScales(UiCommands& commands) : commands_(commands) {}
    std::optional<views::EnvScale> operator()(const model::Envelope& env);

  private:
    // Of which project, in which version of it and with which load overrides.
    using Moment = std::array<std::uint64_t, 3>;
    struct Described {
        model::PluginRef plugin;
        std::shared_ptr<const params::DescribedParam> param;
        std::optional<Moment> silent;  // when it had no description to give
    };
    Described ask(const model::EnvTarget& target, const model::PluginRef& plugin,
                  const Moment& now);
    // Whether a freeze or an override keeps the effect from being asked.
    bool silent(model::Id fx, const model::PluginRef& plugin, const Moment& now);

    UiCommands& commands_;
    std::optional<model::FrozenObjects> frozen_;  // at this moment, found once for all lanes
    Moment frozenAt_{};
    std::map<std::pair<model::Id, std::string>, Described> cache_;  // an effect's parameter
    // A module knob's, with the catalog generation it was made from.
    std::map<std::pair<model::Id, std::string>,
             std::pair<std::uint64_t, std::shared_ptr<const params::DescribedParam>>>
        moduleCache_;
};

}  // namespace supple::gui
