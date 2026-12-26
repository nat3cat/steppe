// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/plugin_ports.h"

namespace supple::gui {

const host::PluginPorts& PluginPortsCache::of(model::Id fx) {
    const model::FxInstance* model = app_.head().fx.find(fx);
    if (const auto* live = model ? app_.instanceOf(fx) : nullptr) return live->ports();
    Probed& probed = probed_[fx];
    if (!model) {
        probed = {};
    } else if (probed.plugin != model->plugin.id) {
        const auto ports = app_.fx().ports(fx, *model);
        probed = {model->plugin.id, ports ? *ports : host::PluginPorts{}};
    }
    return probed.ports;
}

}  // namespace supple::gui
