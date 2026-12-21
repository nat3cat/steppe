// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A capacitor chain advances on ticks, not samples. A cell keeps the
// voltage it was given until the next shift. Changing speed therefore
// changes which real-time intervals are in the pipe, even after a stop.
struct Bucket : Module {
    static constexpr ModuleInfo info = {
        .name = "Bucket Brigade",
        .id = "com.suppleaudio.rack.bucket",
        .vendor = "Supple Audio",
        .description = "Clock a charge delay from audio rates down to one event at a time.",
        .tags = {"circuit", "delay", "sample", "bbd"}};

    Param speed =
        frequency("Rate", 0.1, 40000, 8500)
            .smoothed(6)
            .help("Internal clock in Hz, up to the project rate. Slowing the clock lowers pitch.");
    Param cells = integer("Stages", 1, 1024, 128)
                      .help("Delay in complete ticks. Each stage holds one sample.");
    Param loss = percent("Loss", 6).smoothed(10).help(
        "Charge lost after 256 stages. Zero preserves CV and pitch exactly at the Raw tap.");
    Param smooth = percent("Filter", 65)
                       .smoothed(8)
                       .help(
                           "Darken both ends relative to Rate, also when externally clocked. Zero "
                           "gives unfiltered steps.");
    Input in =
        audioIn("In").help("Voltage sampled at each tick. Patch an envelope, pitch or audio.");
    Input clock = gateIn("Clock").help(
        "A rising edge transfers charge one stage. Replaces the internal clock.");
    Input reset =
        gateIn("Clear").help("A rising edge empties every cell and starts the internal clock.");
    Output out = audioOut("Out").help("Last tapped cell with optional reconstruction filtering.");
    Output raw = audioOut("Raw").help(
        "Held voltage before the output filter. Set Filter and Loss to zero for exact event "
        "memory.");
    Output half = audioOut("Half").help("Tap halfway along the line, rounded toward the input.");

    struct Chain {
        Array<double, 1025> line;
        Trigger tick, clear;
        int head = 0, count = 0;
        double phase = 0.0, front = 0.0, back = 0.0;
        double read(int age) {
            if (age >= count) return 0.0;
            return line[wrap(head - 1 - age, 1025)];
        }
    };
    Array<Chain, 16> chains;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = chains[c];
            for (int i = 0; i < frames; ++i) {
                if (s.clear.rose(reset[c][i])) {
                    s.count = 0;
                    s.phase = 0.0;
                    s.front = 0.0;
                    s.back = 0.0;
                }
                const double rate = min(1.0, speed.at(i, c) / sampleRate());
                const double width = smooth.at(i, c);
                const double coeff = 1.0 - width * exp(-twoPi * rate * (0.48 - 0.36 * width));
                s.front += coeff * (in[c][i] - s.front);
                const bool edge = s.tick.rose(clock[c][i]);
                s.phase += rate;
                const bool due = s.phase >= 1.0;
                if (due) s.phase -= 1.0;
                const int length = roundToInt(cells.at(i, c));
                const double leak = 1.0 - loss.at(i, c);
                const double attenuation = pow(leak, length / 256.0);
                if (clock.connected() ? edge : due) {
                    s.line[s.head] = width == 0.0 ? in[c][i] : s.front;
                    s.head = imod(s.head + 1, 1025);
                    s.count = min(1025, s.count + 1);
                }
                const double wet = s.read(length) * attenuation;
                s.back += coeff * (wet - s.back);
                raw[c][i] = wet;
                half[c][i] = s.read(length / 2) * pow(leak, (length / 2) / 256.0);
                out[c][i] = width == 0.0 ? wet : s.back;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Pitch canon").set(smooth, 0).set(loss, 0).set(cells, 4).set(speed, 4);
        p.add("Flange taps").set(speed, 24500).set(cells, 96).set(loss, 1);
        p.add("Murk").set(speed, 3600).set(cells, 768).set(loss, 18).set(smooth, 88);
    }
};
