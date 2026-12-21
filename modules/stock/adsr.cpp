// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A rational curve has an inexpensive inverse. That gives a retrigger an
// exact place to rejoin a curved attack from the current level.
double ease(double t, double bend) { return t / (t + (1.0 - t) * exp2(-4.0 * bend)); }

enum class Part { Silent, Rise, Fall, Hold, Tail };

struct AdsrContour : Module {
    static constexpr ModuleInfo info = {
        .name = "ADSR",
        .id = "com.suppleaudio.rack.adsr",
        .vendor = "Supple Audio",
        .description =
            "A curved envelope generator for held notes, single hits and repeating contours.",
        .tags = {"modulation", "envelope", "velocity", "adsr"}};

    Param attack =
        milliseconds("Attack", 0.5, 20000, 5)
            .in("Shape")
            .help("Time from silence to the velocity peak in ms. Drag the peak to set it.");
    Param decay =
        milliseconds("Decay", 1, 20000, 300)
            .in("Shape")
            .help("Time from peak to Sustain in ms. Drag the second point left or right.");
    Param sustain =
        percent("Sustain", 60)
            .smoothed(5)
            .in("Shape")
            .help("Held level as a percentage of the peak. Drag the second point up or down.");
    Param release = milliseconds("Release", 1, 20000, 400)
                        .in("Shape")
                        .help("Time to return to zero in ms. Drag the last point to set it.");
    Param attackCurve =
        percent("A Curve", 20, -100, 100)
            .in("Curves")
            .help("Positive starts quickly, negative swells late. Zero is a straight attack.");
    Param decayCurve =
        percent("D Curve", 60, -100, 100)
            .in("Curves")
            .help(
                "Positive drops quickly, negative lingers at the peak. Zero is a straight decay.");
    Param releaseCurve =
        percent("R Curve", 60, -100, 100)
            .in("Curves")
            .help("Positive leaves a quiet tail, negative fades late. Zero is a straight release.");
    Param mode = choice("Mode", {"Gated", "Triggered", "Looping"}, 0)
                     .in("Playback")
                     .help(
                         "Gated holds until gate off. Triggered plays a full hit. Looping repeats "
                         "while high or unplugged.");

    Input gate =
        gateIn("Gate").help("Rise at 0.5 to start, fall below 0.25 to release a gated note.");
    Input retrigger = gateIn("Retrig").help(
        "Restart from the current level on a rise. Gated mode needs Gate high.");
    Input velocity = unipolarIn("Vel").normal(1.0).help(
        "Peak from 0 to 1, captured at every start. Defaults to 1.");
    Output envelope = unipolarOut("Env").help("The envelope from zero to the captured velocity.");
    Output inverted = unipolarOut("Inverse").help("One minus Env, for complementary fades.");
    Output endOfCycle = gateOut("End").help("A 1 ms pulse when the release ends, even in a loop.");

    struct Note {
        Trigger key;
        Trigger repeat;
        Pulse end;
        Part part = Part::Silent;
        double t = 0.0;
        double value = 0.0;
        double peak = 1.0;
    };
    Array<Note, 16> note;
    Shared<int> section;
    Shared<double> progress;
    Shared<double> amplitude;

