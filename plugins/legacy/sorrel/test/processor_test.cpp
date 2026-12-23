// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

#include "../../../common/tests/stock_engine.h"

using namespace supple;

namespace {

using Signal = std::vector<std::vector<double>>;
using Change = std::pair<int, int>;  // absolute frame, Listen choice

Signal render(double rate, int channels, int initial, const std::vector<Change>& changes = {},
              const std::vector<int>& blocks = {512}) {
    test::StockEngine engine;
    // Keep the gate closed so Off, Key and Delta are all positive, distinct
    // signals. Vary them independently to catch a frozen-sample crossfade.
    engine.set("Threshold", 0.0);
    engine.set("Range", -12.0);
    engine.set("Key", 1.0);
    engine.set("Lookahead", 3.0);
    engine.set("Listen", initial);
    engine.activate(rate, *std::max_element(blocks.begin(), blocks.end()), channels, channels);
    const int frames = static_cast<int>(std::round(0.08 * rate));
    Signal output(static_cast<size_t>(channels), std::vector<double>(static_cast<size_t>(frames)));
    Signal key = output;
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < frames; ++i) {
            output[static_cast<size_t>(c)][static_cast<size_t>(i)] =
                0.7 - 0.1 * c + 0.05 * std::sin(2.0 * dsp::kPi * 71.0 * i / rate);
            key[static_cast<size_t>(c)][static_cast<size_t>(i)] =
                0.4 + 0.1 * c + 0.03 * std::cos(2.0 * dsp::kPi * 43.0 * i / rate);
        }
    std::array<double*, 2> audio{};
    std::array<const double*, 2> sidechain{};
    size_t next = 0, block = 0;
    for (int frame = 0; frame < frames; ++block) {
        // Listen is an editor control, not host-automatable. Deliver edits
        // through the store at their exact frame, splitting a block there.
        if (next < changes.size() && changes[next].first == frame) {
            engine.set("Listen", changes[next].second);
            ++next;
        }
        int n = std::min(blocks[block % blocks.size()], frames - frame);
        if (next < changes.size()) n = std::min(n, changes[next].first - frame);
        for (int c = 0; c < channels; ++c) {
            audio[static_cast<size_t>(c)] = output[static_cast<size_t>(c)].data() + frame;
            sidechain[static_cast<size_t>(c)] = key[static_cast<size_t>(c)].data() + frame;
        }
        AudioBuses<double> io;
        io.in = audio.data();
        io.out = audio.data();
        io.sidechain = sidechain.data();
        NoEvents events;
        engine.process(io, n, events, nullptr);
        frame += n;
    }
    engine.deactivate();
    return output;
}

}  // namespace

TEST(every_listen_transition_crossfades_the_live_signals_over_ten_ms) {
    for (double rate : {8000.0, 44100.0, 48000.0, 96000.0})
        for (int channels : {1, 2}) {
            const std::array<Signal, 3> reference = {
                render(rate, channels, 0), render(rate, channels, 1), render(rate, channels, 2)};
            const int start = static_cast<int>(std::round(0.03 * rate));
            const int length = static_cast<int>(std::round(0.01 * rate));
            for (int from = 0; from < 3; ++from)
                for (int to = 0; to < 3; ++to) {
                    if (from == to) continue;
                    const auto output = render(rate, channels, from, {{start, to}});
                    double worst = 0.0;
                    for (size_t c = 0; c < output.size(); ++c)
                        for (size_t i = 0; i < output[c].size(); ++i) {
                            const double t =
                                std::clamp((static_cast<double>(i) - start + 1) / length, 0.0, 1.0);
                            const double a = reference[static_cast<size_t>(from)][c][i];
                            const double b = reference[static_cast<size_t>(to)][c][i];
                            worst = std::max(worst,
                                             test::finiteDifference(output[c][i], a + t * (b - a)));
                        }
                    CHECK_MSG(worst < 1e-12, "%g Hz, %d channels, %d -> %d: difference %g", rate,
                              channels, from, to, worst);
                }
        }
}

