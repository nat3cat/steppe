// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What most compiler tests ask: does a script compile, and if not, with which
// error first.
#pragma once

#include <doctest/doctest.h>

#include <string>

#include "supple/script_compiler.hpp"

namespace supple::scripttest {

inline scriptc::Result compileOk(const std::string& source, const scriptc::Options& options = {}) {
    auto r = scriptc::compile(source, options);
    INFO(scriptc::toText(r.diagnostics));
    REQUIRE(r.program);
    return r;
}

// The first error's code, or "" when the script compiles. Every error says
// how to fix it.
inline std::string firstError(const std::string& source) {
    auto r = scriptc::compile(source);
    std::string first;
    for (const auto& m : r.diagnostics) {
        CHECK_MESSAGE(!m.hint.empty(), m.code << ": " << m.message);
        if (m.error && first.empty()) first = m.code;
    }
    return first;
}

// The smallest script that does something.
inline constexpr const char* kGain = R"(#include <supple/script.h>

struct Gain : Effect {
    static constexpr Info info = {.name = "Gain", .id = "com.example.gain"};
    Param gain = decibels("Gain", -24, 24, 0);
    double g = 1.0;

    void update() { g = dbToGain(gain); }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= g;
    }
};
)";

}  // namespace supple::scripttest
