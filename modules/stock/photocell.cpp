// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Two decay times model charge trapped in a light-dependent resistor.
// Short flashes barely fill the slow reservoir. Sustained light opens it
// fully, so the same release setting gives a longer tail after a long note.
struct Photocell : Module {
    static constexpr ModuleInfo info = {
        .name = "Optocoupler",
        .id = "com.suppleaudio.rack.photocell",
        .vendor = "Supple Audio",
        .description =
            "Light a slow photocell for a low-pass gate, a pluck or a lingering control.",
        .tags = {"circuit", "modulation", "lpg", "filter"}};

    Param attack = milliseconds("Rise", 0.1, 300, 2)
                       .help("Lamp rise time. A shorter rise catches shorter pings.");
    Param decay = milliseconds("Fall", 2, 5000, 125)
                      .help("First decay time. Sustained light can leave a slower afterglow.");
    Param memory = percent("Memory", 45)
                       .help("How much trapped charge keeps the cell open after a long exposure.");
    Param color = frequency("Bright", 150, 20000, 11000)
                      .smoothed(12)
                      .help("Low-pass corner in full light. Closing the cell lowers the corner.");
    Param flash =
        milliseconds("Flash", 0.2, 500, 6).help("Duration of the light pulse fired by Ping.");

    Input in = audioIn("In").help(
        "Signal through the cell. With both light inputs empty the cell is lit.");
    Input light = unipolarIn("Light").help(
        "LED brightness from zero to one. Try an envelope or rectified audio.");
    Input ping = gateIn("Ping").help("A rising edge flashes the lamp at full brightness.");
    Output out = audioOut("Gate").help("The low-pass gate, darker as it falls away.");
    Output clear = audioOut("Level").help("The same photocell controlling level alone.");
    Output glow = unipolarOut("Glow").help(
        "Conductance including afterglow. Patch to a second channel to share the optical control.");

    struct Cell {
        double lamp = 0.0, slow = 0.0, tone = 0.0;
        Trigger trigger;
        Pulse pulse;
    };
    Array<Cell, 16> cells;
    void process(int frames) {
        const bool lit = !light.connected() && !ping.connected();
        const double ms = 1000.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& s = cells[c];
            for (int i = 0; i < frames; ++i) {
                if (s.trigger.rose(ping[c][i]))
                    s.pulse.fire(max(1, ceilToInt(flash.at(i, c) / ms)));
                const double burst = s.pulse.next();
                const double target = lit ? 1.0 : clamp(light[c][i] + burst, 0.0, 1.0);
                const double fall = decay.at(i, c);
                const double time = target > s.lamp ? attack.at(i, c) : fall;
                s.lamp += (target - s.lamp) * (1.0 - exp(-ms / time));
                const double trap = target > s.slow ? 40.0 + 0.25 * fall : 5.0 * fall;
                s.slow += (target - s.slow) * (1.0 - exp(-ms / trap));
                const double g = s.lamp + (1.0 - s.lamp) * s.slow * memory.at(i, c);
                const double hz = 20.0 + g * g * (color.at(i, c) - 20.0);
                const double a = 1.0 - exp(-twoPi * hz / sampleRate());
                s.tone += a * (in[c][i] - s.tone);
                out[c][i] = s.tone * g;
                clear[c][i] = in[c][i] * g;
                glow[c][i] = g;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Wood knock").set(decay, 46).set(memory, 12).set(flash, 3);
        p.add("Bloom").set(attack, 32).set(flash, 75).set(decay, 580).set(memory, 84);
        p.add("Optical control").set(memory, 100).set(attack, 12).set(decay, 90);
    }
};
