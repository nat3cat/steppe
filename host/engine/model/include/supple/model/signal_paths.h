// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "supple/model/session.h"

namespace supple::model {

// Reachability for one session snapshot. Direct includes sends and parent
// sends. Routing also follows MIDI to Notes modules. All adds modulation.
class SignalPaths {
  public:
    enum class Scope { Direct, Routing, All };
    explicit SignalPaths(const Session&, Scope = Scope::Routing,
                         std::optional<Id> ignoredRoute = {});
    bool reaches(Id from, Id to);
    // The loop that adding from -> to would close, in signal order.
    std::optional<std::vector<Id>> cycle(Id from, Id to);

  private:
    std::map<Id, std::vector<Id>> next_;
    std::optional<Id> start_;
    std::map<Id, Id> parent_;
};
}  // namespace supple::model
