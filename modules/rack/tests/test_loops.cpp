// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A loop in a patch goes on through an edit (docs/specs/rack.md#running).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "supple/rack/components.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/schedule.h"

using namespace supple::rack;

namespace {

struct SongClock final : Clock {
    supple::script::Transport transport(std::int64_t) override { return {}; }
};

struct Wave final : HostModule {
    void process(const HostContext& ctx) SUPPLE_RT override {
        auto& out = ctx.instance->outputMember(0);
        out.setChannels(1);
        for (int f = 0; f < ctx.frames; ++f)
            out[0][f] = std::sin(0.37 * static_cast<double>(ctx.position + f));
    }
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

// What reaches it, as long as there is room.
struct Ear final : HostModule {
    Ear() { frames.reserve(8192); }
    void process(const HostContext& ctx) SUPPLE_RT override {
        const auto& in = ctx.instance->inputMember(0);
        for (int f = 0; f < ctx.frames && frames.size() < frames.capacity(); ++f)
            frames.push_back(in[0][f]);
    }
    std::vector<double> frames;
};

std::shared_ptr<const ModuleType> type(int inputs, int outputs) {
    sd::InfoModel info;
    info.id = "test.rack.loops";
    info.name = "Loops";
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
    Patch patch;
    std::unique_ptr<Schedule> schedule;

    int add(std::unique_ptr<HostModule> host, int inputs, int outputs) {
        modules.push_back(Instance::make(type(inputs, outputs), std::move(host), {}));
        const auto id = static_cast<std::uint32_t>(modules.size());
        patch.modules.push_back({id, modules.back().get(), false, {}});
        return static_cast<int>(id) - 1;
    }
    int wave() { return add(std::make_unique<Wave>(), 0, 1); }
    int mix() { return add(std::make_unique<Mix>(), 2, 1); }
    int ear() { return add(std::make_unique<Ear>(), 1, 0); }
    int align() {
        modules.push_back(Instance::make(host::alignType(), std::make_unique<host::Align>(), {}));
        const auto id = static_cast<std::uint32_t>(modules.size());
        patch.modules.push_back({id, modules.back().get(), false, {}});
        return static_cast<int>(id) - 1;
    }
    void cable(int from, int to, int input = 0, int output = 0) {
        patch.cables.push_back({from, output, to, false, input, 1.0});
    }
    std::unique_ptr<Schedule> scheduled() const {
        std::string error;
        auto built = Schedule::build(patch, &error);
        REQUIRE_MESSAGE(built, error);
        return built;
    }
    void play(int frames, int block, std::int64_t position = 0) {
        for (int at = 0; at < frames; at += block)
            schedule->process(position + at, std::min(block, frames - at), clock);
    }
    std::vector<double>& heard(int ear) {
        return static_cast<Ear*>(modules[static_cast<std::size_t>(ear)]->host())->frames;
    }
    SongClock clock;
};

}  // namespace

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

TEST_CASE("rack: an Align module put into a loop's cables adds no frame to them") {
    // The wave and what a second module makes of it meet in the sum, which leads back to that.
    const auto play = [](bool aligned) {
        Rig rig;
        const int source = rig.wave(), late = rig.mix(), sum = rig.mix(), ear = rig.ear();
        rig.modules[static_cast<std::size_t>(late)]->setParam(0, 0.5);
        rig.cable(source, late);
        rig.cable(sum, late, 1);
        rig.cable(sum, ear);
        if (aligned) {
            const int align = rig.align();
            rig.cable(late, align, 0);
            rig.cable(source, align, 1);
            rig.cable(align, sum, 0, 0);
            rig.cable(align, sum, 1, 1);
        } else {
            rig.cable(late, sum, 0);
            rig.cable(source, sum, 1);
        }
        rig.schedule = rig.scheduled();
        int back = 0;
        for (std::size_t k = 0; k < rig.patch.cables.size(); ++k) back += rig.schedule->feedback(k);
        CHECK(back == 1);
        rig.play(1000, 64);
        return rig.heard(ear);
    };
    CHECK((play(true) == play(false)));
}

TEST_CASE("rack: modules that pass on run behind what leads to them") {
    const auto places = [](const std::vector<std::vector<int>>& next, std::vector<bool> passes) {
        return runOrder(next, components(next), passes);
    };
    // 0 -> 1 -> 2 -> 0, and 3 in the cable from 1 to 2.
    CHECK(places({{1}, {3}, {0}, {2}}, {false, false, false, true}) ==
          std::vector<int>{0, 1, 3, 2});
    // Two of them in a row, the later one first.
    CHECK(places({{1}, {4}, {0}, {2}, {3}}, {false, false, false, true, true}) ==
          std::vector<int>{0, 1, 4, 3, 2});
    // In the cable that leads back, and one that hears both what is before and behind.
    CHECK(places({{1}, {2}, {3}, {0}}, {false, false, false, true}) ==
          std::vector<int>{0, 1, 2, 3});
    CHECK(places({{1}, {3}, {0, 3}, {2}}, {false, false, false, true}) ==
          std::vector<int>{0, 1, 3, 2});
    // It leads to one that is before all it hears, and to one behind.
    CHECK(places({{1}, {2}, {0, 3}, {0, 1, 2}}, {false, false, false, true}) ==
          std::vector<int>{0, 1, 2, 3});
    CHECK(places({{1}, {3}, {0}, {0, 2}}, {false, false, false, true}) ==
          std::vector<int>{0, 1, 3, 2});
    // In the cable that leads back, and between its ends.
    CHECK(places({{2}, {0}, {1}}, {false, true, false}) == std::vector<int>{0, 2, 1});
    CHECK(places({{2, 3}, {0}, {1}, {1}}, {false, true, false, false}) ==
          std::vector<int>{0, 3, 1, 2});
    // Before the first of the loop it leads into it.
    CHECK(places({{1}, {2}, {0}}, {true, false, false}) == std::vector<int>{0, 1, 2});
    // Only each other.
    CHECK(places({{1}, {0}}, {true, true}) == std::vector<int>{0, 1});
    // Outside a loop they stay where they are.
    CHECK(places({{1}, {}}, {true, false}) == std::vector<int>{0, 1});
}
