// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// The source holds its voltage for one sample. Exact RC charging over
// that interval gives one slow output and a complementary AC path.
struct Capacitor : Module {
    static constexpr ModuleInfo info = {
        .name = "Capacitor",
        .id = "com.suppleaudio.rack.capacitor",
        .vendor = "Supple Audio",
        .description = "Couple amp stages, smooth a control or discharge a capacitor on a beat.",
        .tags = {"circuit", "filter", "slew", "rc"}};

    Param resistance = continuous("R kOhm", 0.1, 1000, 100)
                           .curved(Curve::Log)
                           .smoothed(5)
                           .help(
                               "Charging resistance in kilohms. Multiply by nF to get the time "
                               "constant in microseconds.");
    Param capacitance =
        continuous("C nF", 0.1, 10000, 22)
            .curved(Curve::Log)
            .smoothed(5)
            .help("Capacitance in nanofarads. Drag across the graph to tune the analog corner.");
    Input in =
        audioIn("In").help("Source voltage, audio or CV. Connect a constant to charge on command.");
    Input drain = gateIn("Drain").help("Hold high to short the capacitor to ground.");
    Output ac = audioOut("AC").help(
        "Voltage across the resistor. Blocks DC for coupling one gain stage to the next.");
    Output dc = audioOut("Charge").help(
        "Voltage stored on the capacitor, a one-pole low pass. AC plus Charge equals In.");

    Array<double, 16> voltage;
    Array<Trigger, 16> shunt;
    Shared<double> monitor;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            double v = voltage[c];
            for (int i = 0; i < frames; ++i) {
                shunt[c].rose(drain[c][i]);
                const double tau = resistance.at(i, c) * capacitance.at(i, c) * 0.000001;
                const double x = in[c][i];
                v = shunt[c].high() ? 0.0 : v + (x - v) * (1.0 - exp(-1.0 / (tau * sampleRate())));
                dc[c][i] = v;
                ac[c][i] = x - v;
            }
            voltage[c] = v;
        }
        monitor.set(voltage[0]);
    }
    void panel(Panel& p) {
        p.size(140, 248);
        p.display(8, 32, 124, 60);
        p.knob(resistance, 39, 118);
        p.knob(capacitance, 101, 118);
        p.input(in, 39, 172);
        p.input(drain, 101, 172);
        p.output(ac, 39, 214);
        p.output(dc, 101, 214);
    }
    void draw(Canvas& g) {
        const double hz = 1000000.0 / (twoPi * resistance.value() * capacitance.value());
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 124, 60, 4);
        for (int t = 0; t < 2; ++t) {
            g.setStroke(t == 0 ? Theme::accent : Theme::modulation, 1.6);
            g.beginPath();
            for (int n = 0; n <= 56; ++n) {
                const double ratioHz = xToHz(14 + 2 * n, 0.1, 30000.0, 14, 112) / hz;
                const double a = (t == 0 ? ratioHz : 1.0) / sqrt(1.0 + ratioHz * ratioHz);
                if (n == 0)
                    g.moveTo(14, 66 - a * 26);
                else
                    g.lineTo(14 + 2 * n, 66 - a * 26);
            }
            g.stroke();
        }
        g.monoFont(10);
        g.fillStyle(Theme::text);
        if (hz < 1000.0)
            g.fillText(format("%.2f Hz", hz), 14, 84);
        else
            g.fillText(format("%.1f kHz", hz * 0.001), 14, 84);
        g.fillStyle(Theme::lineLit);
        g.fillRect(90, 79, 36, 2);
        g.fillStyle(Theme::modulation);
        g.fillCircle(108 + 17 * clamp(monitor.get(), -1.0, 1.0), 80, 2.8);
    }
    bool tuning = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) tuning = p.over(8, 32, 124, 60);
        if (tuning && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            const double f = xToHz(clamp(p.x(), 14.0, 126.0), 0.1, 30000.0, 14, 112);
            capacitance.edit(1000000.0 / (twoPi * resistance.value() * f));
        }
        if (p.action() == PointerAction::Release) tuning = false;
    }
    void factoryPatches(Patches& p) {
        p.add("Remove DC").set(resistance, 330).set(capacitance, 100);
        p.add("Tight coupling").set(resistance, 47).set(capacitance, 15);
        p.add("Slow charge").set(resistance, 220).set(capacitance, 1000);
    }
};
