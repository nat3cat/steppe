// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Random scripts, compiled three ways (machine code, MIR's interpreter and
// C++), must compute the same samples bit for bit. The suite runs fixed
// seeds. To search for new disagreements, configure other ones and run
// script-fuzz.tests again:
//
//   cmake -B build/dev -DSUPPLE_SCRIPT_FUZZ_FIRST=1000 -DSUPPLE_SCRIPT_FUZZ_COUNT=500
//
// A seed that fails prints its script. Fix the compiler, then add what it
// found to test_compiler.cpp in its smallest form.
#include <doctest/doctest.h>

#include <cmath>

#include "fuzz.h"

using namespace supple;
using scripttest::Audio;

namespace {

Audio input() {
    Audio audio(2, 8);
    for (size_t c = 0; c < 2; ++c)
        for (size_t i = 0; i < 8; ++i)
            audio.data[c][i] = (static_cast<double>(i) - 2.5) * (c ? 0.75 : 1.0);
    return audio;
}

// Bit for bit, except which NaN a NaN is: C++ does not fix its sign or
// payload, and optimizers swap the operands of a commutative operation.
bool same(const Audio& a, const Audio& b) {
    for (size_t c = 0; c < a.data.size(); ++c)
        for (size_t i = 0; i < a.data[c].size(); ++i) {
            const double x = a.data[c][i], y = b.data[c][i];
            if (std::isnan(x) && std::isnan(y)) continue;
            if (std::memcmp(&x, &y, sizeof(x)) != 0) return false;
        }
    return true;
}

}  // namespace

TEST_CASE("random scripts compute the same in machine code, the interpreter and C++") {
    for (const auto& script : scripttest::fuzzed()) {
        CAPTURE(script.seed);
        INFO(script.source);
        const Audio native = script.native(input());
        for (bool interpret : {false, true}) {
            CAPTURE(interpret);
            const auto compiled = scriptc::compile(script.source, {.interpret = interpret});
            INFO(scriptc::toText(compiled.diagnostics));
            REQUIRE(compiled.program);
            scripttest::JitRunner run(compiled.program);
            CHECK(same(scripttest::played(run, input()), native));
        }
    }
}
