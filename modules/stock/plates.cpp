// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A simply supported rectangle. The modes are separable products of
// sines. Tension contributes squared wave number to squared frequency,
// bending stiffness contributes its fourth power. Normalize by the (1,1)
// mode so moving from a thin skin to a plate leaves the root in tune.
double shape(int j, double x, double y) {
    return sin((j % 4 + 1) * pi * x) * sin((j / 4 + 1) * pi * y);
}

struct Mode {
    double x = 0.0, y = 0.0;
    double re = 0.0, im = 0.0, force = 0.0, gain = 0.0;
    double left = 0.0, right = 0.0;

    void step(double impulse, double contact) {
        y += impulse * force;
        // Limit stored energy in each mode, keeping its phase. Sustained
        // audio right on a resonance can otherwise build up indefinitely.
        const double energy = x * x + y * y;
        const double scale = energy > 1.0 ? contact / sqrt(energy) : contact;
        const double next = (re * x + im * y) * scale;
        y = (re * y - im * x) * scale;
        x = next;
    }
};

struct Sheet {
    Array<Mode, 16> modes;
    Trigger edge;
    int tick = 0;
    double lastPitch = -1.0, lastRatio = 0.0, lastFlex = 0.0;
    double lastLoss = 0.0, lastTime = 0.0;
    double lastX = 0.0, lastY = 0.0;
    double gainL = 1.0, gainR = 1.0;

    void tune(double fundamental, double aspect, double stiffness, double loss, double time) {
        if (fundamental == lastPitch && aspect == lastRatio && stiffness == lastFlex &&
            loss == lastLoss && time == lastTime)
            return;
        lastPitch = fundamental;
        lastRatio = aspect;
        lastFlex = stiffness;
        lastLoss = loss;
        lastTime = time;
        const double a = aspect * aspect;
        double l = 0.0, r = 0.0;
        for (int j = 0; j < 16; ++j) {
            auto& m = modes[j];
            const int u = j % 4 + 1, v = j / 4 + 1;
            const double q = (u * u + a * v * v) / (1.0 + a);
            const double multiple = sqrt(q * lerp(1.0, q, stiffness));
            const double f = fundamental * multiple;
            const double fade = clamp((0.49 - f) / 0.08, 0.0, 1.0);
            const double radius = exp(-6.907755278982137 * (1.0 + loss * (multiple - 1.0)) / time);
            const double w = twoPi * min(0.49, f);
            m.re = f < 0.49 ? radius * cos(w) : 0.0;
            m.im = f < 0.49 ? radius * sin(w) : 0.0;
            m.gain = fade * fade * (3.0 - 2.0 * fade) / multiple;
            l += abs(m.left) * m.gain;
            r += abs(m.right) * m.gain;
        }
        gainL = 1.0 / max(1.0, l);
        gainR = 1.0 / max(1.0, r);
    }
    void move(double x, double y) {
        if (x == lastX && y == lastY) return;
        lastX = x;
        lastY = y;
        for (int j = 0; j < 16; ++j) modes[j].force = shape(j, x, y);
    }
};

struct Plates : Module {
    static constexpr ModuleInfo info = {
        .name = "Resonant Plate",
        .id = "com.suppleaudio.rack.plates",
        .vendor = "Supple Audio",
        .description =
            "Strike a rectangular surface or play its sixteen resonances with incoming audio.",
        .tags = {"instrument", "modal", "resonator", "percussion"}};

    Param tune = semitones("Tune", -36, 36, 0)
                     .in("Surface")
                     .help("Transpose the lowest resonance by semitones.");
    Param aspect =
        ratio("Aspect", 0.5, 2.5, 1.37)
            .smoothed(8)
            .in("Surface")
            .help("Width divided by height. A square makes exchanged mode pairs coincide.");
    Param stiff = percent("Stiff", 75)
                      .smoothed(8)
                      .in("Surface")
                      .help("Move from a tensioned skin at zero to a rigid plate at 100%.");
    Param decay = milliseconds("Decay", 35, 12000, 1850)
                      .in("Surface")
                      .help("Time in ms for the lowest mode to fade by 60 dB.");
    Param x = percent("Across", 27, 1, 99)
                  .in("Contact")
                  .help("Strike point from left to right. Drag on the surface.");
    Param y = percent("Down", 35, 1, 99)
                  .in("Contact")
                  .help("Strike point from top to bottom. The center cancels even modes.");
    Param loss =
        percent("Loss", 32).in("Contact").help("Damp the higher modes faster than the lowest one.");
    Param drive = decibels("Drive", -30, 30, 0)
                      .smoothed(5)
                      .in("Contact")
                      .help("Force of the external audio input in dB, independent of Strike.");

    Input pitch = pitchIn("Pitch").help("Lowest mode in octaves from C4 before Tune.");
    Input strike = gateIn("Strike").help("A rising edge hits the surface at Across and Down.");
    Input velocity =
        unipolarIn("Vel").normal(1.0).help("Strength sampled on each strike. Normally 1.");
    Input in = audioIn("In").help("Vibrate the same point continuously with audio or an exciter.");
    Input damp =
        unipolarIn("Damp").help("Press on the plate. At 1 it falls by 60 dB in at most 24 ms.");
    Output out = audioOut("Out").help("Pickup near the top left.");
    Output farSide = audioOut("Far").withKey("far").help(
        "Off-center pickup toward the bottom right. Pair with Out for stereo.");
    Output root = audioOut("Root").help("The lowest standing wave by itself.");

