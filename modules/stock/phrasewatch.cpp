// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Listen for successive intervals so a phrase can migrate to any key.
// Every window is tested, including ones overlapping the previous hit.
// A learned reference is private to its channel and lasts until Reset.
struct PhraseWatch : Module {
    static constexpr ModuleInfo info = {
        .name = "Phrase Watch",
        .id = "com.suppleaudio.rack.phrasewatch",
        .vendor = "Supple Audio",
        .description =
            "Cue a new part when a melody returns, turns upside down or plays backwards.",
        .tags = {"generative", "melody", "pattern", "recognition"}};

    Param length = integer("Notes", 2, 8, 4)
                       .in("Listen")
                       .help(
                           "Notes per phrase. Four notes make three intervals. A learned phrase "
                           "keeps its length.");
    Param mode = choice("Match", {"Intervals", "Contour", "Pitch classes"}, 0)
                     .in("Listen")
                     .help(
                         "Compare signed steps exactly, only up, down or level, or ignore octave "
                         "differences.");
    Param tolerance =
        continuous("Cents", 0, 250, 30)
            .in("Listen")
            .help("Allowed error per interval in cents. In Contour, smaller steps count as level.");
    Param step_1 = integer("Step 1", -12, 12, 2)
                       .in("Pattern")
                       .help(
                           "Signed semitones to the next note. Paint the bars, or Shift-click to "
                           "copy the latest phrase, rounded to steps within one octave.");
    Param step_2 = step_1.repeat("Step 2", "step_2", "Pattern", 5);
    Param step_3 = step_1.repeat("Step 3", "step_3", "Pattern", -2);
    Param step_4 = step_1.repeat("Step 4", "step_4", "Pattern", 4);
    Param step_5 = step_1.repeat("Step 5", "step_5", "Pattern", -2);
    Param step_6 = step_1.repeat("Step 6", "step_6", "Pattern", -3);
    Param step_7 = step_1.repeat("Step 7", "step_7", "Pattern", -4);

    Input in = pitchIn("In").help("Melody in octaves. Each channel listens independently.");
    Input strike =
        gateIn("Strike").help("Listen to one note on each rise. Try the Gate from Motif Book.");
    Input touch =
        unipolarIn("Touch").normal(0.8).help("Velocity to pass on a match, normally 0.8.");
    Input learn = gateIn("Learn").help(
        "Capture the last complete phrase on a rise, including a simultaneous note. Start "
        "listening afresh.");
    Input reset = gateIn("Reset").help(
        "Forget learned and recent notes and return to the knobs before a simultaneous note.");
    Output pitch =
        pitchOut("Pitch").help("First pitch of the most recent forward match. Try a bass accent.");
    Output gate = gateOut("Found").help("A 1 ms pulse at the last note of a match in any key.");
    Output velocity = unipolarOut("Vel").help("Touch on the last note of the forward match.");
    Output mirror = gateOut("Mirror").help("A 1 ms pulse when all the intervals are inverted.");
    Output back = gateOut("Back").help("A 1 ms pulse for the notes played in reverse order.");
    Output progress = unipolarOut("Trail").help(
        "Fraction of the opening intervals matched by the most recent notes. One at a full match.");
    Output score = unipolarOut("Score").help(
        "Fraction of correct intervals anywhere in the last complete window.");

    const Param& stepAt(int k) {
        if (k == 0) return step_1;
        if (k == 1) return step_2;
        if (k == 2) return step_3;
        if (k == 3) return step_4;
        if (k == 4) return step_5;
        if (k == 5) return step_6;
        return step_7;
    }
    struct Listener {
        Trigger edge, copy, restart;
        Pulse match, inversion, reverse;
        Array<double, 8> notes;
        Array<double, 7> target;
        int count = 0, learned = 0;
        double start = 0, level = 0, trail = 0, fraction = 0;

