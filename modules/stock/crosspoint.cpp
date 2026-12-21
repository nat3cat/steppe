// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Crosspoint : Module {
    static constexpr ModuleInfo info = {
        .name = "Pin Matrix",
        .id = "com.suppleaudio.rack.crosspoint",
        .vendor = "Supple Audio",
        .description = "Mix four rows into four columns with signed gains at every intersection.",
        .tags = {"routing", "matrix", "mixer", "utility"}};
    Param a1 = percent("A1", 100, -100, 100)
                   .smoothed(5)
                   .in("Row A")
                   .help("Send A to column 1. Negative gain inverts the signal.");
    Param a2 = percent("A2", 0, -100, 100)
                   .smoothed(5)
                   .in("Row A")
                   .help("Send A to column 2. Negative gain inverts the signal.");
    Param a3 = percent("A3", 0, -100, 100)
                   .smoothed(5)
                   .in("Row A")
                   .help("Send A to column 3. Negative gain inverts the signal.");
    Param a4 = percent("A4", 0, -100, 100)
                   .smoothed(5)
                   .in("Row A")
                   .help("Send A to column 4. Negative gain inverts the signal.");
    Param b1 = percent("B1", 0, -100, 100)
                   .smoothed(5)
                   .in("Row B")
                   .help("Send B to column 1. Negative gain inverts the signal.");
    Param b2 = percent("B2", 100, -100, 100)
                   .smoothed(5)
                   .in("Row B")
                   .help("Send B to column 2. Negative gain inverts the signal.");
    Param b3 = percent("B3", 0, -100, 100)
                   .smoothed(5)
                   .in("Row B")
                   .help("Send B to column 3. Negative gain inverts the signal.");
    Param b4 = percent("B4", 0, -100, 100)
                   .smoothed(5)
                   .in("Row B")
                   .help("Send B to column 4. Negative gain inverts the signal.");
    Param c1 = percent("C1", 0, -100, 100)
                   .smoothed(5)
                   .in("Row C")
                   .help("Send C to column 1. Negative gain inverts the signal.");
    Param c2 = percent("C2", 0, -100, 100)
                   .smoothed(5)
                   .in("Row C")
                   .help("Send C to column 2. Negative gain inverts the signal.");
    Param c3 = percent("C3", 100, -100, 100)
                   .smoothed(5)
                   .in("Row C")
                   .help("Send C to column 3. Negative gain inverts the signal.");
    Param c4 = percent("C4", 0, -100, 100)
                   .smoothed(5)
                   .in("Row C")
                   .help("Send C to column 4. Negative gain inverts the signal.");
    Param d1 = percent("D1", 0, -100, 100)
                   .smoothed(5)
                   .in("Row D")
                   .help("Send D to column 1. Negative gain inverts the signal.");
    Param d2 = percent("D2", 0, -100, 100)
                   .smoothed(5)
                   .in("Row D")
                   .help("Send D to column 2. Negative gain inverts the signal.");
    Param d3 = percent("D3", 0, -100, 100)
                   .smoothed(5)
                   .in("Row D")
                   .help("Send D to column 3. Negative gain inverts the signal.");
    Param d4 = percent("D4", 100, -100, 100)
                   .smoothed(5)
                   .in("Row D")
                   .help("Send D to column 4. Negative gain inverts the signal.");
    Param normalize =
        toggle("Normalize", false)
            .help("Reduce a column's total absolute gain to one when it exceeds one.");
    Input rowA = audioIn("A").help("Source for row A, audio or CV.");
    Input rowB = audioIn("B").help("Source for row B, audio or CV.");
    Input rowC = audioIn("C").help("Source for row C, audio or CV.");
    Input rowD = audioIn("D").help("Source for row D, audio or CV.");
    Outputs<4> out =
        audioOut("Out").help("Sum down the column, with independent mixing on each poly channel.");

    double column(double gainA, double gainB, double gainC, double gainD, int c, int i) {
        const double total =
            normalize.on() ? max(1.0, abs(gainA) + abs(gainB) + abs(gainC) + abs(gainD)) : 1.0;
        return (gainA * rowA[c][i] + gainB * rowB[c][i] + gainC * rowC[c][i] + gainD * rowD[c][i]) /
               total;
    }
    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                out[0][c][i] = column(a1.at(i, c), b1.at(i, c), c1.at(i, c), d1.at(i, c), c, i);
                out[1][c][i] = column(a2.at(i, c), b2.at(i, c), c2.at(i, c), d2.at(i, c), c, i);
                out[2][c][i] = column(a3.at(i, c), b3.at(i, c), c3.at(i, c), d3.at(i, c), c, i);
                out[3][c][i] = column(a4.at(i, c), b4.at(i, c), c4.at(i, c), d4.at(i, c), c, i);
            }
    }
    void panel(Panel& p) {
        p.size(242, 326);
        p.input(rowA, 25, 56);
        p.knob(a1, 73, 56, 26);
        p.knob(a2, 120, 56, 26);
        p.knob(a3, 167, 56, 26);
        p.knob(a4, 214, 56, 26);
        p.input(rowB, 25, 110);
        p.knob(b1, 73, 110, 26);
        p.knob(b2, 120, 110, 26);
        p.knob(b3, 167, 110, 26);
        p.knob(b4, 214, 110, 26);
        p.input(rowC, 25, 164);
        p.knob(c1, 73, 164, 26);
        p.knob(c2, 120, 164, 26);
        p.knob(c3, 167, 164, 26);
        p.knob(c4, 214, 164, 26);
        p.input(rowD, 25, 218);
        p.knob(d1, 73, 218, 26);
        p.knob(d2, 120, 218, 26);
        p.knob(d3, 167, 218, 26);
        p.knob(d4, 214, 218, 26);
        for (int k = 0; k < 4; ++k) p.output(out[k], 73 + k * 47, 270);
        p.toggle(normalize, 58, 300, 168, 18);
    }
    void factoryPatches(Patches& p) {
        p.add("Fan out A").set(a2, 100).set(a3, 100).set(a4, 100).set(b2, 0).set(c3, 0).set(d4, 0);
        p.add("Mid and side pairs")
            .set(a1, 50)
            .set(b1, 50)
            .set(a2, 50)
            .set(b2, -50)
            .set(c3, 50)
            .set(d3, 50)
            .set(c4, 50)
            .set(d4, -50);
        p.add("Rotate right")
            .set(a1, 0)
            .set(b2, 0)
            .set(c3, 0)
            .set(d4, 0)
            .set(a2, 100)
            .set(b3, 100)
            .set(c4, 100)
            .set(d1, 100);
    }
};