TEST(interrupted_listen_fades_start_from_the_mix_currently_heard_and_ignore_block_size) {
    constexpr double rate = 48000.0;
    constexpr int start = 1440, length = 480, interrupt = start + length / 2;
    const std::array<Signal, 3> reference = {render(rate, 2, 0), render(rate, 2, 1),
                                             render(rate, 2, 2)};
    for (int from = 0; from < 3; ++from)
        for (int to = 0; to < 3; ++to) {
            if (from == to) continue;
            const int third = 3 - from - to;
            const std::vector<Change> changes = {{start, to}, {interrupt, third}};
            const auto output = render(rate, 2, from, changes);
            const auto fragmented = render(rate, 2, from, changes, {1, 7, 64, 513});
            CHECK(output == fragmented);
            double worst = 0.0;
            for (size_t c = 0; c < output.size(); ++c)
                for (size_t i = static_cast<size_t>(interrupt); i < output[c].size(); ++i) {
                    const double a = reference[static_cast<size_t>(from)][c][i];
                    const double b = reference[static_cast<size_t>(to)][c][i];
                    const double d = reference[static_cast<size_t>(third)][c][i];
                    const double heard = 0.5 * a + 0.5 * b;
                    const double t =
                        std::clamp((static_cast<double>(i) - interrupt + 1) / length, 0.0, 1.0);
                    worst = std::max(worst,
                                     test::finiteDifference(output[c][i], heard + t * (d - heard)));
                }
            CHECK_MSG(worst < 1e-12, "%d -> %d -> %d: difference %g", from, to, third, worst);
        }
}

TEST(follow_keeps_the_fade_it_measured_when_a_control_moves) {
    constexpr double rate = 48000.0;
    constexpr int block = 64;
    // A drum ringing down 40 dB a second, slower than the release: the gate
    // closes about 0.9 s in and fades for the rest. At `movedAt` a control
    // moves that changes nothing heard: the Key LPF, still above its top.
    const auto ringing = [&](double movedAt) {
        test::StockEngine engine;
        engine.activate(rate, block, 1, 1);
        std::vector<double> sound(static_cast<size_t>(1.5 * rate));
        for (size_t i = 0; i < sound.size(); ++i) {
            const double t = static_cast<double>(i) / rate;
            sound[i] = 0.5 * std::pow(10.0, -2.0 * t) * std::sin(2.0 * dsp::kPi * 200.0 * t);
        }
        for (size_t frame = 0; frame + block <= sound.size(); frame += block) {
            const double t = static_cast<double>(frame) / rate;
            if (t >= movedAt && t < movedAt + block / rate) engine.set("Key LPF", 19950.0);
            double* audio = sound.data() + frame;
            engine.process(&audio, &audio, block);
        }
        engine.deactivate();
        return sound;
    };
    const auto untouched = ringing(10.0);
    const auto fading = [&](double t) {
        double peak = 0.0;
        for (size_t i = 0; i < 480; ++i)
            peak = std::max(peak, std::abs(untouched[static_cast<size_t>(t * rate) + i]));
        return 20.0 * std::log10(peak);
    };
    // The fade follows the drum as far as a quarter of the release's rate,
    // 100 dB a second, on top of the drum's own 40.
    CHECK_NEAR(fading(1.1) - fading(1.2), 14.0, 1.0);
    CHECK(ringing(1.08) == untouched);
}

TEST(hold_applies_in_both_gate_and_expand) {
    const auto definition = product::makeCatalog()->list().front();
    const auto named = [&](std::string_view name) {
        size_t i = 0;
        while (name != definition->params().at(i).name) ++i;
        return i;
    };
    const size_t hold = named("Hold"), mode = named("Mode");
    for (int choice : {0, 1})
        CHECK(definition->applies(hold, [&](size_t i) {
            const auto& p = definition->params().at(i);
            return i == mode ? toHost(p, choice) : hostDefault(p);
        }));
}

SUPPLE_TEST_MAIN
