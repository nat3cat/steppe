// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double circle(double x) { return x - floor(x); }

struct Axis {
    double angle = 0.0;
    double previous = 0.0;
    bool following = false;
    Trigger edge;
};

struct Rotor : Module {
    static constexpr ModuleInfo info = {
        .name = "Phase Rotor",
        .id = "com.suppleaudio.rack.rotor",
        .vendor = "Supple Audio",
        .description =
            "Multiply, divide or reverse a cycle and send its phase to other oscillators.",
        .tags = {"oscillator", "phase", "quadrature", "fm"}};

    Param times =
        integer("Times", 1, 32, 1).in("Ratio").help("Cycles played per Divide input cycles.");
    Param divide =
        integer("Divide", 1, 32, 1).in("Ratio").help("Input cycles per Times output cycles.");
    Param angle = degrees("Angle", -360, 360, 0)
                      .smoothed(3)
                      .in("Rotation")
                      .help("Offset both ramps and the sine pair by this many degrees.");
    Param bend =
        percent("Bend", 0, -100, 100)
            .smoothed(3)
            .in("Rotation")
            .help("Positive values linger in the middle of the Bent ramp, negative at the ends.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4 when Drive has no cable.");
    Input drive =
        phaseIn("Drive").help("Replaces Pitch. Follow the shortest turn between phase samples.");
    Input speed = cvIn("Speed").normal(1.0).help(
        "Multiply speed. Normally 1, zero holds and -1 runs backwards.");
    Input reset = gateIn("Reset").help(
        "Return to Angle on a rising edge. A patched Drive keeps turning from there.");

    Output phase = phaseOut("Phase").help("The scaled cycle as a ramp from 0 to 1.");
    Output bent =
        phaseOut("Bent").help("The same cycle with a smooth change of speed set by Bend.");
    Output sine = audioOut("Sine").help("Sine of the straight ramp.");
    Output cosine =
        audioOut("Cos").help("Sine a quarter cycle ahead, for rotating and frequency shifting.");

    Array<Axis, 16> axes;

    void process(int frames) {
        const double concert = 261.6255653005986 / sampleRate();
        const bool driven = drive.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = axes[c];
            for (int i = 0; i < frames; ++i) {
                const double scale = clamp(speed[c][i], -32.0, 32.0) * round(times.at(i, c)) /
                                     round(divide.at(i, c));
                double motion = 0.0;
                if (driven) {
                    const double p = circle(drive[c][i]);
                    // Integrating displacement keeps fractional ratios from
                    // jumping back to zero at each wrap of the master.
                    const double delta = p - v.previous;
                    if (!v.following)
                        v.angle = circle(p * scale);
                    else
                        motion = delta - round(delta);
                    v.previous = p;
                } else {
                    motion = concert * exp2(clamp(pitch[c][i], -24.0, 16.0));
                }
                v.following = driven;
                const bool restart = v.edge.rose(reset[c][i]);
                v.angle = restart ? 0.0 : circle(v.angle + clamp(motion * scale, -0.49, 0.49));
                const double p = circle(v.angle + angle.at(i, c) / 360.0);
                const double y = sin(twoPi * p);
                phase[c][i] = p;
                bent[c][i] = clamp(p + bend.at(i, c) * y / twoPi, 0.0, 1.0);
                sine[c][i] = y;
                cosine[c][i] = cos(twoPi * p);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Three over two").set(times, 3).set(divide, 2);
        p.add("Trailing fourth").set(times, 3).set(divide, 4).set(angle, -90);
        p.add("Bent octave").set(times, 2).set(bend, 85);
    }
};
