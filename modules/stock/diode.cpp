// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// One forward junction per polarity. For x >= 0, solve
//   x = v + R Is (exp(v / nVt) - 1).
// Calibrate Is at 1 mA. Write the resistor drop in terms of the positive
// root of w + log(w) = z so even a hard-driven input needs no huge exp.
double forwardVoltage(double x, double knee, double resistance) {
    if (x <= 0.0) return 0.0;
    const double thermal = 0.04;
    const double drop = resistance / (exp(knee / thermal) - 1.0);
    const double z = (x + drop) / thermal + log(drop / thermal);
    double w = z > 1.0 ? z - log(z) : exp(z);
    if (z > -16.0) {
        for (int k = 0; k < 4; ++k) {
            const double residual = w + log(w) - z;
            const double slope = w + 1.0;
            w -= w * residual * slope / (slope * slope + 0.5 * residual);
        }
    }
    return clamp(x + drop - thermal * w, 0.0, x);
}
double junction(double x, double knee, double imbalance, double r) {
    if (x < 0.0) return -forwardVoltage(-x, knee * (1.0 - imbalance), r);
    return forwardVoltage(x, knee * (1.0 + imbalance), r);
}
struct Diode : Module {
    static constexpr ModuleInfo info = {
        .name = "Diode Pair",
        .id = "com.suppleaudio.rack.diode",
        .vendor = "Supple Audio",
        .description = "Clip each polarity with a different diode and patch out the conduction.",
        .tags = {"circuit", "distortion", "shaper"}};

    Param drive = decibels("Drive", -24, 36, 6).smoothed(8).help("Gain into the series resistor.");
    Param knee =
        continuous("Volts", 0.14, 1.6, 0.62)
            .smoothed(8)
            .help("Forward voltage of each diode at 1 mA. Drag the curve vertically to adjust.");
    Param skew =
        percent("Skew", 0, -60, 60)
            .smoothed(8)
            .help("Raise one forward voltage and lower the other. Drag horizontally on the curve.");
    Param resistance =
        continuous("R kOhm", 0.1, 100, 1)
            .curved(Curve::Log)
            .smoothed(8)
            .help("Series resistance in kilohms. Higher values round the knee sooner.");
    Param trim =
        decibels("Trim", -36, 12, 0).smoothed(8).help("Audio output level after clipping.");
    Param oversample = toggle("4x", false)
                           .help(
                               "Run the junctions at four times the project rate. Leave off "
                               "between 4x Send and Return.");

    Input in = audioIn("In").help(
        "One unit is one volt. Unfiltered at native rate for use inside a 4x bus.");
    Output out = audioOut("Out").help("Voltage across the diode pair, after Trim.");
    Output load = unipolarOut("Load").help(
        "Absolute resistor current. One milliamp or more reads 1. Try feeding a power supply.");

    Array<Oversampler, 16> stages;
    bool high = false;
    Shared<double> point;
    void prepare() {
        for (auto& s : stages) s.prepare(4);
    }
    void process(int frames) {
        if (high && !oversample.on())
            for (auto& s : stages) s.clear();
        high = oversample.on();
        for (int c = 0; c < channels(); ++c) {
            auto& s = stages[c];
            for (int i = 0; i < frames; ++i) {
                const double x = clamp(in[c][i], -8.0, 8.0) * dbToGain(drive.at(i, c));
                const double v = knee.at(i, c);
                const double r = resistance.at(i, c);
                const double d = skew.at(i, c);
                double y = 0.0;
                double current = 0.0;
                if (high) {
                    s.up(x);
                    for (int k = 0; k < 4; ++k) {
                        const double a = s.sample(k);
                        const double b = junction(a, v, d, r);
                        current += 0.25 * abs(a - b) / r;
                        s.set(k, b);
                    }
                    y = s.down();
                } else {
                    y = junction(x, v, d, r);
                    current = abs(x - y) / r;
                }
                out[c][i] = y * dbToGain(trim.at(i, c));
                load[c][i] = min(1.0, current);
            }
        }
        point.set(in[0][frames - 1]);
    }
    void factoryPatches(Patches& p) {
        p.add("Soft germanium").set(knee, 0.28).set(trim, 6).set(resistance, 4.7);
        p.add("Unequal pair").set(skew, 35).set(knee, 0.64).set(drive, 15).set(trim, -1);
        p.add("Red lights").set(knee, 1.5).set(drive, 18).set(trim, -5);
    }
    void panel(Panel& p) {
        p.size(178, 286);
        p.display(9, 32, 160, 74);
        p.knob(drive, 36, 134);
        p.knob(knee, 89, 134);
        p.knob(skew, 142, 134);
        p.knob(resistance, 36, 197);
        p.knob(trim, 89, 197);
        p.toggle(oversample, 121, 187, 42, 20);
        p.input(in, 36, 252);
        p.output(out, 89, 252);
        p.output(load, 142, 252);
    }
    double plot(double x) {
        const double y =
            junction(x * dbToGain(drive.value()), knee.value(), skew.value(), resistance.value());
        return 69 - 32 * clamp(y * dbToGain(trim.value()), -1.0, 1.0);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(9, 32, 160, 74, 5);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(14, 69, 164, 69);
        g.strokeLine(89, 36, 89, 102);
        g.setStroke(Theme::accent, 1.8);
        g.beginPath();
        g.moveTo(14, plot(-1.0));
        for (int k = 1; k <= 100; ++k) g.lineTo(14 + 1.5 * k, plot(k * 0.02 - 1.0));
        g.stroke();
        g.fillStyle(Theme::accent2);
        const double x = clamp(point.get(), -1.0, 1.0);
        g.fillCircle(89 + x * 75, plot(x), 3.5);
    }
    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) {
            dragging = p.over(9, 32, 160, 74);
            if (dragging && p.doubleClick()) {
                knee.reset();
                skew.reset();
            }
        }
        if (dragging && p.action() == PointerAction::Drag) {
            const double speed = p.shift() ? 0.001 : 0.01;
            knee.edit(knee.value() - p.dy() * speed);
            skew.edit(skew.value() * 100.0 + p.dx() * 100.0 * speed);
        }
        if (p.action() == PointerAction::Release) dragging = false;
    }
};
