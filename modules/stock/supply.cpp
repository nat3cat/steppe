// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A shared supply is also a musical sidechain. Current can come from
// another stage (including a feedback cable) or from rectified audio.
struct Supply : Module {
    static constexpr ModuleInfo info = {
        .name = "Power Supply",
        .id = "com.suppleaudio.rack.supply",
        .vendor = "Supple Audio",
        .description = "Let several gain stages draw from one sagging rail and share its recovery.",
        .tags = {"circuit", "modulation", "sag"}};

    Param voltage =
        percent("Supply", 100).smoothed(10).help("Unloaded voltage as a fraction of nominal.");
    Param sag =
        percent("Sag", 35, 0, 95).smoothed(8).help("Voltage lost under sustained full load.");
    Param attack =
        milliseconds("Drain", 0.1, 500, 8).help("Time constant for load to drain the reservoir.");
    Param release =
        milliseconds("Refill", 1, 5000, 140).help("Time constant for the supply to recover.");
    Param ripple = percent("Ripple", 0, 0, 18)
                       .smoothed(8)
                       .help("Extra ripple at twice mains frequency, strongest under load.");
    Param mains = choice("Mains", {"50 Hz", "60 Hz"}, 0)
                      .keys({"hz50", "hz60"})
                      .help("Frequency before full-wave rectification.");

    Input load =
        unipolarIn("Load").help("Sum Draw or Load taps here. A value of 1 represents full load.");
    Input sense = audioIn("Sense").help(
        "Optional audio to rectify and add to the load. A bass drum can starve an unrelated "
        "synth.");
    Output rail = unipolarOut("Rail").help(
        "Available power for a Triode, Transistor Pair or other controlled stage.");
    Output drop =
        unipolarOut("Drop").help("Voltage lost to load and ripple. Add to Rail to recover Supply.");

    struct State {
        double demand = 0.0;
        double phase = 0.0;
    };
    Array<State, 16> state;
    SharedArray<double, 96> history;
    Shared<int> cursor;
    int writeIndex = 0;
    int untilPoint = 0;

    void process(int frames) {
        const double step = 1000.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& s = state[c];
            for (int i = 0; i < frames; ++i) {
                const double target = clamp(load[c][i] + abs(sense[c][i]), 0.0, 1.0);
                const double time = target > s.demand ? attack.at(i, c) : release.at(i, c);
                s.demand += (target - s.demand) * (1.0 - exp(-step / time));
                s.phase += (roundToInt(mains.at(i, c)) == 0 ? 100.0 : 120.0) / sampleRate();
                s.phase -= floor(s.phase);
                const double hum = ripple.at(i, c);
                const double rippleDrop =
                    hum > 0.0 ? 0.5 * hum * (1.0 - cos(twoPi * s.phase)) : 0.0;
                const double v = voltage.at(i, c);
                const double lost = v * min(1.0, s.demand * (sag.at(i, c) + rippleDrop));
                rail[c][i] = v - lost;
                drop[c][i] = lost;
                if (c == 0 && --untilPoint <= 0) {
                    history[writeIndex] = v - lost;
                    writeIndex = imod(writeIndex + 1, 96);
                    cursor.set(writeIndex);
                    untilPoint = max(1, roundToInt(sampleRate() / 64.0));
                }
            }
        }
    }
    void panel(Panel& p) {
        p.size(170, 275);
        p.display(8, 32, 154, 52);
        p.knob(voltage, 33, 112);
        p.knob(sag, 85, 112);
        p.knob(ripple, 137, 112);
        p.knob(attack, 33, 176);
        p.knob(release, 85, 176);
        p.knob(mains, 137, 176);
        p.input(load, 25, 240);
        p.input(sense, 65, 240);
        p.output(rail, 105, 240);
        p.output(drop, 145, 240);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 154, 52, 4);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(14, 58, 156, 58);
        const double idle = voltage.value();
        g.setStroke(Theme::textMuted, 1);
        const double y = 78 - 40 * idle;
        g.strokeLine(14, y, 156, y);
        g.setStroke(Theme::accent, 1.8);
        g.beginPath();
        for (int k = 0; k < 96; ++k) {
            const double v = history[imod(cursor.get() + k, 96)];
            if (k == 0)
                g.moveTo(14, 78 - 40 * v);
            else
                g.lineTo(14 + 142 * k / 95.0, 78 - 40 * v);
        }
        g.stroke();
    }
    void factoryPatches(Patches& p) {
        p.add("Stiff rail").set(sag, 8).set(attack, 3).set(release, 36);
        p.add("Brownout").set(voltage, 74).set(sag, 69).set(attack, 24).set(release, 350);
        p.add("Leaky reservoir").set(ripple, 12).set(sag, 18).set(release, 75);
    }
};