    // Move a fraction of the remaining distance, so even a changing curve
    // cannot move a stage backwards or jump to a new starting level.
    bool advance(Note& v, double ms, double bend, double destination) {
        const double step = 1000.0 / (ms * sampleRate());
        const double next = v.t + step;
        if (next >= 1.0 - 1e-9) {
            v.value = destination;
            v.t = 0.0;
            return true;
        }
        const double divisor = next + (1.0 - next) * exp2(-4.0 * bend);
        const double share = step / ((1.0 - v.t) * divisor);
        v.value = lerp(v.value, destination, clamp(share, 0.0, 1.0));
        v.t = next;
        return false;
    }

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Note& v = note[c];
            for (int i = 0; i < frames; ++i) {
                const int style = roundToInt(mode.at(i, c));
                const bool keyOn = v.key.rose(gate[c][i]);
                const bool restart = v.repeat.rose(retrigger[c][i]);
                const bool cycle = style == 2 && (v.key.high() || !gate.connected());
                const bool play = keyOn || (restart && (style != 0 || v.key.high())) ||
                                  (cycle && v.part == Part::Silent);
                if (play) {
                    v.peak = clamp(velocity[c][i], 0.0, 1.0);
                    v.part = Part::Rise;
                    v.t = v.peak > v.value ? ease(v.value / v.peak, -attackCurve.at(i, c)) : 0.0;
                } else if (v.part != Part::Silent && v.part != Part::Tail &&
                           ((style == 0 && !v.key.high()) ||
                            (v.part == Part::Hold && style != 0))) {
                    v.part = Part::Tail;
                    v.t = 0.0;
                }

                if (v.part == Part::Rise) {
                    if (advance(v, attack.at(i, c), attackCurve.at(i, c), v.peak))
                        v.part = Part::Fall;
                } else if (v.part == Part::Fall) {
                    if (advance(v, decay.at(i, c), decayCurve.at(i, c), v.peak * sustain.at(i, c)))
                        v.part = style == 0 ? Part::Hold : Part::Tail;
                } else if (v.part == Part::Hold) {
                    v.value = v.peak * sustain.at(i, c);
                } else if (v.part == Part::Tail) {
                    if (advance(v, release.at(i, c), releaseCurve.at(i, c), 0.0)) {
                        v.part = Part::Silent;
                        v.end.fire();
                    }
                }
                envelope[c][i] = v.value;
                inverted[c][i] = 1.0 - v.value;
                endOfCycle[c][i] = v.end.next();
            }
        }
        section.set(static_cast<int>(note[0].part));
        progress.set(note[0].t);
        amplitude.set(note[0].value);
    }

    void factoryPatches(Patches& p) {
        p.add("Pluck")
            .set(attack, 1.2)
            .set(decay, 290)
            .set(sustain, 0)
            .set(release, 130)
            .set(decayCurve, 72);
        p.add("Pad").set(attack, 850).set(decay, 2100).set(sustain, 76).set(release, 2900);
        p.add("Organ").set(attack, 3).set(decay, 19).set(sustain, 100).set(release, 24);
        p.add("Swell").set(attack, 2800).set(attackCurve, -66).set(sustain, 100).set(release, 1600);
        p.add("Drum Hit")
            .set(mode, "triggered")
            .set(attack, 0.5)
            .set(decay, 116)
            .set(sustain, 0)
            .set(release, 4);
        p.add("Breathing Loop")
            .set(mode, "looping")
            .set(attack, 1640)
            .set(attackCurve, -34)
            .set(decay, 1240)
            .set(sustain, 56)
            .set(release, 1700)
            .set(releaseCurve, -15);
    }

    void panel(Panel& p) {
        p.size(264, 334);
        p.display(8, 32, 248, 76);
        p.knob(attack, 33, 136);
        p.knob(decay, 99, 136);
        p.knob(sustain, 165, 136);
        p.knob(release, 231, 136);
        p.knob(attackCurve, 33, 202);
        p.knob(decayCurve, 99, 202);
        p.knob(releaseCurve, 231, 202);
        p.choice(mode, 10, 245, 244, 22);
        p.input(gate, 22, 298);
        p.input(retrigger, 66, 298);
        p.input(velocity, 110, 298);
        p.output(envelope, 154, 298);
        p.output(inverted, 198, 298);
        p.output(endOfCycle, 242, 298);
    }

    double firstX() { return 30.0 + 54.0 * attack.normalized(); }
    double secondX() { return firstX() + 12.0 + 54.0 * decay.normalized(); }
    double sustainWidth() { return mode.index() == 0 ? 29.0 : 0.0; }
    double lastX() { return secondX() + sustainWidth() + 12.0 + 54.0 * release.normalized(); }
    double plateau() { return 98.0 - 54.0 * sustain.value(); }

    void segment(Canvas& g, double x0, double y0, double x1, double y1, double bend) {
        for (int j = 1; j <= 36; ++j) {
            const double t = j / 36.0;
            g.lineTo(lerp(x0, x1, t), lerp(y0, y1, ease(t, bend)));
        }
    }

    void draw(Canvas& g) {
        const double a = firstX();
        const double d = secondX();
        const double s = d + sustainWidth();
        const double r = lastX();
        const double y = plateau();
        g.shadedWell(8, 32, 248, 76, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        for (int j = 0; j < 3; ++j) g.strokeLine(18, 44 + j * 27, 246, 44 + j * 27);
        g.strokeLine(a, 44, a, 98);
        g.strokeLine(d, 44, d, 98);
        g.strokeLine(s, 44, s, 98);
        g.beginPath();
        g.moveTo(18, 98);
        segment(g, 18, 98, a, 44, attackCurve.value());
        segment(g, a, 44, d, y, decayCurve.value());
        g.lineTo(s, y);
        segment(g, s, y, r, 98, releaseCurve.value());
        g.setStroke(Theme::modulation, 2);
        g.stroke();
        g.lineTo(18, 98);
        g.closePath();
        g.fillStyle(Theme::modulation);
        g.globalAlpha(0.13);
        g.fill();
        g.globalAlpha(1);
        g.fillStyle(Theme::accent);
        g.fillCircle(a, 44, 3.5);
        g.fillCircle(d, y, 3.5);
        g.fillCircle(r, 98, 3.5);
        const int k = section.get();
        if (k != 0) {
            const double t = progress.get();
            const double x = k == 1   ? lerp(18.0, a, t)
                             : k == 2 ? lerp(a, d, t)
                             : k == 3 ? (d + s) * 0.5
                                      : lerp(s, r, t);
            g.setStroke(Theme::textMuted, 1);
            g.strokeLine(x, 40, x, 101);
            g.fillStyle(Theme::text);
            g.fillCircle(x, 98 - 54 * amplitude.get(), 3);
        }
    }

    int grip = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) grip = 0;
        if (p.action() == PointerAction::Press) {
            grip = p.within(firstX(), 44, 8)           ? 1
                   : p.within(secondX(), plateau(), 8) ? 2
                   : p.within(lastX(), 98, 8)          ? 3
                                                       : 0;
        }
        if (p.action() != PointerAction::Drag) return;
        if (grip == 1) attack.editNormalized(clamp((p.x() - 30.0) / 54.0, 0.0, 1.0));
        if (grip == 2) {
            decay.editNormalized(clamp((p.x() - firstX() - 12.0) / 54.0, 0.0, 1.0));
            sustain.editNormalized(clamp((98.0 - p.y()) / 54.0, 0.0, 1.0));
        }
        if (grip == 3)
            release.editNormalized(
                clamp((p.x() - secondX() - sustainWidth() - 12.0) / 54.0, 0.0, 1.0));
    }
};
