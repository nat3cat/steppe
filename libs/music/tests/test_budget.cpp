// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Execution profiles: Interactive keeps the original limits; Background and
// Extended accept more, and never change the samples of what they accept.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <string>

#include "../src/budget.h"

using namespace supple;

namespace {
struct Rig {
    time::TimeMap tempo;  // 120 BPM: one beat is half a second
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Result<music::Program> compile(std::string_view source, music::Profile profile) {
        auto c = context;
        c.profile = profile;
        return music::compile(source, c);
    }
};

constexpr auto kNote = "play(sine(pitch)*decay(.2),0,'A4',1)\n";

TEST_CASE("music profiles: interactive keeps every original limit and is the default") {
    const auto& b = music::budgetFor(music::Profile::Interactive);
    CHECK(b.instructions == 2000000);
    CHECK(b.heapBytes == 8u * 1024 * 1024);
    CHECK(b.renderWork == music::kWorkLimit);
    CHECK(b.renderWork == 800000000);
    CHECK(b.bufferWork == music::kBufferWork);
    CHECK(b.bufferBytes == music::kBufferBytes);
    CHECK(b.renderBytes == 0);
    CHECK(b.scratchBytes == 0);
    CHECK(b.compileBytes() == 0);
    for (const double rate : {8000., 48000., 192000., 384000.})
        CHECK(b.maxFrames(rate) == 12000000);
    time::TimeMap tempo;
    const music::Context c{tempo, {}, 48000, 0, 4, 1, {}};
    CHECK(c.profile == music::Profile::Interactive);
    for (const auto p :
         {music::Profile::Interactive, music::Profile::Background, music::Profile::Extended})
        CHECK(music::profileNamed(music::profileName(p)) == p);
    CHECK_FALSE(music::profileNamed("fast"));
}

TEST_CASE("music profiles: extended measures the item in time and bounds its memory") {
    const auto& x = music::kExtendedBudget;
    CHECK(x.maxFrames(48000) == 14400000);   // 300 s
    CHECK(x.maxFrames(44100) == 13230000);   // 300 s
    CHECK(x.maxFrames(192000) == 57600000);  // 300 s
    CHECK(x.maxFrames(384000) == 57600000);  // 150 s: the frame cap binds
    CHECK(x.maxFrames(192000) >= 250 * 192000);
    CHECK(music::kBackgroundBudget.maxFrames(192000) == music::kMaxFrames);
    // The worst whole-score render stays inside the cap: stereo output and a
    // stereo send bus as floats, the longest echo ring at 384 kHz and the
    // bounded parallel scratch.
    const auto output = static_cast<std::size_t>(x.frames) * 2 * sizeof(float) * 2;
    const auto echo = std::size_t{8} * 384000 * sizeof(std::array<double, 2>);
    CHECK(output + echo + x.scratchBytes <= x.renderBytes);
    CHECK(x.compileBytes() <= music::kProfilePoolBytes);
    CHECK(x.renderBytes <= music::kProfilePoolBytes);
    // Larger profiles only ever raise a limit.
    for (const auto* b : {&music::kBackgroundBudget, &music::kExtendedBudget}) {
        const auto& i = music::kInteractiveBudget;
        CHECK(b->instructions > i.instructions);
        CHECK(b->heapBytes > i.heapBytes);
        CHECK(b->renderWork > i.renderWork);
        CHECK(b->bufferWork > i.bufferWork);
        CHECK(b->bufferBytes > i.bufferBytes);
        CHECK(b->maxFrames(48000) >= i.maxFrames(48000));
    }
}

TEST_CASE("music profiles: background allows more Lua instructions, heap and buffer memory") {
    Rig r;
    using P = music::Profile;
    // About three million instructions.
    const std::string loop = std::string("local x=0 for i=1,1000000 do x=x+i end\n") + kNote;
    const auto stopped = requireError(r.compile(loop, P::Interactive));
    CHECK(stopped.code == "music.limit");
    CHECK(stopped.message.find("instruction limit") != std::string::npos);
    CHECK(requireValue(r.compile(loop, P::Background)).score().events.size() == 1);

    // About 20 MiB of Lua tables in well under two million instructions.
    const std::string tables =
        std::string(
            "local t={} for i=1,40000 do t[i]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,"
            "16,17,18,19,20,21,22,23,24,25,26,27,28,29,30} end\n") +
        kNote;
    const auto full = requireError(r.compile(tables, P::Interactive));
    CHECK(full.code == "music.memory");
    CHECK(full.message == "music code exceeded its 8 MiB Lua memory budget");
    CHECK(requireValue(r.compile(tables, P::Background)).score().events.size() == 1);

    // Two live buffers of 80 MB each.
    const std::string buffers =
        std::string("local a=buffer.zeros(10000000) local b=buffer.zeros(10000000)\n") + kNote;
    const auto many = requireError(r.compile(buffers, P::Interactive));
    CHECK(many.code == "music.limit");
    CHECK(many.message.find("128 MiB") != std::string::npos);
    const auto kept = requireValue(r.compile(buffers, P::Background));
    CHECK(kept.score().bufferStats.peakBytes > music::kBufferBytes);
    CHECK(music::detail::reservedBytes() == 0);
}

TEST_CASE("music profiles: extended renders 250 s at 192 kHz and beyond 12000000 frames") {
    Rig r;
    using P = music::Profile;
    r.context.length = 500;  // 250 s
    r.context.sampleRate = 192000;
    const auto longer = requireError(r.compile(kNote, P::Interactive));
    CHECK(longer.code == "music.length");
    CHECK(longer.message == "a performance needs 1..12000000 audio frames");
    CHECK(longer.hint == "split long performances into shorter items");
    const auto background = requireError(r.compile(kNote, P::Background));
    CHECK(background.code == "music.length");
    CHECK(background.hint.find("profile extended") != std::string::npos);
    const auto big = requireValue(r.compile(kNote, P::Extended));
    CHECK(big.score().frames == 48000000);
    CHECK(music::profileOf(big) == P::Extended);
    CHECK(music::renderMemory(big) <= music::kExtendedBudget.renderBytes);
    // One 250-second note needs more than 256 MiB in a worker. Fall back
    // to the serial renderer and reserve only the output itself.
    const auto sustained = requireValue(
        r.compile("play(sine(pitch),0,60,500)\nplay(sine(pitch),0,64,1)", P::Extended));
    CHECK(music::renderMemory(sustained) == 48000000u * 2 * sizeof(float));
    r.context.length = 602;  // 301 s
    const auto over = requireError(r.compile(kNote, P::Extended));
    CHECK(over.code == "music.length");
    CHECK(over.message.find("300 s") != std::string::npos);

    // Render past the Interactive frame cap at 48 kHz (260 s). The note
    // sounds exactly as it does in a short Interactive item.
    r.context.sampleRate = 48000;
    r.context.length = 520;
    const auto program = requireValue(r.compile(kNote, P::Extended));
    REQUIRE(program.score().frames == 12480000);
    const auto audio = requireValue(music::render(program));
    CHECK(audio.frames() == 12480000);
    CHECK(music::detail::reservedBytes() == 0);
    r.context.length = 4;
    const auto shortAudio =
        requireValue(music::render(requireValue(r.compile(kNote, P::Interactive))));
    for (std::size_t c = 0; c < 2; ++c) {
        CHECK(std::equal(shortAudio.channels[c].begin(), shortAudio.channels[c].end(),
                         audio.channels[c].begin()));
        CHECK(std::all_of(audio.channels[c].begin() + 96000, audio.channels[c].end(),
                          [](float v) { return v == 0; }));
    }
}

// Large enough to use the parallel renderer where the machine allows, with a
// separate send bus.
constexpr auto kHeavy = R"(
local f = pitch * (1 + .004*drift(.5))
local v = instrument("Heavy", lowpass(saw(f) + saw(f*1.004) + .2*noise(), 900 + 1800*velocity)
    * adsr(.05,.3,.6,.4) * .08)
for i = 0, 47 do
    play(v, i*.6, 40 + (i*7)%30, 3, rand(.4,1), rand(-.8,.8))
end
echo(seconds(.3),.4,.3) room(1.5,.25)
)";

