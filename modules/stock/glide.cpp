// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Glide : Module {
    static constexpr ModuleInfo info = {
        .name = "Glide",
        .id = "com.suppleaudio.rack.glide",
        .vendor = "Supple Audio",
        .description = "Slew a melody or CV, with a separate bend signal and a pulse on arrival.",
        .tags = {"modulation", "slew", "portamento", "pitch"}};

    Param rise = milliseconds("Rise", 0, 5000, 90)
                     .help("Glide time in ms for a rising octave or one CV unit. Zero jumps up.");
    Param fall =
        milliseconds("Fall", 0, 5000, 130)
            .help("Glide time in ms for a falling octave or one CV unit. Zero jumps down.");
    Param distance = percent("Distance", 100)
                         .help(
                             "At zero every step takes the same time. At 100% a two-octave leap "
                             "takes twice as long.");
    Param ease = percent("Ease", 0).help(
        "Round the landing without changing the arrival time. Zero gives constant speed.");
    Input in =
        cvIn("In").help("Pitch in octaves or any CV. The first sample sets the starting point.");
    Input snap =
        gateIn("Snap").help("High passes In immediately and cancels a glide. Leave low to glide.");
    Output out = cvOut("Out").help("The moving pitch or control voltage, with no range limit.");
    Output bend = cvOut("Bend").help(
        "Out minus In, in the original units. Add to another voice for the same scoop.");
    Output moving = gateOut("Moving").help("High while a glide is in progress.");
    Output arrive = gateOut("Arrive").help(
        "A 1 ms trigger when a glide reaches its target. Instant jumps stay silent.");

    struct Slide {
        Trigger bypass;
        Pulse landed;
        double value = 0.0;
        double goal = 0.0;
        double span = 0.0;
        double t = 1.0;
        bool ready = false;
    };
    Array<Slide, 16> slides;

    void process(int frames) {
        const double scale = 1000.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Slide& v = slides[c];
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i];
                v.bypass.rose(snap[c][i]);
                if (!v.ready || v.bypass.high()) {
                    v.ready = true;
                    v.value = x;
                    v.goal = x;
                    v.t = 1.0;
                } else if (x != v.goal) {
                    v.goal = x;
                    v.span = abs(v.goal - v.value);
                    v.t = v.span > 0.0 ? 0.0 : 1.0;
                }
                if (v.t < 1.0) {
                    const double ms = x > v.value ? rise.at(i, c) : fall.at(i, c);
                    const double duration = ms * lerp(1.0, v.span, distance.at(i, c));
                    const double step = duration > 0.0 ? scale / duration : 1.0;
                    const double next = v.t + step;
                    if (next >= 1.0 - 1e-9) {
                        if (v.t > 0.0) v.landed.fire();
                        v.t = 1.0;
                        v.value = x;
                    } else {
                        // Remaining distance for a linear to quadratic glide
                        // is proportional to (1 - t) * (1 - ease * t).
                        const double soft = ease.at(i, c);
                        const double share = step * (1.0 + soft * (1.0 - v.t - next)) /
                                             ((1.0 - v.t) * (1.0 - soft * v.t));
                        v.value += (x - v.value) * clamp(share, 0.0, 1.0);
                        v.t = next;
                    }
                }
                out[c][i] = v.value;
                bend[c][i] = v.value - x;
                moving[c][i] = v.t < 1.0 ? 1.0 : 0.0;
                arrive[c][i] = v.landed.next();
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Bass Scoop").set(rise, 105).set(fall, 32).set(distance, 10).set(ease, 72);
        p.add("Soft Steps").set(rise, 24).set(fall, 24).set(distance, 0).set(ease, 100);
        p.add("Fast Up").set(rise, 0).set(fall, 900).set(distance, 35);
    }
};
