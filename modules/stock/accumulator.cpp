// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Accumulator : Module {
    static constexpr ModuleInfo info = {
        .name = "Accumulator",
        .id = "com.suppleaudio.rack.accumulator",
        .vendor = "Supple Audio",
        .description = "Integrate a signal or add a step on each tick and fire at the boundary.",
        .tags = {"utility", "math", "phase", "counter"}};

    Param speed = continuous("Rate", -100, 100, 1)
                      .help(
                          "Units per second for a unit input. With Clock patched this is the "
                          "increment per tick.");
    Param initial =
        continuous("Start", -8, 8, 0)
            .help("Position at startup and at each Reset, limited by the selected span.");
    Param limit = continuous("Span", 0.01, 16, 1)
                      .curved(Curve::Log)
                      .help("Positive endpoint. Set Bipolar for a matching negative endpoint.");
    Param bipolar = toggle("Bipolar", false).help("Allow travel below zero, down to minus Span.");
    Param wrapMode =
        toggle("Wrap", true).help("Wrap around at the limits. Turn off to stop at them.");
    Param leak = percent("Leak", 0).help(
        "Lose this fraction per second, or per clock tick when patched. Zero retains the sum.");
    Input in = cvIn("In").normal(1.0).help(
        "Signed velocity or step size. Defaults to 1 for a ramp or counter.");
    Input clock =
        gateIn("Clock").help("Sample and add only on rising edges instead of every frame.");
    Input reset = gateIn("Reset").help("Jump to Start before applying a simultaneous step.");
    Output out = cvOut("Sum").help("Running value after the step.");
    Output phase =
        phaseOut("Phase").help("Where the sum lies between the endpoints, normalized to one turn.");
    Output carry =
        gateOut("Carry").help("A 1 ms trigger at each wrap or when first reaching a stop.");

    struct State {
        Trigger tick, restart;
        Pulse pulse;
        double sum = 0.0;
        bool fresh = true;
    };
    Array<State, 16> states;
    void process(int frames) {
        const bool stepped = clock.connected();
        const double dt = stepped ? 1.0 : 1.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& s = states[c];
            for (int i = 0; i < frames; ++i) {
                const bool edge = s.tick.rose(clock[c][i]);
                const double hi = limit.at(i, c);
                const double lo = bipolar.on() ? -hi : 0.0;
                if (s.restart.rose(reset[c][i]) || s.fresh) {
                    s.sum = clamp(initial.at(i, c), lo, hi);
                    s.pulse.clear();
                    s.fresh = false;
                }
                const double last = s.sum;
                if (!stepped || edge) {
                    const double loss = leak.at(i, c);
                    if (loss > 0.0) s.sum *= pow(1.0 - loss, dt);
                    s.sum += dt * speed.at(i, c) * in[c][i];
                }
                if (wrapMode.on()) {
                    if (s.sum >= hi || s.sum < lo) {
                        s.sum -= (hi - lo) * floor((s.sum - lo) / (hi - lo));
                        s.pulse.fire();
                    }
                } else {
                    if ((s.sum >= hi && last < hi) || (s.sum <= lo && last > lo)) s.pulse.fire();
                    s.sum = clamp(s.sum, lo, hi);
                }
                out[c][i] = s.sum;
                phase[c][i] = (s.sum - lo) / (hi - lo);
                carry[c][i] = s.pulse.next();
            }
        }
    }
};
