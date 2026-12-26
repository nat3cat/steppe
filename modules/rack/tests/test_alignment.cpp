// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Parallel paths through modules with latency (docs/specs/rack.md#latency):
// what align() works out, and that a schedule plays it to the bit, whatever
// the host's block and through an edit.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "supple/rack/alignment.h"
#include "supple/rack/schedule.h"

using namespace supple::rack;

namespace {

using Frames = std::vector<std::int64_t>;

struct SongClock final : Clock {
    supple::script::Transport transport(std::int64_t position, std::int64_t late) override {
        supple::script::Transport t;
        t.playing = true;
        t.beats = static_cast<double>(position - late);  // a beat is a frame
        return t;
    }
};

// A wave of the song's position, whose voices come and go on the grid.
double wave(std::int64_t at, int voice) {
    return std::sin(0.37 * static_cast<double>(at) + voice) + 0.01 * voice;
}
int voicesAt(std::int64_t at) { return 1 + static_cast<int>(((at >> 5) + 64) % 3); }

struct Wave final : HostModule {
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& out = ctx.instance->outputMember(0);
        const int voices = voicesAt(ctx.position);
        out.setChannels(voices);
        for (int c = 0; c < voices; ++c)
            for (int f = 0; f < ctx.frames; ++f) out[c][f] = wave(ctx.position + f, c);
    }
};

// Gives its input back `latency` frames later, as a plug-in with latency does.
struct Late final : HostModule {
    explicit Late(int frames) : latency(frames) {}
    void process(const HostContext& ctx) SUPPLE_RT override {
        const auto& in = ctx.instance->inputMember(0);
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(1);
        for (int f = 0; f < ctx.frames; ++f) {
            const auto at = static_cast<std::size_t>(written % latency);
            out[0][f] = past[at];
            past[at] = in[0][f];
            ++written;
        }
    }
    int latency;
    std::int64_t written = 0;
    std::vector<double> past = std::vector<double>(static_cast<std::size_t>(latency));
};

// Its first input plus what its second brings, times its knob.
struct Mix final : HostModule {
    void process(const HostContext& ctx) SUPPLE_RT override {
        const auto &a = ctx.instance->inputMember(0), &b = ctx.instance->inputMember(1);
        const auto& gain = ctx.instance->paramMember(0);
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(1);
        for (int f = 0; f < ctx.frames; ++f) out[0][f] = a[0][f] + gain.at(f, 0) * b[0][f];
    }
};

// Everything that reaches it, frame by frame, as long as there is room.
struct Ear final : HostModule {
    struct Frame {
        int voices = 0;
        std::array<double, kChannels> heard{};
        double knob = 0, beat = 0;
        bool operator==(const Frame&) const = default;
    };
    Ear() { frames.reserve(8192); }
    void process(const HostContext& ctx) SUPPLE_RT override {
        const auto& in = ctx.instance->inputMember(0);
        for (int f = 0; f < ctx.frames && frames.size() < frames.capacity(); ++f) {
            Frame frame;
            frame.voices = in.channels();
            for (int c = 0; c < in.channels(); ++c)
                frame.heard[static_cast<std::size_t>(c)] = in[c][f];
            frame.knob = ctx.instance->paramMember(0).at(f, 0);
            frame.beat = ctx.transport.beats + f;
            frames.push_back(frame);
        }
    }
    std::vector<Frame> frames;
};

std::shared_ptr<const ModuleType> type(int inputs, int outputs) {
    sd::InfoModel info;
    info.id = "test.rack.alignment";
    info.name = "Alignment";
    sd::ParamModel gain;
    gain.key = "gain";
    gain.name = "Gain";
    gain.min = -8;
    gain.max = 8;
    gain.def = 1;
    std::vector<sd::PortModel> ports;
    for (int k = 0; k < inputs + outputs; ++k) {
        sd::PortModel port;
        port.output = k >= inputs;
        port.key = port.output ? "out" : "in_" + std::to_string(k + 1);
        ports.push_back(port);
    }
    return ModuleType::host(info, {gain}, ports);
}

struct Rig {
    std::vector<std::unique_ptr<Instance>> modules;
    std::vector<std::int64_t> latencies;
    Patch patch;
    std::unique_ptr<Schedule> schedule;

