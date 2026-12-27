// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/backend.h"

#include <cassert>

namespace supple::engine {

void BackendUser::use(Backend& backend) {
    leave();
    backend_ = &backend;
    backend.users_.push_back(this);
}

void BackendUser::leave() {
    if (!backend_) return;
    std::erase(backend_->users_, this);
    backend_ = nullptr;
}

Backend::~Backend() {
    assert(users_.empty());  // a backend's destructor begins with dismissUsers()
}

void Backend::dismissUsers() {
    while (!users_.empty()) {
        BackendUser& last = *users_.back();
        last.leave();
        last.gone_();
    }
}

}  // namespace supple::engine
