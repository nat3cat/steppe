// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Scatter : Module {
    static constexpr ModuleInfo info = {
        .name = "Scatter",
        .id = "com.suppleaudio.rack.scatter",
        .vendor = "Supple Audio",
        .description =
            "Rotate four signals without changing total energy, even inside a reverb tank.",
        .tags = {"space", "matrix", "feedback"}};

    Param pair = degrees("Pair", -180, 180, 45)
                     .smoothed(16)
                     .help("Rotate 1 with 2 and 3 with 4 in degrees.");
    Param across = degrees("Across", -180, 180, 45)
                       .smoothed(16)
                       .help("Rotate 1 with 3 and 2 with 4 in degrees.");
    Param twist = degrees("Twist", -180, 180, 0)
                      .smoothed(16)
                      .help("Turn the outside pair against the inside pair in degrees.");

    Inputs<4> in = audioIn("In").help("One column of the matrix, independent on every channel.");
    Outputs<4> out = audioOut("Out").help("One row. Right of centre adds, left subtracts.");

    SharedArray<double, 3> offset;

    void turn(Array<double, 4>& v, int a, int b, double s, double k) {
        double x = v[a];
        double y = v[b];
        v[a] = x * k + y * s;
        v[b] = y * k - x * s;
    }

    // Each pass is two plane rotations. The transpose is the inverse, so
    // even audio-rate sweeps can't inject energy into a four-line loop.
    void rotate(Array<double, 4>& v, double a, double b, double d) {
        double s = sin(a * pi / 180.0);
        double k = cos(a * pi / 180.0);
        turn(v, 0, 1, s, k);
        turn(v, 2, 3, s, k);
        s = sin(b * pi / 180.0);
        k = cos(b * pi / 180.0);
        turn(v, 0, 2, s, k);
        turn(v, 1, 3, s, k);
        s = sin(d * pi / 180.0);
        k = cos(d * pi / 180.0);
        turn(v, 0, 3, s, k);
        turn(v, 1, 2, -s, k);
    }

    void process(int frames) {
        Array<double, 4> v;
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                for (int j = 0; j < 4; ++j) v[j] = in[j][c][i];
                rotate(v, pair.at(i, c), across.at(i, c), twist.at(i, c));
                for (int j = 0; j < 4; ++j) out[j][c][i] = v[j];
            }
        }
        offset[0] = pair.at(frames - 1, 0) - pair.value();
        offset[1] = across.at(frames - 1, 0) - across.value();
        offset[2] = twist.at(frames - 1, 0) - twist.value();
    }

    void panel(Panel& p) {
        p.size(208, 314);
        p.display(10, 34, 188, 106);
        p.knob(pair, 38, 172);
        p.knob(across, 104, 172);
        p.knob(twist, 170, 172);
        for (int j = 0; j < 4; ++j) {
            p.input(in[j], 29 + 50 * j, 232);
            p.output(out[j], 29 + 50 * j, 277);
        }
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(10, 34, 188, 106, 6);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        Array<double, 4> v;
        for (int j = 0; j < 4; ++j) {
            double x = 49.0 + 41.0 * j;
            g.fillStyle(Theme::textMuted);
            g.fillText(format("%d", j + 1), x, 46);
            g.fillText(format("%d", j + 1), 21, 64 + 20 * j);
            v.fill(0.0);
            v[j] = 1.0;
            rotate(v, pair.value() + offset[0], across.value() + offset[1],
                   twist.value() + offset[2]);
            for (int k = 0; k < 4; ++k) {
                double y = 64.0 + k * 20.0;
                double dx = 17.0 * v[k];
                g.fillStyle(Theme::line);
                g.fillRoundRect(x - 17, y - 2, 34, 4, 2);
                g.fillStyle(dx > 0 ? Theme::accent : Theme::accent2);
                if (abs(dx) > 0.05) g.fillRect(x + min(dx, 0.0), y - 3, abs(dx), 6);
                g.fillStyle(Theme::textFaint);
                g.fillRect(x - 0.5, y - 5, 1, 10);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Through").set(pair, 0).set(across, 0);
        p.add("Inside out").set(pair, 0).set(across, 0).set(twist, 90);
        p.add("Slow leak").set(pair, -18).set(across, 12).set(twist, 7);
    }
};
