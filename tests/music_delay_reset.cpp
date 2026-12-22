// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// A voice's own delay buffer (libs/music/src/delay_pool_source.h) through Script
// Player's compiler: its text compiles, and a host reset -- the prepared
// image copied back, as suite::Generation::reset() does on the audio thread
// -- leaves the pool's ScratchBuffer memory as it is yet plays exactly as a
// freshly prepared instance, because the restored lane ages hide every stale
// sample.
#include <doctest/doctest.h>
#include <cstdint>
#include <string>
#include <vector>

#include "../libs/music/src/delay_pool_source.h"
#include "runner.h"

namespace m = supple::music::detail;
namespace D = supple::script::detail;
using supple::scripttest::Audio;
using supple::scripttest::JitRunner;

namespace {

// An effect around the generated pool: two slots, first and last stage,
// feedback and feed-forward, taps up to each stage's whole length.
std::string probe(const std::string& pool, int slots, int stages) {
    const std::string last = std::to_string(slots - 1), top = std::to_string(stages - 1);
    return "#include <supple/script.h>\n\nstruct PoolProbe : Effect {\n"
           "    static constexpr Info info = {.name = \"Pool probe\", .id = "
           "\"com.example.pool-probe\"};\n" +
           pool +
           "    void prepare() { delays.prepare(sampleRate()); }\n"
           "    void process(Block& io) {\n"
           "        for (int i = 0; i < io.frames; ++i) {\n"
           "            const double x = io[0][i];\n"
           "            const double a = delays.read(0, 0, 37.5);\n"
           "            delays.push(0, 0, x + 0.5 * a);\n"
           "            const double b = delays.read(" +
           last + ", " + top + ", 1e9);\n            delays.push(" + last + ", " + top +
           ", x);\n"
           "            io[0][i] = a + b;\n"
           "            if (io.channels > 1) io[1][i] = a - b;\n"
           "        }\n"
           "    }\n"
           "};\n";
}

Audio noise(int frames, std::uint32_t seed) {
    Audio a(2, frames);
    for (int i = 0; i < frames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const double x = static_cast<double>(seed >> 8) / 8388608.0 - 1.0;
        a.data[0][static_cast<size_t>(i)] = a.data[1][static_cast<size_t>(i)] = x;
    }
    return a;
}

}  // namespace

TEST_CASE("music delay reset: long delays keep their memory through a reset and play as new") {
    const std::vector<double> layout{2.0, 2.0, 2.0, 2.0};
    const int slots = 3;
    const auto pool = m::delayPoolSource(layout, slots);
    REQUIRE(pool.ok());
    CHECK(pool->text.find("Array<ScratchBuffer<double>, 3> memory;") != std::string::npos);
    const double rate = 8000.0;  // 2 s rings of 16,001 samples: quick to fill
    const int ring = m::delayRing(2.0, rate);
    const std::string source = probe(pool->text, slots, static_cast<int>(layout.size()));
    for (bool interpret : {false, true}) {
        CAPTURE(interpret);
        auto compiled = supple::scriptc::compile(source, {.interpret = interpret});
        std::string diagnostics;
        for (const auto& d : compiled.diagnostics) diagnostics += d.code + ": " + d.message + "\n";
        INFO(diagnostics);
        REQUIRE(static_cast<bool>(compiled.program));
        const auto& code = compiled.program;
        JitRunner run(code, rate), image(code, rate), fresh(code, rate);
        run.prepare();
        fresh.prepare();
        const auto prepared = D::bufferAllocations();
        {
            D::PristineCopy kept;
            code->copyAudioState(image.self(), run.self());
        }
        // The image holds sizes only: no copy of the pool's memory.
        CHECK(D::bufferAllocations() == prepared);

        // Fill every ring past its length, then reset.
        Audio before = noise(ring + 3000, 7);
        run.process(before, 113);
        code->copyAudioState(run.self(), image.self());
        CHECK(D::bufferAllocations() == prepared);

        // After the reset, bit for bit what a freshly prepared pool plays,
        // across the whole ring and past it.
        Audio after = noise(ring + 500, 99), expected = after;
        run.process(after, 64);
        fresh.process(expected, 257);
        CHECK(after == expected);
    }
}
