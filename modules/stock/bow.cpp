// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A string under a moving bow. The friction curve rises to a maximum
// at the breakaway speed and weakens during a slide. This lets a steady
// stroke feed energy back to the string through the bowing point.
struct Partial {
    double x = 0.0, y = 0.0;
    double re = 0.0, im = 0.0, bx = 0.0, by = 0.0;
    double freeX = 0.0, freeY = 0.0;
    double contact = 0.0, pickup = 0.0, sensitivity = 0.0;
};

struct BowedString {
    Array<Partial, 8> modes;
    Trigger edge;
    Random rng;
    double level = 0.0, pressure = 0.0, staticForce = 0.0;
    double lastStep = 0.0, lastPoint = 0.0, lastLoss = 0.0;
    double compliance = 0.0;
    double scale = 1.0;
    int tick = 0;

    void tune(double step, double point, double damping) {
        if (step == lastStep && point == lastPoint && damping == lastLoss) return;
        lastStep = step;
        lastPoint = point;
        lastLoss = damping;
        compliance = 0.0;
        for (int j = 0; j < 8; ++j) {
            const int n = j + 1;
            auto& m = modes[j];
            const double limit = clamp((0.46 - step * n) / 0.1, 0.0, 1.0);
            const double w = twoPi * step;
            const double decay = exp(-w * damping * (1.0 + 0.16 * (n * n - 1)));
            m.re = decay * cos(w * n) * limit;
            m.im = decay * sin(w * n) * limit;
            m.contact = limit * m.sensitivity * sin(pi * point * n);
            // Trapezoidal integration of the contact force on each mode.
            m.bx = 0.5 * w * m.contact * (1.0 + m.re);
            m.by = 0.5 * w * m.contact * m.im;
            compliance += 0.5 * m.contact * m.bx;
        }
    }

    double freeSpeed() {
        double speed = 0.0;
        for (int j = 0; j < 8; ++j) {
            auto& m = modes[j];
            m.freeX = scale * (m.re * m.x - m.im * m.y);
            m.freeY = scale * (m.im * m.x + m.re * m.y);
            speed += 0.5 * (scale * m.x + m.freeX) * m.contact;
        }
        return speed;
    }

    double move(double force) {
        double sound = 0.0, energy = 0.0;
        for (int j = 0; j < 8; ++j) {
            auto& m = modes[j];
            m.x = m.freeX + m.bx * force;
            m.y = m.freeY + m.by * force;
            sound += m.x * m.pickup;
            energy += m.x * m.x + m.y * m.y;
        }
        scale = 1.0 / sqrt(max(1.0, energy));
        return 0.86 * sound * scale;
    }

    // Solve for relative speed at the center of the sample. Using
    // the previous frame's force would add a pitch-dependent delay.
    double slide(double velocity, double weight, double grip) {
        double u = velocity;
        const double k = weight * compliance;
        for (int j = 0; j < 3; ++j) {
            const double q = u * u / (grip * grip);
            const double g = k / (1.0 + q);
            u -= (u + g * u - velocity) / (1.0 + g * (1.0 - q) / (1.0 + q));
        }
        return u;
    }
};

struct Bow : Module {
    static constexpr ModuleInfo info = {
        .name = "Friction Bow",
        .id = "com.suppleaudio.rack.bow",
        .vendor = "Supple Audio",
        .description = "Bow a string and send the changing friction force into another resonator.",
        .tags = {"instrument", "string", "bowed", "exciter"}};

    Param tune = semitones("Tune", -36, 24, 0)
                     .in("String")
                     .help("Transpose in semitones. Range 24 Hz to 18% of the sample rate.");
    Param point =
        percent("Point", 23, 5, 50)
            .smoothed(5)
            .in("String")
            .help("Bow position from bridge to midpoint. Play closer to the bridge for harmonics.");
    Param loss = percent("Loss", 50)
                     .smoothed(4)
                     .in("String")
                     .help("String damping. A heavy mute can stop the stroke from sustaining.");
    Param speed =
        percent("Speed", 60, -100, 100)
            .smoothed(6)
            .in("Stroke")
            .help("Stroke speed and direction. A slow or stationary bow holds the string still.");
    Param weight =
        percent("Weight", 60)
            .smoothed(6)
            .in("Stroke")
            .help("Press the hair against the string. Light pressure allows it to slip.");
    Param rosin = percent("Rosin", 50)
                      .smoothed(5)
                      .in("Stroke")
                      .help("Raise the relative speed at which friction gives way.");
    Param grain = percent("Grain", 6)
                      .smoothed(5)
                      .in("Stroke")
                      .help("Introduce small irregularities into the bow speed.");