TEST_CASE("music profiles: every profile renders the same samples") {
    Rig r;
    r.context.length = 36;
    using P = music::Profile;
    const auto interactive = requireValue(r.compile(kHeavy, P::Interactive));
    REQUIRE(interactive.score().work > 100000000);
    const auto reference = requireValue(music::render(interactive));
    for (const auto p : {P::Background, P::Extended}) {
        const auto program = requireValue(r.compile(kHeavy, p));
        CHECK(program.score().work == interactive.score().work);
        CHECK(music::renderMemory(program) <= music::renderMemory(interactive));
        for (int repeat = 0; repeat < 2; ++repeat)
            CHECK(requireValue(music::render(program)).channels == reference.channels);
    }
    CHECK(music::detail::reservedBytes() == 0);
}

TEST_CASE("music profiles: background work shares one memory pool and reports music.busy") {
    Rig r;
    using P = music::Profile;
    {
        // Another job holds all but a little of the pool.
        auto held = requireValue(
            music::detail::Reservation::take(music::kProfilePoolBytes - 1024, "another job"));
        CHECK(music::detail::reservedBytes() == music::kProfilePoolBytes - 1024);
        const auto busy = requireError(r.compile(kNote, P::Background));
        CHECK(busy.code == "music.busy");
        CHECK(busy.path == "/profile");
        // Interactive work never waits on the pool.
        CHECK(requireValue(r.compile(kNote, P::Interactive)).score().events.size() == 1);
    }
    CHECK(music::detail::reservedBytes() == 0);
    const auto program = requireValue(r.compile(kNote, P::Background));
    {
        auto held = requireValue(
            music::detail::Reservation::take(music::kProfilePoolBytes - 1024, "another job"));
        CHECK(requireError(music::render(program)).code == "music.busy");
    }
    CHECK(requireValue(music::render(program)).frames() == 96000);
    CHECK(requireError(music::detail::Reservation::take(music::kProfilePoolBytes + 1, "it")).code ==
          "music.limit");
    CHECK(music::detail::reservedBytes() == 0);
}
}  // namespace
