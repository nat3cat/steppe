// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A periodic drawing is a train of sixteen impulses convolved with a
// brush. A rectangular brush gives steps and a cubic spline rounds
// them off. The spectra of these brushes are the first and fourth powers of
// sinc. Synthesize the audible harmonics directly, leaving out DC.
struct Brushes {
    Array<double, 16> cosine, sine;
    Array<double, 32> flat, roundTip;

    void build() {
        for (int k = 0; k < 16; ++k) {
            const double theta = twoPi * k / 16.0;
            cosine[k] = cos(theta) / 8.0;
            sine[k] = sin(theta) / 8.0;
        }
        for (int k = 1; k < 32; ++k) {
            const double theta = pi * k / 16.0;
            const double f = sin(theta) / theta;
            flat[k] = f;
            roundTip[k] = f * f * f * f;
        }
    }
};

struct Drawing {
    Array<double, 16> points;
    Array<double, 9> re, im;
    double gain = 1.0;
    bool dirty = false;

    void setPoint(int j, double x) {
        if (points[j] != x) dirty = true;
        points[j] = x;
    }

    void refresh(const Brushes& brushes) {
        if (!dirty) return;
        dirty = false;
        double sum = 0.0, lo = 1.0, hi = -1.0;
        re.fill(0.0);
        im.fill(0.0);
        for (int j = 0; j < 16; ++j) {
            const double x = points[j];
            sum += x;
            lo = min(lo, x);
            hi = max(hi, x);
            for (int k = 1; k <= 8; ++k) {
                const int t = (k * j) % 16;
                re[k] += x * brushes.cosine[t];
                im[k] += x * brushes.sine[t];
            }
        }
        const double mean = sum / 16.0;
        gain = 0.86 / max(1.0, max(hi - mean, mean - lo));
    }
};

struct Reader {
    Drawing left, right;
    double pos = 0.0, rotation = 0.0;
    bool first = true;
    Trigger edge;

    double band(double f) {
        const double t = clamp((0.49 - f) / 0.08, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }
};

struct Table : Module {
    static constexpr ModuleInfo info = {
        .name = "Wave Sketch",
        .id = "com.suppleaudio.rack.table",
        .vendor = "Supple Audio",
        .description = "Draw two repeating waves and move between them with a knob or cable.",
        .tags = {"oscillator", "wavetable", "morph", "drawing"}};

    Param a1 =
        percent("A1", 0, -100, 100)
            .smoothed(4)
            .in("Cycle A")
            .withKey("a_1")
            .help(
                "Height of this point. Draw across a curve or double-click to restore its shape.");
    Param a2 = a1.repeat("A2", "a_2", "Cycle A", 34);
    Param a3 = a1.repeat("A3", "a_3", "Cycle A", 64);
    Param a4 = a1.repeat("A4", "a_4", "Cycle A", 83);
    Param a5 = a1.repeat("A5", "a_5", "Cycle A", 90);
    Param a6 = a1.repeat("A6", "a_6", "Cycle A", 83);
    Param a7 = a1.repeat("A7", "a_7", "Cycle A", 64);
    Param a8 = a1.repeat("A8", "a_8", "Cycle A", 34);
    Param a9 = a1.repeat("A9", "a_9", "Cycle A", 0);
    Param a10 = a1.repeat("A10", "a_10", "Cycle A", -34);
    Param a11 = a1.repeat("A11", "a_11", "Cycle A", -64);
    Param a12 = a1.repeat("A12", "a_12", "Cycle A", -83);
    Param a13 = a1.repeat("A13", "a_13", "Cycle A", -90);
    Param a14 = a1.repeat("A14", "a_14", "Cycle A", -83);
    Param a15 = a1.repeat("A15", "a_15", "Cycle A", -64);
    Param a16 = a1.repeat("A16", "a_16", "Cycle A", -34);
    Param b1 = a1.repeat("B1", "b_1", "Cycle B", 0);
    Param b2 = a1.repeat("B2", "b_2", "Cycle B", 94);
    Param b3 = a1.repeat("B3", "b_3", "Cycle B", 47);
    Param b4 = a1.repeat("B4", "b_4", "Cycle B", 8);
    Param b5 = a1.repeat("B5", "b_5", "Cycle B", 82);
    Param b6 = a1.repeat("B6", "b_6", "Cycle B", 30);
    Param b7 = a1.repeat("B7", "b_7", "Cycle B", 10);
    Param b8 = a1.repeat("B8", "b_8", "Cycle B", 64);
    Param b9 = a1.repeat("B9", "b_9", "Cycle B", 0);
    Param b10 = a1.repeat("B10", "b_10", "Cycle B", -78);
    Param b11 = a1.repeat("B11", "b_11", "Cycle B", -12);
    Param b12 = a1.repeat("B12", "b_12", "Cycle B", -38);
    Param b13 = a1.repeat("B13", "b_13", "Cycle B", -96);
    Param b14 = a1.repeat("B14", "b_14", "Cycle B", -34);
    Param b15 = a1.repeat("B15", "b_15", "Cycle B", -8);
    Param b16 = a1.repeat("B16", "b_16", "Cycle B", -42);

