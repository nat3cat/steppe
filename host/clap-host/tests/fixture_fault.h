// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>

namespace supple::test {

// Both fixtures need a real memory fault in their own image. Keep the address
// opaque to the optimizer so the write is emitted even in a release build.
[[gnu::noinline]] static void badWrite() {
    volatile std::uintptr_t address = 8;
    *reinterpret_cast<volatile int*>(address) = 1;
}

}  // namespace supple::test
