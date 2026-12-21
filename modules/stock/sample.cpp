// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct SampleWindow : Module {
    static constexpr ModuleInfo info = {
        .name = "Sample Window",
        .id = "com.suppleaudio.rack.sample",
        .vendor = "Supple Audio",
        .description =
            "Sample and hold a step, track a gate or catch the mean and extremes inside it.",
        .tags = {"modulation", "sample-hold", "track-hold", "random"}};

    Param pick = choice("Pick", {"Start", "Track", "Mean", "High", "Low"}, 0)
                     .help(
                         "Take the first sample, follow the input or collect the average, maximum "
                         "or minimum while Clock is high.");
    Param memory =
        percent("Memory", 0)
            .help(
                "Keep this much of the previous result in each new window. At 100% Out stays put.");
    Param rate = frequency("Rate", 0.02, 100, 2)
                     .help("Windows per second without a clock, starting immediately.");
    Param width =
        percent("Width", 50, 2, 98).help("Percentage of the internal cycle spent tracking.");
    Input in = cvIn("In").help(
        "Signal to sample. Unplugged, each window gets one seeded random value from -1 to 1.");
    Input clock = gateIn("Clock").help(
        "High opens a window and low holds its result. A cable replaces Rate and Width.");
    Input reset = gateIn("Reset").help(
        "Clear the hold and rewind the random sequence. A simultaneous clock starts a window.");
    Output out = cvOut("Out").help("The chosen value with Memory applied once per window.");
    Output first =
        cvOut("First").help("The original signal on the opening edge, held until the next edge.");
    Output span = unipolarOut("Span").help(
        "Half the distance from lowest to highest this window. Full -1 to 1 travel gives 1.");
    Output closed =
        gateOut("Closed").help("A 1 ms pulse when the result locks, on the falling edge.");

    struct Window {
        Trigger gate;
        Trigger clear;
        Pulse done;
        Random rng;
        double tick = 0.0;
        double noise = 0.0;
        double start = 0.0;
        double lo = 0.0;
        double hi = 0.0;
        double count = 0.0;
        double average = 0.0;
        double previous = 0.0;
        double result = 0.0;
    };
    Array<Window, 16> window;

    void prepare() {
        for (int c = 0; c < 16; ++c) window[c].rng.seed(seed() + 7919 * c);
    }

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Window& w = window[c];
            for (int i = 0; i < frames; ++i) {
                if (w.clear.rose(reset[c][i])) {
                    w.rng.seed(seed() + 7919 * c);
                    w.gate.clear();
                    w.done.clear();
                    w.tick = 0.0;
                    w.result = 0.0;
                    w.start = 0.0;
                    w.lo = 0.0;
                    w.hi = 0.0;
                }
                double control = clock[c][i];
                if (!clock.connected()) {
                    control = w.tick < sampleRate() * width.at(i, c) ? 1.0 : 0.0;
                    w.tick += rate.at(i, c);
                    if (w.tick >= sampleRate()) w.tick -= sampleRate();
                }
                const bool wasHigh = w.gate.high();
                const bool edge = w.gate.rose(control);
                if (w.gate.high()) {
                    if (edge) {
                        const double draw = w.rng.bipolar();
                        w.noise = draw;
                    }
                    const double x = in.connected() ? in[c][i] : w.noise;
                    if (edge) {
                        w.count = 0.0;
                        w.average = 0.0;
                        w.start = x;
                        w.lo = x;
                        w.hi = x;
                        w.previous = w.result;
                    }
                    w.count += 1.0;
                    w.average += (x - w.average) / w.count;
                    w.lo = min(w.lo, x);
                    w.hi = max(w.hi, x);
                    const int mode = roundToInt(pick.at(i, c));
                    const double captured = mode == 0   ? w.start
                                            : mode == 1 ? x
                                            : mode == 2 ? w.average
                                            : mode == 3 ? w.hi
                                                        : w.lo;
                    w.result = lerp(captured, w.previous, memory.at(i, c));
                } else if (wasHigh) {
                    w.done.fire();
                }
                out[c][i] = w.result;
                first[c][i] = w.start;
                span[c][i] = 0.5 * (w.hi - w.lo);
                closed[c][i] = w.done.next();
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Sticky Notes").set(rate, 5).set(memory, 54);
        p.add("Track and Hold").set(pick, "track").set(width, 68);
        p.add("Catch Peaks").set(pick, "high").set(rate, 8).set(width, 94);
    }
};