    Param morph = percent("Morph", 25)
                      .smoothed(5)
                      .in("Read")
                      .help("Blend from the top drawing to the bottom one.");
    Param edge = percent("Edge", 28)
                     .smoothed(5)
                     .in("Read")
                     .help("Round the corners at zero or sharpen into steps at 100%.");
    Param tune = semitones("Tune", -36, 36, 0)
                     .in("Read")
                     .help("Transpose the internal oscillator in semitones.");
    Param twist = degrees("Twist", -180, 180, 0)
                      .smoothed(5)
                      .in("Read")
                      .help("Turn B relative to A in degrees. Try half a turn for cancellation.");

    Input pitch = pitchIn("Pitch").help("Octaves from C4 before Tune.");
    Input phase = phaseIn("Phase").help(
        "Read the drawings from an external ramp instead of Pitch, Tune and Reset.");
    Input reset = gateIn("Reset").help("Start at the first point on a rising edge.");
    Output a = audioOut("A").help("Top cycle with DC removed.");
    Output b = audioOut("B").help("Bottom cycle with DC removed and Twist applied.");
    Output out = audioOut("Out").help("The blend of both cycles.");

    Brushes brushes;
    Array<Reader, 16> voices;
    Shared<double> head;
    Shared<double> blendMod;

    const Param& point(int row, int j) {
        if (row == 0) {
            if (j == 0) return a1;
            if (j == 1) return a2;
            if (j == 2) return a3;
            if (j == 3) return a4;
            if (j == 4) return a5;
            if (j == 5) return a6;
            if (j == 6) return a7;
            if (j == 7) return a8;
            if (j == 8) return a9;
            if (j == 9) return a10;
            if (j == 10) return a11;
            if (j == 11) return a12;
            if (j == 12) return a13;
            if (j == 13) return a14;
            if (j == 14) return a15;
            return a16;
        }
        if (j == 0) return b1;
        if (j == 1) return b2;
        if (j == 2) return b3;
        if (j == 3) return b4;
        if (j == 4) return b5;
        if (j == 5) return b6;
        if (j == 6) return b7;
        if (j == 7) return b8;
        if (j == 8) return b9;
        if (j == 9) return b10;
        if (j == 10) return b11;
        if (j == 11) return b12;
        if (j == 12) return b13;
        if (j == 13) return b14;
        if (j == 14) return b15;
        return b16;
    }

    void prepare() { brushes.build(); }

