// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <memory>

#include "supple/rack/schedule.h"

namespace supple::engine::detail {

// The module types every engine knows: the host modules (the rack runtime's
// and the plugin module) and the stock ones.
std::shared_ptr<const rack::Catalog> builtinModuleCatalog();

}  // namespace supple::engine::detail
