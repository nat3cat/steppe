// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Passive three-capacitor tone stack. Nodes T, B and M are joined by
// the treble and bass pots. X follows the input through the slope resistor.
//
//     In --- Ct --- T
//       |           |-- Wiper -- 1 M to ground
//       Rs          |
//       X --- Cb -- B
//       |           Rb
//       + --- Cm -- M --- Rm to ground
//
// Eliminate the loaded wiper, then T and M, leaving one symmetric two-node
// system. Each capacitor is a trapezoidal companion, i = g (v - state).
struct ToneStack : Module {
    static constexpr ModuleInfo info = {
        .name = "Tone Stack",
        .id = "com.suppleaudio.rack.tonestack",
        .vendor = "Supple Audio",
        .description =
            "Tune a passive guitar amp network from the three pots down to the capacitors.",
        .tags = {"circuit", "filter", "eq", "amp"}};

    Param bass = percent("Bass", 45)
                     .smoothed(12)
                     .in("Pots")
                     .help("Resistance between the bass and mid nodes, from 1 to 1001 kilohms.");
    Param middle = percent("Mid", 50).smoothed(12).in("Pots").help(
        "Resistance to ground at the mid node, from 0.1 to 25.1 kilohms.");
    Param treble =
        percent("Treble", 55)
            .smoothed(12)
            .in("Pots")
            .help("Wiper position on a 250 kilohm pot between the bass and treble nodes.");
    Param trim = decibels("Trim", -24, 24, 0)
                     .smoothed(8)
                     .in("Pots")
                     .help("Recover insertion loss after the wiper. The raw taps stay passive.");
    Param slope = continuous("R kOhm", 10, 250, 68)
                      .curved(Curve::Log)
                      .smoothed(15)
                      .in("Parts")
                      .help("Slope resistor feeding the bass and mid branches in kilohms.");
    Param bassCap = continuous("B nF", 1, 220, 68)
                        .curved(Curve::Log)
                        .smoothed(15)
                        .in("Parts")
                        .help("Bass capacitor in nanofarads.");
    Param midCap = continuous("M nF", 1, 100, 22)
                       .curved(Curve::Log)
                       .smoothed(15)
                       .in("Parts")
                       .help("Mid capacitor in nanofarads. Smaller moves the dip higher.");
    Param topCap = continuous("T pF", 47, 2000, 330)
                       .curved(Curve::Log)
                       .smoothed(15)
                       .in("Parts")
                       .help("Treble capacitor in picofarads. Larger admits more upper mids.");
    Input in = audioIn("In").help("Signal from the previous gain stage.");
    Output out = audioOut("Wiper").help("Loaded output after Trim. All three pots interact.");
    Output bottom = audioOut("Bass").help("Raw signal at the low end of the treble pot.");
    Output top = audioOut("Bright").help("Raw signal at the high end of the treble pot.");

    struct Caps {
        double t = 0.0, b = 0.0, m = 0.0;
    };
    Array<Caps, 16> caps;
    void process(int frames) {
        // kOhm, nF, volts and mA. Eliminate the wiper with a star to
        // delta transform. 0.1 kOhm at either stop bounds conductances.
        const double g = 2.0e-6 * sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& s = caps[c];
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i];
                const double tap = treble.at(i, c);
                const double gt = 1.0 / (0.1 + 250.0 * (1.0 - tap));
                const double gb = 1.0 / (0.1 + 250.0 * tap);
                const double total = gt + gb + 0.001;
                const double link = gt * gb / total;
                const double rb = 1.0 / (1.0 + 1000.0 * bass.at(i, c));
                const double rm = 1.0 / (0.1 + 25.0 * middle.at(i, c));
                const double rs = 1.0 / slope.at(i, c);
                const double ct = g * topCap.at(i, c) * 0.001;
                const double cb = g * bassCap.at(i, c);
                const double cm = g * midCap.at(i, c);
                const double dt = ct + link + gt * 0.001 / total;
                const double dm = cm + rb + rm;
                const double vt0 = ct * (x - s.t) / dt;
                const double vm0 = -cm * s.m / dm;
                const double db =
                    cb + link + rb + gb * 0.001 / total - link * link / dt - rb * rb / dm;
                const double dx = rs + cb + cm - cm * cm / dm;
                const double coupling = cb + rb * cm / dm;
                const double vb0 = -cb * s.b + link * vt0 + rb * vm0;
                const double vx0 = rs * x + cb * s.b + cm * (s.m + vm0);
                const double vb = (vb0 * dx + vx0 * coupling) / (db * dx - coupling * coupling);
                const double vx = (vx0 + coupling * vb) / dx;
                const double vt = vt0 + link * vb / dt;
                const double vm = vm0 + (cm * vx + rb * vb) / dm;
                s.t = 2.0 * (x - vt) - s.t;
                s.b = 2.0 * (vx - vb) - s.b;
                s.m = 2.0 * (vx - vm) - s.m;
                out[c][i] = dbToGain(trim.at(i, c)) * (gt * vt + gb * vb) / total;
                bottom[c][i] = vb;
                top[c][i] = vt;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Scooped clean")
            .set(bass, 75)
            .set(middle, 12)
            .set(treble, 64)
            .set(slope, 100)
            .set(topCap, 250);
        p.add("Small combo")
            .set(bassCap, 10)
            .set(midCap, 10)
            .set(topCap, 500)
            .set(bass, 30)
            .set(middle, 78);
        p.add("Dense mids")
            .set(slope, 33)
            .set(midCap, 15)
            .set(topCap, 470)
            .set(treble, 42)
            .set(middle, 92);
    }
};
