// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A stock plug-in's engine, its parameters set by name.
#pragma once

#include <string_view>

#include "Check.h"
#include "core/Catalog.h"
#include "core/Engine.h"
#include "dsp/Math.h"

namespace supple::test {

struct StockEngine : Engine {
    StockEngine() : Engine(product::makeCatalog()->list().front()) {}

    // From another thread's point of view, as an editor sets it: heard from
    // the next block.
    void set(std::string_view name, double plain) {
        const auto& table = definition()->params();
        for (size_t i = 0; i < table.count(); ++i)
            if (name == table.at(i).name) return store().set(i, toHost(table.at(i), plain));
        CHECK_MSG(false, "no parameter %.*s", static_cast<int>(name.size()), name.data());
    }
};

// The one event of a block, at its start.
struct OneEvent {
    EngineEvent event;
    bool given = false;
    bool next(EngineEvent& e) {
        if (given) return false;
        given = true;
        e = event;
        return true;
    }
};

}  // namespace supple::test