    Input pitch = pitchIn("Pitch").help("String pitch in octaves from C4 before Tune.");
    Input gate =
        gateIn("Gate").help("Hold to bow. Without Gate a Motion or Press cable engages the bow.");
    Input motion = cvIn("Motion").normal(1.0).help("Signed multiplier for Speed. Normally 1.");
    Input press = unipolarIn("Press").normal(1.0).help(
        "Continuous pressure as a fraction of Weight. Normally 1.");
    Input in = audioIn("In").help(
        "Vibrate the string at Point with external sound, with or without the bow.");
    Output out = audioOut("Out").help("The string's motion at a fixed pickup.");
    Output force = audioOut("Force").help("Changing friction force, ready to excite another body.");
    Output slip = cvOut("Slip").help("Signed speed of the bow relative to the string.");

    Array<BowedString, 16> strings;
    double rise = 0.0, dc = 0.0;

    void prepare() {
        rise = 1.0 - exp(-1.0 / (0.008 * sampleRate()));
        dc = 1.0 - exp(-twoPi * 18.0 / sampleRate());
        for (int c = 0; c < 16; ++c) {
            auto& v = strings[c];
            v.rng.seed(seed() + 4549 * c);
            for (int j = 0; j < 8; ++j) {
                const double n = j + 1.0;
                v.modes[j].pickup = sin(pi * 0.37 * n) / n;
                v.modes[j].sensitivity = pow(n, -0.65);
            }
        }
    }

    void process(int frames) {
        const bool continuous = motion.connected() || press.connected();
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& v = strings[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(gate[c][i]);
                const bool active = gate.connected() ? v.edge.high() : continuous;
                if (v.tick == 0 || restart) {
                    const double oct = pitch[c][i] + tune.at(i, c) / 12.0;
                    const double hz =
                        clamp(261.6255653005986 * exp2(clamp(oct, -24.0, 16.0)), 24.0, 0.18 * sr);
                    v.tune(hz / sr, point.at(i, c), 0.003 + 0.014 * loss.at(i, c));
                }
                v.tick = (v.tick + 1) % 8;
                v.level += rise * ((active ? 1.0 : 0.0) - v.level);
                const double load = active ? clamp(press[c][i], 0.0, 1.0) : 0.0;
                v.pressure += rise * (load - v.pressure);
                const double friction = 2.7 * v.pressure * weight.at(i, c);
                const double fuzz = 1.0 + 0.06 * v.rng.bipolar() * grain.at(i, c);
                const double hand =
                    0.32 * speed.at(i, c) * clamp(motion[c][i], -1.0, 1.0) * fuzz * v.level;
                const double source = clamp(in[c][i], -4.0, 4.0) * 0.18;
                const double velocity = v.freeSpeed();
                const double grip = 0.045 + 0.06 * rosin.at(i, c);
                const double u = v.slide(hand - velocity - source * v.compliance, friction, grip);
                const double drag = friction * u / (1.0 + u * u / (grip * grip));
                v.staticForce += dc * (drag - v.staticForce);
                out[c][i] = v.move(drag + source);
                force[c][i] = 3.0 * (drag - v.staticForce);
                slip[c][i] = clamp(2.0 * u, -1.0, 1.0);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Slow stroke").set(speed, 38).set(weight, 71).set(rosin, 22).set(point, 34);
        p.add("Near the bridge").set(point, 12).set(speed, 51).set(weight, 82).set(loss, 18);
        p.add("Reverse grain").set(speed, -68).set(weight, 70).set(grain, 65);
    }
};
