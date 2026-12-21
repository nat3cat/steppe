// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A dense patch can reach the minimum and maximum knob settings within a
// single rack block, on different voices. Check small split blocks as well
// as full ones at both ends of the supported sample-rate range.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <ostream>  // doctest prints string_view and shared_ptr through it (MSVC STL)
#include <string_view>

#include "module_harness.h"
#include "supple/rack/stock.h"
#include "supple/script_compiler.hpp"
#include "supple/script_program.hpp"

namespace {
namespace sd = supple::script::detail;
using supple::rack::test::ModuleHarness;
constexpr int kWidth = ModuleHarness::kChannels;

void patch(ModuleHarness& h, const sd::ModuleCode& code, int setting) {
    h.startAt(-31);
    ModuleHarness::Transport t;
    t.playing = true;
    t.tempo = 193.25;
    t.beats = -0.01;
    h.transport(t);
    for (const auto& p : code.params()) {
        h.set(p.key, setting == 0 ? p.min : setting == 1 ? p.max : p.def);
        if (setting == 2 && p.kind != sd::ParamModel::Kind::Toggle)
            h.modulate(
                p.key, kWidth,
                [](int c, std::int64_t frame) { return 1.25 * std::sin((frame + 23 * c) * 0.073); },
                p.unit == sd::ParamModel::Unit::Hertz ? 7.0 : p.max - p.min);
    }
    using Signal = sd::PortModel::Signal;
    for (const auto& p : code.ports())
        if (!p.output)
            h.input(p.key, kWidth, [&p](int c, std::int64_t frame) {
                const auto sample = frame + c * 13;
                if (p.key == "run") return 1.0;
                if (p.key == "reset") return sample % 719 == 0 ? 1.0 : 0.0;
                if (p.signal == Signal::Gate) return sample % (7 + c) < 3 ? 1.0 : 0.0;
                const double ramp = static_cast<double>(sample % 97) / 97;
                if (p.signal == Signal::Phase || p.signal == Signal::Unipolar) return ramp;
                if (p.signal == Signal::Pitch) return 9 * ramp - 5;
                return 2.7 * std::sin(0.275 * sample + p.index);
            });
}

void check(const ModuleHarness& h, const sd::ModuleCode& code) {
    CHECK(h.status().budgetExceeded.load() == 0);
    CHECK(h.status().outOfRange.load() == 0);
    for (const auto& p : code.ports()) {
        if (!p.output) continue;
        CAPTURE(p.key);
        REQUIRE(h.channels(p.key) >= 1);
        REQUIRE(h.channels(p.key) <= kWidth);
        for (int c = 0; c < kWidth; ++c) {
            CAPTURE(c);
            const auto& data = h.output(p.key, c);
            CHECK(std::all_of(data.begin(), data.end(), [](double v) { return std::isfinite(v); }));
        }
    }
}
}  // namespace

TEST_CASE("stock modules take full-width patches at extreme rates and settings") {
    const char* env = std::getenv("SUPPLE_TESTS_FULL");
    const bool full = env && std::string_view(env) == "1";
    for (const auto* m : supple::rack::stockModules()) {
        CAPTURE(m->name);
        std::shared_ptr<const sd::ModuleCode> jit;
        if (full) {
            const auto result = supple::scriptc::compile(m->source, {});
            REQUIRE_MESSAGE(result.program, supple::scriptc::toText(result.diagnostics));
            jit = supple::scriptc::moduleCode(result.program);
            REQUIRE(jit);
        }
        for (double rate : {8000.0, 384000.0}) {
            CAPTURE(rate);
            for (int setting = 0; setting < 3; ++setting) {
                CAPTURE(setting);
                const int frames = full ? 4160 : 512;
                ModuleHarness native(*m->code, rate);
                patch(native, *m->code, setting);
                native.runSplit(frames, {1, 7, 32, 11, 128, 3});
                check(native, *m->code);
                if (jit) {
                    ModuleHarness compiled(*jit, rate);
                    patch(compiled, *jit, setting);
                    compiled.run(frames);
                    check(compiled, *jit);
                    for (const auto& p : jit->ports()) {
                        if (!p.output) continue;
                        CAPTURE(p.key);
                        CHECK(native.channels(p.key) == compiled.channels(p.key));
                        for (int c = 0; c < kWidth; ++c) {
                            CAPTURE(c);
                            const auto& a = native.output(p.key, c);
                            const auto& b = compiled.output(p.key, c);
                            CHECK(std::equal(a.begin(), a.end(), b.begin(), b.end()));
                        }
                    }
                }
            }
        }
    }
}
