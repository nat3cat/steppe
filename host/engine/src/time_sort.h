// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Engine wrapper over the shared allocation-free stable time-order sort.
#pragma once

#include <span>
#include "supple/host/time_sort.h"

namespace supple::engine::detail {

using host::kTimeSortSmallRun;
using host::stableTimeSort;

template <class T>
void stableFrameSort(std::span<T> items, std::span<T> scratch) SUPPLE_RT {
    stableTimeSort(items, scratch, [](const T& event) noexcept SUPPLE_RT { return event.frame; });
}

}  // namespace supple::engine::detail