        void clearWindow() {
            count = 0;
            trail = 0;
            fraction = 0;
            match.clear();
            inversion.clear();
            reverse.clear();
        }
        void push(double note) {
            for (int k = 0; k < 7; ++k) notes[k] = notes[k + 1];
            notes[7] = note;
            count = min(count + 1, 8);
        }
        double interval(int index) { return (notes[index + 1] - notes[index]) * 12.0; }
        bool same(double a, double b, int rule, double epsilon) {
            if (rule == 1) {
                const double from = abs(a) <= epsilon ? 0.0 : sign(a);
                const double to = abs(b) <= epsilon ? 0.0 : sign(b);
                return from == to;
            }
            double error = a - b;
            if (rule == 2) error -= 12.0 * round(error / 12.0);
            return abs(error) <= epsilon;
        }
        void listen(int n, int rule, double epsilon, double accent) {
            trail = 0.0;
            fraction = 0.0;
            for (int window = min(count - 1, n); window > 0; --window) {
                bool opening = true;
                for (int k = 0; k < window; ++k)
                    if (!same(interval(7 - window + k), target[k], rule, epsilon)) {
                        opening = false;
                        break;
                    }
                if (opening) {
                    trail = double(window) / n;
                    break;
                }
            }
            if (count <= n) return;
            int hits = 0;
            bool inverted = true, reversed = true;
            for (int k = 0; k < n; ++k) {
                const double step = interval(7 - n + k);
                if (same(step, target[k], rule, epsilon)) ++hits;
                if (!same(step, -target[k], rule, epsilon)) inverted = false;
                if (!same(step, -target[n - 1 - k], rule, epsilon)) reversed = false;
            }
            fraction = double(hits) / n;
            if (hits == n) {
                start = notes[7 - n];
                level = accent;
                match.fire();
            }
            if (inverted) inversion.fire();
            if (reversed) reverse.fire();
        }
    };
    Array<Listener, 16> voices;
    SharedArray<double, 7> heard, memory;
    Shared<int> available, captured;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.restart.rose(reset[c][i])) {
                    v.clearWindow();
                    v.learned = 0;
                    v.start = 0;
                    v.level = 0;
                    if (c == 0) {
                        available.set(0);
                        captured.set(0);
                    }
                }
                const bool event = v.edge.rose(strike[c][i]);
                const bool capture = v.copy.rose(learn[c][i]);
                if (event || capture) {
                    if (event) v.push(clamp(in[c][i], -32.0, 32.0));
                    const int span = roundToInt(length.at(i, c)) - 1;
                    const bool take = capture && v.count > span;
                    if (take) {
                        v.learned = span;
                        for (int k = 0; k < span; ++k) v.target[k] = v.interval(7 - span + k);
                        if (c == 0) {
                            for (int k = 0; k < span; ++k) memory[k] = v.target[k];
                            captured.set(span);
                        }
                        v.clearWindow();
                    } else if (event) {
                        const int n = v.learned > 0 ? v.learned : span;
                        if (v.learned == 0)
                            for (int k = 0; k < n; ++k) v.target[k] = stepAt(k).at(i, c);
                        v.listen(n, roundToInt(mode.at(i, c)), tolerance.at(i, c) * 0.01 + 1.0e-8,
                                 clamp(touch[c][i], 0.0, 1.0));
                    }
                    if (c == 0) {
                        for (int k = 0; k < 7; ++k) heard[k] = v.interval(k);
                        available.set(max(0, v.count - 1));
                    }
                }
                pitch[c][i] = v.start;
                gate[c][i] = v.match.next();
                velocity[c][i] = v.level;
                mirror[c][i] = v.inversion.next();
                back[c][i] = v.reverse.next();
                progress[c][i] = v.trail;
                score[c][i] = v.fraction;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Rise and fall").set(length, 3).set(mode, "contour").set(step_2, -2);
        p.add("Major arpeggio")
            .set(length, 3)
            .set(step_1, 4)
            .set(step_2, 3)
            .set(mode, "pitch_classes");
        p.add("Three repeated notes").set(length, 3).set(step_1, 0).set(step_2, 0);
        p.add("Three steps down").set(mode, "contour").set(step_1, -2).set(step_2, -2);
    }
    void panel(Panel& p) {
        p.size(336, 382);
        p.display(8, 32, 320, 132);
        for (int k = 0; k < 7; ++k) p.knob(stepAt(k), 33 + k * 45, 186, 26);
        p.knob(length, 54, 240);
        p.knob(tolerance, 123, 240);
        p.choice(mode, 174, 228, 136, 24);
        p.input(in, 36, 297);
        p.input(strike, 102, 297);
        p.input(touch, 168, 297);
        p.input(learn, 234, 297);
        p.input(reset, 300, 297);
        p.output(pitch, 33, 344);
        p.output(gate, 78, 344);
        p.output(velocity, 123, 344);
        p.output(mirror, 168, 344);
        p.output(back, 213, 344);
        p.output(progress, 258, 344);
        p.output(score, 303, 344);
    }
    int spanNow() { return captured.get() > 0 ? captured.get() : roundToInt(length.value()) - 1; }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 320, 132, 4);
        const int n = spanNow();
        g.monoFont(10);
        g.align(TextAlign::Center, TextBaseline::Middle);
        const bool held = captured.get() > 0;
        for (int k = 0; k < 7; ++k) {
            const double x = 33 + 45 * k;
            g.fillStyle(k < n ? Theme::raised : Theme::ground);
            g.fillRoundRect(x - 20, 40, 40, 102, 3);
            g.setStroke(Theme::lineLit, 1);
            g.strokeLine(x - 20, 91, x + 20, 91);
            const double step = held && k < n ? double(memory[k]) : stepAt(k).value();
            const double h = clamp(step, -12.0, 12.0) * 4.0;
            g.fillStyle(k < n ? (held ? Theme::modulation : Theme::accent) : Theme::lineLit);
            g.fillRoundRect(x - 12, 91 - max(0.0, h), 24, max(2.0, abs(h)), 2);
            if (k < n && k >= n - available.get()) {
                const double y = 91 - 4 * clamp(double(heard[7 - n + k]), -12.0, 12.0);
                g.fillStyle(Theme::recess);
                g.fillCircle(x, y, 5);
                g.fillStyle(Theme::text);
                g.fillCircle(x, y, 3);
            }
        }
        g.fillStyle(Theme::textMuted);
        if (held)
            g.fillText("Learned  /  Shift-click to keep  /  Reset to edit", 168, 153);
        else if (available.get() >= n)
            g.fillText("Shift-click to keep the last intervals", 168, 153);
        else
            g.fillText("Paint semitone steps    /    Dots follow In", 168, 153);
    }
    bool painting = false;
    double lastX = 0, lastStep = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) painting = false;
        if (p.action() == PointerAction::Press) {
            painting = p.over(11, 38, 315, 106) && captured.get() == 0;
            if (p.over(8, 32, 320, 132) && p.shift()) {
                painting = false;
                const int n = spanNow();
                if (available.get() >= n || captured.get() != 0) {
                    for (int k = 0; k < n; ++k) {
                        const double v =
                            captured.get() > 0 ? double(memory[k]) : double(heard[7 - n + k]);
                        stepAt(k).edit(clamp(roundToInt(v), -12, 12));
                    }
                    length.edit(n + 1);
                }
            }
        }
        if (painting && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            const int k = clamp(roundToInt((p.x() - 33.0) / 45.0), 0, 6);
            const double x = clamp((p.x() - 33.0) / 45.0, 0.0, 6.0);
            const double step = clamp((91.0 - p.y()) / 4.0, -12.0, 12.0);
            if (p.doubleClick()) {
                stepAt(k).reset();
                painting = false;
            } else if (p.action() == PointerAction::Press || x == lastX || roundToInt(lastX) == k) {
                stepAt(k).edit(roundToInt(step));
            } else {
                for (int j = 0; j < 7; ++j) {
                    const double t = (j - lastX) / (x - lastX);
                    if (t > 0.0 && t <= 1.0)
                        stepAt(j).edit(roundToInt(lerp(lastStep, step, t)));
                    else if (j == k)
                        stepAt(k).edit(roundToInt(step));
                }
            }
            lastX = x;
            lastStep = step;
        }
    }
};
