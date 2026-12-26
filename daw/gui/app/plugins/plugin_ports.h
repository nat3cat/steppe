// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// What the windows show of a plug-in's ports.
#include <map>
#include <string>

#include "supple/engine/app.h"

namespace supple::gui {

// From the running plug-in, or else from a probe, asked once for each plug-in an effect holds.
class PluginPortsCache {
  public:
    explicit PluginPortsCache(engine::EngineApp& app) : app_(app) {}
    const host::PluginPorts& of(model::Id fx);
    // Another project is open: the ids mean other effects.
    void clear() { probed_.clear(); }

  private:
    struct Probed {
        std::string plugin;
        host::PluginPorts ports;
    };
    engine::EngineApp& app_;
    std::map<model::Id, Probed> probed_;
};

}  // namespace supple::gui
