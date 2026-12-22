// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The plugin the framework's own tests run against. Each test program runs
// every test once for each plugin in test/product/Catalog.cpp; a test asks
// here what the current one has.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "Check.h"
#include "core/Definition.h"
#include "product/Catalog.h"

namespace supple::test {

inline DefinitionPtr& plugin() { return product::current(); }
// Where the module's factories list it.
inline uint32_t pluginIndex() {
    const auto& all = product::plugins();
    return static_cast<uint32_t>(std::find(all.begin(), all.end(), plugin()) - all.begin());
}
inline const PluginInfo& info() { return plugin()->info(); }
inline const ParamTable& params() { return plugin()->params(); }
inline const PropertyList& properties() { return plugin()->properties(); }
inline const std::vector<FactoryPreset>& presets() { return plugin()->presets(); }

// A table of its own with the same parameters.
inline ParamTable copyOfParams() {
    std::vector<ParamDef> defs;
    for (size_t i = 0; i < params().count(); ++i) defs.push_back(params().at(i));
    return ParamTable(std::move(defs));
}

inline int runForEachPlugin(int argc, char** argv) {
    int failed = 0;
    for (const DefinitionPtr& definition : product::plugins()) {
        plugin() = definition;
        std::printf("%s\n", info().name.c_str());
        failed |= run(argc, argv);
    }
    return failed;
}

}  // namespace supple::test