    Array<Sheet, 16> sheets;
    SharedArray<double, 16> displacement;

    void prepare() {
        for (int c = 0; c < 16; ++c) {
            for (int j = 0; j < 16; ++j) {
                sheets[c].modes[j].left = shape(j, 0.31, 0.28);
                sheets[c].modes[j].right = shape(j, 0.74, 0.57);
            }
        }
    }

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& s = sheets[c];
            for (int i = 0; i < frames; ++i) {
                const bool hit = s.edge.rose(strike[c][i]);
                if (s.tick == 0 || hit) {
                    const double oct = pitch[c][i] + tune.at(i, c) / 12.0;
                    const double base = 261.6255653005986 * exp2(clamp(oct, -24.0, 16.0)) / sr;
                    s.tune(base, aspect.at(i, c), stiff.at(i, c), loss.at(i, c),
                           sr * 0.001 * decay.at(i, c));
                }
                s.tick = (s.tick + 1) % 8;
                s.move(x.at(i, c), y.at(i, c));
                const double audio =
                    clamp(in[c][i], -8.0, 8.0) * dbToGain(drive.at(i, c)) * (450.0 / sr);
                const double excitation = audio + (hit ? clamp(velocity[c][i], 0.0, 1.0) : 0.0);
                const double touch =
                    exp(-6.907755278982137 * clamp(damp[c][i], 0.0, 1.0) / (0.024 * sr));
                double l = 0.0, r = 0.0;
                for (int j = 0; j < 16; ++j) {
                    auto& m = s.modes[j];
                    m.step(excitation, touch);
                    const double motion = m.x * m.gain;
                    l += m.left * motion;
                    r += m.right * motion;
                }
                out[c][i] = l * s.gainL;
                farSide[c][i] = r * s.gainR;
                root[c][i] = s.modes[0].x * s.modes[0].gain;
            }
        }
        for (int j = 0; j < 16; ++j) {
            const auto& m = sheets[0].modes[j];
            displacement[j] = m.x * m.gain;
        }
    }

    void panel(Panel& p) {
        p.size(248, 372);
        p.display(8, 32, 232, 112);
        p.knob(tune, 37, 171);
        p.knob(aspect, 95, 171);
        p.knob(stiff, 153, 171);
        p.knob(decay, 211, 171);
        p.knob(x, 37, 235);
        p.knob(y, 95, 235);
        p.knob(loss, 153, 235);
        p.knob(drive, 211, 235);
        p.input(pitch, 28, 291);
        p.input(strike, 76, 291);
        p.input(velocity, 124, 291);
        p.input(in, 172, 291);
        p.input(damp, 220, 291);
        p.output(out, 66, 337);
        p.output(farSide, 124, 337);
        p.output(root, 182, 337);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 232, 112, 6);
        // Project the first voice onto a grid. When still, leave a
        // contour of the coupling around the selected strike point.
        Array<double, 96> across;
        Array<double, 4> profile;
        for (int col = 1; col < 24; ++col)
            for (int j = 0; j < 4; ++j) across[4 * col + j] = sin((j + 1) * pi * col / 24.0);
        for (int row = 1; row < 12; ++row) {
            const double v = row / 12.0;
            profile.fill(0.0);
            for (int j = 0; j < 4; ++j) {
                const double height = sin((j + 1) * pi * v);
                for (int k = 0; k < 4; ++k) profile[k] += displacement[4 * j + k] * height;
            }
            for (int col = 1; col < 24; ++col) {
                const double u = col / 24.0;
                double motion = 0.0;
                for (int j = 0; j < 4; ++j) motion += profile[j] * across[4 * col + j];
                const double dx = u - x.value(), dy = v - y.value();
                const double halo = 1.0 / (1.0 + 120.0 * dx * dx + 32.0 * dy * dy);
                const double level = min(1.0, abs(motion) + 0.4 * halo);
                g.fillStyle(motion < 0.0 ? Theme::accent2 : Theme::accent);
                g.globalAlpha(0.22 + 0.78 * level);
                g.fillCircle(16 + u * 216, 40 + v * 96, 0.9 + 2.7 * level);
            }
        }
        g.globalAlpha(1.0);
        g.setStroke(Theme::text, 1.5);
        g.strokeCircle(16 + x.value() * 216, 40 + y.value() * 96, 6);
        g.fillStyle(Theme::modulation);
        g.fillCircle(16 + 0.31 * 216, 40 + 0.28 * 96, 2.5);
        g.fillCircle(16 + 0.74 * 216, 40 + 0.57 * 96, 2.5);
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) dragging = p.over(8, 32, 232, 112);
        if (p.action() == PointerAction::Release) dragging = false;
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            x.editNormalized(clamp(((p.x() - 16) / 216.0 - 0.01) / 0.98, 0.0, 1.0));
            y.editNormalized(clamp(((p.y() - 40) / 96.0 - 0.01) / 0.98, 0.0, 1.0));
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Square tile").set(aspect, 1).set(stiff, 98).set(x, 50).set(y, 50).set(decay, 1050);
        p.add("Bronze sheet")
            .set(aspect, 1.69)
            .set(stiff, 87)
            .set(decay, 5400)
            .set(loss, 12)
            .set(tune, -7);
        p.add("Stretched hide")
            .set(aspect, 1.13)
            .set(stiff, 2)
            .set(decay, 640)
            .set(loss, 76)
            .set(tune, -12);
    }
};
