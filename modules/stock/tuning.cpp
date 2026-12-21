// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Tuning : Module {
    static constexpr ModuleInfo info = {
        .name = "Equal Divisions",
        .id = "com.suppleaudio.rack.tuning",
        .vendor = "Supple Audio",
        .description =
            "Divide any period into equal steps and play it by pitch or one key per step.",
        .tags = {"pitch", "tuning", "microtonal", "edo"}};

    Param steps = integer("Steps", 1, 96, 19)
                      .in("Tuning")
                      .help(
                          "Number of equal divisions per period. Twelve per octave gives ordinary "
                          "semitones.");
    Param period =
        choice("Period", {"Octave", "Fifth", "Tritave", "Custom"}, 0)
            .in("Tuning")
            .help("Repeat at a frequency ratio of 2 to 1, 3 to 2, 3 to 1 or a custom distance.");
    Param custom =
        cents("Custom", 100, 2400, 1200)
            .in("Tuning")
            .activeWhen(period, {"Custom"})
            .help("Size of the custom period in cents, from one semitone to two octaves.");
    Param mapping = choice("Input", {"Nearest", "Keys", "Glide"}, 0)
                        .in("Playing")
                        .help(
                            "Nearest snaps pitch to a division. Keys assigns each semitone to one "
                            "step. Glide keeps the bends between those keys.");
    Param shift = integer("Shift", -48, 48, 0)
                      .in("Playing")
                      .help("Transpose by whole divisions after mapping.");
    Param fine =
        cents("Fine", -100, 100, 0).in("Playing").help("Fine adjustment in cents after tuning.");

    Input in = pitchIn("In").help("One pitch per channel in octaves from C4.");
    Input strike = gateIn("Strike").help(
        "Pass note gates while tuning continuously. Open triggers once per change of step.");
    Input touch = unipolarIn("Touch").normal(0.8).help("Velocity per voice, normally 0.8.");
    Input root = pitchIn("Root").help("The key and pitch at step zero, in octaves from C4.");
    Output pitch = pitchOut("Pitch").help(
        "The tuned pitch. Feed an oscillator directly to hear fractional semitones.");
    Output gate = gateOut("Gate").help("Strike or a 1 ms pulse at each new step.");
    Output velocity = unipolarOut("Vel").help("Touch limited to the range from 0 to 1.");
    Output next = pitchOut("Next").help("One equal division above Pitch.");
    Output phase = phaseOut("Phase").help(
        "Position within this period from 0 to just under 1, wrapping below the root too.");
    Output difference =
        pitchOut("Move").help("How far tuning moves the original pitch, in signed octaves.");

    double span(int kind, double distance) {
        if (kind == 1) return log2(1.5);
        if (kind == 2) return log2(3.0);
        return kind == 3 ? distance / 1200.0 : 1.0;
    }

    struct Voice {
        Trigger key;
        Pulse pulse;
        int previous = 0;
        bool ready = false;
    };
    Array<Voice, 16> voices;
    int previousWidth = 0;
    Shared<double> cursor;
    Shared<double> correction;
    Shared<int> division;
    Shared<int> stepOffset;
    Shared<double> spanOffset;

    void process(int frames) {
        if (channels() < previousWidth) {
            Voice released;
            for (int c = channels(); c < previousWidth; ++c) voices[c] = released;
        }
        previousWidth = channels();
        const bool played = strike.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const int count = roundToInt(steps.at(i, c));
                const double unit = span(roundToInt(period.at(i, c)), custom.at(i, c)) / count;
                const double origin = root[c][i];
                const double x = in[c][i] - origin;
                const int mode = roundToInt(mapping.at(i, c));
                const double raw = mode == 0 ? x / unit : x * 12.0;
                const double index =
                    (mode == 2 ? raw : floor(raw + 0.5 + 1.0e-10)) + roundToInt(shift.at(i, c));
                const double value = origin + index * unit + fine.at(i, c) / 1200.0;
                const int key = floorToInt(index + 0.5);
                v.key.rose(strike[c][i]);
                if (!played && (!v.ready || key != v.previous)) v.pulse.fire();
                v.previous = key;
                v.ready = true;
                const double position = index / count;
                pitch[c][i] = value;
                const double trigger = v.pulse.next();
                gate[c][i] = played ? (v.key.high() ? 1.0 : 0.0) : trigger;
                velocity[c][i] = clamp(touch[c][i], 0.0, 1.0);
                next[c][i] = value + unit;
                phase[c][i] = position - floor(position);
                difference[c][i] = value - in[c][i];
                if (c == 0 && i == frames - 1) {
                    cursor.set(position - floor(position));
                    correction.set((value - in[c][i]) * 1200.0);
                    division.set(count);
                    stepOffset.set(count - steps.index());
                    spanOffset.set(unit * count - span(period.index(), custom.value()));
                }
            }
        }
    }

    void panel(Panel& p) {
        p.size(264, 320);
        p.display(8, 32, 248, 78);
        p.choice(period, 10, 119, 116, 23);
        p.choice(mapping, 138, 119, 116, 23);
        p.knob(steps, 36, 173);
        p.knob(custom, 100, 173);
        p.knob(shift, 164, 173);
        p.knob(fine, 228, 173);
        p.input(in, 36, 228);
        p.input(strike, 100, 228);
        p.input(touch, 164, 228);
        p.input(root, 228, 228);
        p.output(pitch, 27, 282);
        p.output(gate, 69, 282);
        p.output(velocity, 111, 282);
        p.output(next, 153, 282);
        p.output(phase, 195, 282);
        p.output(difference, 237, 282);
    }
    void draw(Canvas& g) {
        const int n = clamp(steps.index() + stepOffset.get(), 1, 96);
        const double centsWide = clamp(
            1200.0 * (span(period.index(), custom.value()) + spanOffset.get()), 100.0, 2400.0);
        g.shadedWell(8, 32, 248, 78, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        g.strokeLine(20, 74, 244, 74);
        for (int k = 0; k <= n; ++k) {
            const double x = 20.0 + 224.0 * k / n;
            g.setStroke(Theme::modulation, 1);
            g.strokeLine(x, 73, x, k == 0 || k == n ? 54 : 60);
        }
        for (int k = 0; k <= 24; ++k) {
            if (k * 100.0 > centsWide) break;
            const double x = 20.0 + 224.0 * k * 100.0 / centsWide;
            g.setStroke(Theme::textMuted, 1);
            g.strokeLine(x, 75, x, 82);
        }
        const double offset = shift.index() * 1.0 / n;
        const double point = division.get() == n ? cursor.get() : offset - floor(offset);
        g.fillStyle(Theme::accent);
        g.fillCircle(20 + 224.0 * point, 69, 3.5);
        g.monoFont(10);
        g.fillStyle(Theme::text);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillText(format("%d equal steps", n), 84, 46);
        g.fillText(format("%.2f ct", centsWide / n), 199, 46);
        g.fillStyle(Theme::textMuted);
        g.fillText("100 ct marks", 71, 95);
        g.fillStyle(Theme::accent);
        const double delta =
            division.get() == n ? correction.get() : shift.index() * centsWide / n + fine.value();
        g.fillText(format("%+.2f ct", delta), 194, 95);
    }
    void factoryPatches(Patches& p) {
        p.add("Quarter tone keyboard").set(steps, 24).set(mapping, 1);
        p.add("Thirteen to the tritave").set(steps, 13).set(period, 2).set(mapping, 1);
        p.add("Stretched octaves").set(steps, 12).set(period, 3).set(custom, 1215).set(mapping, 2);
        p.add("Fifth in seven").set(steps, 7).set(period, 1);
    }
};
