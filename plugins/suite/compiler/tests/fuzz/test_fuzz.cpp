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
// found to test_compiler.cpp in its smallest form. A seed whose script the
// subset refuses, which chance writes now and then, has nothing to compare.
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
    std::size_t refused = 0;
    for (const auto& script : scripttest::fuzzed()) {
        CAPTURE(script.seed);
        INFO(script.source);
        const auto machine = scriptc::compile(script.source);
        INFO(scriptc::toText(machine.diagnostics));
        if (!machine.program) {
            ++refused;
            for (const auto& m : machine.diagnostics) CHECK(m.code != "script.internal");
            MESSAGE("seed ", script.seed, " is refused: ", scriptc::toText(machine.diagnostics));
            continue;
        }
        const Audio native = script.native(input());
        for (bool interpret : {false, true}) {
            CAPTURE(interpret);
            const auto compiled =
                interpret ? scriptc::compile(script.source, {.interpret = true}) : machine;
            REQUIRE(compiled.program);
            scripttest::JitRunner run(compiled.program);
            CHECK(same(scripttest::played(run, input()), native));
        }
    }
    CHECK(refused * 20 <= scripttest::fuzzed().size());
}
