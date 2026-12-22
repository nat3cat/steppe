// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "core/Catalog.h"

namespace supple {

DefinitionPtr Catalog::find(std::string_view id) {
    for (DefinitionPtr& d : list())
        if (d->info().id == id) return d;
    return nullptr;
}

Catalog& catalog() {
    static const std::unique_ptr<Catalog> instance = product::makeCatalog();
    return *instance;
}

std::mutex& catalogMutex() {
    static std::mutex instance;
    return instance;
}

}  // namespace supple
