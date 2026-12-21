// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Two players with independent recovery. Positive coupling shares the
// effort, negative coupling lets the other player pick up the phrase.
// Simultaneous strikes both hear the strength before either spends it.
struct Accent : Module {
    static constexpr ModuleInfo info = {
        .name = "Accent Pair",
        .id = "com.suppleaudio.rack.accent",
        .vendor = "Supple Audio",
        .description = "Shape two rhythms by the strength each player regains between strikes.",
        .tags = {"rhythm", "velocity", "accent", "dynamics"}};

    Param recover = milliseconds("Recover", 5, 5000, 240)
                        .help("Milliseconds to regain about 63 percent of the missing strength.");
    Param effort =
        percent("Effort", 70)
            .help("Fraction of available strength spent by a full hit. Softer hits spend less.");
    Param link = percent("Link", -40, -100, 100)
                     .help(
                         "Positive spends the other player's strength too. Negative restores it. "
                         "Zero is independent.");
    Param minimum =
        percent("Floor", 25)
            .help("Minimum fraction of incoming velocity even when a player is exhausted.");
    Param threshold =
        percent("Strong", 80)
            .help("Velocity for a Strong pulse. Drag the line over the two recovery meters.");

    Input a = gateIn("A").help("Each rising edge plays the first part.");
    Input b =
        gateIn("B").help("Each rising edge plays the second part. Leave empty for one player.");
    Input touchA =
        unipolarIn("Touch A").normal(1.0).help("Incoming velocity for A. Defaults to 1.");
    Input touchB =
        unipolarIn("Touch B").normal(1.0).help("Incoming velocity for B. Defaults to 1.");
    Input reset =
        gateIn("Reset").help("Restore both players before simultaneous hits. Try a bar pulse.");

    Output velocityA =
        unipolarOut("Vel A").help("Held velocity for the first part, updated on each A rise.");
    Output velocityB =
        unipolarOut("Vel B").help("Held velocity for the second part, updated on each B rise.");
    Output readyA =
        unipolarOut("Ready A").help("Available strength after A plays, recovering between hits.");
    Output readyB =
        unipolarOut("Ready B").help("Available strength after B plays, recovering between hits.");
    Output strong = gateOut("Strong").help(
        "A 1 ms pulse on strikes reaching the velocity threshold in either part.");

    struct Voice {
        Trigger left;
        Trigger right;
        Trigger restart;
        Pulse mark;
        double energyA = 1.0;
        double energyB = 1.0;
        double heldA = 0.0;
        double heldB = 0.0;
        double recovery = 0.0;
        double rate = 0.0;
        double spend(double energy, double own, double other) const {
            const double leftOver = energy * (1.0 - own);
            return other >= 0.0 ? leftOver * (1.0 - other) : lerp(leftOver, 1.0, -other);
        }
    };
    Array<Voice, 16> voices;
    Shared<double> spentA, spentB, lastA, lastB;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const double ms = recover.at(i, c);
                if (ms != v.recovery) {
                    v.recovery = ms;
                    v.rate = 1.0 - exp(-1000.0 / (sampleRate() * ms));
                }
                v.energyA += (1.0 - v.energyA) * v.rate;
                v.energyB += (1.0 - v.energyB) * v.rate;
                if (v.restart.rose(reset[c][i])) {
                    v.energyA = 1.0;
                    v.energyB = 1.0;
                    v.heldA = 0.0;
                    v.heldB = 0.0;
                    v.mark.clear();
                }
                const bool left = v.left.rose(a[c][i]);
                const bool right = v.right.rose(b[c][i]);
                if (left || right) {
                    const double x = left ? clamp(touchA[c][i], 0.0, 1.0) : 0.0;
                    const double y = right ? clamp(touchB[c][i], 0.0, 1.0) : 0.0;
                    const double base = minimum.at(i, c);
                    const double cut = threshold.at(i, c);
                    if (left) v.heldA = x * lerp(base, 1.0, v.energyA);
                    if (right) v.heldB = y * lerp(base, 1.0, v.energyB);
                    if ((left && v.heldA >= cut) || (right && v.heldB >= cut)) v.mark.fire();
                    const double debitA = x * effort.at(i, c);
                    const double debitB = y * effort.at(i, c);
                    const double share = link.at(i, c);
                    v.energyA = v.spend(v.energyA, debitA, share * debitB);
                    v.energyB = v.spend(v.energyB, debitB, share * debitA);
                }
                velocityA[c][i] = v.heldA;
                velocityB[c][i] = v.heldB;
                readyA[c][i] = v.energyA;
                readyB[c][i] = v.energyB;
                strong[c][i] = v.mark.next();
            }
        }
        spentA.set(1.0 - voices[0].energyA);
        spentB.set(1.0 - voices[0].energyB);
        lastA.set(voices[0].heldA);
        lastB.set(voices[0].heldB);
    }
    void panel(Panel& p) {
        p.size(238, 266);
        p.display(8, 32, 222, 58);
        p.knob(recover, 27, 118);
        p.knob(effort, 73, 118);
        p.knob(link, 119, 118);
        p.knob(minimum, 165, 118);
        p.knob(threshold, 211, 118);
        p.input(a, 27, 180);
        p.input(touchA, 73, 180);
        p.input(reset, 119, 180);
        p.input(touchB, 165, 180);
        p.input(b, 211, 180);
        p.output(velocityA, 27, 229);
        p.output(readyA, 73, 229);
        p.output(strong, 119, 229);
        p.output(readyB, 165, 229);
        p.output(velocityB, 211, 229);
    }
    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 222, 58, 4);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(11);
        for (int k = 0; k < 2; ++k) {
            const int y = 50 + k * 22;
            const int ink = k == 0 ? Theme::accent : Theme::modulation;
            const double last = k == 0 ? lastA.get() : lastB.get();
            const double spent = k == 0 ? spentA.get() : spentB.get();
            g.fillStyle(Theme::raised);
            g.fillRoundRect(34, y - 6, 184, 12, 3);
            g.fillStyle(ink);
            if (k == 0)
                g.fillText("A", 21, y);
            else
                g.fillText("B", 21, y);
            g.fillRoundRect(34, y - 6, max(1.0, 184 * (1.0 - spent)), 12, 3);
            if (last > 0.0) {
                const double x = 34 + 184 * last;
                g.fillStyle(Theme::recess);
                g.fillCircle(x, y, 4);
                g.fillStyle(Theme::text);
                g.fillCircle(x, y, 2.5);
            }
        }
        const double mark = 34 + 184 * threshold.value();
        g.setStroke(Theme::text, 1.5);
        g.strokeLine(mark, 39, mark, 83);
        g.fillStyle(Theme::text);
        g.fillCircle(mark, 39, 2.5);
    }
    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = false;
        if (p.action() == PointerAction::Press) {
            dragging = p.over(8, 32, 222, 58);
            if (dragging && p.doubleClick()) {
                threshold.reset();
                dragging = false;
            }
        }
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag))
            threshold.editNormalized(clamp((p.x() - 34.0) / 184.0, 0.0, 1.0));
    }
    void factoryPatches(Patches& p) {
        p.add("Trade fours").set(link, -100).set(recover, 410).set(effort, 85);
        p.add("One breath").set(link, 100).set(recover, 320).set(minimum, 35);
        p.add("Soft rolls").set(link, 0).set(effort, 40).set(recover, 120).set(minimum, 50);
    }
};
