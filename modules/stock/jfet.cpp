// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A series resistor feeds an n-channel JFET shunt. At each end of the
// channel, the positive part of the local gate overdrive stores charge.
// The difference of its squares gives the current in mA. Voltages are
// in V, resistances in kOhm. Reversing polarity exchanges the two ends.
//
// x = v + r * (positive(t + a*v)^2 - positive(t - (1-a)*v)^2)
// r = R * Idss / Voff^2. Solve the monotone load line in closed form,
// using the positive root that avoids subtracting two close numbers.
double loadedVoltage(double x, double t, double a, double r) {
    if (t <= 0.0) {
        if (t + a * x <= 0.0) return x;
        const double start = -t / a;
        const double excess = x - start;
        return start + 2.0 * excess / (1.0 + sqrt(1.0 + 4.0 * r * a * a * excess));
    }
    double b = 1.0 + 2.0 * r * t;
    double q = r * (2.0 * a - 1.0);
    double u = x;
    // In saturation only the charge at the near end contributes.
    if (a < 1.0) {
        const double knee = t / (1.0 - a);
        if (x > knee * (1.0 + r * knee)) {
            b = 1.0 + 2.0 * r * t * a;
            q = r * a * a;
            u -= r * t * t;
        }
    }
    return 2.0 * u / (b + sqrt(max(0.0, b * b + 4.0 * q * u)));
}

struct Jfet : Module {
    static constexpr ModuleInfo info = {
        .name = "JFET Shunt",
        .id = "com.suppleaudio.rack.jfet",
        .vendor = "Supple Audio",
        .description =
            "Pull a signal to ground with a JFET. Feed a follower into CV for compression.",
        .tags = {"circuit", "transistor", "vca", "compressor"}};

    Param bias = continuous("Bias V", -12, 0, -2.2)
                     .smoothed(5)
                     .in("Gate")
                     .help(
                         "Gate voltage at zero CV. Drag across the chart to choose where "
                         "attenuation begins.");
    Param sweep = continuous("Span V", -8, 8, 2.2)
                      .smoothed(5)
                      .in("Gate")
                      .help(
                          "Volts added to Bias per unit CV. Positive values turn the signal down "
                          "as CV rises.");
    Param bridge = percent("Track", 100)
                       .smoothed(5)
                       .in("Gate")
                       .help(
                           "At 100% half the signal tracks onto the gate, cancelling even "
                           "harmonics. Lower for grit.");
    Param pinch = continuous("Off V", 0.25, 6, 2)
                      .smoothed(5)
                      .in("Device")
                      .help(
                          "Magnitude of the negative gate voltage that pinches off the current at "
                          "small signals.");
    Param current = continuous("Idss mA", 0.1, 30, 4)
                        .curved(Curve::Log)
                        .smoothed(5)
                        .in("Device")
                        .help(
                            "Saturation current in milliamps at zero gate bias. Higher values give "
                            "more range.");
    Param series = continuous("R kOhm", 0.1, 100, 4.7)
                       .curved(Curve::Log)
                       .smoothed(5)
                       .in("Device")
                       .help("Series resistor in kilohms. Together with the FET it sets the gain.");
    Param volts = continuous("Volts", 0.01, 8, 0.2)
                      .curved(Curve::Log)
                      .smoothed(5)
                      .in("Device")
                      .help(
                          "Voltage at full scale, compensated on the way out. Low for clean gain, "
                          "high for distortion.");
    Input in = audioIn("In").help("Signal before the resistor. Accepts audio and DC.");
    Input cv =
        cvIn("CV").help("Gate control added to Bias through Span. Gate bias stops at zero volts.");
    Output out = audioOut("Out").help("Signal across the JFET. Full level when it is cut off.");
    Output drop = audioOut("Drop").help("Signal across the resistor. Add to Out to recover In.");
    Output gain =
        unipolarOut("Gain").help("Small-signal gain at the current bias, before distortion.");

    Shared<double> last;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double x = clamp(in[c][i], -32.0, 32.0);
                const double scale = volts.at(i, c);
                const double p = pinch.at(i, c);
                const double r = series.at(i, c) * current.at(i, c) / (p * p);
                const double t = p + min(0.0, bias.at(i, c) + sweep.at(i, c) * cv[c][i]);
                const double mix = 0.5 * bridge.at(i, c);
                const double a = x < 0.0 ? 1.0 - mix : mix;
                const double v = loadedVoltage(abs(x) * scale, t, a, r);
                const double y = sign(x) * v / scale;
                out[c][i] = y;
                drop[c][i] = x - y;
                gain[c][i] = 1.0 / (1.0 + 2.0 * r * max(0.0, t));
            }
        last.set(cv[0][frames - 1]);
    }
    void factoryPatches(Patches& p) {
        p.add("Envelope duck").set(bias, -2.4).set(sweep, 3).set(volts, 0.04);
        p.add("Open with velocity").set(bias, 0).set(sweep, -2.25).set(series, 47).set(volts, 0.05);
        p.add("One-sided fuzz").set(bias, -2.1).set(volts, 3.2).set(bridge, 0);
    }
    void panel(Panel& p) {
        p.size(226, 291);
        p.display(8, 32, 210, 88);
        p.knob(bias, 33, 147);
        p.knob(sweep, 86, 147);
        p.knob(bridge, 140, 147);
        p.knob(volts, 193, 147);
        p.knob(pinch, 33, 207);
        p.knob(current, 86, 207);
        p.knob(series, 140, 207);
        p.input(cv, 193, 207);
        p.input(in, 33, 258);
        p.output(out, 86, 258);
        p.output(drop, 140, 258);
        p.output(gain, 193, 258);
    }
    double dbAt(double control) {
        const double p = pinch.value();
        const double r = series.value() * current.value() / (p * p);
        const double t = p + min(0.0, bias.value() + sweep.value() * control);
        return gainToDb(1.0 / (1.0 + 2.0 * r * max(0.0, t)));
    }
    double ordinate(double x) { return 42 - max(-48.0, dbAt(x)) * 1.125; }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 210, 88, 5);
        g.setStroke(Theme::lineLit, 1);
        for (int k = 0; k < 5; ++k) {
            g.strokeLine(16, 42 + 13.5 * k, 210, 42 + 13.5 * k);
            g.strokeLine(16 + 48.5 * k, 42, 16 + 48.5 * k, 96);
        }
        g.setStroke(Theme::accent, 2);
        g.beginPath();
        g.moveTo(16, ordinate(0));
        for (int k = 1; k <= 97; ++k) g.lineTo(16 + 2 * k, ordinate(k / 97.0));
        g.stroke();
        const double active = last.get();
        const double x = clamp(active, 0.0, 1.0);
        g.fillStyle(Theme::accent2);
        g.fillCircle(16 + 194 * x, ordinate(x), 3.5);
        g.monoFont(10);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.fillText("0 CV", 15, 108);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText("1 CV", 211, 108);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(Theme::text);
        g.fillText(format("%.1f dB", dbAt(active)), 113, 108);
    }
    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) {
            dragging = p.over(8, 32, 210, 88);
            if (dragging && p.doubleClick()) {
                bias.reset();
                dragging = false;
            }
        }
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            bias.edit(clamp(-pinch.value() - sweep.value() * clamp((p.x() - 16) / 194, 0.0, 1.0),
                            -12.0, 0.0));
        if (p.action() == PointerAction::Release) dragging = false;
    }
};
