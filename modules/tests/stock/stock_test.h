// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What every stock module's test starts from: doctest, a module in a harness,
// test inputs, measurements, and the library's modules by name.
#pragma once

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "measure_sound.h"
#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;
