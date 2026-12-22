// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Drumlin's engine, compiled here from its script, and what every part of the
// tool uses. The parts are one program: fit.cpp includes them in order.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <dr_wav.h>
#include <pocketfft_hdronly.h>

#include "supple/script_native.h"

namespace supple::script::drumlin_fit {
#include "../script/drumlin.cpp"
}

namespace {

namespace S = supple::script;
namespace D = S::detail;
namespace E = S::drumlin_fit;

constexpr double kRate = 48000.0;  // the recordings' rate: renders are made at it
constexpr double kPi = 3.14159265358979323846;
constexpr double kSilent = -119.0;  // an amount below this is none

}  // namespace
