// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The plugins the framework's own tests run against: an effect and an
// instrument that between them have every kind of parameter, property, bus
// and note input the framework serves. Each test program runs once for each
// (tests/Fixture.h). A note effect that plays every note an octave up covers
// what a plugin sends; only the tests of that use it.
#pragma once

#include <cstdint>
#include <vector>

#include "core/Definition.h"

namespace product {

// The effect's.
enum EffectParam : uint32_t {
    kInput = 0,
    kOutput = 1,
    kMix = 2,
    kBypass = 3,
    kCut = 4,
    kCutOn = 5,
    kSlope = 6,
    kThreshold = 7,
    kRelease = 8,
    kLookahead = 9,
    kReduction = 10,
    kTilt = 11,
    kPasses = 12,
    kOldGain = 13,
};
enum EffectProperty : uint32_t { kLabel = 1, kNotes = 2, kSample = 3 };

// The instrument's.
enum InstrumentParam : uint32_t { kLevel = 100, kAttack = 101, kDecay = 102, kMode = 103, kGlide = 104 };

// The effect, then the instrument.
const std::vector<supple::DefinitionPtr>& plugins();
// Listed by the module after them.
const supple::DefinitionPtr& noteEffect();
// The one the tests are running against.
supple::DefinitionPtr& current();

}  // namespace product
