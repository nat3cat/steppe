// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <cmath>
#include <set>
#include <string>
#include "audioeffectx.h"
// Access control only; all standard headers are included before the macro.
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#endif
#define private public
#include "EveryConsole/EveryConsole.h"
#undef private
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#include "adapter.h"

namespace supple::everyconsole::test {
std::unique_ptr<Reference> everyConsole(float type) {
    auto adapter = std::make_unique<Adapter<EveryConsole>>();
    adapter->effect.setParameter(kParamA, type);
    return adapter;
}
}  // namespace supple::everyconsole::test
