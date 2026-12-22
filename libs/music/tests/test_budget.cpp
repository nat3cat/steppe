// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The budgets of a direct call and of a background job, and the memory pool
// jobs share. A budget accepts or refuses a score; it never changes a sample.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <string>

#include "../src/budget.h"
#include "../src/observer.h"
#include "../src/plan.h"

using namespace supple;

namespace {
struct Rig {
    time::TimeMap tempo;  // 120 BPM: one beat is half a second
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Result<music::Program> call(std::string_view source) { return compile(source, false); }
    Result<music::Program> job(std::string_view source) { return compile(source, true); }

  private:
    Result<music::Program> compile(std::string_view source, bool job) {
        auto c = context;
        c.job = job;
        return music::compile(source, c);
    }
};

constexpr auto kNote = "play(sine(pitch)*decay(.2),0,'A4',1)\n";
constexpr double kLongBeats = 520;  // 260 s: past the 12,000,000 frames of a call at 48 kHz

TEST_CASE("music budget: a job allows more of everything, and items up to 300 seconds") {
    const auto& call = music::kCallBudget;
    const auto& job = music::kJobBudget;
    CHECK(job.instructions > call.instructions);
    CHECK(job.heapBytes > call.heapBytes);
    CHECK(job.renderWork > call.renderWork);
    CHECK(job.bufferWork > call.bufferWork);
    CHECK(job.bufferBytes > call.bufferBytes);
    for (const double rate : {8000., 48000., 192000., 384000.})
        CHECK(call.maxFrames(rate) == 12000000);
    CHECK(job.maxFrames(8000) == 12000000);  // never less than a call
    CHECK(job.maxFrames(44100) == 13230000);
    CHECK(job.maxFrames(48000) == 14400000);
    CHECK(job.maxFrames(192000) == 57600000);
    CHECK(job.maxFrames(384000) == 57600000);  // 150 s: the frame cap binds
    // The longest render stays inside its cap: output and send bus as
    // floats, the longest echo at 384 kHz and the note scratch.
    const auto output = static_cast<std::size_t>(job.frames) * 2 * sizeof(float) * 2;
    const auto echo = std::size_t{8} * 384000 * sizeof(std::array<double, 2>);
    CHECK(output + echo + 256 * music::kMiB <= music::kRenderBytes);
    CHECK(music::kRenderBytes <= music::kJobPoolBytes);
    CHECK(job.heapBytes + job.bufferBytes <= music::kJobPoolBytes);
}

TEST_CASE("music budget: a call names the job it needs for more Lua, memory or buffers") {
    Rig r;
    const auto needsJob = [&](const std::string& start, const char* code, const char* says) {
        CAPTURE(says);
        const auto refused = requireError(r.call(start + kNote));
        CHECK(refused.code == code);
        CHECK(refused.message.find(says) != std::string::npos);
        CHECK(refused.hint.starts_with("set job to true"));
        const auto accepted = requireValue(r.job(start + kNote));
        CHECK(accepted.score().events.size() == 1);
        CHECK(accepted.score().needsJob);
        CHECK(music::detail::reservedBytes() == 0);
    };
    // About three million instructions.
    needsJob("local x=0 for i=1,1000000 do x=x+i end\n", "music.limit", "instruction limit");
    // About 20 MiB of Lua tables in well under two million instructions.
    needsJob(
        "local t={} for i=1,40000 do t[i]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,"
        "16,17,18,19,20,21,22,23,24,25,26,27,28,29,30} end\n",
        "music.memory", "music code exceeded its 8 MiB Lua memory budget");
    // Two live buffers of 80 MB each.
    needsJob("local a=buffer.zeros(10000000) local b=buffer.zeros(10000000)\n", "music.limit",
             "128 MiB");
    needsJob("local a=buffer.ones(9000000) for i=1,80 do a:sum() end\n", "music.limit",
             "buffer work limit");
    CHECK_FALSE(requireValue(r.job(kNote)).score().needsJob);
}

TEST_CASE("music budget: a job collects garbage before it takes a share of the pool") {
    Rig r;
    // 150,000 live numbers, and far more than 8 MiB of tables that nothing keeps.
    const std::string source = std::string("local t={} for i=1,150000 do t[i]=i+.5 end ") +
                               "for i=1,60000 do local x={i,i+1,i+2} end\n" + kNote;
    REQUIRE(r.call(source));
    const auto held =
        requireValue(music::detail::Reservation::take(music::kJobPoolBytes, "another job"));
    CHECK_FALSE(requireValue(r.job(source)).score().needsJob);
}

TEST_CASE("music budget: a job's calls can nest past the memory of a call") {
    Rig r;
    // Lua cannot collect while it moves its stack: refusing once would end the score.
    const std::string source =
        std::string(
            "local function f(n) if n==0 then return 0 end return 1+f(n-1) end f(150000)\n") +
        kNote;
    CHECK(requireError(r.call(source)).code == "music.memory");
    CHECK(requireValue(r.job(source)).score().needsJob);
    CHECK(music::detail::reservedBytes() == 0);
}

TEST_CASE("music budget: a job that would only collect takes its share of the pool") {
    Rig r;
    const auto source = [](int tables, int loops) {
        return "local t={} for i=1,65536 do t[i]={} end local s={} for i=1," +
               std::to_string(tables) + " do s[i]={} end for i=1," + std::to_string(loops) +
               " do local x={i,i+1,i+2} end\n" + kNote;
    };
    // The most a call can keep: from there, each new table costs it a collection.
    int fits = 0, over = 65536;
    while (over - fits > 1) {
        const int middle = (fits + over) / 2;
        (r.call(source(middle, 0)) ? fits : over) = middle;
    }
    CHECK_FALSE(requireValue(r.job(source(fits - 2000, 2000))).score().needsJob);
    CHECK(requireValue(r.job(source(fits - 5, 20000))).score().needsJob);
}

TEST_CASE("music budget: only a job renders an item past 12000000 frames") {
    Rig r;
    r.context.length = 500;  // 250 s
    r.context.sampleRate = 192000;
    const auto longer = requireError(r.call(kNote));
    CHECK(longer.code == "music.length");
    CHECK(longer.message == "a performance needs 1..12000000 audio frames");
    CHECK(longer.hint == "set job to true, or split long performances into shorter items");
    const auto big = requireValue(r.job(kNote));
    CHECK(big.score().frames == 48000000);
    CHECK(big.score().needsJob);
    CHECK(music::renderMemory(big) <= music::kRenderBytes);
    // One 250-second note needs more than 256 MiB in a worker. Fall back
    // to the serial renderer and reserve only the output itself.
    const auto sustained =
        requireValue(r.job("play(sine(pitch),0,60,500)\nplay(sine(pitch),0,64,1)"));
    CHECK(music::renderMemory(sustained) == 48000000u * 2 * sizeof(float));
    r.context.length = 602;  // 301 s
    const auto over = requireError(r.job(kNote));
    CHECK(over.code == "music.length");
    CHECK(over.message.find("57600000") != std::string::npos);
    CHECK(over.hint == "split long performances into shorter items");
    // A check describes a score nothing can render.
    r.context.inspectOnly = true;
    const auto inspected = requireValue(r.call(kNote));
    CHECK_FALSE(inspected.score().needsJob);
    CHECK(music::renderRefusal(inspected, true)->message == over.message);
    r.context.inspectOnly = false;

    // The note sounds exactly as it does in a short item.
    r.context.sampleRate = 48000;
    r.context.length = kLongBeats;
    const auto audio = requireValue(music::render(requireValue(r.job(kNote))));
    CHECK(audio.frames() == 12480000);
    CHECK(music::detail::reservedBytes() == 0);
    r.context.length = 4;
    const auto shortAudio = requireValue(music::render(requireValue(r.call(kNote))));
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

TEST_CASE("music budget: a job renders the same samples as a call, outside the pool") {
    Rig r;
    r.context.length = 36;
    const auto direct = requireValue(r.call(kHeavy));
    REQUIRE(direct.score().work > 100000000);
    const auto reference = requireValue(music::render(direct));
    auto held =
        requireValue(music::detail::Reservation::take(music::kJobPoolBytes - 1024, "another job"));
    const auto program = requireValue(r.job(kHeavy));
    CHECK_FALSE(program.score().needsJob);
    CHECK(program.score().work == direct.score().work);
    for (int repeat = 0; repeat < 2; ++repeat)
        CHECK(requireValue(music::render(program)).channels == reference.channels);
    CHECK(music::detail::reservedBytes() == music::kJobPoolBytes - 1024);
}

TEST_CASE("music budget: jobs past the call budget share one memory pool and report music.busy") {
    Rig r;
    using music::detail::Reservation;
    r.context.length = kLongBeats;
    const auto program = requireValue(r.job(kNote));
    CHECK(music::detail::reservedBytes() == 0);  // evaluated within the call budget
    {
        // Another job holds all but a little of the pool.
        auto held = requireValue(Reservation::take(music::kJobPoolBytes - 1024, "another job"));
        const auto busy = requireError(music::render(program));
        CHECK(busy.code == "music.busy");
        CHECK(busy.hint.find("cancel one") != std::string::npos);
        for (const char* start :
             {"local t={} for i=1,40000 do t[i]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,"
              "16,17,18,19,20,21,22,23,24,25,26,27,28,29,30} end\n",
              "local a=buffer.zeros(10000000) local b=buffer.zeros(10000000)\n"})
            CHECK(requireError(r.job(std::string(start) + kNote)).code == "music.busy");
        CHECK(music::detail::reservedBytes() == music::kJobPoolBytes - 1024);
    }
    CHECK(requireValue(music::render(program)).frames() == 12480000);
    CHECK(requireError(Reservation::take(music::kJobPoolBytes + 1, "it")).code == "music.limit");
    CHECK(music::detail::reservedBytes() == 0);
}

TEST_CASE("music budget: a render can keep its share for publication, counted once") {
    Rig r;
    using music::detail::reservedBytes;
    REQUIRE(reservedBytes() == 0);
    r.context.length = kLongBeats;
    const auto program = requireValue(r.job(kNote));
    const auto memory = music::renderMemory(program);
    constexpr std::size_t kOutput = 12480000 * 2 * sizeof(float);
    REQUIRE(memory >= kOutput);

    music::PoolHold hold;
    // Keeping less than the render needs keeps the render's own share.
    CHECK(music::render(program, {}, 0, hold));
    CHECK(hold.bytes() == memory);
    CHECK(reservedBytes() == memory);
    // Keeping more takes one share of the larger size, never both, and a
    // second render into the hold first returns the old share.
    CHECK(music::render(program, {}, 4 * memory, hold));
    CHECK(hold.bytes() == 4 * memory);
    CHECK(reservedBytes() == 4 * memory);
    // Copies, as a posted job result makes, share the hold.
    auto copy = hold;
    CHECK(reservedBytes() == 4 * memory);
    // Narrowing returns the rest for every copy, and never grows the share.
    hold.keep(kOutput);
    CHECK(copy.bytes() == kOutput);
    CHECK(reservedBytes() == kOutput);
    copy.keep(2 * kOutput);
    CHECK(hold.bytes() == kOutput);
    // The kept bytes count against other work until the last copy goes.
    CHECK(requireError(
              music::detail::Reservation::take(music::kJobPoolBytes - kOutput + 1, "another job"))
              .code == "music.busy");
    hold = {};
    CHECK(reservedBytes() == kOutput);
    copy = {};
    CHECK(reservedBytes() == 0);

    // A refused render leaves the hold empty and the pool as it was.
    {
        auto other = requireValue(
            music::detail::Reservation::take(music::kJobPoolBytes - 1024, "another job"));
        const auto busy = requireError(music::render(program, {}, 4 * memory, hold));
        CHECK(busy.code == "music.busy");
        CHECK(busy.message.find("rendering and publishing") != std::string::npos);
        CHECK(hold.bytes() == 0);
    }
    CHECK(requireError(music::render(program, {}, music::kJobPoolBytes + 1, hold)).code ==
          "music.limit");
    CHECK(hold.bytes() == 0);

    // Within the call budget nothing is reserved, whatever the caller would keep.
    r.context.length = 4;
    CHECK(music::render(requireValue(r.job(kNote)), {}, 4 * memory, hold));
    CHECK(hold.bytes() == 0);
    CHECK(reservedBytes() == 0);
}

// A 1,000,000-value buffer played by the note. The two others, past the call
// budget together, are garbage by the end of the score.
constexpr auto kPlayed = R"(
local ir = buffer.zeros(1000000)
do local a, b = buffer.zeros(9000000), buffer.zeros(9000000) end
play(ir:play(t) + sine(pitch)*decay(.2), 0, 'A4', 1)
play(ir:play(t*.5), 1, 'A4', 1)
)";
constexpr std::size_t kPlayedBytes = 1000000 * sizeof(double);

TEST_CASE("music budget: played buffers stay reserved for as long as a plan can play them") {
    Rig r;
    using music::detail::reservedBytes;
    REQUIRE(reservedBytes() == 0);
    std::optional<music::Program> program = requireValue(r.job(kPlayed));
    // The evaluation's share shrinks to exactly the one played buffer: the
    // garbage is returned, and a buffer played by two notes counts once.
    CHECK(program->score().buffers.size() == 1);
    CHECK(reservedBytes() == kPlayedBytes);
    CHECK(music::detail::liveBufferBytes() == static_cast<std::int64_t>(kPlayedBytes));
    CHECK(requireValue(music::render(*program)).frames() == 96000);
    CHECK(reservedBytes() == kPlayedBytes);
    // The held bytes count against other work in the pool.
    {
        const auto busy = requireError(music::detail::Reservation::take(
            music::kJobPoolBytes - kPlayedBytes + 1, "another job"));
        CHECK(busy.code == "music.busy");
        auto fits = requireValue(
            music::detail::Reservation::take(music::kJobPoolBytes - kPlayedBytes, "another job"));
        CHECK(reservedBytes() == music::kJobPoolBytes);
    }
    CHECK(reservedBytes() == kPlayedBytes);

    // Copies of the program, of its plan and of the buffer list share the
    // one reservation, which returns only with the last of them.
    std::optional<music::Program> copy = *program;
    std::optional<music::detail::Plan> plan = music::detail::Inspector::plan(*program);
    auto buffers = plan->buffers;
    REQUIRE(buffers.size() == 1);
    CHECK(buffers[0]->bytes == kPlayedBytes);
    CHECK(reservedBytes() == kPlayedBytes);
    program.reset();
    CHECK(reservedBytes() == kPlayedBytes);
    copy.reset();
    CHECK(reservedBytes() == kPlayedBytes);
    plan.reset();
    CHECK(reservedBytes() == kPlayedBytes);
    CHECK(music::detail::liveBufferBytes() == static_cast<std::int64_t>(kPlayedBytes));
    buffers.clear();
    CHECK(reservedBytes() == 0);
    CHECK(music::detail::liveBufferBytes() == 0);

    // A plan made for one note, as renderEvent and renderKey make, holds it
    // too while it renders.
    program = requireValue(r.job(kPlayed));
    CHECK(reservedBytes() == kPlayedBytes);
    CHECK(requireValue(music::renderEvent(*program, 1)).frames() > 0);
    CHECK(reservedBytes() == kPlayedBytes);
    program.reset();
    CHECK(reservedBytes() == 0);

    // Within the call budget played buffers stay outside the pool.
    program = requireValue(r.job("play(buffer.zeros(1000000):play(t),0,'A4',1)"));
    CHECK(program->score().buffers.size() == 1);
    CHECK(reservedBytes() == 0);
    program.reset();
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("music budget: an evaluation that fails or is cancelled keeps no buffer bytes") {
    Rig r;
    using music::detail::reservedBytes;
    // Refused after the buffer was played.
    r.context.length = 1000;  // 500 s
    const auto longer = requireError(r.job(kPlayed));
    CHECK(longer.code == "music.length");
    CHECK(reservedBytes() == 0);
    CHECK(music::detail::liveBufferBytes() == 0);
    r.context.length = 4;

    // Cancelled after the buffer was played, while more buffer work runs.
    const std::string later =
        std::string(kPlayed) + "local x = buffer.zeros(10) for i = 1, 100 do x = x + 1 end\n";
    int calls = 0, total = 0;
    const std::function<bool()> count = [&] {
        ++total;
        return false;
    };
    {
        auto c = r.context;
        c.job = true;
        const auto finished = requireValue(music::compile(later, c, count));
        CHECK(reservedBytes() == kPlayedBytes);
    }
    CHECK(reservedBytes() == 0);
    REQUIRE(total > 20);
    for (const int at : {total / 2, total - 1}) {
        calls = 0;
        const std::function<bool()> stop = [&] { return ++calls > at; };
        auto c = r.context;
        c.job = true;
        const auto e = requireError(music::compile(later, c, stop));
        CHECK(e.code == "job.cancelled");
        CHECK(reservedBytes() == 0);
        CHECK(music::detail::liveBufferBytes() == 0);
    }

    // Refused by a full pool.
    {
        auto held = requireValue(
            music::detail::Reservation::take(music::kJobPoolBytes - 1024, "another job"));
        CHECK(requireError(r.job(kPlayed)).code == "music.busy");
    }
    CHECK(reservedBytes() == 0);
}

TEST_CASE("music budget: a reservation splits without touching the pool") {
    using music::detail::Reservation;
    using music::detail::reservedBytes;
    auto whole = requireValue(Reservation::take(1000, "it"));
    auto part = whole.split(300);
    CHECK(part.bytes() == 300);
    CHECK(whole.bytes() == 700);
    CHECK(reservedBytes() == 1000);
    auto rest = whole.split(5000);  // at most what is held
    CHECK(rest.bytes() == 700);
    CHECK(whole.bytes() == 0);
    CHECK(Reservation().split(10).bytes() == 0);
    CHECK(reservedBytes() == 1000);
    part = Reservation();
    CHECK(reservedBytes() == 700);
    rest = Reservation();
    CHECK(reservedBytes() == 0);
}
}  // namespace
