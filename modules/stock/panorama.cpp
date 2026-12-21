// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Panorama : Module {
    static constexpr ModuleInfo info = {
        .name = "Panorama",
        .id = "com.suppleaudio.rack.panorama",
        .vendor = "Supple Audio",
        .description = "Place each voice in stereo or move it among four speakers or delay lines.",
        .tags = {"routing", "pan", "stereo", "quad"}};
    Param pan =
        percent("Pan", 0, -100, 100)
            .smoothed(10)
            .help(
                "Horizontal position from left to right. Drag the dot or patch a moving position.");
    Param depth = percent("Back", 0).smoothed(10).help(
        "Move from the front pair to the rear. The stereo pair stays in place.");
    Param spread = percent("Spread", 0, -100, 100)
                       .smoothed(10)
                       .help(
                           "Spread poly voices left to right around Pan. Negative values reverse "
                           "their order.");
    Param level = decibels("Trim", -60, 12, 0)
                      .offAtMin()
                      .smoothed(8)
                      .help("Per-voice level before panning. Reduce when stacking voices.");
    Input in = audioIn("In").help(
        "One sound per channel. For a chord, every output keeps the voices separate.");
    Input orbit = phaseIn("Turn").help(
        "One clockwise turn per ramp, starting at the front. Replaces Pan and Back while patched.");
    Output left = audioOut("L").help("Stereo left at equal power. Independent of Back.");
    Output right = audioOut("R").help("Stereo right at equal power.");
    Output frontL = audioOut("Front L").help("Front left of four equal-power feeds.");
    Output frontR = audioOut("Front R").help("Front right of four equal-power feeds.");
    Output rearL = audioOut("Rear L").help("Rear left of four equal-power feeds.");
    Output rearR = audioOut("Rear R").help("Rear right of four equal-power feeds.");
    SharedArray<double, 16> horiz, vert;
    Shared<int> count;
    void process(int frames) {
        const int n = channels();
        count.set(n);
        for (int c = 0; c < n; ++c) {
            const double offset = n == 1 ? 0.0 : 2.0 * c / (n - 1) - 1.0;
            for (int i = 0; i < frames; ++i) {
                const double phase = twoPi * orbit[c][i];
                const double center = orbit.connected() ? sin(phase) : pan.at(i, c);
                const double x = clamp(center + offset * spread.at(i, c), -1.0, 1.0);
                const double y = orbit.connected() ? 0.5 - 0.5 * cos(phase) : depth.at(i, c);
                const double db = level.at(i, c);
                const double amp = db <= -60.0 ? 0.0 : in[c][i] * dbToGain(db);
                const double l = amp * cos((1 + x) * pi * 0.25);
                const double r = amp * sin((1 + x) * pi * 0.25);
                const double a = cos(y * pi * 0.5), b = sin(y * pi * 0.5);
                left[c][i] = l;
                right[c][i] = r;
                frontL[c][i] = l * a;
                frontR[c][i] = r * a;
                rearL[c][i] = l * b;
                rearR[c][i] = r * b;
                horiz[c] = x;
                vert[c] = y;
            }
        }
    }
    void panel(Panel& p) {
        p.size(212, 296);
        p.display(8, 32, 196, 82);
        p.knob(pan, 31, 141);
        p.knob(depth, 81, 141);
        p.knob(spread, 131, 141);
        p.knob(level, 181, 141);
        p.input(in, 31, 202);
        p.input(orbit, 81, 202);
        p.output(left, 131, 202);
        p.output(right, 181, 202);
        p.output(frontL, 31, 250);
        p.output(frontR, 81, 250);
        p.output(rearL, 131, 250);
        p.output(rearR, 181, 250);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 196, 82, 4);
        g.setStroke(Theme::lineLit, 0.8);
        g.strokeLine(106, 43, 106, 103);
        g.strokeLine(20, 73, 192, 73);
        g.strokeRoundRect(20, 43, 172, 60, 3);
        g.fillStyle(Theme::lineLit);
        for (int k = 0; k < 4; ++k) g.fillCircle(20 + 172 * imod(k, 2), 43 + 60 * idiv(k, 2), 3);
        for (int c = 0; c < max(1, count.get()); ++c) {
            const double x = count.get() == 0 ? pan.value() : horiz[c];
            const double y = count.get() == 0 ? depth.value() : vert[c];
            g.fillStyle(c == 0 ? Theme::accent : Theme::modulation);
            g.fillCircle(106 + 86 * x, 43 + 60 * y, 3.5);
        }
    }
    bool moving = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) moving = p.over(8, 32, 196, 82);
        if (moving && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            pan.edit(100 * (p.x() - 106) / 86);
            depth.edit(100 * (p.y() - 43) / 60);
        }
        if (p.action() == PointerAction::Release) moving = false;
    }
    void factoryPatches(Patches& p) {
        p.add("Voice spread").set(spread, 95).set(level, -9);
        p.add("Rear left").set(pan, -100).set(depth, 100);
    }
};