    void process(int frames) {
        const bool driven = phase.connected();
        const double concert = 261.6255653005986 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(reset[c][i]);
                double speed = 0.0;
                if (driven) {
                    const double d = phase[c][i] - v.pos;
                    speed = d - round(d);
                } else {
                    const double oct = pitch[c][i] + tune.at(i, c) / 12.0;
                    speed = min(0.49, concert * exp2(clamp(oct, -24.0, 16.0)));
                }
                v.pos = !driven && restart ? 0.0 : v.pos + speed;
                v.pos -= floor(v.pos);
                for (int j = 0; j < 16; ++j) {
                    v.left.setPoint(j, point(0, j).at(i, c));
                    v.right.setPoint(j, point(1, j).at(i, c));
                }
                v.left.refresh(brushes);
                v.right.refresh(brushes);
                // A cable can rotate B at audio rate. Its own phase
                // velocity determines which harmonics remain audible.
                const double rotation = twist.at(i, c) / 360.0;
                const double delta = v.first ? 0.0 : rotation - v.rotation;
                v.first = false;
                v.rotation = rotation;
                const double rateA = abs(speed);
                const double rateB = abs(speed + (delta - round(delta)));
                const double alpha = twoPi * v.pos;
                const double beta = twoPi * (v.pos + rotation);
                const double ax = cos(alpha), ay = sin(alpha);
                const double bx = cos(beta), by = sin(beta);
                const double sharp = edge.at(i, c);
                double x1 = 1.0, y1 = 0.0, x2 = 1.0, y2 = 0.0;
                double top = 0.0, bottom = 0.0;
                for (int k = 1; k < 32; ++k) {
                    if (min(rateA, rateB) * k >= 0.49) break;
                    const double brush = lerp(brushes.roundTip[k], brushes.flat[k], sharp);
                    const double tapA = brush * v.band(rateA * k);
                    const double tapB = rateA == rateB ? tapA : brush * v.band(rateB * k);
                    const double xx = x1 * ax - y1 * ay;
                    y1 = y1 * ax + x1 * ay;
                    x1 = xx;
                    const double yy = x2 * bx - y2 * by;
                    y2 = y2 * bx + x2 * by;
                    x2 = yy;
                    // Reuse the conjugate bins for the upper part of each period.
                    const int bin = k % 16;
                    const int j = min(bin, 16 - bin);
                    const double signY = bin > 8 ? -1.0 : 1.0;
                    top += tapA * (x1 * v.left.re[j] + signY * y1 * v.left.im[j]);
                    bottom += tapB * (x2 * v.right.re[j] + signY * y2 * v.right.im[j]);
                }
                a[c][i] = top * v.left.gain;
                b[c][i] = bottom * v.right.gain;
                out[c][i] = lerp(a[c][i], b[c][i], morph.at(i, c));
                if (c == 0 && i + 1 == frames) {
                    head.set(v.pos);
                    blendMod.set(morph.at(i, c) - morph.value());
                }
            }
        }
    }

    void panel(Panel& p) {
        p.size(368, 388);
        for (int row = 0; row < 2; ++row) {
            p.display(8, 32 + row * 124, 352, 78);
            for (int j = 0; j < 16; ++j)
                p.slider(point(row, j), 10 + j * 22, 115 + row * 124, 18, 32);
        }
        p.knob(morph, 52, 298);
        p.knob(edge, 140, 298);
        p.knob(tune, 228, 298);
        p.knob(twist, 316, 298);
        p.input(pitch, 34, 354);
        p.input(phase, 88, 354);
        p.input(reset, 142, 354);
        p.output(a, 226, 354);
        p.output(b, 280, 354);
        p.output(out, 334, 354);
    }

    void draw(Canvas& g) {
        const double amount = clamp(morph.value() + blendMod.get(), 0.0, 1.0);
        for (int row = 0; row < 2; ++row) {
            const double center = 71 + row * 124;
            const int ink = row == 0 ? Theme::accent : Theme::accent2;
            g.fillStyle(Theme::recess);
            g.fillRoundRect(8, center - 39, 352, 78, 6);
            g.setStroke(Theme::line, 1);
            g.strokeLine(10, center, 358, center);
            for (int j = 0; j < 16; j += 4) {
                const double x = 19 + j * 22;
                g.strokeLine(x, center - 34, x, center + 34);
            }
            g.fillStyle(ink);
            g.globalAlpha(0.14);
            g.beginPath();
            g.moveTo(19, center);
            for (int j = 0; j < 16; ++j)
                g.lineTo(19 + j * 22, center - 30.0 * point(row, j).value());
            g.lineTo(349, center);
            g.closePath();
            g.fill();
            g.globalAlpha(1.0);
            g.setStroke(ink, 1.8);
            g.beginPath();
            g.moveTo(19, center - 30.0 * point(row, 0).value());
            for (int j = 1; j < 16; ++j)
                g.lineTo(19 + j * 22, center - 30.0 * point(row, j).value());
            g.stroke();
            for (int j = 0; j < 16; ++j)
                g.fillCircle(19 + j * 22, center - 30.0 * point(row, j).value(), 2.8);
            const double pos = head.get() + row * twist.value() / 360.0;
            const double x = 8 + 352 * (pos - floor(pos));
            g.setStroke(Theme::text, 1);
            g.globalAlpha(0.45);
            g.strokeLine(x, center - 32, x, center + 32);
            g.globalAlpha(1.0);
            g.fillRoundRect(12, center + 34, 344 * (row == 0 ? 1.0 - amount : amount), 2, 1);
        }
    }

    int activeRow = -1;
    double lastX = 0, lastHeight = 0;

    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) activeRow = -1;
        const bool down = p.action() == PointerAction::Press;
        if (!down && p.action() != PointerAction::Drag) return;
        if (down) {
            activeRow = -1;
            for (int row = 0; row < 2; ++row)
                if (p.over(8, 32 + row * 124, 352, 78)) activeRow = row;
            if (activeRow >= 0 && p.doubleClick()) {
                for (int j = 0; j < 16; ++j) point(activeRow, j).reset();
                activeRow = -1;
            }
        }
        if (activeRow < 0) return;
        const int node = clamp(floorToInt((p.x() - 8.0) / 22.0), 0, 15);
        const double value = clamp(0.5 + (71 + activeRow * 124 - p.y()) / 60.0, 0.0, 1.0);
        // Sample the stroke at each point's actual centre. Rounding the
        // mouse positions first would bend a straight line as events arrive.
        const double x = clamp((p.x() - 19.0) / 22.0, 0.0, 15.0);
        if (down || x == lastX || roundToInt(lastX) == node) {
            point(activeRow, node).editNormalized(value);
        } else {
            for (int k = 0; k < 16; ++k) {
                const double t = (k - lastX) / (x - lastX);
                if (t > 0.0 && t <= 1.0)
                    point(activeRow, k).editNormalized(lerp(lastHeight, value, t));
                else if (k == node)
                    point(activeRow, k).editNormalized(value);
            }
        }
        lastX = x;
        lastHeight = value;
    }

    void factoryPatches(Patches& p) {
        p.add("Rounded pulse")
            .set(a1, 85)
            .set(a2, 85)
            .set(a3, 85)
            .set(a4, 85)
            .set(a5, 85)
            .set(a6, 85)
            .set(a7, 85)
            .set(a8, 85)
            .set(a9, -85)
            .set(a10, -85)
            .set(a11, -85)
            .set(a12, -85)
            .set(a13, -85)
            .set(a14, -85)
            .set(a15, -85)
            .set(a16, -85)
            .set(edge, 0)
            .set(morph, 0);
        p.add("Glass steps").set(edge, 100).set(morph, 100).set(twist, 90);
        p.add("Hinges").set(morph, 53).set(twist, -155).set(edge, 75);
    }
};
