// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct PureIntervals : Module {
    static constexpr ModuleInfo info = {
        .name = "Pure Intervals",
        .id = "com.suppleaudio.rack.interval",
        .vendor = "Supple Audio",
        .description =
            "Tune each note to a small frequency ratio above a bass line or the lowest held key.",
        .tags = {"pitch", "interval", "just", "tuning"}};

    Param limit = integer("Limit", 1, 32, 8)
                      .help(
                          "Largest denominator to try within one octave. Four admits the 5 over 4 "
                          "third and 7 over 4 seventh.");
    Param window =
        cents("Window", 0, 80, 40)
            .help("Maximum correction in cents. A note with no ratio this close stays unchanged.");
    Param amount =
        percent("Tune", 100)
            .help("Blend from the played pitch at 0% to the selected pure interval at 100%.");
    Param method = choice("Find", {"Simple", "Closest"}, 0)
                       .help(
                           "Choose the smallest denominator within Window, or the ratio that moves "
                           "the pitch least.");
    Param lock = toggle("Lock", false)
                     .help(
                         "Keep each voice's tuning correction from its Strike, even when the bass "
                         "changes. Bends still pass.");

    Input in = pitchIn("In").help("The notes of a chord on separate channels, in octaves from C4.");
    Input strike = gateIn("Strike").help(
        "Held keys of the chord. Leave open to tune all voices and trigger at each semitone "
        "change.");
    Input touch = unipolarIn("Touch").normal(0.8).help("Velocity of each attack, normally 0.8.");
    Input root = pitchIn("Root").help(
        "Tune against this first channel. Open uses the lowest held note of a chord, or C4 for a "
        "mono melody.");
    Output pitch = pitchOut("Pitch").help(
        "Retuned notes on their original channels. Send directly to an oscillator for pure "
        "intervals.");
    Output gate =
        gateOut("Gate").help("The original note gates, or 1 ms triggers with Strike open.");
    Output velocity = unipolarOut("Vel").help("Touch from each attack, or live with Strike open.");
    Output bend = cvOut("Bend").help(
        "Applied correction per voice, with 1 for a semitone up and -1 for a semitone down.");
    Output bass = pitchOut("Bass").help(
        "The current reference pitch on one cable. Keeps its last value between chords.");
    Output match = gateOut("Match").help("High while this held voice has a ratio within Window.");

    struct Ratio {
        int numerator = 0;
        int denominator = 0;
        double change = 0.0;

        void choose(double gap, int stop, double tolerance, bool closest) {
            const double octave = gap - floor(gap);
            const double target = exp2(octave);
            const double range = exp2(tolerance / 1200.0);
            numerator = 0;
            denominator = 0;
            double best = 2.0;
            for (int d = 1; d <= stop; ++d) {
                // Compare either side in ratio space. The midpoint for cents is geometric.
                const double exact = target * d;
                const int lower = max(1, floorToInt(exact));
                const int n = exact * exact > lower * (lower + 1) ? lower + 1 : lower;
                const double error = max(exact / n, n / exact);
                if (error > range + 1.0e-12 || error >= best - 1.0e-12) continue;
                best = error;
                numerator = n;
                denominator = d;
                if (!closest || best < 1.0 + 1.0e-12) break;
            }
            change = denominator > 0 ? log2(numerator * 1.0 / denominator) - octave : 0.0;
        }
    };
    struct Voice {
        Trigger key;
        Pulse hit;
        Ratio fit;
        bool attack = false;
        bool ready = false;
        int last = 0;
        double gap = 0.0;
        double tolerance = 0.0;
        int stop = 0;
        bool closest = false;
        double shift = 0.0;
        double note = 0.0;
        double strength = 0.0;
    };
    Array<Voice, 16> parts;
    int previousWidth = 0;
    double base = 0.0;
    SharedArray<int, 4> over;
    SharedArray<int, 4> under;
    SharedArray<double, 4> correction;
    Shared<int> live;

    void process(int frames) {
        const int n = max(1, max(max(in.channels(), strike.channels()), touch.channels()));
        if (n < previousWidth) {
            Voice released;
            for (int c = n; c < previousWidth; ++c) parts[c] = released;
        }
        previousWidth = n;
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        bend.setChannels(n);
        match.setChannels(n);
        bass.setChannels(1);
        const bool played = strike.connected();
        for (int i = 0; i < frames; ++i) {
            // Find the whole simultaneous chord before tuning its first voice.
            bool found = false;
            bool snapshot = i == frames - 1;
            for (int c = 0; c < n; ++c) {
                Voice& v = parts[c];
                const bool attack = v.key.rose(strike[c][i]);
                v.attack = attack;
                if (attack) snapshot = true;
                if ((!played || v.key.high()) && (!found || in[c][i] < base)) {
                    base = in[c][i];
                    found = true;
                }
            }
            if (root.connected() || n == 1) base = root[0][i];
            bass[0][i] = base;
            int shown = 0;
            for (int c = 0; c < n; ++c) {
                Voice& v = parts[c];
                const bool on = !played || v.key.high();
                const double raw = in[c][i];
                if (on) {
                    if (!lock.on() || !played || v.attack || !v.ready) {
                        const double gap = raw - base;
                        const int stop = roundToInt(limit.at(i, c));
                        const double tolerance = window.at(i, c);
                        const bool closest = method.at(i, c) >= 0.5;
                        if (!v.ready || v.gap != gap || v.stop != stop ||
                            v.tolerance != tolerance || v.closest != closest) {
                            v.fit.choose(gap, stop, tolerance, closest);
                            v.gap = gap;
                            v.stop = stop;
                            v.tolerance = tolerance;
                            v.closest = closest;
                        }
                        v.shift = amount.at(i, c) * v.fit.change;
                    }
                    v.note = raw + v.shift;
                    if (!played || v.attack) v.strength = clamp(touch[c][i], 0.0, 1.0);
                    const int key = roundToInt(12.0 * raw);
                    if (!played && (!v.ready || key != v.last)) v.hit.fire();
                    v.last = key;
                    v.ready = true;
                    if (snapshot && shown < 4) {
                        over[shown] = v.fit.numerator;
                        under[shown] = v.fit.denominator;
                        correction[shown] = v.shift * 1200.0;
                        ++shown;
                    }
                }
                pitch[c][i] = v.note;
                const double trigger = v.hit.next();
                gate[c][i] = played ? (on ? 1.0 : 0.0) : trigger;
                velocity[c][i] = v.strength;
                bend[c][i] = v.shift * 12.0;
                match[c][i] = on && v.fit.denominator > 0 ? 1.0 : 0.0;
            }
            // A one-millisecond gate can fall between repaints. Keep the last chord in view.
            if (snapshot && (!in.connected() || shown > 0)) live.set(in.connected() ? shown : 0);
        }
    }

    void panel(Panel& p) {
        p.size(272, 314);
        p.display(8, 32, 256, 96);
        p.knob(limit, 34, 159);
        p.knob(window, 93, 159);
        p.knob(amount, 152, 159);
        p.choice(method, 188, 135, 76, 23);
        p.toggle(lock, 188, 164, 76, 23);
        p.input(in, 34, 220);
        p.input(strike, 102, 220);
        p.input(touch, 170, 220);
        p.input(root, 238, 220);
        p.output(pitch, 26, 276);
        p.output(gate, 70, 276);
        p.output(velocity, 114, 276);
        p.output(bend, 158, 276);
        p.output(bass, 202, 276);
        p.output(match, 246, 276);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 256, 96, Theme::ground, Theme::recess);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        g.fillStyle(Theme::textMuted);
        const bool preview = live.get() == 0;
        g.fillText(preview ? "C7 preview" : "Last ratios", 63, 46);
        g.fillText("Bend in cents", 205, 46);
        const int count = preview ? 4 : live.get();
        g.setStroke(Theme::line, 1);
        g.strokeLine(18, 88, 254, 88);
        for (int k = 0; k < count; ++k) {
            const double x = 16.0 + (k + 0.5) * 240.0 / count;
            int a = over[k];
            int b = under[k];
            double delta = correction[k];
            if (preview) {
                Ratio example;
                const int degree = k == 0 ? 0 : 1 + 3 * k;
                example.choose(degree / 12.0, limit.index(), window.value(), method.index() == 1);
                a = example.numerator;
                b = example.denominator;
                delta = example.change * amount.value() * 1200.0;
            }
            g.fillStyle(Theme::text);
            if (b > 0)
                g.fillText(format("%d/%d", a, b), x, 63);
            else
                g.fillText("free", x, 63);
            const double height = delta * 0.2;
            g.fillStyle(delta >= 0.0 ? Theme::accent : Theme::modulation);
            g.fillRoundRect(x - 6, 87.0 - max(0.0, height), 12, 2.0 + abs(height), 1);
            g.fillText(format("%+.1f", delta), x, 115);
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Pure thirds").set(limit, 5).set(window, 18);
        p.add("Nearest small ratio").set(limit, 16).set(method, 1);
        p.add("Let the keys ring").set(lock, true).set(amount, 65);
    }
};