    int add(std::unique_ptr<HostModule> host, int inputs, int outputs, std::int64_t latency = 0) {
        modules.push_back(Instance::make(type(inputs, outputs), std::move(host), {}));
        latencies.push_back(latency);
        const auto id = static_cast<std::uint32_t>(modules.size());
        patch.modules.push_back({id, modules.back().get(), false, {}});
        return static_cast<int>(id) - 1;
    }
    int wave() { return add(std::make_unique<Wave>(), 0, 1); }
    int late(int frames) { return add(std::make_unique<Late>(frames), 1, 1, frames); }
    int mix() { return add(std::make_unique<Mix>(), 2, 1); }
    int ear() { return add(std::make_unique<Ear>(), 1, 0); }
    void cable(int from, int to, int input = 0) {
        patch.cables.push_back({from, 0, to, false, input, 1.0});
    }
    void knob(int from, int to, double amount) {
        patch.cables.push_back({from, 0, to, true, 0, amount});
    }
    Alignment alignment() const {
        std::vector<Link> links;
        for (const auto& c : patch.cables) links.push_back({c.from, c.to});
        return align(links, latencies, std::vector<bool>(latencies.size()));
    }
    std::unique_ptr<Schedule> scheduled(bool aligned = true) const {
        std::string error;
        auto built = Schedule::build(patch, &error);
        REQUIRE_MESSAGE(built, error);
        if (aligned) built->align(alignment());
        return built;
    }
    void play(int frames, int block, std::int64_t position = 0) {
        for (int at = 0; at < frames; at += block)
            schedule->process(position + at, std::min(block, frames - at), clock);
    }
    std::vector<Ear::Frame>& heard(int ear) {
        return static_cast<Ear*>(modules[static_cast<std::size_t>(ear)]->host())->frames;
    }
    SongClock clock;
};

}  // namespace

TEST_CASE("alignment: a cable waits for the latest that reaches its module") {
    // 0 -> 1 (64) -> 3, 0 -> 2 (10) -> 3, 0 -> 3, and 3 -> 4.
    const auto a = align({{0, 1}, {1, 3}, {0, 2}, {2, 3}, {0, 3}, {3, 4}}, {0, 64, 10, 5, 0},
                         std::vector<bool>(5));
    CHECK(a.input == Frames{0, 0, 0, 64, 69});
    CHECK(a.output == Frames{0, 64, 10, 69, 69});
    CHECK(a.delay == Frames{0, 0, 0, 54, 64, 0});
}

TEST_CASE("alignment: what enters a loop waits, never what goes round in it") {
    // The loop 2 -> 3 (32) -> 4 -> 2; 0 (100) reaches 4, and 1 reaches 2 and 4.
    const auto a = align({{2, 3}, {3, 4}, {4, 2}, {0, 4}, {1, 2}, {1, 4}, {4, 5}, {1, 5}},
                         {100, 0, 0, 32, 0, 0}, std::vector<bool>(6));
    // 4 hears the loop 32 frames after 2 does, so 2 starts at 68 and both 1's
    // signal in the loop and 0's meet at 4.
    CHECK(a.input == Frames{0, 0, 68, 68, 100, 100});
    CHECK(a.delay == Frames{0, 0, 0, 0, 68, 100, 0, 100});
}

TEST_CASE("alignment: a prompt module takes its cables as they come") {
    const auto a = align({{0, 1}, {1, 2}, {0, 2}}, {64, 0, 0}, {false, true, false});
    CHECK(a.input == Frames{0, 0, 64});
    CHECK(a.delay == Frames{0, 64, 0});
}

TEST_CASE("rack: a waiting cable is its source, later, whatever the host's block" *
          doctest::description("rt")) {
    for (const int latency : {1, 5, 31, 32, 33, 64, 300}) {
        CAPTURE(latency);
        std::vector<Ear::Frame> first;
        for (const int block : {512, 1, 7, 32, 48, 333}) {
            CAPTURE(block);
            Rig rig;
            const int source = rig.wave(), late = rig.late(latency), mix = rig.mix();
            const int ear = rig.ear(), alone = rig.ear();
            rig.cable(source, late);
            rig.cable(late, mix);
            rig.cable(late, ear);
            rig.cable(source, mix, 1);
            rig.cable(source, ear);
            rig.knob(source, ear, 0.25);
            rig.cable(source, alone);
            rig.schedule = rig.scheduled();
            // The two ways to `ear` are one signal and its copy.
            const std::int64_t start = 7;
            rig.play(1500, block, start);
            const auto& heard = rig.heard(ear);
            REQUIRE(heard.size() == 1500);
            bool exact = true, voices = true, knob = true, beat = true;
            for (std::size_t i = 0; i < heard.size(); ++i) {
                const auto at = start + static_cast<std::int64_t>(i) - latency;
                const bool began = at >= start;
                for (int c = 0; c < heard[i].voices; ++c) {
                    // The late module's one voice, in every channel, and the wave's own.
                    const double late1 = began ? wave(at, 0) : 0.0;
                    const double dry = began && c < voicesAt(at) ? wave(at, c) : 0.0;
                    exact &= heard[i].heard[static_cast<std::size_t>(c)] == late1 + dry;
                }
                voices &= !began || heard[i].voices >= voicesAt(at);
                knob &= heard[i].knob == 1.0 + 0.25 * (began ? wave(at, 0) : 0.0);
                beat &= heard[i].beat == static_cast<double>(at);
            }
            CHECK(exact);
            CHECK(voices);
            CHECK(knob);
            CHECK(beat);
            CHECK(rig.schedule->late(ear) == latency);
            CHECK(rig.schedule->late(alone) == 0);
            CHECK(rig.heard(alone).back().beat == static_cast<double>(start + 1499));
            if (first.empty())
                first = heard;
            else
                CHECK(heard == first);
        }
    }
}

TEST_CASE("rack: a loop plays on as it does without latency, all of it later" *
          doctest::description("rt")) {
    constexpr int kLatency = 45;
    // The wave into a loop of two mixers directly, or by a way that takes 45 frames
    // as well as directly: then it meets itself, and the loop hears it twice as loud.
    const auto render = [&](bool latent, bool aligned, int block) {
        Rig rig;
        const int source = rig.wave();
        const int late = latent ? rig.late(kLatency) : rig.mix();
        const int a = rig.mix(), b = rig.mix(), ear = rig.ear();
        rig.modules[static_cast<std::size_t>(a)]->setParam(0, 0.7);
        rig.modules[static_cast<std::size_t>(b)]->setParam(0, 0.5);
        rig.cable(source, late);
        rig.cable(late, a);
        rig.cable(source, a);
        rig.cable(a, b);
        rig.cable(b, a, 1);  // the last frame's
        rig.cable(a, b, 1);
        rig.cable(b, ear);
        rig.schedule = rig.scheduled(aligned);
        rig.play(4000, block);
        std::vector<double> out;
        for (const auto& frame : rig.heard(ear)) out.push_back(frame.heard.front());
        return out;
    };
    const auto plain = render(false, true, 64);
    CHECK(plain == render(false, false, 64));  // nothing to align
    const auto latent = render(true, true, 64);
    CHECK(latent == render(true, true, 27));
    CHECK(std::all_of(latent.begin(), latent.begin() + kLatency, [](double x) { return x == 0; }));
    CHECK(std::equal(latent.begin() + kLatency, latent.end(), plain.begin()));
}

TEST_CASE("rack: a restart empties the waiting cables, the next schedule keeps them" *
          doctest::description("rt")) {
    Rig rig;
    const int source = rig.wave(), late = rig.late(100), mix = rig.mix(), ear = rig.ear();
    rig.modules[static_cast<std::size_t>(mix)]->setParam(0, -1.0);
    rig.cable(source, late);
    rig.cable(late, mix);
    rig.cable(source, mix, 1);
    rig.cable(mix, ear);
    rig.schedule = rig.scheduled();
    rig.play(1000, 64);
    const auto silent = [&](std::size_t from, std::size_t to) {
        const auto& heard = rig.heard(ear);
        return std::all_of(heard.begin() + static_cast<std::ptrdiff_t>(from),
                           heard.begin() + static_cast<std::ptrdiff_t>(to),
                           [](const auto& frame) { return frame.heard.front() == 0.0; });
    };
    CHECK(silent(0, 1000));

    // An edit: the same patch with one more module.
    rig.ear();
    auto next = rig.scheduled();
    next->carry(*rig.schedule);
    rig.schedule = std::move(next);
    rig.play(1000, 64, 1000);
    CHECK(silent(1000, 2000));

    // Without what the last one held, the dry way comes 100 frames short.
    rig.schedule = rig.scheduled();
    rig.play(1000, 64, 2000);
    CHECK_FALSE(silent(2000, 2100));
    CHECK(silent(2100, 3000));

    rig.schedule->restart();
    rig.play(1000, 64, 3000);
    CHECK_FALSE(silent(3000, 3100));  // the late module was not restarted
    CHECK(silent(3100, 4000));
}

TEST_CASE("rack: a loop goes on through an edit as if there had been none" *
          doctest::description("rt")) {
    // `edits`: that many before the next block, so a schedule between two of them never runs.
    const auto play = [](int edit, int block, int edits = 1) {
        Rig rig;
        // What it has heard so far, slowly forgotten.
        const int source = rig.wave(), sum = rig.mix(), ear = rig.ear();
        rig.modules[static_cast<std::size_t>(sum)]->setParam(0, 0.99);
        rig.cable(source, sum);
        rig.cable(sum, sum, 1);
        rig.cable(sum, ear);
        rig.schedule = rig.scheduled();
        rig.play(edit, block);
        for (int k = 0; k < edits; ++k) {
            rig.ear();
            auto next = rig.scheduled();
            next->carry(*rig.schedule);
            rig.schedule = std::move(next);
        }
        rig.play(2000 - edit, block, edit);
        return rig.heard(ear);
    };
    const auto expected = play(0, 64);  // before the first frame
    CHECK((play(1000, 64) == expected));
    CHECK((play(1000, 37) == expected));
    CHECK((play(1024, 512) == expected));
    CHECK((play(1000, 64, 2) == expected));
    CHECK((play(1000, 64, 3) == expected));
}
